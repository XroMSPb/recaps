#include "stdafx.h"
#include "settings_ui.h"
#include "resource.h"
#include <algorithm>
#include <shellapi.h>

#define TASK_NAME L"Recaps"

static BOOL RunCommandHidden(const WCHAR* exe, const WCHAR* params, BOOL asAdmin, DWORD* pExitCode)
{
    if (asAdmin)
    {
        SHELLEXECUTEINFO sei = {0};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = exe;
        sei.lpParameters = params;
        sei.nShow = SW_HIDE;

        if (!ShellExecuteEx(&sei))
            return FALSE;

        if (sei.hProcess)
        {
            WaitForSingleObject(sei.hProcess, 10000);
            if (pExitCode)
                GetExitCodeProcess(sei.hProcess, pExitCode);
            CloseHandle(sei.hProcess);
        }
        return TRUE;
    }
    else
    {
        WCHAR cmdline[1024];
        swprintf_s(cmdline, _countof(cmdline), L"\"%s\" %s", exe, params);

        STARTUPINFO si = {0};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;

        PROCESS_INFORMATION pi = {0};
        if (!CreateProcess(NULL, cmdline, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
            return FALSE;

        WaitForSingleObject(pi.hProcess, 10000);
        if (pExitCode)
            GetExitCodeProcess(pi.hProcess, pExitCode);

        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return TRUE;
    }
}

static BOOL IsRunningElevated()
{
    BOOL isElevated = FALSE;
    HANDLE hToken = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
    {
        TOKEN_ELEVATION elevation;
        DWORD cbSize = sizeof(TOKEN_ELEVATION);
        if (GetTokenInformation(hToken, TokenElevation, &elevation, sizeof(elevation), &cbSize))
        {
            isElevated = elevation.TokenIsElevated != 0;
        }
        CloseHandle(hToken);
    }
    return isElevated;
}

BOOL IsAdminAutostartEnabled()
{
    DWORD exitCode = 1;
    if (RunCommandHidden(L"schtasks.exe", L"/Query /TN \"" TASK_NAME L"\"", FALSE, &exitCode))
    {
        return (exitCode == 0);
    }
    return FALSE;
}

BOOL SetAdminAutostart(BOOL enable)
{
    WCHAR exePath[MAX_PATH];
    if (GetModuleFileName(NULL, exePath, _countof(exePath)) == 0)
        return FALSE;

    BOOL elevated = IsRunningElevated();

    if (enable)
    {
        WCHAR params[MAX_PATH + 128];
        swprintf_s(params, _countof(params),
            L"/Create /TN \"" TASK_NAME L"\" /TR \"\\\"%s\\\"\" /SC ONLOGON /RL HIGHEST /F",
            exePath);

        DWORD exitCode = 1;
        BOOL ok = RunCommandHidden(L"schtasks.exe", params, !elevated, &exitCode);
        return ok && (exitCode == 0);
    }
    else
    {
        DWORD exitCode = 1;
        BOOL ok = RunCommandHidden(L"schtasks.exe", L"/Delete /TN \"" TASK_NAME L"\" /F", !elevated, &exitCode);
        return ok && (exitCode == 0);
    }
}

bool IsSupportedShortcut(Shortcut shortcut)
{
    if (shortcut.key == 0)
        return true;
    if (shortcut.modifiers & ~(MOD_CONTROL | MOD_ALT | MOD_SHIFT))
        return false;
    // Leave the native Caps Lock chord available and keep plain typing intact.
    if (shortcut.key == VK_CAPITAL)
        return (shortcut.modifiers & MOD_ALT) == 0;
    if ((shortcut.key >= 'A' && shortcut.key <= 'Z') ||
        (shortcut.key >= '0' && shortcut.key <= '9'))
        return (shortcut.modifiers & (MOD_CONTROL | MOD_ALT)) != 0;
    return (shortcut.key >= VK_F1 && shortcut.key <= VK_F24) ||
        shortcut.key == VK_SCROLL || shortcut.key == VK_INSERT;
}

bool SameShortcut(Shortcut first, Shortcut second)
{
    return first.key != 0 && first.key == second.key && first.modifiers == second.modifiers;
}

namespace {
constexpr int KeyControls[] = {IDC_SWITCH_KEY, IDC_CORRECT_KEY, IDC_CASE_KEY};
constexpr int ModifierControls[] = {IDC_SWITCH_MODIFIERS, IDC_CORRECT_MODIFIERS, IDC_CASE_MODIFIERS};
constexpr int TargetControls[] = {IDC_LEFT_LAYOUT, IDC_RIGHT_LAYOUT};
constexpr Ui::Phrase ActionNames[] = {
    {L"Switch layout", L"Смена раскладки"},
    {L"Correct layout", L"Исправление раскладки"},
    {L"Cycle text case", L"Смена регистра"},
};

struct DialogContext {
    SettingsDialogData& data;
    std::array<std::vector<std::wstring>, 2> targets;
};

void LocalizeDialog(HWND dialog)
{
    if (!Ui::IsRussian())
        return;
    SetWindowText(dialog, L"Настройки Recaps");
    struct Caption { int control; const WCHAR* text; };
    const Caption captions[] = {
        {IDC_SHORTCUT_GROUP, L"Сочетания клавиш"},
        {IDC_SWITCH_LABEL, L"Смена раскладки"},
        {IDC_CORRECT_LABEL, L"Исправление"},
        {IDC_CASE_LABEL, L"Смена регистра"},
        {IDC_CONVERT_SELECTION, L"Исправлять выделение при смене раскладки"},
        {IDC_CORRECT_WORD, L"Исправление последнего слова"},
        {IDC_WORD_HINT, L"При исправлении раскладки, если текст не выделен."},
        {IDC_SHORTCUT_DEFAULTS, L"Сбросить сочетания"},
        {IDC_LAYOUT_GROUP, L"Раскладки клавиатуры"},
        {IDC_LAYOUT_UP, L"Выше"},
        {IDC_LAYOUT_DOWN, L"Ниже"},
        {IDC_LAYOUT_ENABLED, L"Включить в цикл"},
        {IDC_LEFT_LABEL, L"Левый Alt+Shift"},
        {IDC_RIGHT_LABEL, L"Правый Alt+Shift"},
        {IDC_IGNORED_GROUP, L"Исключения"},
        {IDC_IGNORE_ADD, L"Добавить…"},
        {IDC_IGNORE_ACTIVE, L"Добавить активное"},
        {IDC_IGNORE_REMOVE, L"Удалить"},
        {IDC_GENERAL_GROUP, L"Общие"},
        {IDC_CARET, L"Показывать индикатор у курсора"},
        {IDC_SOUND, L"Звук при смене раскладки"},
        {IDC_UI_LANGUAGE_LABEL, L"Язык интерфейса"},
        {IDOK, L"ОК"},
        {IDCANCEL, L"Отмена"},
    };
    for (const auto& caption : captions)
        SetDlgItemText(dialog, caption.control, caption.text);
}

void AddChoice(HWND dialog, int control, const WCHAR* label, UINT value)
{
    LRESULT index = SendDlgItemMessage(dialog, control, CB_ADDSTRING, 0, (LPARAM)label);
    if (index >= 0)
        SendDlgItemMessage(dialog, control, CB_SETITEMDATA, index, value);
}

void SelectChoice(HWND dialog, int control, UINT value)
{
    LRESULT count = SendDlgItemMessage(dialog, control, CB_GETCOUNT, 0, 0);
    for (LRESULT i = 0; i < count; i++) {
        if (SendDlgItemMessage(dialog, control, CB_GETITEMDATA, i, 0) == (LRESULT)value) {
            SendDlgItemMessage(dialog, control, CB_SETCURSEL, i, 0);
            return;
        }
    }
    SendDlgItemMessage(dialog, control, CB_SETCURSEL, 0, 0);
}

UINT GetChoice(HWND dialog, int control)
{
    LRESULT index = SendDlgItemMessage(dialog, control, CB_GETCURSEL, 0, 0);
    return index == CB_ERR ? 0 : (UINT)SendDlgItemMessage(dialog, control, CB_GETITEMDATA, index, 0);
}

void ShowShortcuts(HWND dialog, const std::array<Shortcut, ShortcutCount>& shortcuts)
{
    for (size_t i = 0; i < shortcuts.size(); i++) {
        SelectChoice(dialog, KeyControls[i], shortcuts[i].key);
        SelectChoice(dialog, ModifierControls[i], shortcuts[i].modifiers);
    }
}

bool ReadShortcuts(HWND dialog, std::array<Shortcut, ShortcutCount>& shortcuts)
{
    std::wstring error;
    for (size_t i = 0; i < shortcuts.size(); i++) {
        UINT key = GetChoice(dialog, KeyControls[i]);
        shortcuts[i] = {key, key ? GetChoice(dialog, ModifierControls[i]) : 0};
        EnableWindow(GetDlgItem(dialog, ModifierControls[i]), key != 0);
        if (!IsSupportedShortcut(shortcuts[i]) && error.empty()) {
            error = key == VK_CAPITAL
                ? Ui::Text(L"Alt+CapsLock is reserved for standard Caps Lock.",
                    L"Alt+CapsLock зарезервировано для обычного CapsLock.")
                : Ui::Text(L"Use Ctrl or Alt with a letter or digit.",
                    L"Для букв и цифр добавьте Ctrl или Alt.");
        }
        for (size_t previous = 0; previous < i && error.empty(); previous++) {
            if (SameShortcut(shortcuts[i], shortcuts[previous])) {
                WCHAR conflict[240];
                swprintf_s(conflict, Ui::Text(L"The same shortcut is assigned to %s and %s.",
                    L"«%s» и «%s» используют одно сочетание."),
                    ActionNames[i].Get(), ActionNames[previous].Get());
                error = conflict;
            }
        }
    }
    SetDlgItemText(dialog, IDC_SHORTCUT_STATUS, error.c_str());
    EnableWindow(GetDlgItem(dialog, IDOK), error.empty());
    return error.empty();
}

void FillShortcutChoices(HWND dialog)
{
    struct ModifierChoice { const WCHAR* name; UINT bits; };
    const ModifierChoice choices[] = {
        {Ui::Text(L"None", L"Нет"), 0}, {L"Ctrl", MOD_CONTROL}, {L"Shift", MOD_SHIFT}, {L"Alt", MOD_ALT},
        {L"Ctrl+Shift", MOD_CONTROL | MOD_SHIFT}, {L"Ctrl+Alt", MOD_CONTROL | MOD_ALT},
        {L"Alt+Shift", MOD_ALT | MOD_SHIFT}, {L"Ctrl+Alt+Shift", MOD_CONTROL | MOD_ALT | MOD_SHIFT},
    };
    for (size_t i = 0; i < ShortcutCount; i++) {
        for (const auto& choice : choices)
            AddChoice(dialog, ModifierControls[i], choice.name, choice.bits);
        AddChoice(dialog, KeyControls[i], Ui::Text(L"Disabled", L"Отключено"), 0);
        AddChoice(dialog, KeyControls[i], L"CapsLock", VK_CAPITAL);
        AddChoice(dialog, KeyControls[i], L"Scroll Lock", VK_SCROLL);
        AddChoice(dialog, KeyControls[i], L"Insert", VK_INSERT);
        for (UINT key = VK_F1; key <= VK_F24; key++) {
            WCHAR name[5];
            swprintf_s(name, L"F%u", key - VK_F1 + 1);
            AddChoice(dialog, KeyControls[i], name, key);
        }
        for (UINT key = 'A'; key <= 'Z'; key++) {
            const WCHAR name[] = {(WCHAR)key, 0};
            AddChoice(dialog, KeyControls[i], name, key);
        }
        for (UINT key = '0'; key <= '9'; key++) {
            const WCHAR name[] = {(WCHAR)key, 0};
            AddChoice(dialog, KeyControls[i], name, key);
        }
    }
}

void FillTargets(HWND dialog, DialogContext& context)
{
    for (size_t side = 0; side < context.targets.size(); side++) {
        int control = TargetControls[side];
        auto& targets = context.targets[side];
        const auto& configured = context.data.options.altShiftLayouts[side];
        AddChoice(dialog, control, side == 0 ? Ui::Text(L"First in cycle", L"Первая в цикле")
            : Ui::Text(L"Second in cycle", L"Вторая в цикле"), 0);
        AddChoice(dialog, control, Ui::Text(L"Disabled in Recaps", L"Отключено в Recaps"), 1);
        targets = {L"", DisabledLayoutShortcut};
        for (const auto& layout : context.data.layouts) {
            AddChoice(dialog, control, layout.name.c_str(), (UINT)targets.size());
            targets.push_back(layout.id);
        }
        auto selected = std::find(targets.begin(), targets.end(), configured);
        UINT index = (UINT)(selected - targets.begin());
        if (selected == targets.end()) {
            const auto unavailable = std::wstring(Ui::Text(L"Unavailable (", L"Недоступна (")) + configured + L")";
            AddChoice(dialog, control, unavailable.c_str(), index);
            targets.push_back(configured);
        }
        SelectChoice(dialog, control, index);
    }
}

void ShowLayoutSelection(HWND dialog, const SettingsDialogData& data)
{
    LRESULT index = SendDlgItemMessage(dialog, IDC_LAYOUTS, LB_GETCURSEL, 0, 0);
    bool selected = index >= 0 && (size_t)index < data.layouts.size();
    EnableWindow(GetDlgItem(dialog, IDC_LAYOUT_UP), selected && index > 0);
    EnableWindow(GetDlgItem(dialog, IDC_LAYOUT_DOWN), selected && (size_t)index + 1 < data.layouts.size());
    EnableWindow(GetDlgItem(dialog, IDC_LAYOUT_ENABLED), selected);
    CheckDlgButton(dialog, IDC_LAYOUT_ENABLED,
        selected && data.layouts[index].enabled ? BST_CHECKED : BST_UNCHECKED);
}

void ShowLayouts(HWND dialog, const SettingsDialogData& data, LRESULT selected)
{
    SendDlgItemMessage(dialog, IDC_LAYOUTS, LB_RESETCONTENT, 0, 0);
    for (const auto& layout : data.layouts) {
        const auto label = std::wstring(layout.enabled ? L"" : Ui::Text(L"[Excluded] ", L"[Исключена] ")) + layout.name;
        SendDlgItemMessage(dialog, IDC_LAYOUTS, LB_ADDSTRING, 0, (LPARAM)label.c_str());
    }
    SendDlgItemMessage(dialog, IDC_LAYOUTS, LB_SETCURSEL, selected, 0);
    ShowLayoutSelection(dialog, data);
}

bool CanIgnore(const SettingsDialogData& data, const std::wstring& name)
{
    return !name.empty() && data.ignoredApps.size() < data.maxIgnoredApps &&
        std::none_of(data.ignoredApps.begin(), data.ignoredApps.end(), [&](const std::wstring& app) {
            return _wcsicmp(app.c_str(), name.c_str()) == 0;
        });
}

void ShowIgnored(HWND dialog, const SettingsDialogData& data, LRESULT selected)
{
    SendDlgItemMessage(dialog, IDC_IGNORED, LB_RESETCONTENT, 0, 0);
    for (const auto& app : data.ignoredApps)
        SendDlgItemMessage(dialog, IDC_IGNORED, LB_ADDSTRING, 0, (LPARAM)app.c_str());
    SendDlgItemMessage(dialog, IDC_IGNORED, LB_SETCURSEL, selected, 0);
    EnableWindow(GetDlgItem(dialog, IDC_IGNORE_REMOVE), selected >= 0 && (size_t)selected < data.ignoredApps.size());
    EnableWindow(GetDlgItem(dialog, IDC_IGNORE_ADD), data.ignoredApps.size() < data.maxIgnoredApps);
    EnableWindow(GetDlgItem(dialog, IDC_IGNORE_ACTIVE), CanIgnore(data, data.activeApp));
}

void AddIgnored(HWND dialog, SettingsDialogData& data, const std::wstring& name)
{
    if (CanIgnore(data, name)) {
        data.ignoredApps.push_back(name);
        ShowIgnored(dialog, data, data.ignoredApps.size() - 1);
    }
}

void BrowseForIgnoredApp(HWND dialog, SettingsDialogData& data)
{
    WCHAR path[MAX_PATH] = L"";
    OPENFILENAME picker = {sizeof(picker)};
    picker.hwndOwner = dialog;
    picker.lpstrTitle = Ui::Text(L"Add an ignored application", L"Добавить приложение в исключения");
    picker.lpstrFilter = Ui::Text(L"Applications (*.exe)\0*.exe\0\0", L"Приложения (*.exe)\0*.exe\0\0");
    picker.lpstrFile = path;
    picker.nMaxFile = _countof(path);
    picker.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileName(&picker)) {
        const WCHAR* separator = wcsrchr(path, L'\\');
        AddIgnored(dialog, data, separator ? separator + 1 : path);
    }
}

INT_PTR CALLBACK SettingsProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_INITDIALOG) {
        auto& context = *(DialogContext*)lParam;
        SetWindowLongPtr(dialog, DWLP_USER, lParam);
        LocalizeDialog(dialog);
        AddChoice(dialog, IDC_UI_LANGUAGE, Ui::Text(L"Windows default", L"Как в Windows"), (UINT)Ui::Language::Windows);
        AddChoice(dialog, IDC_UI_LANGUAGE, L"English", (UINT)Ui::Language::English);
        AddChoice(dialog, IDC_UI_LANGUAGE, L"Русский", (UINT)Ui::Language::Russian);
        SelectChoice(dialog, IDC_UI_LANGUAGE, (UINT)context.data.options.language);
        FillShortcutChoices(dialog);
        ShowShortcuts(dialog, context.data.options.shortcuts);
        std::array<Shortcut, ShortcutCount> shortcuts;
        ReadShortcuts(dialog, shortcuts);
        ShowLayouts(dialog, context.data, 0);
        FillTargets(dialog, context);
        ShowIgnored(dialog, context.data, 0);
        CheckDlgButton(dialog, IDC_CONVERT_SELECTION, context.data.options.convertSelection ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_CORRECT_WORD, context.data.options.correctLastWord ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_CARET, context.data.options.caretIndicator ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_SOUND, context.data.options.soundFeedback ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    }
    if (message != WM_COMMAND)
        return FALSE;

    auto* context = (DialogContext*)GetWindowLongPtr(dialog, DWLP_USER);
    if (context == nullptr)
        return FALSE;
    auto& data = context->data;
    const int control = LOWORD(wParam);
    if (HIWORD(wParam) == CBN_SELCHANGE &&
        ((control >= IDC_SWITCH_KEY && control <= IDC_CASE_KEY) ||
         (control >= IDC_SWITCH_MODIFIERS && control <= IDC_CASE_MODIFIERS))) {
        std::array<Shortcut, ShortcutCount> shortcuts;
        ReadShortcuts(dialog, shortcuts);
        return TRUE;
    }

    LRESULT layoutIndex = SendDlgItemMessage(dialog, IDC_LAYOUTS, LB_GETCURSEL, 0, 0);
    LRESULT ignoredIndex = SendDlgItemMessage(dialog, IDC_IGNORED, LB_GETCURSEL, 0, 0);
    switch (control) {
    case IDC_SHORTCUT_DEFAULTS: {
        ShowShortcuts(dialog, DefaultShortcuts);
        for (int target : TargetControls)
            SelectChoice(dialog, target, 0);
        std::array<Shortcut, ShortcutCount> shortcuts;
        ReadShortcuts(dialog, shortcuts);
        return TRUE;
    }
    case IDC_LAYOUTS:
        ShowLayoutSelection(dialog, data);
        return TRUE;
    case IDC_LAYOUT_UP:
    case IDC_LAYOUT_DOWN: {
        LRESULT destination = layoutIndex + (control == IDC_LAYOUT_UP ? -1 : 1);
        if (layoutIndex >= 0 && (size_t)layoutIndex < data.layouts.size() &&
            destination >= 0 && (size_t)destination < data.layouts.size()) {
            std::swap(data.layouts[layoutIndex], data.layouts[destination]);
            ShowLayouts(dialog, data, destination);
        }
        return TRUE;
    }
    case IDC_LAYOUT_ENABLED:
        if (layoutIndex >= 0 && (size_t)layoutIndex < data.layouts.size()) {
            data.layouts[layoutIndex].enabled = IsDlgButtonChecked(dialog, control) == BST_CHECKED;
            ShowLayouts(dialog, data, layoutIndex);
        }
        return TRUE;
    case IDC_IGNORED:
        EnableWindow(GetDlgItem(dialog, IDC_IGNORE_REMOVE), ignoredIndex >= 0);
        return TRUE;
    case IDC_IGNORE_ADD:
        BrowseForIgnoredApp(dialog, data);
        return TRUE;
    case IDC_IGNORE_ACTIVE:
        AddIgnored(dialog, data, data.activeApp);
        return TRUE;
    case IDC_IGNORE_REMOVE:
        if (ignoredIndex >= 0 && (size_t)ignoredIndex < data.ignoredApps.size()) {
            data.ignoredApps.erase(data.ignoredApps.begin() + ignoredIndex);
            ShowIgnored(dialog, data, (std::min)(ignoredIndex, (LRESULT)data.ignoredApps.size() - 1));
        }
        return TRUE;
    case IDOK:
        if (!ReadShortcuts(dialog, data.options.shortcuts))
            return TRUE;
        for (size_t side = 0; side < context->targets.size(); side++)
            data.options.altShiftLayouts[side] = context->targets[side][GetChoice(dialog, TargetControls[side])];
        data.options.convertSelection = IsDlgButtonChecked(dialog, IDC_CONVERT_SELECTION) == BST_CHECKED;
        data.options.correctLastWord = IsDlgButtonChecked(dialog, IDC_CORRECT_WORD) == BST_CHECKED;
        data.options.caretIndicator = IsDlgButtonChecked(dialog, IDC_CARET) == BST_CHECKED;
        data.options.soundFeedback = IsDlgButtonChecked(dialog, IDC_SOUND) == BST_CHECKED;
        data.options.language = Ui::DecodeLanguage(GetChoice(dialog, IDC_UI_LANGUAGE));
        EndDialog(dialog, IDOK);
        return TRUE;
    case IDCANCEL:
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}
} // namespace

bool ShowSettingsDialog(HWND parent, SettingsDialogData& data)
{
    SettingsDialogData draft = data;
    DialogContext context{draft, {}};
    INT_PTR result = DialogBoxParam(GetModuleHandle(NULL), MAKEINTRESOURCE(IDD_SETTINGS),
        parent, SettingsProc, (LPARAM)&context);
    if (result != IDOK)
        return false;
    data = std::move(draft);
    return true;
}
