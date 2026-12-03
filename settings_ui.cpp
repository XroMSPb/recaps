#include "stdafx.h"
#include "settings_ui.h"
#include <shellapi.h>

#define TASK_NAME L"Recaps"
#define DLG_CLASS L"RecapsIgnoredAppsDialog"

#define IDC_LIST_APPS   201
#define IDC_BTN_ADD     202
#define IDC_BTN_REMOVE  203
#define IDC_BTN_CLOSE   204

extern void LoadIgnoredApps();
extern BOOL IsAppIgnored(const WCHAR* app);
extern void ToggleIgnoredApp(const WCHAR* app);
extern WCHAR g_ignored[64][MAX_PATH];
extern UINT g_ignoredCount;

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

///////////////////////////////////////////////////////////////////////////////
// Blacklist GUI Window Implementation
static HWND s_hDlgWnd = NULL;
static HWND s_hList = NULL;
static HFONT s_hFont = NULL;

static void PopulateList(HWND hList)
{
    SendMessage(hList, LB_RESETCONTENT, 0, 0);
    LoadIgnoredApps();
    for (UINT i = 0; i < g_ignoredCount; i++)
    {
        SendMessage(hList, LB_ADDSTRING, 0, (LPARAM)g_ignored[i]);
    }
}

static LRESULT CALLBACK DlgWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_BTN_ADD:
            {
                WCHAR filename[MAX_PATH] = L"";
                OPENFILENAME ofn = {0};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hWnd;
                ofn.lpstrFilter = L"Applications (*.exe)\0*.exe\0All Files (*.*)\0*.*\0";
                ofn.lpstrFile = filename;
                ofn.nMaxFile = _countof(filename);
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

                if (GetOpenFileName(&ofn))
                {
                    const WCHAR* name = wcsrchr(filename, L'\\');
                    name = name ? name + 1 : filename;
                    if (name[0] != L'\0' && !IsAppIgnored(name))
                    {
                        ToggleIgnoredApp(name);
                        PopulateList(s_hList);
                    }
                }
                return 0;
            }

        case IDC_BTN_REMOVE:
            {
                int index = (int)SendMessage(s_hList, LB_GETCURSEL, 0, 0);
                if (index != LB_ERR)
                {
                    WCHAR name[MAX_PATH];
                    if (SendMessage(s_hList, LB_GETTEXT, index, (LPARAM)name) != LB_ERR)
                    {
                        ToggleIgnoredApp(name);
                        PopulateList(s_hList);
                    }
                }
                return 0;
            }

        case IDC_BTN_CLOSE:
        case IDCANCEL:
            DestroyWindow(hWnd);
            return 0;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hWnd);
        return 0;

    case WM_DESTROY:
        if (s_hFont)
        {
            DeleteObject(s_hFont);
            s_hFont = NULL;
        }
        s_hDlgWnd = NULL;
        s_hList = NULL;
        return 0;
    }

    return DefWindowProc(hWnd, uMsg, wParam, lParam);
}

void ShowIgnoredAppsDialog(HWND hParent)
{
    if (s_hDlgWnd != NULL)
    {
        SetForegroundWindow(s_hDlgWnd);
        return;
    }

    HINSTANCE hInst = GetModuleHandle(NULL);
    WNDCLASSEX wc = {0};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DlgWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = DLG_CLASS;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassEx(&wc);

    HMODULE hUser32 = GetModuleHandle(L"user32.dll");
    UINT dpi = 96;
    if (hUser32)
    {
        typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
        GetDpiForWindowFn pGetDpiForWindow = (GetDpiForWindowFn)GetProcAddress(hUser32, "GetDpiForWindow");
        if (pGetDpiForWindow && hParent)
            dpi = pGetDpiForWindow(hParent);
    }

    int width = MulDiv(380, dpi, 96);
    int height = MulDiv(340, dpi, 96);

    int posX = (GetSystemMetrics(SM_CXSCREEN) - width) / 2;
    int posY = (GetSystemMetrics(SM_CYSCREEN) - height) / 2;

    s_hDlgWnd = CreateWindowEx(
        WS_EX_DLGMODALFRAME | WS_EX_TOPMOST,
        DLG_CLASS, L"Ignored Applications - Recaps",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        posX, posY, width, height, hParent, NULL, hInst, NULL);

    if (!s_hDlgWnd)
        return;

    s_hFont = CreateFont(-(MulDiv(13, dpi, 96)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    // Static label
    HWND hLabel = CreateWindowEx(0, L"STATIC",
        L"Recaps leaves CapsLock alone in these applications:",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        MulDiv(14, dpi, 96), MulDiv(12, dpi, 96), MulDiv(340, dpi, 96), MulDiv(20, dpi, 96),
        s_hDlgWnd, NULL, hInst, NULL);
    SendMessage(hLabel, WM_SETFONT, (WPARAM)s_hFont, TRUE);

    // ListBox
    s_hList = CreateWindowEx(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_SORT,
        MulDiv(14, dpi, 96), MulDiv(36, dpi, 96), MulDiv(340, dpi, 96), MulDiv(210, dpi, 96),
        s_hDlgWnd, (HMENU)IDC_LIST_APPS, hInst, NULL);
    SendMessage(s_hList, WM_SETFONT, (WPARAM)s_hFont, TRUE);

    // Buttons
    HWND hBtnAdd = CreateWindowEx(0, L"BUTTON", L"Add...",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        MulDiv(14, dpi, 96), MulDiv(258, dpi, 96), MulDiv(90, dpi, 96), MulDiv(28, dpi, 96),
        s_hDlgWnd, (HMENU)IDC_BTN_ADD, hInst, NULL);
    SendMessage(hBtnAdd, WM_SETFONT, (WPARAM)s_hFont, TRUE);

    HWND hBtnRemove = CreateWindowEx(0, L"BUTTON", L"Remove",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        MulDiv(112, dpi, 96), MulDiv(258, dpi, 96), MulDiv(90, dpi, 96), MulDiv(28, dpi, 96),
        s_hDlgWnd, (HMENU)IDC_BTN_REMOVE, hInst, NULL);
    SendMessage(hBtnRemove, WM_SETFONT, (WPARAM)s_hFont, TRUE);

    HWND hBtnClose = CreateWindowEx(0, L"BUTTON", L"Close",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_DEFPUSHBUTTON,
        MulDiv(264, dpi, 96), MulDiv(258, dpi, 96), MulDiv(90, dpi, 96), MulDiv(28, dpi, 96),
        s_hDlgWnd, (HMENU)IDC_BTN_CLOSE, hInst, NULL);
    SendMessage(hBtnClose, WM_SETFONT, (WPARAM)s_hFont, TRUE);

    PopulateList(s_hList);
    SetForegroundWindow(s_hDlgWnd);
}
