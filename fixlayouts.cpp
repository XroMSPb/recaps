#include "stdafx.h"
#include "fixlayouts.h"
#include "localization.h"
#include "utils.h"
#include <ole2.h>

// Cast through ULONG_PTR so that these are well formed on 64-bit builds too
#define HKL_HEBREW  ((HKL)(ULONG_PTR)0x040D040D)
#define HKL_ENGLISH ((HKL)(ULONG_PTR)0x04090409)

// Another application may well have the clipboard open - the clipboard
// history, browsers and chat clients all watch it - so we give it a few tries
#define CLIPBOARD_OPEN_ATTEMPTS 10
#define CLIPBOARD_OPEN_WAIT     20

// How long we wait for the active window to put the copied text on the
// clipboard before giving up on it
#define COPY_ATTEMPTS 10
#define COPY_WAIT     30

// How long we wait for a selection we asked for with a keystroke to appear
#define SELECTION_ATTEMPTS 5
#define SELECTION_WAIT     40

// How long the application gets to read the clipboard after we paste,
// before the previous contents go back on it
#define PASTE_WAIT 250

struct ClipboardFormat
{
	UINT format;
	HANDLE dataHandle;
};

struct ClipboardData
{
	int count;
	ClipboardFormat* dataArray;
	DWORD sequence;
	LONG keyboardInput;
	bool modified;
};

LONG GetKeyboardInputGeneration();

enum TextStatus {
	TextNotRun, TextRunning, TextFocusChanged, TextClipboardUnavailable,
	TextInputChanged, TextClipboardChanged, TextNoChange, TextPasteRequested,
	TextRestoreFailed,
};
static volatile LONG g_textStatus = TextNotRun;
static void SetTextStatus(TextStatus status)
{
	InterlockedExchange(&g_textStatus, status);
}

const WCHAR* GetTextOperationStatus()
{
	static constexpr Ui::Phrase labels[] = {
		{L"No text operation yet.", L"Текст ещё не преобразовывался."},
		{L"Working.", L"Преобразование выполняется."},
		{L"Stopped: focus changed.", L"Остановлено: фокус изменился."},
		{L"Stopped: clipboard could not be backed up.", L"Остановлено: не удалось сохранить буфер обмена."},
		{L"Stopped: new keyboard input.", L"Остановлено: получен новый ввод с клавиатуры."},
		{L"Newer clipboard data kept.", L"Сохранено новое содержимое буфера обмена."},
		{L"No replacement was pasted.", L"Текст не был заменён."},
		{L"Paste requested.", L"Отправлена команда вставки."},
		{L"Clipboard restoration failed.", L"Не удалось восстановить буфер обмена."},
	};
	return labels[InterlockedCompareExchange(&g_textStatus, 0, 0)].Get();
}

// The window that owns the clipboard while we work with it
static HWND g_clipboardWindow = NULL;

// Formats that ask the Windows 10 and 11 clipboard history and the cloud
// clipboard to leave the data we put on the clipboard alone
static UINT g_cfExcludeFromMonitor = 0;
static UINT g_cfCanIncludeInHistory = 0;
static UINT g_cfCanUploadToCloud = 0;

///////////////////////////////////////////////////////////////////////////////
// Remembers the window to open the clipboard with and registers the clipboard
// formats we need
void SetClipboardWindow(HWND hwnd)
{
	g_clipboardWindow = hwnd;
	g_cfExcludeFromMonitor  = RegisterClipboardFormat(L"ExcludeClipboardContentFromMonitorProcessing");
	g_cfCanIncludeInHistory = RegisterClipboardFormat(L"CanIncludeInClipboardHistory");
	g_cfCanUploadToCloud    = RegisterClipboardFormat(L"CanUploadToCloudClipboard");
}

///////////////////////////////////////////////////////////////////////////////
// Opens the clipboard, retrying while another application holds it open.
//
// The window we pass in becomes the clipboard owner, and it must not be NULL:
// EmptyClipboard sets the owner to NULL when the clipboard was opened without
// a window, and SetClipboardData then fails.
static BOOL OpenClipboardWithRetry()
{
	for (int i = 0; i < CLIPBOARD_OPEN_ATTEMPTS; i++)
	{
		if (OpenClipboard(g_clipboardWindow))
			return TRUE;
		Sleep(CLIPBOARD_OPEN_WAIT);
	}

	PrintDebugString("Could not open the clipboard, last error %lu", GetLastError());
	return FALSE;
}

///////////////////////////////////////////////////////////////////////////////
// Puts a single DWORD on the clipboard under `format`.
// Must be called with the clipboard open.
static void SetClipboardDword(UINT format, DWORD value)
{
	if (!format)
		return;

	HANDLE handle = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
	if (!handle)
		return;

	DWORD* data = (DWORD*)GlobalLock(handle);
	if (!data)
	{
		GlobalFree(handle);
		return;
	}
	*data = value;
	GlobalUnlock(handle);

	if (!SetClipboardData(format, handle))
		GlobalFree(handle);
}

///////////////////////////////////////////////////////////////////////////////
// Keeps the text we are about to put on the clipboard out of the clipboard
// history and out of the cloud clipboard: it is a temporary value of ours, not
// something the user copied.
// Must be called with the clipboard open.
static void ExcludeFromClipboardHistory()
{
	SetClipboardDword(g_cfExcludeFromMonitor, 1);
	SetClipboardDword(g_cfCanIncludeInHistory, 0);
	SetClipboardDword(g_cfCanUploadToCloud, 0);
}

///////////////////////////////////////////////////////////////////////////////
// Puts unicode text on the clipboard
static BOOL SetClipboardText(ClipboardData* formats, const WCHAR* text)
{
	size_t size = sizeof(WCHAR) * (wcslen(text) + 1);
	HANDLE handle = GlobalAlloc(GMEM_MOVEABLE, size);
	if (!handle)
		return FALSE;

	WCHAR* clipboardText = (WCHAR*)GlobalLock(handle);
	if (!clipboardText)
	{
		GlobalFree(handle);
		return FALSE;
	}
	memcpy(clipboardText, text, size);
	GlobalUnlock(handle);

	if (!OpenClipboardWithRetry())
	{
		GlobalFree(handle);
		return FALSE;
	}

	BOOL result = FALSE;
	bool replaced = false;
	if (formats->sequence == GetClipboardSequenceNumber() &&
		formats->keyboardInput == GetKeyboardInputGeneration() && EmptyClipboard())
	{
		formats->modified = true;
		replaced = true;
		if (SetClipboardData(CF_UNICODETEXT, handle))
		{
			// the clipboard owns the handle now
			ExcludeFromClipboardHistory();
			result = TRUE;
		}
		formats->sequence = GetClipboardSequenceNumber();
	}
	if (!result)
	{
		GlobalFree(handle);
	}

	CloseClipboard();
	// Windows can synthesize text formats when the writing window closes
	// the clipboard. Only adopt that sequence while our window is the owner.
	if (replaced)
	{
		DWORD sequence = GetClipboardSequenceNumber();
		if (GetClipboardOwner() != g_clipboardWindow)
			return FALSE;
		formats->sequence = sequence;
	}
	return result;
}

///////////////////////////////////////////////////////////////////////////////
// Gets unicode text from the clipboard. 
// You must free the returned string when you do not need it anymore.
static WCHAR* GetOpenClipboardText()
{
	WCHAR* text = NULL;
	HANDLE handle = GetClipboardData(CF_UNICODETEXT);
	if (handle)
	{
		const WCHAR* clipboardText = (const WCHAR*)GlobalLock(handle);
		if (clipboardText)
		{
			// GlobalSize is rounded up, so look for the terminator ourselves
			// and never read past the end of the block
			size_t maxLength = GlobalSize(handle) / sizeof(WCHAR);
			size_t length = 0;
			while (length < maxLength && clipboardText[length] != L'\0')
				length++;

			text = (WCHAR*)malloc(sizeof(WCHAR) * (length + 1));
			if (text)
			{
				memcpy(text, clipboardText, sizeof(WCHAR) * length);
				text[length] = L'\0';
			}
			GlobalUnlock(handle);
		}
	}

	return text;
}

///////////////////////////////////////////////////////////////////////////////
// Tells whether a clipboard format can be copied aside and put back later.
//
// Display-only and private formats can depend on the original owner.
static BOOL IsRestorableClipboardFormat(UINT format)
{
	switch (format)
	{
	case CF_DSPBITMAP:
	case CF_DSPMETAFILEPICT:
	case CF_DSPENHMETAFILE:
	case CF_OWNERDISPLAY:
		return FALSE;
	default:
		break;
	}

	if (format >= CF_PRIVATEFIRST && format <= CF_PRIVATELAST)
		return FALSE;
	return TRUE;
}

static HANDLE CopyClipboardFormat(UINT format, HANDLE source)
{
	if (!source)
		return NULL;
	switch (format)
	{
	case CF_BITMAP:
	case CF_PALETTE:
	case CF_METAFILEPICT:
		return OleDuplicateData(source, (CLIPFORMAT)format, GMEM_MOVEABLE);
	case CF_ENHMETAFILE:
		return CopyEnhMetaFile((HENHMETAFILE)source, NULL);
	default:
		return GlobalSize(source) ? OleDuplicateData(source, (CLIPFORMAT)format, GMEM_MOVEABLE) : NULL;
	}
}

static void FreeClipboardFormat(const ClipboardFormat& format)
{
	switch (format.format)
	{
	case CF_BITMAP:
	case CF_PALETTE:
		DeleteObject((HGDIOBJ)format.dataHandle);
		return;
	case CF_ENHMETAFILE:
		DeleteEnhMetaFile((HENHMETAFILE)format.dataHandle);
		return;
	case CF_METAFILEPICT:
		if (auto* pict = (const METAFILEPICT*)GlobalLock(format.dataHandle))
		{
			DeleteMetaFile(pict->hMF);
			GlobalUnlock(format.dataHandle);
		}
		break;
	}
	GlobalFree(format.dataHandle);
}

///////////////////////////////////////////////////////////////////////////////
// Stores the clipboard data in all the formats we can put back in `formats`.
// You must call FreeClipboardData on `formats` when it is no longer needed.
static void FreeClipboardData(ClipboardData* formats);

static BOOL StoreClipboardData(ClipboardData* formats)
{
	ZeroMemory(formats, sizeof(*formats));

	if (!OpenClipboardWithRetry())
		return FALSE;

	formats->keyboardInput = GetKeyboardInputGeneration();
	int maxFormats = CountClipboardFormats();
	if (maxFormats <= 0)
	{
		// the clipboard is empty - there is nothing to remember, but putting
		// it back later still means emptying it
		formats->sequence = GetClipboardSequenceNumber();
		CloseClipboard();
		return TRUE;
	}

	formats->dataArray = (ClipboardFormat*)malloc(sizeof(ClipboardFormat) * maxFormats);
	if (!formats->dataArray)
	{
		CloseClipboard();
		return FALSE;
	}
	ZeroMemory(formats->dataArray, sizeof(ClipboardFormat) * maxFormats);

	SetLastError(ERROR_SUCCESS);
	UINT format = EnumClipboardFormats(0);
	while (format != 0 && formats->count < maxFormats)
	{
		if (!IsRestorableClipboardFormat(format))
			break;
		HANDLE copy = CopyClipboardFormat(format, GetClipboardData(format));
		if (!copy)
			break;
		formats->dataArray[formats->count++] = {format, copy};

		SetLastError(ERROR_SUCCESS);
		format = EnumClipboardFormats(format);
	}

	BOOL complete = format == 0 && GetLastError() == ERROR_SUCCESS && formats->count == maxFormats;
	formats->sequence = GetClipboardSequenceNumber();
	CloseClipboard();
	if (!complete)
		FreeClipboardData(formats);
	return complete;
}

///////////////////////////////////////////////////////////////////////////////
// Restores the data in the clipboard from `formats` that was generated by
// StoreClipboardData. Every handle the clipboard accepts becomes its property
// and is dropped from `formats`.
static BOOL RestoreClipboardData(ClipboardData* formats)
{
	if (!formats->modified)
		return TRUE;
	if (!OpenClipboardWithRetry())
		return FALSE;

	if (formats->sequence != GetClipboardSequenceNumber())
	{
		CloseClipboard();
		return TRUE; // a newer copy belongs to the user or another application
	}
	if (!EmptyClipboard())
	{
		CloseClipboard();
		return FALSE;
	}
	BOOL result = TRUE;
	for (int i = 0; i < formats->count; i++)
	{
		if (!formats->dataArray[i].dataHandle)
			continue;

		if (SetClipboardData(formats->dataArray[i].format, formats->dataArray[i].dataHandle))
			formats->dataArray[i].dataHandle = NULL;
		else
			result = FALSE;
	}

	CloseClipboard();
	return result;
}

///////////////////////////////////////////////////////////////////////////////
// Frees `formats` allocated by StoreClipboardData, along with any handle the
// clipboard did not take over
static void FreeClipboardData(ClipboardData* formats)
{
	if (formats->dataArray)
	{
		for (int i = 0; i < formats->count; i++)
		{
			if (formats->dataArray[i].dataHandle)
				FreeClipboardFormat(formats->dataArray[i]);
		}
		free(formats->dataArray);
	}

	ZeroMemory(formats, sizeof(*formats));
}

///////////////////////////////////////////////////////////////////////////////
// Asks UI Automation what the focused control has selected.
//
// This is what EM_GETSEL could never do: UI Automation reaches the control
// through its accessibility interface, so it works across process boundaries
// and in applications whose controls are not windows at all. When the focused
// element does not implement the text pattern we say so and the caller falls
// back to the clipboard.
//
// Returns TRUE when it could find out. *ppText is then the selected text, or
// NULL when nothing is selected; free it with free(). *pIsDocument, when
// asked for, says whether what has the focus is a document rather than a
// field, which decides what selecting everything would mean.
static BOOL GetSelectedTextFromFocus(IUIAutomation* automation, WCHAR** ppText, BOOL* pIsDocument)
{
	*ppText = NULL;
	if (pIsDocument)
		*pIsDocument = FALSE;

	if (!automation)
		return FALSE;

	BOOL answered = FALSE;
	IUIAutomationElement* focused = NULL;
	if (SUCCEEDED(automation->GetFocusedElement(&focused)) && focused != NULL)
	{
		CONTROLTYPEID controlType = 0;
		if (pIsDocument && SUCCEEDED(focused->get_CurrentControlType(&controlType)))
			*pIsDocument = (controlType == UIA_DocumentControlTypeId);

		IUIAutomationTextPattern* textPattern = NULL;
		if (SUCCEEDED(focused->GetCurrentPatternAs(UIA_TextPatternId,
				IID_IUIAutomationTextPattern, (void**)&textPattern)) && textPattern != NULL)
		{
			IUIAutomationTextRangeArray* ranges = NULL;
			if (SUCCEEDED(textPattern->GetSelection(&ranges)) && ranges != NULL)
			{
				int count = 0;
				ranges->get_Length(&count);
				answered = TRUE;

				IUIAutomationTextRange* range = NULL;
				if (count > 0 && SUCCEEDED(ranges->GetElement(0, &range)) && range != NULL)
				{
					BSTR selected = NULL;
					if (SUCCEEDED(range->GetText(-1, &selected)) && selected != NULL)
					{
						UINT length = SysStringLen(selected);
						if (length > 0)
						{
							size_t size = sizeof(WCHAR) * (length + 1);
							*ppText = (WCHAR*)malloc(size);
							if (*ppText)
								memcpy(*ppText, selected, size);
						}
						SysFreeString(selected);
					}
					range->Release();
				}
				ranges->Release();
			}
			textPattern->Release();
		}
		focused->Release();
	}

	return answered;
}

///////////////////////////////////////////////////////////////////////////////
// Waits for a selection we just asked for with a keystroke to appear.
//
// The keystroke has to travel to the other application and be acted upon
// there, which takes a good deal longer than it takes us to ask the question
// again, so asking once and believing the answer finds nothing selected.
static WCHAR* WaitForSelection(IUIAutomation* automation, const WCHAR* expected = NULL)
{
	for (int i = 0; i < SELECTION_ATTEMPTS; i++)
	{
		Sleep(SELECTION_WAIT);

		WCHAR* text = NULL;
		GetSelectedTextFromFocus(automation, &text, NULL);
		if (text && (!expected || wcscmp(text, expected) == 0))
			return text;
		free(text);
	}

	return NULL;
}

///////////////////////////////////////////////////////////////////////////////
HWND RemoteGetFocus();
static BOOL SendKeyCombo(HWND focus, BYTE modifier, BYTE vk, BOOL extended = FALSE);
static BOOL SelectSuffix(HWND focus, size_t length);

///////////////////////////////////////////////////////////////////////////////
static bool ClipboardOperationCurrent(const ClipboardData* formats)
{
	return formats->keyboardInput == GetKeyboardInputGeneration() &&
		formats->sequence == GetClipboardSequenceNumber();
}

static bool PasteText(HWND focus, ClipboardData* formats, const WCHAR* text)
{
	if (focus != RemoteGetFocus() || !SetClipboardText(formats, text) ||
		!ClipboardOperationCurrent(formats) || !SendKeyCombo(focus, VK_LCONTROL, 'V'))
		return false;
	Sleep(PASTE_WAIT);
	return true;
}

static void FinishTextOperation(HWND focus, ClipboardData* formats, bool pasteRequested)
{
	TextStatus status = pasteRequested ? TextPasteRequested : TextNoChange;
	if (formats->sequence != GetClipboardSequenceNumber())
		status = TextClipboardChanged;
	else if (!pasteRequested && focus != RemoteGetFocus())
		status = TextFocusChanged;
	else if (!pasteRequested && formats->keyboardInput != GetKeyboardInputGeneration())
		status = TextInputChanged;
	if (!RestoreClipboardData(formats))
		status = TextRestoreFailed;
	FreeClipboardData(formats);
	SetTextStatus(status);
}

// Accept clipboard data from the target of our Ctrl+C while the user is still
// in the same control and has not started typing a new command.
static WCHAR* CopySelectedText(HWND focus, ClipboardData* formats)
{
	DWORD targetProcess = 0;
	if (!GetWindowThreadProcessId(focus, &targetProcess) ||
		!ClipboardOperationCurrent(formats) || !SendKeyCombo(focus, VK_LCONTROL, 'C'))
		return NULL;

	for (int i = 0; i < COPY_ATTEMPTS; i++)
	{
		Sleep(COPY_WAIT);
		if (formats->keyboardInput != GetKeyboardInputGeneration() || focus != RemoteGetFocus())
			return NULL;
		if (formats->sequence == GetClipboardSequenceNumber() || !OpenClipboardWithRetry())
			continue;
		DWORD ownerProcess = 0;
		HWND owner = GetClipboardOwner();
		if (owner)
			GetWindowThreadProcessId(owner, &ownerProcess);
		if (formats->sequence == GetClipboardSequenceNumber() || ownerProcess != targetProcess)
		{
			CloseClipboard();
			return NULL;
		}
		WCHAR* text = GetOpenClipboardText();
		if (text && formats->keyboardInput == GetKeyboardInputGeneration() && focus == RemoteGetFocus())
		{
			formats->sequence = GetClipboardSequenceNumber();
			formats->modified = true;
			CloseClipboard();
			return text;
		}
		CloseClipboard();
		free(text);
	}

	return NULL;
}

// A key that types punctuation in one layout can type a letter in another.
// Only whitespace separates words for layout correction.
static const WCHAR* LastWordStart(const WCHAR* text)
{
	const WCHAR* start = NULL;
	bool afterSpace = true;
	for (; *text; text++)
	{
		WORD type = 0;
		GetStringTypeW(CT_CTYPE1, text, 1, &type);
		if (type & C1_CNTRL && *text != L'\t')
			return NULL;
		bool space = (type & C1_SPACE) != 0;
		if (afterSpace && !space)
			start = text;
		afterSpace = space;
	}
	return start;
}

static WCHAR* ReadSelection(HWND focus, IUIAutomation* automation, ClipboardData* formats,
	const WCHAR* expected = NULL)
{
	WCHAR* text = automation ? WaitForSelection(automation, expected) : NULL;
	if (!text)
		text = CopySelectedText(focus, formats);
	return text;
}

static WCHAR* SelectLastWord(HWND focus, IUIAutomation* automation, ClipboardData* formats)
{
	if (!ClipboardOperationCurrent(formats) || !SendKeyCombo(focus, VK_LSHIFT, VK_HOME, TRUE))
		return NULL;
	WCHAR* prefix = ReadSelection(focus, automation, formats);
	if (!prefix)
		return NULL;

	const WCHAR* word = LastWordStart(prefix);
	if (word == prefix)
		return prefix;

	WCHAR* selected = NULL;
	if (word && ClipboardOperationCurrent(formats) && SelectSuffix(focus, wcslen(word)))
	{
		selected = ReadSelection(focus, automation, formats, word);
		// Different editors move by different character units. Verify the
		// selection before pasting so adjacent text cannot be replaced.
		if (selected && wcscmp(selected, word) == 0)
		{
			free(prefix);
			return selected;
		}
	}
	if (formats->keyboardInput == GetKeyboardInputGeneration())
		SendKeyCombo(focus, 0, VK_RIGHT, TRUE);
	free(selected);
	free(prefix);
	return NULL;
}

///////////////////////////////////////////////////////////////////////////////
// Converts the text in the active window from one keyboard layout to another
// using the clipboard.
void ConvertSelectedTextInActiveWindow(HWND focus, HKL hklSource, HKL hklTarget, bool correctLastWord)
{
	if (focus != RemoteGetFocus())
	{
		SetTextStatus(TextFocusChanged);
		return;
	}
	SetTextStatus(TextRunning);

	// store previous clipboard data. if we cannot, we leave the clipboard
	// alone rather than destroy what the user had on it.
	ClipboardData prevClipboardData;
	if (!StoreClipboardData(&prevClipboardData))
	{
		SetTextStatus(TextClipboardUnavailable);
		PrintDebugString("Could not store the clipboard, giving up on the conversion");
		return;
	}

	WCHAR* sourceText = NULL;
	BOOL isDocument = FALSE;

	IUIAutomation* automation = NULL;
	CoCreateInstance(CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER,
		IID_IUIAutomation, (void**)&automation);

	// Ask UI Automation first: it hands us the selected text without going
	// near the clipboard, and it also tells us when nothing is selected.
	BOOL selectionKnown = GetSelectedTextFromFocus(automation, &sourceText, &isDocument);
	bool selectedLastWord = false;
	if (correctLastWord && sourceText == NULL)
	{
		if (!selectionKnown)
			sourceText = CopySelectedText(focus, &prevClipboardData);
		if (sourceText == NULL)
		{
			sourceText = SelectLastWord(focus, automation, &prevClipboardData);
			selectedLastWord = sourceText != NULL;
		}
	}
	else if (selectionKnown && sourceText == NULL && ClipboardOperationCurrent(&prevClipboardData))
	{
		// Nothing is selected, so there is nothing to convert yet. In a field -
		// a search box, an address bar - taking all of it is what the user
		// means by fixing what they just typed. In a document that would take
		// the entire text, so the line up to the caret is taken instead: a
		// phrase of short words is one line, and taking only the word before
		// the caret would leave the rest of it in the wrong layout.
		BOOL selected = isDocument
			? SendKeyCombo(focus, VK_LSHIFT, VK_HOME, TRUE)
			: SendKeyCombo(focus, VK_LCONTROL, 'A');
		if (selected)
			sourceText = WaitForSelection(automation);
	}

	if (automation)
	{
		automation->Release();
		automation = NULL;
	}

	if (sourceText == NULL && !correctLastWord)
	{
		// the application does not tell us, so go through the clipboard
		sourceText = CopySelectedText(focus, &prevClipboardData);
		if (!sourceText && !isDocument && ClipboardOperationCurrent(&prevClipboardData))
		{
			// nothing was selected: select the whole field and try again. Never
			// in a document, where that would mean the whole text.
			if (SendKeyCombo(focus, VK_LCONTROL, 'A'))
				sourceText = CopySelectedText(focus, &prevClipboardData);
		}
	}

	bool pasted = false;
	if (sourceText)
	{
		size_t length = wcslen(sourceText);
		WCHAR* targetText = (WCHAR*)malloc(sizeof(WCHAR) * (length + 1));
		if (targetText)
		{
			// if the string only matches one particular layout, use it
			// otherwise use the provided layout
			int matches = 0;
			HKL hklDetected = DetectLayoutFromString(sourceText, &matches);
			if (matches == 1)
				hklSource = hklDetected;

			// convert the text between layouts and put it on the clipboard
			if (LayoutConvertString(sourceText, targetText, length + 1, hklSource, hklTarget))
				pasted = PasteText(focus, &prevClipboardData, targetText);

			free(targetText);
		}
	}
	if (sourceText && selectedLastWord && !pasted &&
		prevClipboardData.keyboardInput == GetKeyboardInputGeneration())
		SendKeyCombo(focus, 0, VK_RIGHT, TRUE);
	free(sourceText);

	FinishTextOperation(focus, &prevClipboardData, pasted);
}

///////////////////////////////////////////////////////////////////////////////
// Converts text in the active window only if text is already selected.
// Does nothing and avoids touching the clipboard if no selection is found.
void ConvertOnlySelectedText(HWND focus, HKL hklSource, HKL hklTarget)
{
	SetTextStatus(focus == RemoteGetFocus() ? TextNoChange : TextFocusChanged);
	if (focus != RemoteGetFocus() || hklSource == NULL || hklTarget == NULL || hklSource == hklTarget)
		return;

	IUIAutomation* automation = NULL;
	CoCreateInstance(CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER,
		IID_IUIAutomation, (void**)&automation);
	if (!automation)
		return;

	WCHAR* sourceText = NULL;
	BOOL isDocument = FALSE;
	BOOL selectionKnown = GetSelectedTextFromFocus(automation, &sourceText, &isDocument);
	automation->Release();

	// If UI Automation confirmed that there is an existing non-empty selection:
	if (selectionKnown && sourceText != NULL && sourceText[0] != L'\0')
	{
		ClipboardData prevClipboardData;
		if (!StoreClipboardData(&prevClipboardData))
		{
			SetTextStatus(TextClipboardUnavailable);
			free(sourceText);
			return;
		}

		bool pasted = false;
		size_t length = wcslen(sourceText);
		WCHAR* targetText = (WCHAR*)malloc(sizeof(WCHAR) * (length + 1));
		if (targetText)
		{
			int matches = 0;
			HKL hklDetected = DetectLayoutFromString(sourceText, &matches);
			if (matches == 1)
				hklSource = hklDetected;

			if (LayoutConvertString(sourceText, targetText, length + 1, hklSource, hklTarget))
				pasted = PasteText(focus, &prevClipboardData, targetText);

			free(targetText);
		}

		FinishTextOperation(focus, &prevClipboardData, pasted);
		free(sourceText);
	}
	else if (sourceText != NULL)
	{
		free(sourceText);
	}
}

///////////////////////////////////////////////////////////////////////////////
// Cycles string case between lower, UPPER, and Title Case.
// Also inverts accidental CapsLock typos (e.g., "пРИВЕТ" -> "Привет").
static void CycleStringCase(const WCHAR* src, WCHAR* dst, size_t size)
{
	if (!src || !dst || size == 0)
		return;

	size_t len = wcslen(src);
	if (len == 0 || size <= len)
	{
		if (size > 0) dst[0] = L'\0';
		return;
	}

	size_t countUpper = 0;
	size_t countLower = 0;
	BOOL firstIsUpper = FALSE;

	for (size_t i = 0; i < len; i++)
	{
		WCHAR c = src[i];
		BOOL upper = IsCharUpperW(c);
		BOOL lower = IsCharLowerW(c);
		if (upper || lower)
		{
			if (countUpper == 0 && countLower == 0)
				firstIsUpper = upper;
			if (upper)
				countUpper++;
			else
				countLower++;
		}
	}

	enum CaseMode { MODE_UPPER, MODE_LOWER, MODE_TITLE, MODE_INVERT };
	CaseMode mode = MODE_LOWER;

	if (countLower > 0 && countUpper == 0)
	{
		// all lower -> UPPER
		mode = MODE_UPPER;
	}
	else if (countUpper > 0 && countLower == 0)
	{
		// ALL UPPER -> Title Case
		mode = MODE_TITLE;
	}
	else if (!firstIsUpper && countUpper > 0)
	{
		// Inverted caps lock accidental typo (e.g. "пРИВЕТ" or "hELLO") -> "Привет" / "Hello"
		mode = MODE_INVERT;
	}
	else
	{
		// Title case or mixed -> all lower
		mode = MODE_LOWER;
	}

	BOOL newWord = TRUE;
	for (size_t i = 0; i < len; i++)
	{
		WCHAR c = src[i];
		dst[i] = c;
		switch (mode)
		{
		case MODE_UPPER:
			CharUpperBuffW(&dst[i], 1);
			break;
		case MODE_LOWER:
			CharLowerBuffW(&dst[i], 1);
			break;
		case MODE_TITLE:
			if (IsCharAlphaW(c))
			{
				if (newWord)
					CharUpperBuffW(&dst[i], 1);
				else
					CharLowerBuffW(&dst[i], 1);
				newWord = FALSE;
			}
			else
			{
				newWord = TRUE;
			}
			break;
		case MODE_INVERT:
			if (IsCharUpperW(c))
				CharLowerBuffW(&dst[i], 1);
			else if (IsCharLowerW(c))
				CharUpperBuffW(&dst[i], 1);
			break;
		}
	}
	dst[len] = L'\0';
	// A single capital (or a series of initials) is already in title case.
	if (mode == MODE_TITLE && wcscmp(src, dst) == 0)
		CharLowerBuffW(dst, (DWORD)len);
}

///////////////////////////////////////////////////////////////////////////////
// Cycles the case of selected text (or current field/line) in the active window
void CycleCaseInActiveWindow(HWND focus)
{
	if (focus != RemoteGetFocus())
	{
		SetTextStatus(TextFocusChanged);
		return;
	}
	SetTextStatus(TextRunning);

	ClipboardData prevClipboardData;
	if (!StoreClipboardData(&prevClipboardData))
	{
		SetTextStatus(TextClipboardUnavailable);
		return;
	}

	WCHAR* sourceText = NULL;
	BOOL isDocument = FALSE;

	IUIAutomation* automation = NULL;
	CoCreateInstance(CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER,
		IID_IUIAutomation, (void**)&automation);

	BOOL selectionKnown = GetSelectedTextFromFocus(automation, &sourceText, &isDocument);
	if (selectionKnown && sourceText == NULL && ClipboardOperationCurrent(&prevClipboardData))
	{
		BOOL selected = isDocument
			? SendKeyCombo(focus, VK_LSHIFT, VK_HOME, TRUE)
			: SendKeyCombo(focus, VK_LCONTROL, 'A');
		if (selected)
			sourceText = WaitForSelection(automation);
	}

	if (automation)
		automation->Release();

	if (sourceText == NULL)
	{
		sourceText = CopySelectedText(focus, &prevClipboardData);
		if (!sourceText && !isDocument && ClipboardOperationCurrent(&prevClipboardData))
		{
			if (SendKeyCombo(focus, VK_LCONTROL, 'A'))
				sourceText = CopySelectedText(focus, &prevClipboardData);
		}
	}

	bool pasted = false;
	if (sourceText)
	{
		size_t length = wcslen(sourceText);
		WCHAR* targetText = (WCHAR*)malloc(sizeof(WCHAR) * (length + 1));
		if (targetText)
		{
			CycleStringCase(sourceText, targetText, length + 1);
			if (wcscmp(sourceText, targetText) != 0)
				pasted = PasteText(focus, &prevClipboardData, targetText);
			free(targetText);
		}
		free(sourceText);
	}

	FinishTextOperation(focus, &prevClipboardData, pasted);
}

static inline BOOL IsCyrillicLayout(HKL hkl)
{
	WORD lang = PRIMARYLANGID(LOWORD((ULONG_PTR)hkl));
	return (lang == LANG_RUSSIAN || lang == LANG_UKRAINIAN || lang == LANG_BELARUSIAN);
}

///////////////////////////////////////////////////////////////////////////////
// Converts a character from one keyboard layout to another
WCHAR LayoutConvertChar(WCHAR ch, HKL hklSource, HKL hklTarget)
{
	// special handling for some ambivalent characters in hebrew layout
	if (hklSource == HKL_HEBREW && hklTarget == HKL_ENGLISH)
	{
		switch (ch)
		{
			case L'.':  return L'/';
			case L'/':  return L'q';
			case L'\'': return L'w';
			case L',':  return L'\'';
		}
	}
	else if (hklSource == HKL_ENGLISH && hklTarget == HKL_HEBREW)
	{
		switch (ch)
		{
			case L'/':  return L'.';
			case L'q':  return L'/';
			case L'w':  return L'\'';
			case L'\'': return L',';
		}
	}
	else if (ch == L'\x2116' && !IsCyrillicLayout(hklTarget))
	{
		// № has no virtual key in US layout; map it to '#' (same physical key Shift+3)
		return L'#';
	}

	// get the virtual key code and the shift state using the character and the source keyboard layout
	SHORT vkAndShift = VkKeyScanEx(ch, hklSource);
	if (vkAndShift == -1)
		return 0; // no such char in source keyboard layout

	BYTE vk = LOBYTE(vkAndShift);
	BYTE shift = HIBYTE(vkAndShift);

	// convert the shift state returned from VkKeyScanEx to an array that represents the
	// key state usable with ToUnicodeEx that we will be calling next
	BYTE keyState[256] = {0};
	if (shift & 1) keyState[VK_SHIFT] = 0x80;	// turn on high bit
	if (shift & 2) keyState[VK_CONTROL] = 0x80;
	if (shift & 4) keyState[VK_MENU] = 0x80;

	// convert virtual key and key state to a new character using the target keyboard layout.
	// We pass scan code and flag 0x04 (bit 2) so that ToUnicodeEx does not modify the
	// internal keyboard driver state (such as dead-key buffer) on Windows 10/11.
	WCHAR buffer[10] = {0};
	UINT scanCode = MapVirtualKeyEx(vk, MAPVK_VK_TO_VSC, hklSource);
	int result = ToUnicodeEx(vk, scanCode, keyState, buffer, _countof(buffer), 0x04, hklTarget);

	// result can be 1 (single char) or -1 (dead-key char).
	// result can also be > 1 if the char translates to multiple characters in target layout,
	// but we take the first char to keep simple 1:1 mapping.
	if (result == 1 || result == -1)
		return buffer[0];
	
	// conversion failed for some reason
	return 0;
}

///////////////////////////////////////////////////////////////////////////////
// Converts a string from one keyboard layout to another
size_t LayoutConvertString(const WCHAR* str, WCHAR* buffer, size_t size, HKL hklSource, HKL hklTarget)
{
	size_t i;
	size_t changed = 0;
	size_t length = wcslen(str);
	for (i = 0; i < length && i < size-1; i++)
	{
		// A character the source layout cannot produce - a line break, a dash
		// pasted in from somewhere, an emoji - is kept as it is. Abandoning
		// the whole string over one of them is why converting a paragraph in
		// a document did nothing at all.
		WCHAR ch = LayoutConvertChar(str[i], hklSource, hklTarget);
		buffer[i] = ch ? ch : str[i];
		if (ch != 0 && ch != str[i])
			changed++;
	}
	buffer[i] = '\0';

	// nothing came out any different, so there is nothing worth pasting
	return changed ? i : 0;
}

///////////////////////////////////////////////////////////////////////////////
// Goes through all the installed keyboard layouts and returns a layout that
// can generate the string. If not matching layout is found, returns NULL.
// If `pmatches` is not NULL it will be set to the number of matched layouts.
HKL DetectLayoutFromString(const WCHAR* str, int* pmatches)
{
	HKL result = NULL;
	UINT layoutCount = GetKeyboardLayoutList(0, NULL);
	HKL* hkls = (HKL*)malloc(sizeof(HKL) * layoutCount);
	if (!hkls)
	{
		if (pmatches)
			*pmatches = 0;
		return NULL;
	}
	layoutCount = GetKeyboardLayoutList(layoutCount, hkls);

	int matches = 0;
	size_t length = wcslen(str);
	for (UINT layout = 0; layout < layoutCount; layout++)
	{
		BOOL validLayout = TRUE;
		for (size_t i = 0; i < length; i++)
		{
			SHORT vk = VkKeyScanEx(str[i], hkls[layout]);
			if (vk == -1)
			{
				validLayout = FALSE;
				break;
			}
		}
		if (validLayout)
		{
			matches++;
			if (!result)
				result = hkls[layout];
		}
	}

	free(hkls);

	if (pmatches)
		*pmatches = matches;

	return result;
}

///////////////////////////////////////////////////////////////////////////////
// Fills in one keyboard event for SendInput.
//
// SendInput rather than keybd_event, which this used to call: keybd_event is
// deprecated, and it sends no scan code, which applications that read the raw
// input instead of the window messages ignore.
static void FillKeyInput(INPUT* input, BYTE vk, BOOL extended, BOOL keyUp)
{
	ZeroMemory(input, sizeof(*input));
	input->type = INPUT_KEYBOARD;
	input->ki.wVk = vk;
	input->ki.wScan = (WORD)MapVirtualKey(vk, MAPVK_VK_TO_VSC);
	input->ki.dwFlags = (extended ? KEYEVENTF_EXTENDEDKEY : 0) | (keyUp ? KEYEVENTF_KEYUP : 0);
}

///////////////////////////////////////////////////////////////////////////////
// Simulates a key press in the active window
BOOL SendKey(BYTE vk, BOOL extended)
{
	INPUT inputs[2];
	FillKeyInput(&inputs[0], vk, extended, FALSE);
	FillKeyInput(&inputs[1], vk, extended, TRUE);

	return SendInput(2, inputs, sizeof(INPUT)) == 2;
}

///////////////////////////////////////////////////////////////////////////////
// Send input only while the intended control still has focus and the user
// has released the modifiers. Injecting releases changes their live state.
static bool CanSendInput(HWND focus)
{
	const int keys[] = {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN};
	for (int key : keys)
	{
		if (GetAsyncKeyState(key) & 0x8000)
			return false;
	}
	return focus == RemoteGetFocus();
}

static BOOL SendKeyCombo(HWND focus, BYTE modifier, BYTE vk, BOOL extended)
{
	if (!CanSendInput(focus))
		return FALSE;

	INPUT inputs[4];
	UINT count = 0;
	if (modifier != 0)
		FillKeyInput(&inputs[count++], modifier, modifier == VK_LWIN, FALSE);
	FillKeyInput(&inputs[count++], vk, extended, FALSE);
	FillKeyInput(&inputs[count++], vk, extended, TRUE);
	if (modifier != 0)
		FillKeyInput(&inputs[count++], modifier, modifier == VK_LWIN, TRUE);

	return SendInput(count, inputs, sizeof(INPUT)) == count;
}

static BOOL SelectSuffix(HWND focus, size_t length)
{
	if (length > (UINT_MAX - 4) / 2 || length > (SIZE_MAX / sizeof(INPUT) - 4) / 2)
		return FALSE;
	UINT count = (UINT)(2 * length + 4);
	INPUT* inputs = (INPUT*)malloc(count * sizeof(INPUT));
	if (!inputs)
		return FALSE;

	// Collapse the line selection back to the caret, then select just its
	// suffix. Send both steps together so no keystroke falls between them.
	FillKeyInput(&inputs[0], VK_RIGHT, TRUE, FALSE);
	FillKeyInput(&inputs[1], VK_RIGHT, TRUE, TRUE);
	FillKeyInput(&inputs[2], VK_LSHIFT, FALSE, FALSE);
	for (UINT i = 3; i < count - 1; i += 2)
	{
		FillKeyInput(&inputs[i], VK_LEFT, TRUE, FALSE);
		FillKeyInput(&inputs[i + 1], VK_LEFT, TRUE, TRUE);
	}
	FillKeyInput(&inputs[count - 1], VK_LSHIFT, FALSE, TRUE);
	BOOL selected = CanSendInput(focus) && SendInput(count, inputs, sizeof(INPUT)) == count;
	free(inputs);
	return selected;
}

// Windows itself advances to the next layout when it receives Win+Space.
BOOL SendSystemLayoutShortcut(HWND focus)
{
	return SendKeyCombo(focus, VK_LWIN, VK_SPACE);
}
