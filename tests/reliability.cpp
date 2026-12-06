#include "../stdafx.h"
#include <algorithm>
#include <string>
#include <vector>

namespace {
const HWND App = (HWND)1;
const HWND Other = (HWND)2;
const HWND ClipboardWindow = (HWND)3;
const HKL English = (HKL)1, Russian = (HKL)2, German = (HKL)3;
struct PostedMessage { UINT id; WPARAM argument; };
std::vector<PostedMessage> messages;
std::vector<HKL> layouts;
bool pressed[256] = {};
HWND active = App;
HKL activeLayout = English;
int systemSwitches = 0;
HWND clipboardOwner = nullptr;
HWND clipboardOpener = nullptr;
DWORD clipboardSequence = 1;
bool modifiedWhileOpen = false;
struct Format { UINT id; HANDLE data; };
std::vector<Format> clipboard;
unsigned idleTime = 0, pasteAt = 0;
std::wstring pasted;
bool changedDuringPaste = false;
enum class CopyResult { Nothing, Own, Foreign, NewInput };
CopyResult copyResult = CopyResult::Nothing;
bool copySent = false;

int checks = 0;
void Check(bool condition, const char* expression, int line) {
    ++checks;
    if (!condition) {
        fprintf(stderr, "Line %d: %s\n", line, expression);
        exit(1);
    }
}
#define CHECK(...) Check((__VA_ARGS__), #__VA_ARGS__, __LINE__)

SHORT WINAPI KeyState(int key) {
    if (key == VK_SHIFT) return pressed[VK_LSHIFT] || pressed[VK_RSHIFT] ? -32768 : 0;
    if (key == VK_CONTROL) return pressed[VK_LCONTROL] || pressed[VK_RCONTROL] ? -32768 : 0;
    if (key == VK_MENU) return pressed[VK_LMENU] || pressed[VK_RMENU] ? -32768 : 0;
    return pressed[key] ? -32768 : 0;
}
BOOL WINAPI Post(HWND, UINT id, WPARAM arg, LPARAM) { messages.push_back({id, arg}); return TRUE; }
LRESULT WINAPI NextHook(HHOOK, int, WPARAM, LPARAM) { return 0; }
HWND WINAPI Foreground() { return active; }
DWORD WINAPI WindowThread(HWND window, LPDWORD process) {
    if (process) *process = (DWORD)(UINT_PTR)window;
    return (DWORD)(UINT_PTR)window;
}
BOOL WINAPI GuiThread(DWORD, PGUITHREADINFO) { return FALSE; }
HKL WINAPI ActiveLayout(DWORD) { return activeLayout; }
int WINAPI Layouts(int capacity, HKL* output) {
    if (!capacity) return (int)layouts.size();
    int count = (std::min)(capacity, (int)layouts.size());
    std::copy_n(layouts.begin(), count, output);
    return count;
}
BOOL WINAPI Open(HWND window) { clipboardOpener = window; modifiedWhileOpen = false; return TRUE; }
BOOL WINAPI Close() {
    if (modifiedWhileOpen && std::any_of(clipboard.begin(), clipboard.end(), [](const Format& entry) {
            return entry.id == CF_UNICODETEXT;
        })) {
        ++clipboardSequence; // Windows adds synthesized text formats on close.
    }
    clipboardOpener = nullptr;
    return TRUE;
}
BOOL WINAPI Empty() {
    for (const auto& format : clipboard) GlobalFree(format.data);
    clipboard.clear();
    clipboardOwner = clipboardOpener;
    modifiedWhileOpen = true;
    ++clipboardSequence;
    return TRUE;
}
HANDLE WINAPI Put(UINT format, HANDLE handle) {
    clipboard.push_back({format, handle});
    modifiedWhileOpen = true;
    ++clipboardSequence;
    return handle;
}
HANDLE WINAPI Read(UINT format) {
    for (const auto& entry : clipboard)
        if (entry.id == format) return entry.data;
    return nullptr;
}
HWND WINAPI Owner() { return clipboardOwner; }
DWORD WINAPI Sequence() { return clipboardSequence; }
int WINAPI Count() { return (int)clipboard.size(); }
UINT WINAPI Enumerate(UINT previous) {
    if (!previous) return clipboard.empty() ? 0 : clipboard.front().id;
    for (size_t i = 0; i + 1 < clipboard.size(); ++i)
        if (clipboard[i].id == previous) return clipboard[i + 1].id;
    return 0;
}
void Publish(HWND owner, const WCHAR* value, UINT format = CF_UNICODETEXT) {
    Open(owner);
    Empty();
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (wcslen(value) + 1) * sizeof(WCHAR));
    auto* text = (WCHAR*)GlobalLock(memory);
    wcscpy_s(text, wcslen(value) + 1, value);
    GlobalUnlock(memory);
    Put(format, memory);
    Close();
}
std::wstring CurrentText() {
    HANDLE memory = Read(CF_UNICODETEXT);
    if (!memory) return {};
    auto* text = (const WCHAR*)GlobalLock(memory);
    std::wstring result(text);
    GlobalUnlock(memory);
    return result;
}
UINT WINAPI Input(UINT count, LPINPUT keys, int) {
    for (UINT i = 0; i < count; ++i) {
        if (keys[i].ki.dwFlags & KEYEVENTF_KEYUP) continue;
        if (keys[i].ki.wVk == 'V') pasteAt = idleTime + 180;
        if (keys[i].ki.wVk == 'C') copySent = true;
        if (keys[i].ki.wVk == VK_SPACE) ++systemSwitches;
    }
    return count;
}
void WINAPI Advance(DWORD duration);
}

#undef PostMessage
#define PostMessage Post
#define CallNextHookEx NextHook
#define GetAsyncKeyState KeyState
#define GetForegroundWindow Foreground
#define GetWindowThreadProcessId WindowThread
#define GetGUIThreadInfo GuiThread
#define GetKeyboardLayout ActiveLayout
#define GetKeyboardLayoutList Layouts
#define SendInput Input
#define OpenClipboard Open
#define CloseClipboard Close
#define EmptyClipboard Empty
#define SetClipboardData Put
#define GetClipboardData Read
#define GetClipboardOwner Owner
#define GetClipboardSequenceNumber Sequence
#define CountClipboardFormats Count
#define EnumClipboardFormats Enumerate
#define Sleep Advance
#include "../recaps.cpp"
#include "../fixlayouts.cpp"

namespace {
bool Key(DWORD key, bool down = true, bool injected = false) {
    KBDLLHOOKSTRUCT data{};
    data.vkCode = key;
    if (injected) data.flags = LLKHF_INJECTED;
    bool swallow = LowLevelHookProc(HC_ACTION, down ? WM_KEYDOWN : WM_KEYUP, (LPARAM)&data) == 1;
    if (!swallow) pressed[key] = down;
    return swallow;
}

void WINAPI Advance(DWORD duration) {
    idleTime += duration;
    if (copySent) {
        copySent = false;
        if (copyResult == CopyResult::NewInput) Key('C');
        if (copyResult != CopyResult::Nothing)
            Publish(copyResult == CopyResult::Foreign ? Other : App, L"new copy");
    }
    if (pasteAt && idleTime >= pasteAt) {
        pasted = CurrentText();
        pasteAt = 0;
        if (changedDuringPaste) Publish(Other, L"new copy during paste");
    }
}

void Reset() {
    ResetKeyboardShortcuts();
    std::fill_n(pressed, 256, false);
    std::fill_n(g_swallowedKeys, 256, false);
    messages.clear();
    g_options = RecapsOptions{};
    g_ignoreActive = 0;
    g_settingsOpen = false;
    active = App;
    activeLayout = English;
    layouts = {English, Russian};
    systemSwitches = 0;
}

void TestShortcuts() {
    Reset();
    CHECK(Key(VK_CAPITAL));
    LONG generation = GetKeyboardInputGeneration();
    CHECK(Key(VK_CAPITAL) && Key(VK_CAPITAL, false));
    CHECK(GetKeyboardInputGeneration() == generation);
    CHECK(messages.size() == 1 && messages[0].id == APPWM_SWITCH_LAYOUT);
    Reset();
    Key(VK_LCONTROL);
    CHECK(Key(VK_CAPITAL) && Key(VK_CAPITAL, false) && messages.empty());
    Key(VK_LCONTROL, false);
    CHECK(messages.size() == 1 && messages[0].id == APPWM_SWITCH_AND_CONVERT);
    Reset();
    Key(VK_RSHIFT);
    CHECK(Key(VK_CAPITAL));
    Key(VK_RSHIFT, false);
    CHECK(Key(VK_CAPITAL, false) && messages.size() == 1 && messages[0].id == APPWM_CYCLE_CASE);
    Reset();
    Key(VK_LMENU); Key(VK_LSHIFT); Key(VK_LMENU, false); Key(VK_LSHIFT, false);
    CHECK(messages.size() == 1 && messages[0].id == APPWM_SWITCH_TO_NUMBER && messages[0].argument == 0);
    Reset();
    Key(VK_RSHIFT); Key(VK_RMENU); Key(VK_RSHIFT, false); Key(VK_RMENU, false);
    CHECK(messages.size() == 1 && messages[0].id == APPWM_SWITCH_TO_NUMBER && messages[0].argument == 1);
    Reset();
    Key(VK_LMENU); Key(VK_RSHIFT); Key(VK_LMENU, false); Key(VK_RSHIFT, false);
    CHECK(messages.empty());
    Reset();
    g_options.shortcuts[SwitchLayoutAction] = {'A', MOD_ALT | MOD_CONTROL};
    Key(VK_LCONTROL, true, true); Key(VK_RMENU);
    CHECK(!Key('A') && messages.empty());
    Reset();
    Key(VK_LWIN); CHECK(!Key(VK_SPACE)); Key(VK_SPACE, false); Key(VK_LWIN, false);
    CHECK(messages.empty());
    CHECK(!Key(VK_CAPITAL, true, true) && messages.empty());
    g_ignoreActive = 1;
    CHECK(!Key(VK_CAPITAL) && messages.empty());
}

void VerifyRequest() {
    g_switchFocus = App;
    g_switchFrom = English;
    g_switchTo = Russian;
    g_switchInputGeneration = GetKeyboardInputGeneration();
}

void TestFallback() {
    Reset();
    VerifyRequest();
    VerifySwitch();
    CHECK(systemSwitches == 1);
    VerifySwitch();
    CHECK(systemSwitches == 1);
    Reset();
    layouts.push_back(German);
    VerifyRequest();
    VerifySwitch();
    CHECK(systemSwitches == 0);
    Reset();
    VerifyRequest();
    active = Other;
    VerifySwitch();
    CHECK(systemSwitches == 0);
    Reset();
    VerifyRequest();
    Key('A');
    VerifySwitch();
    CHECK(systemSwitches == 0);
    Reset();
    VerifyRequest();
    activeLayout = Russian;
    VerifySwitch();
    CHECK(systemSwitches == 0 && wcscmp(g_layoutStatus.Get(), L"Target layout confirmed.") == 0);
}

void TestClipboard() {
    Reset();
    g_clipboardWindow = ClipboardWindow;
    ClipboardData snapshot{};
    Publish(Other, L"initial");
    CHECK(StoreClipboardData(&snapshot));
    CHECK(PasteText(App, &snapshot, L"temporary"));
    CHECK(pasted == L"temporary");
    FinishTextOperation(App, &snapshot, true);
    CHECK(CurrentText() == L"initial");

    CHECK(StoreClipboardData(&snapshot));
    Publish(Other, L"new before write");
    CHECK(!PasteText(App, &snapshot, L"temporary"));
    FinishTextOperation(App, &snapshot, false);
    CHECK(CurrentText() == L"new before write");

    changedDuringPaste = true;
    CHECK(StoreClipboardData(&snapshot));
    CHECK(PasteText(App, &snapshot, L"temporary"));
    FinishTextOperation(App, &snapshot, true);
    CHECK(CurrentText() == L"new copy during paste");
    changedDuringPaste = false;

    CHECK(StoreClipboardData(&snapshot));
    active = Other;
    CHECK(!PasteText(App, &snapshot, L"temporary"));
    FinishTextOperation(App, &snapshot, false);
    CHECK(CurrentText() == L"new copy during paste");
    active = App;

    for (auto outcome : {CopyResult::Nothing, CopyResult::Own, CopyResult::Foreign, CopyResult::NewInput}) {
        Publish(Other, L"initial");
        CHECK(StoreClipboardData(&snapshot));
        copyResult = outcome;
        WCHAR* selected = CopySelectedText(App, &snapshot);
        CHECK((selected != nullptr) == (outcome == CopyResult::Own));
        free(selected);
        FinishTextOperation(App, &snapshot, false);
        CHECK(CurrentText() == (outcome == CopyResult::Foreign || outcome == CopyResult::NewInput
            ? L"new copy" : L"initial"));
    }

    Publish(Other, L"private", CF_PRIVATEFIRST);
    CHECK(!StoreClipboardData(&snapshot) && Owner() == Other && Read(CF_PRIVATEFIRST));
    Open(Other);
    Empty();
    Close();
}
}

int main() {
    Ui::SetLanguage(Ui::Language::English);
    TestShortcuts();
    TestFallback();
    TestClipboard();
    const WCHAR line[] = L"first Lj,hsq  ";
    CHECK(wcscmp(LastWordStart(line), L"Lj,hsq  ") == 0);
    WCHAR cased[10]{};
    CycleStringCase(L"\u043f\u0420\u0418\u0412\u0415\u0422", cased, _countof(cased));
    CHECK(wcscmp(cased, L"\u041f\u0440\u0438\u0432\u0435\u0442") == 0);
    CHECK(Ui::DecodeLanguage(99) == Ui::Language::Windows);
    CHECK(wcsstr(AboutText.Get(), L"Co-author: XroM") != nullptr);
    Ui::SetLanguage(Ui::DecodeLanguage(2));
    CHECK(wcsstr(AboutText.Get(), L"Соавтор: XroM") != nullptr);
    CHECK(wcscmp(g_layoutStatus.Get(), L"Нужная раскладка включена.") == 0);
    SetTextStatus(TextFocusChanged);
    CHECK(wcscmp(GetTextOperationStatus(), L"Остановлено: фокус изменился.") == 0);
    Ui::SetLanguage(Ui::Language::Windows);
    CHECK(Ui::IsRussian() == (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN));
    printf("Passed %d reliability assertions.\n", checks);
}
