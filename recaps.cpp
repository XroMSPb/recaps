/******************************************************************************

Recaps - change language and keyboard layout using the CapsLock key.
Copyright (C) 2007 Eli Golovinsky
Copyright (C) 2014 Victor Homyakov

-------------------------------------------------------------------------------

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA

*******************************************************************************/

#include "stdafx.h"
#include "resource.h"
#include "version.h"
#include "trayicon.h"
#include "fixlayouts.h"
#include "indicator.h"
#include "settings_ui.h"
#include "utils.h"
#include <algorithm>

static constexpr Ui::Phrase AboutText{
    L"Default shortcuts\r\n"
    L"CapsLock switches the keyboard layout.\r\n"
    L"Ctrl+CapsLock corrects text typed in the wrong layout.\r\n"
    L"Shift+CapsLock cycles the case of selected text.\r\n"
    L"Alt+CapsLock toggles standard Caps Lock.\r\n\r\n"
    L"Left Alt+Shift selects the first enabled layout.\r\n"
    L"Right Alt+Shift selects the second enabled layout.\r\n"
    L"Open Settings from the tray icon to change these shortcuts.\r\n\r\n"
    L"http://www.gooli.org/blog/recaps\r\n\r\n"
    L"Eli Golovinsky, Israel 2008\r\n"
    L"Co-author: XroM",

    L"Стандартные сочетания клавиш\r\n"
    L"CapsLock переключает раскладку клавиатуры.\r\n"
    L"Ctrl+CapsLock исправляет текст, набранный в другой раскладке.\r\n"
    L"Shift+CapsLock меняет регистр выделенного текста.\r\n"
    L"Alt+CapsLock включает или выключает обычный Caps Lock.\r\n\r\n"
    L"Левые Alt+Shift выбирают первую включённую раскладку.\r\n"
    L"Правые Alt+Shift выбирают вторую включённую раскладку.\r\n"
    L"Изменить сочетания можно в настройках через значок в трее.\r\n\r\n"
    L"http://www.gooli.org/blog/recaps\r\n\r\n"
    L"Eli Golovinsky, Израиль, 2008\r\n"
    L"Соавтор: XroM",
};

// Tray icon constants
#define ID_TRAYICON          1
#define APPWM_TRAYICON       (WM_APP + 0)
#define APPWM_NOP            (WM_APP + 1)

// Work the keyboard hook asks us to do. The hook procedure itself must return
// as quickly as it can (see LowLevelHookProc), so all it does is post these.
#define APPWM_SWITCH_LAYOUT      (WM_APP + 2)
#define APPWM_SWITCH_AND_CONVERT (WM_APP + 3)
#define APPWM_SWITCH_TO_NUMBER   (WM_APP + 4)
#define APPWM_CYCLE_CASE         (WM_APP + 6)

//  Our commands
#define ID_ABOUT             2000
#define ID_EXIT              2001
#define ID_AUTOSTART         2002
#define ID_PAUSE             2003
#define ID_IGNORE_APP        2004
#define ID_AUTOSTART_ADMIN   2005
#define ID_CARET_INDICATOR   2006
#define ID_SOUND_FEEDBACK    2007
#define ID_SETTINGS          2008
#define ID_DIAGNOSTICS       2009
// one command per installed language, so they start clear of the rest
#define ID_LANG              2100

// Where Windows keeps the programs that start with it, and where we keep
// the applications to stay away from
#define RUN_KEY     L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_VALUE   L"Recaps"
#define IGNORED_KEY L"Software\\Recaps\\Ignored"
#define MAX_IGNORED 64
#define PATH_SEPARATOR L'\\'

// General constants
#define MAXLEN 1024
#define MAX_LAYOUTS 256
#define MUTEX L"recaps-D3E743A3-E0F9-47f5-956A-CD15C6548789"
#define WINDOWCLASS_NAME L"RECAPS"
#define TITLE L"Recaps"

#define CONFIG_KEY           L"Software\\Recaps"
#define LANGUAGE_VALUE       L"InterfaceLanguage"
#define KEYBOARD_LAYOUTS_KEY L"SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts"

// How often we look at the active window to see which language it is using
#define IDT_LAYOUT_POLL      2
#define IDT_SWITCH_VERIFY    3
#define SWITCH_VERIFY_DELAY  250
#define LAYOUT_POLL_PERIOD   500
#define THEME_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"

// How often we make sure our keyboard hook is still installed
#define IDT_HOOK_WATCHDOG    1
#define HOOK_WATCHDOG_PERIOD 10000

struct KeyboardLayoutInfo {
    WCHAR names[MAX_LAYOUTS][MAXLEN];
    WCHAR klids[MAX_LAYOUTS][KL_NAMELENGTH];
    HKL   hkls[MAX_LAYOUTS];
    UINT  menuIds[MAX_LAYOUTS];
    UINT  order[MAX_LAYOUTS];
    BOOL  inUse[MAX_LAYOUTS];
    UINT  count;
    UINT  current;
};

KeyboardLayoutInfo g_keyboardInfo = {0};
BOOL g_modalShown = FALSE;
HHOOK g_hHook = NULL;
HWND g_hMessageWindow = NULL;

// Explorer broadcasts this message when the taskbar is created, which is when
// we have to put our tray icon back.
UINT g_uTaskbarCreated = 0;

// Set while a conversion is in progress, so that two of them never fight over
// the clipboard.
volatile LONG g_converting = 0;
static volatile LONG g_keyboardInputGeneration = 0;

LONG GetKeyboardInputGeneration() {
    return InterlockedCompareExchange(&g_keyboardInputGeneration, 0, 0);
}

// The applications Recaps leaves alone, the last application offered by the
// tray menu, and whether to ignore the foreground window.
WCHAR g_ignored[MAX_IGNORED][MAX_PATH] = {0};
UINT g_ignoredCount = 0;
WCHAR g_menuApp[MAX_PATH] = L"";
volatile LONG g_ignoreActive = 0;

// Set while Recaps is paused and the hook is deliberately not installed
BOOL g_paused = FALSE;
bool g_settingsOpen = false;
static bool g_swallowedKeys[256] = {};
RecapsOptions g_options;
std::vector<std::wstring> g_layoutOrder;
HWINEVENTHOOK g_hWinEventHook = NULL;

// The layout the tray icon is currently showing
HKL g_shownLayout = NULL;

// What the last switch asked for, so that we can tell afterwards whether the
// window took any notice of it
HKL g_switchFrom = NULL;
HKL g_switchTo = NULL;
HWND g_switchFocus = NULL;
static LONG g_switchInputGeneration = 0;
static Ui::Phrase g_lastAction{L"No shortcut yet.", L"Сочетания ещё не использовались."};
static Ui::Phrase g_layoutStatus{L"No layout request yet.", L"Раскладка ещё не переключалась."};
static BOOL g_tsfRequested = FALSE;
static DWORD g_layoutMessageError = ERROR_SUCCESS;

// What GetLastInputInfo reported the last time the watchdog looked
DWORD g_lastCheckedInput = 0;

// Prototypes
LRESULT CALLBACK WindowProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
int OnTrayIcon(HWND hWnd, WPARAM wParam, LPARAM lParam);
int OnCommand(HWND hWnd, WORD wID, HWND hCtl);
BOOL ShowPopupMenu(HWND hWnd);

void RefreshKeyboardLayouts(KeyboardLayoutInfo* info);
void RefreshKeyboardLayoutsIfChanged(KeyboardLayoutInfo* info);
void LoadConfiguration(KeyboardLayoutInfo* info);
bool SaveConfiguration(const KeyboardLayoutInfo* info);
static void ApplyLayoutOrder(KeyboardLayoutInfo* info);

HWND RemoteGetFocus();
HKL GetCurrentLayout();
HKL SwitchLayout();
void SwitchToAssignedLayout(size_t side);
void UpdateTrayIcon(BOOL force);
void UpdateForegroundApp();
void VerifySwitch();
void StartSwitchAndConvert(HWND focus);
void StartConvertIfSelected(HWND focus, HKL source, HKL target);
void StartCycleCase(HWND focus);
BOOL InstallHook();
void CheckHook();
static void ResetKeyboardShortcuts();
LRESULT CALLBACK LowLevelHookProc(int nCode, WPARAM wParam, LPARAM lParam);

///////////////////////////////////////////////////////////////////////////////
// Fills `path` with the executable of the Recaps instance that is already
// running, so that we can name it instead of leaving the user guessing which
// copy holds the mutex - an older build left running in the notification area
// takes the same name as this one. Best effort: the message makes sense
// without it too.
static BOOL GetRunningInstancePath(WCHAR* path, DWORD size) {
    HWND existing = FindWindow(WINDOWCLASS_NAME, NULL);
    if (existing == NULL) {
        return FALSE;
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(existing, &processId);
    if (processId == 0) {
        return FALSE;
    }

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (process == NULL) {
        return FALSE;
    }

    BOOL result = QueryFullProcessImageName(process, 0, path, &size);
    CloseHandle(process);
    return result;
}

///////////////////////////////////////////////////////////////////////////////
// Whether Recaps starts with Windows.
//
// This is a value under the Run key rather than a shortcut in the Startup
// folder: the Startup page of the Settings app lists what is under Run, so the
// user finds us where they look for it, and no administrator rights are needed
// for it either.
static BOOL IsAutostartEnabled() {
    HKEY hkey;
    if (RegOpenKeyEx(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_READ, &hkey) != ERROR_SUCCESS) {
        return FALSE;
    }

    BOOL enabled = RegQueryValueEx(hkey, RUN_VALUE, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
    RegCloseKey(hkey);
    return enabled;
}

///////////////////////////////////////////////////////////////////////////////
// Turns starting with Windows on or off
static void SetAutostart(BOOL enable) {
    HKEY hkey;
    if (RegOpenKeyEx(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_WRITE, &hkey) != ERROR_SUCCESS) {
        return;
    }

    if (enable) {
        WCHAR path[MAX_PATH];
        WCHAR quoted[MAX_PATH + 4];
        if (GetModuleFileName(NULL, path, _countof(path)) > 0 &&
            swprintf_s(quoted, _countof(quoted), L"\"%s\"", path) > 0) {
            RegSetValueEx(hkey, RUN_VALUE, 0, REG_SZ, (const BYTE*)quoted,
                (DWORD)((wcslen(quoted) + 1) * sizeof(WCHAR)));
        }
    } else {
        RegDeleteValue(hkey, RUN_VALUE);
    }

    RegCloseKey(hkey);
}

///////////////////////////////////////////////////////////////////////////////
// Reads the applications Recaps is to keep its hands off. They are stored one
// registry value per executable name, which makes adding and removing one a
// single call and needs no parsing.
void LoadIgnoredApps() {
    g_ignoredCount = 0;

    HKEY hkey;
    if (RegOpenKeyEx(HKEY_CURRENT_USER, IGNORED_KEY, 0, KEY_READ, &hkey) != ERROR_SUCCESS) {
        return;
    }

    for (DWORD index = 0; g_ignoredCount < MAX_IGNORED; index++) {
        DWORD length = _countof(g_ignored[g_ignoredCount]);
        if (RegEnumValue(hkey, index, g_ignored[g_ignoredCount], &length,
                NULL, NULL, NULL, NULL) != ERROR_SUCCESS) {
            break;
        }
        if (g_ignored[g_ignoredCount][0] != L'\0') {
            g_ignoredCount++;
        }
    }

    RegCloseKey(hkey);
}

///////////////////////////////////////////////////////////////////////////////
// Tells whether `app`, an executable name, is one of those we leave alone
BOOL IsAppIgnored(const WCHAR* app) {
    for (UINT i = 0; i < g_ignoredCount; i++) {
        if (_wcsicmp(g_ignored[i], app) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

///////////////////////////////////////////////////////////////////////////////
// Adds `app` to the list or takes it off again, and saves it
void ToggleIgnoredApp(const WCHAR* app) {
    HKEY hkey;
    if (RegCreateKeyEx(HKEY_CURRENT_USER, IGNORED_KEY, 0, NULL, 0,
            KEY_WRITE, NULL, &hkey, NULL) != ERROR_SUCCESS) {
        return;
    }

    if (IsAppIgnored(app)) {
        RegDeleteValue(hkey, app);
    } else {
        DWORD one = 1;
        RegSetValueEx(hkey, app, 0, REG_DWORD, (const BYTE*)(&one), sizeof(one));
    }

    RegCloseKey(hkey);
    LoadIgnoredApps();
}

///////////////////////////////////////////////////////////////////////////////
// Tells whether a window is part of the shell itself - the taskbar, a second
// taskbar on another monitor, or the flyout that holds the hidden notification
// icons.
//
// Clicking our icon brings one of those to the front. That is the user
// reaching for our menu, not a change of what they were working in, so it must
// not count as the application the menu offers to ignore. A window belonging
// to explorer.exe that is NOT one of these is a real folder window, and
// ignoring that one is a perfectly reasonable thing to ask for.
static BOOL IsShellWindow(HWND hwnd) {
    static const WCHAR* shellClasses[] = {
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"NotifyIconOverflowWindow",
        L"TopLevelWindowForOverflowXamlIsland",
        L"Xaml_WindowedPopupClass",
    };

    WCHAR className[64];
    if (GetClassName(hwnd, className, _countof(className)) == 0) {
        return FALSE;
    }

    for (int i = 0; i < _countof(shellClasses); i++) {
        if (_wcsicmp(className, shellClasses[i]) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

///////////////////////////////////////////////////////////////////////////////
// Works out which application owns the foreground window and whether we are
// meant to leave it alone.
//
// The hook procedure only reads the answer: opening a process to ask for its
// name takes far longer than a low level hook is allowed to spend. Keep the
// last identifiable application separately for the tray menu.
void UpdateForegroundApp() {
    WCHAR path[MAX_PATH] = L"";

    HWND foreground = GetForegroundWindow();
    DWORD processId = 0;
    if (foreground != NULL) {
        GetWindowThreadProcessId(foreground, &processId);
    }

    if (processId != 0 && processId != GetCurrentProcessId()) {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
        if (process != NULL) {
            DWORD size = _countof(path);
            if (!QueryFullProcessImageName(process, 0, path, &size)) {
                path[0] = L'\0';
            }
            CloseHandle(process);
        }
    }

    const WCHAR* separator = wcsrchr(path, PATH_SEPARATOR);
    const WCHAR* name = separator != NULL ? separator + 1 : path;
    if (*name != L'\0' && !IsShellWindow(foreground)) {
        wcscpy_s(g_menuApp, _countof(g_menuApp), name);
    }

    InterlockedExchange(&g_ignoreActive, *name != L'\0' && IsAppIgnored(name));
}

///////////////////////////////////////////////////////////////////////////////
// Called by Windows when a different window comes to the front. Without it we
// would only notice on the next tick of the timer, and a CapsLock pressed in
// the first moments after switching to an ignored application would still be
// swallowed.
static void CALLBACK ForegroundChanged(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
        LONG idObject, LONG idChild, DWORD threadId, DWORD time) {
    UNREFERENCED_PARAMETER(hook);
    UNREFERENCED_PARAMETER(event);
    UNREFERENCED_PARAMETER(hwnd);
    UNREFERENCED_PARAMETER(idObject);
    UNREFERENCED_PARAMETER(idChild);
    UNREFERENCED_PARAMETER(threadId);
    UNREFERENCED_PARAMETER(time);

    UpdateForegroundApp();
    UpdateTrayIcon(FALSE);
}

///////////////////////////////////////////////////////////////////////////////
// Stops and starts Recaps without quitting it, for the times when CapsLock has
// to be CapsLock: a game that binds it, or an application whose own shortcut
// it gets in the way of.
static void SetPaused(BOOL paused) {
    g_paused = paused;

    if (paused) {
        g_switchFocus = NULL;
        if (g_hHook != NULL) {
            UnhookWindowsHookEx(g_hHook);
            g_hHook = NULL;
        }
    } else {
        InstallHook();
    }

    UpdateTrayIcon(TRUE);
}

///////////////////////////////////////////////////////////////////////////////
// Program's entry point
int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);
    UNREFERENCED_PARAMETER(nCmdShow);

    DWORD language = 0;
    DWORD languageSize = sizeof(language);
    if (RegGetValue(HKEY_CURRENT_USER, CONFIG_KEY, LANGUAGE_VALUE, RRF_RT_REG_DWORD,
            NULL, &language, &languageSize) == ERROR_SUCCESS) {
        g_options.language = Ui::DecodeLanguage(language);
    }
    Ui::SetLanguage(g_options.language);

    // Prevent from two copies of Recaps from running at the same time.
    // CreateMutex only sets ERROR_ALREADY_EXISTS when the mutex was there
    // before us, so clear the last error first and nothing that ran before
    // us can be mistaken for a second copy.
    SetLastError(ERROR_SUCCESS);
    HANDLE mutex = CreateMutex(NULL, TRUE, MUTEX);
    if (mutex == NULL) {
        ShowError(Ui::Text(L"Recaps could not create its mutex.",
            L"Не удалось создать блокировку для единственного экземпляра Recaps."));
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        WCHAR message[MAXLEN];
        WCHAR path[MAX_PATH] = {0};
        if (GetRunningInstancePath(path, _countof(path))) {
            swprintf_s(message, _countof(message),
                Ui::Text(L"Recaps is already running.\n\nThe copy that is running is:\n%s"
                    L"\n\nRight-click the icon in the notification area to open its menu.",
                    L"Recaps уже запущен.\n\nПуть к запущенной копии:\n%s"
                    L"\n\nЧтобы открыть меню, щёлкните правой кнопкой мыши по значку в области уведомлений."),
                path);
        } else {
            wcscpy_s(message, _countof(message),
                Ui::Text(L"Recaps is already running.\n\nRight-click the icon in the notification area to open its menu.",
                    L"Recaps уже запущен.\n\nЧтобы открыть меню, щёлкните правой кнопкой мыши по значку в области уведомлений."));
        }
        MessageBox(NULL, message, TITLE, MB_OK | MB_ICONINFORMATION);
        CloseHandle(mutex);
        return 1;
    }

    // TSF and UI Automation are COM. This thread pumps messages, so it is an
    // apartment; the conversion thread sets itself up separately.
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    // Create a hidden window to listen to events. It has to be a top level
    // window rather than a message-only one: broadcast messages, and the
    // TaskbarCreated message we need in particular, are never delivered to
    // message-only windows.
    WNDCLASSEX wclx = {0};
    wclx.cbSize         = sizeof( wclx );
    wclx.lpfnWndProc    = &WindowProc;
    wclx.hInstance      = hInstance;
    wclx.lpszClassName  = WINDOWCLASS_NAME;
    RegisterClassEx(&wclx);
    g_hMessageWindow = CreateWindowEx(WS_EX_TOOLWINDOW, WINDOWCLASS_NAME, TITLE,
        WS_POPUP, 0, 0, 0, 0, NULL, NULL, hInstance, NULL);
    if (g_hMessageWindow == NULL) {
        ShowError(Ui::Text(L"Recaps could not create its window.", L"Не удалось создать окно Recaps."));
        CloseHandle(mutex);
        return 1;
    }

    g_uTaskbarCreated = RegisterWindowMessage(L"TaskbarCreated");

    // Initialize
    SetClipboardWindow(g_hMessageWindow);
    AddTrayIcon(g_hMessageWindow, ID_TRAYICON, APPWM_TRAYICON, IDI_MAINFRAME, TITLE);
    InitIndicator(hInstance);
    RefreshKeyboardLayouts(&g_keyboardInfo);
    LoadIgnoredApps();
    UpdateForegroundApp();
    UpdateTrayIcon(TRUE);

    // Notice straight away when another application comes to the front, so
    // that the ignore list takes effect on the very first keystroke in it
    g_hWinEventHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        NULL, ForegroundChanged, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    // Set hook to capture CapsLock
    if (!InstallHook()) {
        ShowError(Ui::Text(L"Recaps could not install its keyboard hook.",
            L"Не удалось включить обработку сочетаний клавиш Recaps."));
    }
    SetTimer(g_hMessageWindow, IDT_HOOK_WATCHDOG, HOOK_WATCHDOG_PERIOD, NULL);
    SetTimer(g_hMessageWindow, IDT_LAYOUT_POLL, LAYOUT_POLL_PERIOD, NULL);

    // Handle messages
    MSG msg;
    BOOL result;
    while ((result = GetMessage(&msg, NULL, 0, 0)) != 0) {
        if (result == -1) {
            break; // the queue is broken, there is nothing left to wait for
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    // Clean up
    KillTimer(g_hMessageWindow, IDT_HOOK_WATCHDOG);
    KillTimer(g_hMessageWindow, IDT_LAYOUT_POLL);
    KillTimer(g_hMessageWindow, IDT_SWITCH_VERIFY);
    if (g_hWinEventHook != NULL) {
        UnhookWinEvent(g_hWinEventHook);
        g_hWinEventHook = NULL;
    }
    if (g_hHook != NULL) {
        UnhookWindowsHookEx(g_hHook);
        g_hHook = NULL;
    }
    SaveConfiguration(&g_keyboardInfo);
    DestroyIndicator();
    RemoveTrayIcon(g_hMessageWindow, ID_TRAYICON);
    DestroyWindow(g_hMessageWindow);
    g_hMessageWindow = NULL;
    UnregisterClass(WINDOWCLASS_NAME, hInstance);
    CoUninitialize();
    ReleaseMutex(mutex);
    CloseHandle(mutex);

    return 0;
}

///////////////////////////////////////////////////////////////////////////////
// Handles events at the window (both hot key and from the tray icon)
LRESULT CALLBACK WindowProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    // Explorer was restarted and took our tray icon with it
    if (uMsg == g_uTaskbarCreated && g_uTaskbarCreated != 0) {
        AddTrayIcon(hWnd, ID_TRAYICON, APPWM_TRAYICON, IDI_MAINFRAME, TITLE);
        UpdateTrayIcon(TRUE);
        return 0;
    }

    // The messages the keyboard hook posts. Doing this work here instead of in
    // the hook procedure keeps the hook fast enough for Windows not to drop it,
    // and lets it talk to a foreground window that may be busy.
    if ((uMsg == APPWM_SWITCH_LAYOUT || uMsg == APPWM_SWITCH_AND_CONVERT ||
            uMsg == APPWM_CYCLE_CASE || uMsg == APPWM_SWITCH_TO_NUMBER) &&
            (g_paused || g_settingsOpen || g_ignoreActive || (HWND)lParam != RemoteGetFocus())) {
        return 0;
    }

    switch (uMsg) {
    case APPWM_TRAYICON:
        return OnTrayIcon(hWnd, wParam, lParam);

    case APPWM_SWITCH_LAYOUT: {
        g_lastAction = {L"Switch layout", L"Смена раскладки"};
        RefreshKeyboardLayoutsIfChanged(&g_keyboardInfo);
        HKL from = GetCurrentLayout();
        HKL to = SwitchLayout();
        if (g_options.convertSelection && to != NULL && from != to) {
            StartConvertIfSelected((HWND)lParam, from, to);
        }
        return 0;
    }

    case APPWM_SWITCH_AND_CONVERT:
        g_lastAction = {L"Correct layout", L"Исправление раскладки"};
        RefreshKeyboardLayoutsIfChanged(&g_keyboardInfo);
        StartSwitchAndConvert((HWND)lParam);
        return 0;

    case APPWM_CYCLE_CASE:
        g_lastAction = {L"Cycle text case", L"Смена регистра"};
        StartCycleCase((HWND)lParam);
        return 0;

    case APPWM_SWITCH_TO_NUMBER:
        g_lastAction = {L"Select assigned layout", L"Выбор назначенной раскладки"};
        RefreshKeyboardLayoutsIfChanged(&g_keyboardInfo);
        SwitchToAssignedLayout(wParam);
        return 0;

    case WM_TIMER:
        if (wParam == IDT_HOOK_WATCHDOG) {
            CheckHook();
            return 0;
        }
        if (wParam == IDT_SWITCH_VERIFY) {
            KillTimer(hWnd, IDT_SWITCH_VERIFY);
            VerifySwitch();
            return 0;
        }
        if (wParam == IDT_LAYOUT_POLL) {
            // the event hook above is the quick way; this is the backstop,
            // and it is also what notices a layout changed with Win+Space
            UpdateForegroundApp();
            UpdateTrayIcon(FALSE);
            return 0;
        }
        break;

    // The user added, removed or renamed a keyboard layout
    case WM_SETTINGCHANGE:
    case WM_INPUTLANGCHANGE:
        RefreshKeyboardLayouts(&g_keyboardInfo);
        // the taskbar may have gone from light to dark as well
        UpdateTrayIcon(TRUE);
        return 0;

    case WM_COMMAND:
        return OnCommand(hWnd, LOWORD(wParam), (HWND)lParam);

    case WM_CLOSE:
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }

    return DefWindowProc(hWnd, uMsg, wParam, lParam);
}

///////////////////////////////////////////////////////////////////////////////
// Create and display a popup menu when the user right-clicks on the icon
int OnTrayIcon(HWND hWnd, WPARAM wParam, LPARAM lParam) {
    UNREFERENCED_PARAMETER(wParam);

    if (g_modalShown || g_settingsOpen) {
        return 0;
    }

    // In NOTIFYICON_VERSION_4, the event code is in LOWORD(lParam).
    // Support WM_CONTEXTMENU, NIN_KEYSELECT, and legacy WM_RBUTTONUP.
    UINT event = LOWORD(lParam);
    switch (event) {
    case WM_CONTEXTMENU:
    case WM_RBUTTONUP:
    case NIN_KEYSELECT:
        // Show the context menu
        ShowPopupMenu(hWnd);
        return 0;
    }
    return 0;
}

///////////////////////////////////////////////////////////////////////////////
// Handles user commands from the menu
static bool SaveIgnoredApps(const std::vector<std::wstring>& apps) {
    HKEY key;
    if (RegCreateKeyEx(HKEY_CURRENT_USER, IGNORED_KEY, 0, NULL, 0, KEY_WRITE,
            NULL, &key, NULL) != ERROR_SUCCESS) {
        return false;
    }

    bool saved = true;
    for (UINT i = 0; i < g_ignoredCount; i++) {
        if (std::none_of(apps.begin(), apps.end(), [i](const std::wstring& app) {
                return _wcsicmp(app.c_str(), g_ignored[i]) == 0;
            })) {
            LONG result = RegDeleteValue(key, g_ignored[i]);
            saved &= result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
        }
    }
    const DWORD one = 1;
    for (const auto& app : apps) {
        if (!IsAppIgnored(app.c_str())) {
            saved &= RegSetValueEx(key, app.c_str(), 0, REG_DWORD, (const BYTE*)&one,
                sizeof(one)) == ERROR_SUCCESS;
        }
    }
    RegCloseKey(key);
    LoadIgnoredApps();
    UpdateForegroundApp();
    return saved;
}

static void ConfigureRecaps(HWND owner) {
    RefreshKeyboardLayoutsIfChanged(&g_keyboardInfo);
    SettingsDialogData settings{g_options, {}, {}, g_menuApp, MAX_IGNORED};
    for (UINT i = 0; i < g_keyboardInfo.count; i++) {
        UINT index = g_keyboardInfo.order[i];
        settings.layouts.push_back({g_keyboardInfo.klids[index], g_keyboardInfo.names[index],
            g_keyboardInfo.inUse[index] != FALSE});
    }
    for (UINT i = 0; i < g_ignoredCount; i++) {
        settings.ignoredApps.emplace_back(g_ignored[i]);
    }

    g_settingsOpen = true;
    ResetKeyboardShortcuts();
    bool confirmed = ShowSettingsDialog(owner, settings);
    g_settingsOpen = false;
    if (!confirmed) {
        return;
    }

    g_options = std::move(settings.options);
    Ui::SetLanguage(g_options.language);
    const auto previousOrder = std::move(g_layoutOrder);
    g_layoutOrder.clear();
    for (const auto& layout : settings.layouts) {
        g_layoutOrder.push_back(layout.id);
        for (UINT i = 0; i < g_keyboardInfo.count; i++) {
            if (layout.id == g_keyboardInfo.klids[i]) {
                g_keyboardInfo.inUse[i] = layout.enabled;
                break;
            }
        }
    }
    // Keep entries for layouts temporarily removed from Windows.
    for (const auto& id : previousOrder) {
        if (g_layoutOrder.size() < MAX_LAYOUTS &&
                std::find(g_layoutOrder.begin(), g_layoutOrder.end(), id) == g_layoutOrder.end()) {
            g_layoutOrder.push_back(id);
        }
    }
    ApplyLayoutOrder(&g_keyboardInfo);
    bool saved = SaveConfiguration(&g_keyboardInfo);
    if (!SaveIgnoredApps(settings.ignoredApps) || !saved) {
        ShowError(Ui::Text(L"Recaps could not save all settings.", L"Не удалось сохранить все настройки Recaps."));
    }
    UpdateTrayIcon(TRUE);
}

int OnCommand(HWND hWnd, WORD wID, HWND hCtl) {
    UNREFERENCED_PARAMETER(hCtl);

    //  Have a look at the command and act accordingly
    if (wID == ID_EXIT) {
        PostMessage( hWnd, WM_CLOSE, 0, 0 );
    } else if (wID == ID_ABOUT) {
        const auto title = std::wstring(Ui::Text(L"About Recaps ", L"О программе Recaps ")) + RECAPS_VERSION_STRW;
        MessageBox(hWnd, AboutText.Get(), title.c_str(), MB_OK | MB_ICONINFORMATION);
    } else if (wID == ID_PAUSE) {
        SetPaused(!g_paused);
    } else if (wID == ID_CARET_INDICATOR) {
        g_options.caretIndicator = !g_options.caretIndicator;
        SaveConfiguration(&g_keyboardInfo);
    } else if (wID == ID_SOUND_FEEDBACK) {
        g_options.soundFeedback = !g_options.soundFeedback;
        if (g_options.soundFeedback) {
            PlaySwitchSound();
        }
        SaveConfiguration(&g_keyboardInfo);
    } else if (wID == ID_AUTOSTART) {
        SetAutostart(!IsAutostartEnabled());
    } else if (wID == ID_AUTOSTART_ADMIN) {
        BOOL newState = !IsAdminAutostartEnabled();
        if (SetAdminAutostart(newState)) {
            if (newState) {
                SetAutostart(FALSE); // turn off registry run to avoid double execution
            }
        }
    } else if (wID == ID_IGNORE_APP) {
        if (g_menuApp[0] != L'\0') {
            ToggleIgnoredApp(g_menuApp);
            UpdateForegroundApp();
        }
    } else if (wID == ID_SETTINGS) {
        ConfigureRecaps(hWnd);
    } else if (wID == ID_DIAGNOSTICS) {
        WCHAR summary[768];
        swprintf_s(summary, Ui::Text(L"Last shortcut: %s\nLayout: %s\nText: %s\n\n"
                L"TSF accepted last request: %s\nLayout message error: %lu",
            L"Последнее сочетание: %s\nРаскладка: %s\nТекст: %s\n\n"
                L"TSF приняла последний запрос: %s\nКод ошибки сообщения о смене раскладки: %lu"),
            g_lastAction.Get(), g_layoutStatus.Get(), GetTextOperationStatus(),
            g_tsfRequested ? Ui::Text(L"Yes", L"Да") : Ui::Text(L"No", L"Нет"), g_layoutMessageError);
        MessageBox(hWnd, summary, Ui::Text(L"Recaps Diagnostics", L"Диагностика Recaps"), MB_OK | MB_ICONINFORMATION);
    } else {
        for (UINT i = 0; i < g_keyboardInfo.count; i++) {
            if (g_keyboardInfo.menuIds[i] == wID) {
                g_keyboardInfo.inUse[i] = ! (g_keyboardInfo.inUse[i]);
                break;
            }
        }
        SaveConfiguration(&g_keyboardInfo);
    }

    return 0;
}

///////////////////////////////////////////////////////////////////////////////
// Create and display a popup menu when the user right-clicks on the icon
BOOL ShowPopupMenu(HWND hWnd) {
    int i = 0;

    RefreshKeyboardLayoutsIfChanged(&g_keyboardInfo);

    // Create the menu
    HMENU hPop = CreatePopupMenu();
    InsertMenu(hPop, i++, MF_BYPOSITION | MF_STRING, ID_ABOUT, Ui::Text(L"About", L"О программе"));
    InsertMenu(hPop, i++, MF_SEPARATOR, 0, NULL);

    InsertMenu(hPop, i++, MF_BYPOSITION | MF_STRING | (g_paused ? MF_CHECKED : 0),
        ID_PAUSE, Ui::Text(L"Paused", L"Пауза"));
    InsertMenu(hPop, i++, MF_BYPOSITION | MF_STRING | (g_options.caretIndicator ? MF_CHECKED : 0),
        ID_CARET_INDICATOR, Ui::Text(L"Show Indicator at Caret", L"Показывать индикатор у курсора"));
    InsertMenu(hPop, i++, MF_BYPOSITION | MF_STRING | (g_options.soundFeedback ? MF_CHECKED : 0),
        ID_SOUND_FEEDBACK, Ui::Text(L"Sound on Switch", L"Звук при смене раскладки"));

    InsertMenu(hPop, i++, MF_SEPARATOR, 0, NULL);

    InsertMenu(hPop, i++, MF_BYPOSITION | MF_STRING | (IsAutostartEnabled() ? MF_CHECKED : 0),
        ID_AUTOSTART, Ui::Text(L"Start with Windows", L"Запускать вместе с Windows"));
    InsertMenu(hPop, i++, MF_BYPOSITION | MF_STRING | (IsAdminAutostartEnabled() ? MF_CHECKED : 0),
        ID_AUTOSTART_ADMIN, Ui::Text(L"Start with Windows (as Administrator)",
            L"Запускать вместе с Windows от имени администратора"));

    InsertMenu(hPop, i++, MF_SEPARATOR, 0, NULL);

    // An entry for whichever application was in front when the menu opened,
    // so that keeping Recaps out of it is one click and needs no dialog and
    // no typing of executable names.
    if (g_menuApp[0] != L'\0') {
        WCHAR caption[MAX_PATH + 32];
        _snwprintf_s(caption, _countof(caption), _TRUNCATE, Ui::Text(L"Ignore %s", L"Добавить %s в исключения"), g_menuApp);
        InsertMenu(hPop, i++, MF_BYPOSITION | MF_STRING | (IsAppIgnored(g_menuApp) ? MF_CHECKED : 0),
            ID_IGNORE_APP, caption);
    }
    InsertMenu(hPop, i++, MF_BYPOSITION | MF_STRING,
        ID_SETTINGS, Ui::Text(L"Settings...", L"Настройки…"));
    InsertMenu(hPop, i++, MF_BYPOSITION | MF_STRING, ID_DIAGNOSTICS, Ui::Text(L"Diagnostics...", L"Диагностика…"));

    InsertMenu(hPop, i++, MF_SEPARATOR, 0, NULL);

    // Add items for the languages
    for (UINT iLayout = 0; iLayout < g_keyboardInfo.count; iLayout++) {
        UINT layout = g_keyboardInfo.order[iLayout];
        UINT flags = MF_BYPOSITION | MF_STRING;
        if (g_keyboardInfo.inUse[layout]) {
            flags |= MF_CHECKED;
        }
        InsertMenu(hPop, i++, flags, ID_LANG+layout, g_keyboardInfo.names[layout]);
        g_keyboardInfo.menuIds[layout] = ID_LANG+layout;
    }

    InsertMenu(hPop, i++, MF_SEPARATOR, 0, NULL);
    InsertMenu(hPop, i++, MF_BYPOSITION | MF_STRING, ID_EXIT, Ui::Text(L"Exit", L"Выход"));

    // Show the menu

    // See http://support.microsoft.com/kb/135788 for the reasons 
    // for the SetForegroundWindow and Post Message trick.
    POINT curpos;
    GetCursorPos(&curpos);
    SetForegroundWindow(hWnd);
    g_modalShown = TRUE;
    BOOL cmd = (WORD)TrackPopupMenu(
        hPop, TPM_LEFTALIGN|TPM_RIGHTBUTTON|TPM_RETURNCMD|TPM_NONOTIFY,
        curpos.x, curpos.y, 0, hWnd, NULL
        );
    PostMessage(hWnd, WM_NULL, 0, 0);
    g_modalShown = FALSE;

    // Send a command message to the window to handle the menu item the user chose
    if (cmd) {
        SendMessage(hWnd, WM_COMMAND, cmd, 0);
    }

    DestroyMenu(hPop);

    return cmd;
}

///////////////////////////////////////////////////////////////////////////////
// Finds the KLID - the eight hex digit name a keyboard layout goes by in the
// registry, such as "00010419" - of the layout with the given "Layout Id".
static BOOL FindKlidByLayoutId(WORD layoutId, WCHAR* klid, size_t size) {
    HKEY hLayouts;
    if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, KEYBOARD_LAYOUTS_KEY, 0, KEY_READ, &hLayouts) != ERROR_SUCCESS) {
        return FALSE;
    }

    BOOL found = FALSE;
    for (DWORD index = 0; !found; index++) {
        WCHAR subKeyName[64];
        DWORD subKeyLength = _countof(subKeyName);
        if (RegEnumKeyEx(hLayouts, index, subKeyName, &subKeyLength, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) {
            break;
        }

        HKEY hLayout;
        if (RegOpenKeyEx(hLayouts, subKeyName, 0, KEY_READ, &hLayout) != ERROR_SUCCESS) {
            continue;
        }

        WCHAR value[16] = {0};
        DWORD type = 0;
        DWORD length = sizeof(value) - sizeof(WCHAR);
        if (RegQueryValueEx(hLayout, L"Layout Id", NULL, &type, (BYTE*)value, &length) == ERROR_SUCCESS &&
            type == REG_SZ &&
            (WORD)wcstoul(value, NULL, 16) == layoutId) {
            found = wcscpy_s(klid, size, subKeyName) == 0;
        }
        RegCloseKey(hLayout);
    }

    RegCloseKey(hLayouts);
    return found;
}

///////////////////////////////////////////////////////////////////////////////
// Builds the KLID of an HKL.
//
// The low word of an HKL is the language id. The high word identifies the
// keyboard layout: zero for the default layout of that language, a small
// number for one of the layouts that ship with Windows, and 0xFxxx for a
// layout that is only identified by a "Layout Id" value in the registry.
static void HklToKlid(HKL hkl, WCHAR* klid, size_t size) {
    WORD language = LOWORD((ULONG_PTR)hkl);
    WORD layout = HIWORD((ULONG_PTR)hkl);

    if ((layout & 0xF000) == 0xF000 && FindKlidByLayoutId((WORD)(layout & 0x0FFF), klid, size)) {
        return;
    }

    if (swprintf_s(klid, size, L"%04X%04X", layout, language) < 0) {
        klid[0] = L'\0';
    }
}

///////////////////////////////////////////////////////////////////////////////
// Reads the name a keyboard layout has of its own, such as
// "Russian - Typewriter", from the registry.
static BOOL GetLayoutText(const WCHAR* klid, WCHAR* text, size_t size) {
    if (klid[0] == L'\0') {
        return FALSE;
    }

    WCHAR keyName[MAXLEN];
    if (swprintf_s(keyName, MAXLEN, L"%s\\%s", KEYBOARD_LAYOUTS_KEY, klid) < 0) {
        return FALSE;
    }

    HKEY hkey;
    if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, keyName, 0, KEY_READ, &hkey) != ERROR_SUCCESS) {
        return FALSE;
    }

    // Zero the buffer and leave room for a terminator: RegQueryValueEx does not
    // promise that the string it hands back is terminated.
    ZeroMemory(text, size * sizeof(WCHAR));
    DWORD type = 0;
    DWORD length = (DWORD)((size - 1) * sizeof(WCHAR));
    BOOL result = RegQueryValueEx(hkey, L"Layout Text", NULL, &type, (BYTE*)text, &length) == ERROR_SUCCESS &&
                  type == REG_SZ && text[0] != L'\0';
    RegCloseKey(hkey);

    return result;
}

///////////////////////////////////////////////////////////////////////////////
// Fills in the names we show in the menu. Two layouts of the same language -
// "Russian" and "Russian - Typewriter", say - share one language name, so the
// name of the layout itself is appended whenever a language has more than one
// layout installed and the entries would be indistinguishable otherwise.
static void BuildLayoutNames(KeyboardLayoutInfo* info) {
    for (UINT i = 0; i < info->count; i++) {
        WORD language = LOWORD((ULONG_PTR)info->hkls[i]);
        LCID locale = MAKELCID(language, SORT_DEFAULT);
        if (GetLocaleInfo(locale, LOCALE_SLANGUAGE, info->names[i], MAXLEN) == 0) {
            swprintf_s(info->names[i], MAXLEN, L"%s", info->klids[i]);
        }

        BOOL ambiguous = FALSE;
        for (UINT j = 0; j < info->count; j++) {
            if (j != i && LOWORD((ULONG_PTR)info->hkls[j]) == language) {
                ambiguous = TRUE;
                break;
            }
        }
        if (!ambiguous) {
            continue;
        }

        WCHAR layoutText[MAXLEN];
        if (GetLayoutText(info->klids[i], layoutText, MAXLEN)) {
            WCHAR combined[MAXLEN];
            if (swprintf_s(combined, MAXLEN, L"%s (%s)", info->names[i], layoutText) > 0) {
                wcscpy_s(info->names[i], MAXLEN, combined);
            }
        }
    }
}

///////////////////////////////////////////////////////////////////////////////
// Fills ``info`` with the currently installed keyboard layouts and with the
// configuration saved for them.
// Based on http://blogs.msdn.com/michkap/archive/2004/12/05/275231.aspx.
void RefreshKeyboardLayouts(KeyboardLayoutInfo* info) {
    UINT current = info->current;

    memset(info, 0, sizeof(KeyboardLayoutInfo));
    info->current = current;
    info->count = GetKeyboardLayoutList(MAX_LAYOUTS, info->hkls);

    for (UINT i = 0; i < info->count; i++) {
        HklToKlid(info->hkls[i], info->klids[i], KL_NAMELENGTH);
        info->inUse[i] = TRUE;
    }

    BuildLayoutNames(info);
    LoadConfiguration(info);
    ApplyLayoutOrder(info);
}

///////////////////////////////////////////////////////////////////////////////
// Re-reads the installed keyboard layouts if the user added or removed one
// since we last looked. Windows has no notification for this that we can rely
// on, and the list is cheap to ask for, so we just compare it with ours.
void RefreshKeyboardLayoutsIfChanged(KeyboardLayoutInfo* info) {
    HKL hkls[MAX_LAYOUTS] = {0};
    UINT count = GetKeyboardLayoutList(MAX_LAYOUTS, hkls);

    if (count == info->count && memcmp(hkls, info->hkls, count * sizeof(HKL)) == 0) {
        return;
    }

    PrintDebugString("The installed keyboard layouts changed, re-reading them");
    RefreshKeyboardLayouts(info);
}

///////////////////////////////////////////////////////////////////////////////
// Apply saved priorities, appending newly installed layouts in Windows order.
static void ApplyLayoutOrder(KeyboardLayoutInfo* info) {
    bool added[MAX_LAYOUTS] = {};
    UINT next = 0;
    for (const auto& id : g_layoutOrder) {
        for (UINT i = 0; i < info->count; i++) {
            if (!added[i] && id == info->klids[i]) {
                info->order[next++] = i;
                added[i] = true;
                break;
            }
        }
    }
    for (UINT i = 0; i < info->count; i++) {
        if (!added[i]) {
            info->order[next++] = i;
        }
    }
}

static DWORD ReadSettingDword(HKEY key, const WCHAR* name, DWORD fallback) {
    DWORD data = 0;
    DWORD size = sizeof(data);
    return RegGetValue(key, NULL, name, RRF_RT_REG_DWORD, NULL, &data, &size) == ERROR_SUCCESS
        ? data : fallback;
}

static std::wstring ReadSettingString(HKEY key, const WCHAR* name) {
    WCHAR value[MAX_LAYOUTS * KL_NAMELENGTH] = {};
    DWORD size = sizeof(value);
    return RegGetValue(key, NULL, name, RRF_RT_REG_SZ, NULL, value, &size) == ERROR_SUCCESS
        ? value : L"";
}

constexpr const WCHAR* ShortcutValueNames[] = {L"SwitchShortcut", L"CorrectShortcut", L"CaseShortcut"};
constexpr const WCHAR* TargetValueNames[] = {L"LeftAltShiftLayout", L"RightAltShiftLayout"};

// Load currently active keyboard layouts and other options from the registry.
void LoadConfiguration(KeyboardLayoutInfo* info) {
    HKEY hkey;
    if (RegOpenKeyEx(HKEY_CURRENT_USER, CONFIG_KEY, 0, KEY_READ, &hkey) != ERROR_SUCCESS) {
        return;
    }

    // Load current isUse value for each language
    for (UINT i = 0; i < info->count; i++) {
        DWORD data = 0;
        DWORD type = 0;
        DWORD length = sizeof(data);
        LONG result = RegQueryValueEx(hkey, info->klids[i], 0, &type, (BYTE*)(&data), &length);
        if (result != ERROR_SUCCESS || type != REG_DWORD) {
            // Settings used to be keyed by the localized name of the language,
            // which changed along with the Windows display language and could
            // not tell two layouts of one language apart. Fall back to the old
            // name so that a configuration written by an earlier version of
            // Recaps still counts.
            type = 0;
            length = sizeof(data);
            result = RegQueryValueEx(hkey, info->names[i], 0, &type, (BYTE*)(&data), &length);
        }
        if (result == ERROR_SUCCESS && type == REG_DWORD) {
            info->inUse[i] = (data != 0);
        }
    }

    g_options.caretIndicator = ReadSettingDword(hkey, L"CaretIndicator", 1) != 0;
    g_options.soundFeedback = ReadSettingDword(hkey, L"SoundFeedback", 0) != 0;
    g_options.convertSelection = ReadSettingDword(hkey, L"ConvertSelectionOnSwitch", 1) != 0;
    g_options.correctLastWord = ReadSettingDword(hkey, L"CorrectLastWord", 0) != 0;

    auto shortcuts = DefaultShortcuts;
    bool valid = true;
    for (size_t i = 0; i < shortcuts.size(); i++) {
        DWORD encoded = ReadSettingDword(hkey, ShortcutValueNames[i],
            DefaultShortcuts[i].key | (DefaultShortcuts[i].modifiers << 8));
        shortcuts[i] = {encoded & 0xFF, encoded >> 8};
        valid &= IsSupportedShortcut(shortcuts[i]);
        for (size_t j = 0; j < i; j++) {
            valid &= !SameShortcut(shortcuts[j], shortcuts[i]);
        }
    }
    g_options.shortcuts = valid ? shortcuts : DefaultShortcuts;
    for (size_t side = 0; side < g_options.altShiftLayouts.size(); side++) {
        g_options.altShiftLayouts[side] = ReadSettingString(hkey, TargetValueNames[side]);
    }
    std::wstring order = ReadSettingString(hkey, L"LayoutOrder");
    g_layoutOrder.clear();
    WCHAR* context = NULL;
    for (const WCHAR* part = wcstok_s(order.data(), L" ", &context); part != NULL;
            part = wcstok_s(NULL, L" ", &context)) {
        if (wcslen(part) == KL_NAMELENGTH - 1 && g_layoutOrder.size() < MAX_LAYOUTS) {
            g_layoutOrder.emplace_back(part);
        }
    }

    RegCloseKey(hkey);
}

///////////////////////////////////////////////////////////////////////////////
// Saves currently active keyboard layouts to the registry
bool SaveConfiguration(const KeyboardLayoutInfo* info) {
    HKEY hkey;
    if (RegCreateKeyEx(HKEY_CURRENT_USER, CONFIG_KEY, 0, NULL, 0, KEY_WRITE, NULL, &hkey, NULL) != ERROR_SUCCESS) {
        return false;
    }

    bool saved = true;
    auto writeDword = [&](const WCHAR* name, DWORD value) {
        saved &= RegSetValueEx(hkey, name, 0, REG_DWORD, (const BYTE*)&value,
            sizeof(value)) == ERROR_SUCCESS;
    };
    auto writeString = [&](const WCHAR* name, const std::wstring& value) {
        saved &= RegSetValueEx(hkey, name, 0, REG_SZ, (const BYTE*)value.c_str(),
            (DWORD)((value.size() + 1) * sizeof(WCHAR))) == ERROR_SUCCESS;
    };

    writeDword(L"CaretIndicator", g_options.caretIndicator);
    writeDword(L"SoundFeedback", g_options.soundFeedback);
    writeDword(L"ConvertSelectionOnSwitch", g_options.convertSelection);
    writeDword(L"CorrectLastWord", g_options.correctLastWord);
    writeDword(LANGUAGE_VALUE, (DWORD)g_options.language);
    for (size_t i = 0; i < g_options.shortcuts.size(); i++) {
        const auto& shortcut = g_options.shortcuts[i];
        writeDword(ShortcutValueNames[i], shortcut.key | (shortcut.modifiers << 8));
    }
    for (size_t side = 0; side < g_options.altShiftLayouts.size(); side++) {
        writeString(TargetValueNames[side], g_options.altShiftLayouts[side]);
    }
    std::wstring order;
    for (const auto& id : g_layoutOrder) {
        if (!order.empty()) {
            order += L' ';
        }
        order += id;
    }
    writeString(L"LayoutOrder", order);

    // Save current isUse value for each language
    for (UINT i = 0; i < info->count; i++) {
        if (info->klids[i][0] == L'\0') {
            continue;
        }
        writeDword(info->klids[i], info->inUse[i] ? 1 : 0);
    }

    RegCloseKey(hkey);
    return saved;
}

///////////////////////////////////////////////////////////////////////////////
// Finds out which window has the focus.
//
// GUITHREADINFO rather than AttachThreadInput, which this used to use:
// attaching our input queue to the queue of another process blocks while that
// process is busy and affects how focus behaves in both of them.
HWND RemoteGetFocus() {
    HWND foreground = GetForegroundWindow();
    if (foreground == NULL) {
        return NULL;
    }

    GUITHREADINFO gui = {0};
    gui.cbSize = sizeof(gui);
    DWORD threadId = GetWindowThreadProcessId(foreground, NULL);
    if (GetGUIThreadInfo(threadId, &gui) && gui.hwndFocus != NULL) {
        return gui.hwndFocus;
    }

    return foreground;
}

///////////////////////////////////////////////////////////////////////////////
// Returns the current layout in the active window
HKL GetCurrentLayout() {
    HWND hwnd = RemoteGetFocus();
    DWORD threadId = GetWindowThreadProcessId(hwnd, NULL);
    return GetKeyboardLayout(threadId);
}

///////////////////////////////////////////////////////////////////////////////
// Picks the colour to draw the language with: white on the dark taskbar, black
// on the light one.
static COLORREF GetTrayTextColor() {
    DWORD lightTheme = 0;
    DWORD type = 0;
    DWORD length = sizeof(lightTheme);

    HKEY hkey;
    if (RegOpenKeyEx(HKEY_CURRENT_USER, THEME_KEY, 0, KEY_READ, &hkey) == ERROR_SUCCESS) {
        if (RegQueryValueEx(hkey, L"SystemUsesLightTheme", NULL, &type, (BYTE*)(&lightTheme), &length) != ERROR_SUCCESS ||
            type != REG_DWORD) {
            lightTheme = 0;
        }
        RegCloseKey(hkey);
    }

    return lightTheme ? RGB(0, 0, 0) : RGB(255, 255, 255);
}

///////////////////////////////////////////////////////////////////////////////
// Shows the language of the active window on the tray icon, so that the icon
// says something rather than being a logo that never changes.
//
// This runs on a timer because the layout also changes without us - with
// Win+Space, or from the language bar - and there is no notification we could
// subscribe to for another window.
void UpdateTrayIcon(BOOL force) {
    HKL layout = GetCurrentLayout();
    if (layout == NULL || (!force && layout == g_shownLayout)) {
        return;
    }
    g_shownLayout = layout;

    LANGID language = LOWORD((ULONG_PTR)layout);
    LCID locale = MAKELCID(language, SORT_DEFAULT);

    WCHAR abbreviation[16];
    if (GetLocaleInfo(locale, LOCALE_SISO639LANGNAME, abbreviation, _countof(abbreviation)) == 0) {
        wcscpy_s(abbreviation, _countof(abbreviation), L"?");
    }
    CharUpperBuff(abbreviation, (DWORD)wcslen(abbreviation));

    // the full name of the layout goes into the tooltip
    WCHAR tooltip[128];
    const WCHAR* name = NULL;
    for (UINT i = 0; i < g_keyboardInfo.count; i++) {
        if (g_keyboardInfo.hkls[i] == layout) {
            name = g_keyboardInfo.names[i];
            break;
        }
    }
    _snwprintf_s(tooltip, _countof(tooltip), _TRUNCATE, L"Recaps%s%s%s",
        name != NULL ? L" - " : L"",
        name != NULL ? name : L"",
        g_paused ? Ui::Text(L" (paused)", L" (пауза)") : L"");

    // grey while paused, so that the icon says at a glance that CapsLock is
    // CapsLock again
    COLORREF color = g_paused ? RGB(128, 128, 128) : GetTrayTextColor();
    SetTrayIconText(g_hMessageWindow, ID_TRAYICON, abbreviation, color, tooltip);
}

///////////////////////////////////////////////////////////////////////////////
// Switches the input of the whole desktop to `hkl` through the Text Services
// Framework.
//
// WM_INPUTLANGCHANGEREQUEST only reaches windows that run a classic message
// loop, so it does nothing in UWP and WinUI applications - Settings, the Store,
// anything built on XAML - while TSF is how Windows itself switches the input
// profile. The profile is activated for the whole desktop, which is what
// Windows 10 and 11 do by default: one input language for everything rather
// than one per window.
static BOOL ActivateLayoutViaTsf(HKL hkl) {
    ITfInputProcessorProfiles* profiles = NULL;
    HRESULT hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, NULL, CLSCTX_INPROC_SERVER,
        IID_ITfInputProcessorProfiles, (void**)&profiles);
    if (FAILED(hr) || profiles == NULL) {
        return FALSE;
    }

    ITfInputProcessorProfileMgr* profileMgr = NULL;
    hr = profiles->QueryInterface(IID_ITfInputProcessorProfileMgr, (void**)&profileMgr);
    if (FAILED(hr) || profileMgr == NULL) {
        profiles->Release();
        return FALSE;
    }

    LANGID language = LOWORD((ULONG_PTR)hkl);

    // Move the input language first. ActivateProfile picks which layout a
    // language uses; on its own it is documented to fail when the language
    // asked for is not the current one, and the flag that stops it failing
    // only marks the profile for later rather than switching now.
    profiles->ChangeCurrentLanguage(language);
    hr = profileMgr->ActivateProfile(TF_PROFILETYPE_KEYBOARDLAYOUT, language,
        CLSID_NULL, GUID_NULL, hkl, TF_IPPMF_FORSESSION);
    if (FAILED(hr)) {
        // Without this flag the call is documented to fail when the language
        // being asked for is not the one that is currently active, which is
        // exactly the case every time we switch.
        hr = profileMgr->ActivateProfile(TF_PROFILETYPE_KEYBOARDLAYOUT, language,
            CLSID_NULL, GUID_NULL, hkl,
            TF_IPPMF_FORSESSION | TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE);
    }
    profileMgr->Release();
    profiles->Release();

    if (FAILED(hr)) {
        PrintDebugString("ActivateProfile failed with 0x%08lX", hr);
        return FALSE;
    }
    return TRUE;
}

///////////////////////////////////////////////////////////////////////////////
// Activates the selected language
HKL ChangeInputLanguage(UINT newLanguage) {
    HWND hwnd = RemoteGetFocus();
    if (hwnd == NULL) {
        return NULL;
    }

    g_keyboardInfo.current = newLanguage;
    HKL hkl = g_keyboardInfo.hkls[g_keyboardInfo.current];

    // Ask through TSF first, which is what reaches modern applications, and
    // post the message as well for the windows that only understand that.
    // Both ask for the same layout, so asking twice costs nothing.
    g_switchFrom = GetCurrentLayout();
    g_switchTo = hkl;
    g_switchFocus = hwnd;
    g_switchInputGeneration = GetKeyboardInputGeneration();
    g_layoutStatus = {L"Switch requested.", L"Запрошена смена раскладки."};
    g_tsfRequested = ActivateLayoutViaTsf(hkl);
    g_layoutMessageError = PostMessage(hwnd, WM_INPUTLANGCHANGEREQUEST, 0, (LPARAM)hkl)
        ? ERROR_SUCCESS : GetLastError();

    // and look in a moment at whether any of that was listened to
    SetTimer(g_hMessageWindow, IDT_SWITCH_VERIFY, SWITCH_VERIFY_DELAY, NULL);

    if (g_options.soundFeedback) {
        PlaySwitchSound();
    }
    if (g_options.caretIndicator) {
        LANGID language = LOWORD((ULONG_PTR)hkl);
        LCID locale = MAKELCID(language, SORT_DEFAULT);
        WCHAR abbreviation[16];
        if (GetLocaleInfo(locale, LOCALE_SISO639LANGNAME, abbreviation, _countof(abbreviation)) == 0) {
            wcscpy_s(abbreviation, _countof(abbreviation), L"?");
        }
        CharUpperBuff(abbreviation, (DWORD)wcslen(abbreviation));
        ShowCaretIndicator(abbreviation, GetTrayTextColor() == RGB(255, 255, 255));
    }
#ifdef _DEBUG
    PrintDebugString("Language set to %S", g_keyboardInfo.names[g_keyboardInfo.current]);
#endif
    return hkl;
}

///////////////////////////////////////////////////////////////////////////////
// Looks at whether the layout we asked for actually took, and reaches for the
// system shortcut when nothing moved at all.
//
// Some windows act on neither the message nor on what TSF was asked for - the
// XAML windows the shell is built out of - and for those the shortcut Windows
// handles itself is the only thing left to try.
//
// It does NOT rescue the Windows Security credential prompt, which is what
// this was written for. That window was measured: it ignores the layout
// change message, it ignores an injected Win+Space that works everywhere
// else, and the keystrokes typed into it never reach a low level hook at all.
// Input into a password prompt is protected, so nothing here can run for it.
// This fallback is kept for the windows that are merely stubborn rather than
// protected, and it has not been shown to rescue one of those either.
//
// The fallback only fires when the layout is still exactly the one we started
// from, so a switch that did work is never disturbed, and it happens at most
// once per keystroke.
void VerifySwitch() {
    HKL target = g_switchTo;
    HKL source = g_switchFrom;
    HWND focus = g_switchFocus;
    g_switchTo = NULL;
    g_switchFrom = NULL;
    g_switchFocus = NULL;

    if (focus == NULL || target == NULL || source == NULL || target == source) {
        return;
    }
    if (focus != RemoteGetFocus() || g_paused || g_ignoreActive) {
        g_layoutStatus = {L"Verification stopped after a focus or mode change.",
            L"Проверка прервана после смены фокуса или режима."};
        return;
    }

    HKL current = GetCurrentLayout();
    if (current == target) {
        g_layoutStatus = {L"Target layout confirmed.", L"Нужная раскладка включена."};
        return;
    }
    if (current != source || g_converting || g_switchInputGeneration != GetKeyboardInputGeneration()) {
        g_layoutStatus = {L"Target not confirmed. Fallback skipped after newer input or during conversion.",
            L"Смена раскладки не подтверждена. Win+Space пропущено из-за нового ввода или преобразования текста."};
        return;
    }

    g_layoutStatus = {L"Target not confirmed. Win+Space cannot select it reliably.",
        L"Смена раскладки не подтверждена. Win+Space может выбрать другую раскладку."};
    // Win+Space advances to the next installed layout. It can only stand in
    // for a request for a specific layout when these are the two choices.
    HKL layouts[2];
    if (GetKeyboardLayoutList(0, NULL) == 2 && GetKeyboardLayoutList(2, layouts) == 2 &&
            ((layouts[0] == source && layouts[1] == target) ||
             (layouts[1] == source && layouts[0] == target))) {
        g_layoutStatus = SendSystemLayoutShortcut(focus)
            ? Ui::Phrase{L"Target not confirmed. Win+Space requested.",
                L"Смена раскладки не подтверждена. Отправлено Win+Space."}
            : Ui::Phrase{L"Target not confirmed. Win+Space input was blocked or modifiers were held.",
                L"Смена раскладки не подтверждена. Win+Space заблокировано или удерживаются модификаторы."};
    }
}

///////////////////////////////////////////////////////////////////////////////
// Switches the current language
HKL SwitchLayout() {
    if (g_keyboardInfo.count == 0) {
        return NULL;
    }

    HKL currentLayout = GetCurrentLayout();

    // Find the current keyboard layout's index
    UINT currentLanguageIndex = g_keyboardInfo.count - 1;
    for (UINT i = 0; i < g_keyboardInfo.count; i++) {
        if (g_keyboardInfo.hkls[g_keyboardInfo.order[i]] == currentLayout) {
            currentLanguageIndex = i;
            break;
        }
    }

    // Find the next active layout
    for (UINT offset = 1; offset <= g_keyboardInfo.count; offset++) {
        UINT position = (currentLanguageIndex + offset) % g_keyboardInfo.count;
        UINT newLanguage = g_keyboardInfo.order[position];
        if (g_keyboardInfo.inUse[newLanguage]) {
            return g_keyboardInfo.hkls[newLanguage] == currentLayout
                ? currentLayout : ChangeInputLanguage(newLanguage);
        }
    }
    return NULL;
}

///////////////////////////////////////////////////////////////////////////////
// An explicit shortcut can target an installed layout outside the cycle.
void SwitchToAssignedLayout(size_t side) {
    if (side >= g_options.altShiftLayouts.size()) {
        return;
    }
    const auto& target = g_options.altShiftLayouts[side];
    if (target == DisabledLayoutShortcut) {
        return;
    }
    HKL currentLayout = GetCurrentLayout();
    size_t number = side;
    for (UINT i = 0; i < g_keyboardInfo.count; i++) {
        UINT index = g_keyboardInfo.order[i];
        bool matches = target.empty()
            ? g_keyboardInfo.inUse[index] && number-- == 0
            : target == g_keyboardInfo.klids[index];
        if (matches) {
            if (g_keyboardInfo.hkls[index] != currentLayout) {
                ChangeInputLanguage(index);
            }
            return;
        }
    }
}

///////////////////////////////////////////////////////////////////////////////
// Converts current selection or the entire text to the current keyboard layout
struct ConvertParams {
    HWND focus;
    HKL source;
    HKL target;
    bool selectionOnly;
    bool correctLastWord;
};

static void ConvertThread(void* param) {
    ConvertParams params = *(ConvertParams*)param;
    free(param);
    // This thread has no message loop, so it joins the multi threaded
    // apartment, which is what UI Automation wants from a client anyway.
    HRESULT comInitialized = CoInitializeEx(NULL, COINIT_MULTITHREADED);

    if (params.selectionOnly) {
        ConvertOnlySelectedText(params.focus, params.source, params.target);
    } else {
        ConvertSelectedTextInActiveWindow(params.focus, params.source, params.target, params.correctLastWord);
    }

    if (SUCCEEDED(comInitialized)) {
        CoUninitialize();
    }
    InterlockedExchange(&g_converting, 0);
}

///////////////////////////////////////////////////////////////////////////////
// Starts a conversion in another thread, since it simulates the keystrokes
// that copy and paste the text and has to wait for the other application to
// react to them. Only one conversion runs at a time: two of them would fight
// over the clipboard.
static void StartConversion(HWND focus, HKL source, HKL target, bool selectionOnly) {
    if (source != NULL && target != NULL) {
        ConvertParams* params = (ConvertParams*)malloc(sizeof(ConvertParams));
        if (params != NULL) {
            *params = {focus, source, target, selectionOnly, g_options.correctLastWord};
            if (_beginthread(ConvertThread, 0, params) != (uintptr_t)(-1)) {
                return;
            }
            free(params);
        }
    }
    InterlockedExchange(&g_converting, 0);
}

void StartSwitchAndConvert(HWND focus) {
    if (InterlockedCompareExchange(&g_converting, 1, 0) == 0) {
        HKL source = GetCurrentLayout();
        HKL target = SwitchLayout();
        StartConversion(focus, source, target, false);
    }
}

void StartConvertIfSelected(HWND focus, HKL source, HKL target) {
    if (InterlockedCompareExchange(&g_converting, 1, 0) == 0) {
        StartConversion(focus, source, target, true);
    }
}

static void CycleCaseThread(void* param) {
    HRESULT comInitialized = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    CycleCaseInActiveWindow((HWND)param);
    if (SUCCEEDED(comInitialized)) {
        CoUninitialize();
    }
    InterlockedExchange(&g_converting, 0);
}

void StartCycleCase(HWND focus) {
    if (InterlockedCompareExchange(&g_converting, 1, 0) != 0) {
        return;
    }
    if (_beginthread(CycleCaseThread, 0, focus) == (uintptr_t)(-1)) {
        InterlockedExchange(&g_converting, 0);
    }
}

///////////////////////////////////////////////////////////////////////////////
// Installs the low level keyboard hook
BOOL InstallHook() {
    if (g_hHook != NULL) {
        return TRUE;
    }

    ResetKeyboardShortcuts();
    memset(g_swallowedKeys, 0, sizeof(g_swallowedKeys));
    g_hHook = SetWindowsHookEx(WH_KEYBOARD_LL, LowLevelHookProc, GetModuleHandle(NULL), 0);
    if (g_hHook == NULL) {
        PrintDebugString("SetWindowsHookEx failed with error %lu", GetLastError());
        return FALSE;
    }
    return TRUE;
}

///////////////////////////////////////////////////////////////////////////////
// Makes sure our keyboard hook is still there.
//
// Windows removes a low level keyboard hook whose procedure takes longer than
// LowLevelHooksTimeout to return and tells nobody about it, and there is no API
// to ask whether a hook is still installed. So we put it back from time to
// time: a hook that is still alive only moves to the front of the hook chain,
// and no keystroke is lost, since the new hook is in place before the old one
// is removed. We skip the whole thing while nobody is using the machine, so
// that we never keep it from going idle.
void CheckHook() {
    if (g_paused) {
        return; // the hook is meant to be gone
    }

    if (g_hHook != NULL) {
        LASTINPUTINFO lastInput = {0};
        lastInput.cbSize = sizeof(lastInput);
        if (GetLastInputInfo(&lastInput)) {
            if (lastInput.dwTime == g_lastCheckedInput) {
                return;
            }
            g_lastCheckedInput = lastInput.dwTime;
        }
    }

    HHOOK previous = g_hHook;
    HHOOK fresh = SetWindowsHookEx(WH_KEYBOARD_LL, LowLevelHookProc, GetModuleHandle(NULL), 0);
    if (fresh == NULL) {
        PrintDebugString("Reinstalling the keyboard hook failed with error %lu", GetLastError());
        return;
    }

    g_hHook = fresh;
    if (previous != NULL) {
        UnhookWindowsHookEx(previous);
    }
}

///////////////////////////////////////////////////////////////////////////////
// The asynchronous state of the key currently being reported still reflects
// its previous state inside this hook. Use the event for that key.
static bool IsKeyDown(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

static bool IsModifierDownExcept(DWORD releasedKey) {
    const int keys[] = {VK_LSHIFT, VK_RSHIFT, VK_LCONTROL, VK_RCONTROL,
        VK_LMENU, VK_RMENU, VK_LWIN, VK_RWIN};
    for (int vk : keys) {
        if ((DWORD)vk != releasedKey && IsKeyDown(vk)) {
            return true;
        }
    }
    return false;
}

enum AltShiftKey {
    LeftAlt = 1,
    LeftShift = 2,
    RightAlt = 4,
    RightShift = 8,
};

static unsigned g_altShiftKeys = 0;
static bool g_altShiftInterrupted = false;
static int g_altShiftLayout = -1;
static HWND g_altShiftFocus = NULL;

static UINT g_pendingShortcutAction = 0;
static HWND g_pendingShortcutFocus = NULL;

static void ResetKeyboardShortcuts() {
    g_altShiftKeys = 0;
    g_altShiftInterrupted = false;
    g_altShiftLayout = -1;
    g_altShiftFocus = NULL;
    g_pendingShortcutAction = 0;
    g_pendingShortcutFocus = NULL;
}

static unsigned GetAltShiftKey(DWORD vk) {
    switch (vk) {
    case VK_LMENU: return LeftAlt;
    case VK_LSHIFT: return LeftShift;
    case VK_RMENU: return RightAlt;
    case VK_RSHIFT: return RightShift;
    default: return 0;
    }
}

static void TrackAltShift(DWORD vk, bool down) {
    unsigned key = GetAltShiftKey(vk);
    if (key == 0) {
        // With a modifier held, another key identifies a different shortcut.
        if (g_altShiftKeys != 0) {
            g_altShiftInterrupted = true;
        }
        return;
    }

    if (down && (g_altShiftKeys & key) == 0) {
        if (g_altShiftKeys == 0) {
            g_altShiftFocus = RemoteGetFocus();
        }
        g_altShiftKeys |= key;
        if (g_ignoreActive || IsKeyDown(VK_CONTROL) || IsKeyDown(VK_LWIN) || IsKeyDown(VK_RWIN) ||
                g_altShiftLayout != -1) {
            g_altShiftInterrupted = true;
        }
        if (g_altShiftKeys == (LeftAlt | LeftShift)) {
            g_altShiftLayout = 0;
        } else if (g_altShiftKeys == (RightAlt | RightShift)) {
            g_altShiftLayout = 1;
        } else if ((g_altShiftKeys & (LeftAlt | LeftShift)) != 0 &&
                   (g_altShiftKeys & (RightAlt | RightShift)) != 0) {
            g_altShiftInterrupted = true;
        }
    } else if (!down && (g_altShiftKeys & key) != 0) {
        g_altShiftKeys &= ~key;
        if (g_altShiftKeys == 0) {
            if (!g_altShiftInterrupted && g_altShiftLayout != -1 && g_altShiftFocus != NULL &&
                    g_options.altShiftLayouts[g_altShiftLayout] != DisabledLayoutShortcut &&
                    !g_ignoreActive && !IsModifierDownExcept(vk)) {
                PostMessage(g_hMessageWindow, APPWM_SWITCH_TO_NUMBER, g_altShiftLayout, (LPARAM)g_altShiftFocus);
            }
            g_altShiftInterrupted = false;
            g_altShiftLayout = -1;
            g_altShiftFocus = NULL;
        }
    }
}

static UINT GetShortcutAction(DWORD vk) {
    bool configured = false;
    for (const auto& shortcut : g_options.shortcuts) {
        configured |= shortcut.key != 0 && shortcut.key == vk;
    }
    if (!configured || g_ignoreActive || IsKeyDown(VK_LWIN) || IsKeyDown(VK_RWIN)) {
        return 0;
    }

    UINT modifiers = 0;
    if (IsKeyDown(VK_CONTROL)) {
        modifiers |= MOD_CONTROL;
    }
    if (IsKeyDown(VK_MENU)) {
        modifiers |= MOD_ALT;
    }
    if (IsKeyDown(VK_SHIFT)) {
        modifiers |= MOD_SHIFT;
    }

    // AltGr commonly presents as right Alt plus Control.
    if ((modifiers & (MOD_CONTROL | MOD_ALT)) == (MOD_CONTROL | MOD_ALT) && IsKeyDown(VK_RMENU)) {
        return 0;
    }

    constexpr UINT Actions[] = {APPWM_SWITCH_LAYOUT, APPWM_SWITCH_AND_CONVERT, APPWM_CYCLE_CASE};
    for (size_t i = 0; i < g_options.shortcuts.size(); i++) {
        const auto& shortcut = g_options.shortcuts[i];
        if (shortcut.key == vk && shortcut.modifiers == modifiers) {
            return Actions[i];
        }
    }
    return 0;
}

///////////////////////////////////////////////////////////////////////////////
// Keep the hook fast: post work to the window and ignore simulated input.
LRESULT CALLBACK LowLevelHookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        const auto* data = (const KBDLLHOOKSTRUCT*)lParam;
        if ((data->flags & LLKHF_INJECTED) == 0) {
            bool down = wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN;
            DWORD vk = data->vkCode;
            if (vk < _countof(g_swallowedKeys) && g_swallowedKeys[vk]) {
                if (!down) {
                    g_swallowedKeys[vk] = false;
                }
                return 1;
            }
            if (down) {
                InterlockedIncrement(&g_keyboardInputGeneration);
            }

            if (!g_settingsOpen && vk < _countof(g_swallowedKeys)) {
                TrackAltShift(vk, down);
                if (down) {
                    g_pendingShortcutAction = 0;
                    UINT action = GetShortcutAction(vk);
                    if (action != 0 && !IsKeyDown(vk)) {
                        HWND focus = RemoteGetFocus();
                        if (focus != NULL) {
                            if (IsModifierDownExcept(0)) {
                                // Wait until copy and paste can run without the user's modifiers.
                                g_pendingShortcutAction = action;
                                g_pendingShortcutFocus = focus;
                            } else if (!PostMessage(g_hMessageWindow, action, 0, (LPARAM)focus)) {
                                return CallNextHookEx(g_hHook, nCode, wParam, lParam);
                            }
                            g_swallowedKeys[vk] = true;
                            return 1;
                        }
                    }
                } else if (g_pendingShortcutAction && !IsModifierDownExcept(vk)) {
                    if (!g_ignoreActive) {
                        PostMessage(g_hMessageWindow, g_pendingShortcutAction, 0, (LPARAM)g_pendingShortcutFocus);
                    }
                    g_pendingShortcutAction = 0;
                }
            }
        }
    }

    return CallNextHookEx(g_hHook, nCode, wParam, lParam);
}
