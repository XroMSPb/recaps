#include "stdafx.h"
#include "trayicon.h"

int GetTrayIconSize(HWND hWnd)
{
    // Query DPI for the taskbar window or target window on Windows 10/11
    HMODULE hUser32 = GetModuleHandle(L"user32.dll");
    if (hUser32)
    {
        typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
        typedef int (WINAPI *GetSystemMetricsForDpiFn)(int, UINT);

        GetDpiForWindowFn pGetDpiForWindow = (GetDpiForWindowFn)GetProcAddress(hUser32, "GetDpiForWindow");
        GetSystemMetricsForDpiFn pGetSystemMetricsForDpi = (GetSystemMetricsForDpiFn)GetProcAddress(hUser32, "GetSystemMetricsForDpi");

        if (pGetDpiForWindow && pGetSystemMetricsForDpi)
        {
            HWND hTrayWnd = FindWindow(L"Shell_TrayWnd", NULL);
            UINT dpi = pGetDpiForWindow(hTrayWnd ? hTrayWnd : hWnd);
            if (dpi == 0)
                dpi = 96;
            int size = pGetSystemMetricsForDpi(SM_CXSMICON, dpi);
            if (size > 0)
                return size;
        }
    }

    int size = GetSystemMetrics(SM_CXSMICON);
    return (size > 0) ? size : 16;
}

void AddTrayIcon(HWND hWnd, UINT uID, UINT uCallbackMsg, UINT uIcon, LPCWSTR pszToolTip)
{
    NOTIFYICONDATA  nid     = {0};
    nid.cbSize              = sizeof(nid);
    nid.hWnd                = hWnd;
    nid.uID                 = uID;
    nid.uFlags              = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage    = uCallbackMsg;
    nid.hIcon               = LoadSmallIcon(hWnd, GetModuleHandle(NULL), uIcon);
    wcscpy_s(nid.szTip, _countof(nid.szTip), pszToolTip);
    Shell_NotifyIcon(NIM_ADD, &nid);

    // Request modern Windows notification area behavior
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIcon(NIM_SETVERSION, &nid);

    // the shell keeps a copy of the icon, so ours can go
    if (nid.hIcon)
        DestroyIcon(nid.hIcon);
}

void ModifyTrayIcon( HWND hWnd, UINT uID, UINT uIcon, LPCWSTR pszToolTip )
{
    NOTIFYICONDATA  nid = {0};
    nid.cbSize  = sizeof(nid);
    nid.hWnd    = hWnd;
    nid.uID     = uID;

    if (uIcon != (UINT)-1) 
    {
        nid.hIcon = LoadSmallIcon(hWnd, GetModuleHandle( NULL ), uIcon);
        nid.uFlags |= NIF_ICON;
    }

    if (pszToolTip) 
    {
        wcscpy_s(nid.szTip, _countof(nid.szTip), pszToolTip);
        nid.uFlags |= NIF_TIP;
    }

    if (uIcon != (UINT)-1 || pszToolTip)
        Shell_NotifyIcon(NIM_MODIFY, &nid);

    if (nid.hIcon)
        DestroyIcon(nid.hIcon);
}

void RemoveTrayIcon(HWND hWnd, UINT uID)
{
    NOTIFYICONDATA nid = {0};
    nid.cbSize  = sizeof( nid );
    nid.hWnd    = hWnd;
    nid.uID     = uID;
    Shell_NotifyIcon( NIM_DELETE, &nid );
}

HICON LoadSmallIcon(HWND hWnd, HINSTANCE hInstance, UINT uID)
{
    int size = GetTrayIconSize(hWnd);
    return (HICON)LoadImage(hInstance, MAKEINTRESOURCE(uID), IMAGE_ICON, size, size, 0);
}

///////////////////////////////////////////////////////////////////////////////
// Draws a 32-bit ARGB antialiased icon that shows `text`, so that the
// notification area in Windows 10 and 11 displays smooth, crisp text on both
// light and dark taskbars at any DPI scaling.
HICON CreateTextIcon(HWND hWnd, LPCWSTR text, COLORREF color)
{
    int size = GetTrayIconSize(hWnd);

    HDC screenDC = GetDC(NULL);

    // Create 32-bit ARGB DIB section
    BITMAPINFO bmi = {0};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size;
    bmi.bmiHeader.biHeight = -size; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    RGBQUAD* pBits = NULL;
    HBITMAP colorBitmap = CreateDIBSection(screenDC, &bmi, DIB_RGB_COLORS, (void**)&pBits, NULL, 0);

    // Two offscreen DCs: one on black, one on white to compute exact alpha channel
    HDC dcBlack = CreateCompatibleDC(screenDC);
    HDC dcWhite = CreateCompatibleDC(screenDC);

    HBITMAP bmpBlack = CreateCompatibleBitmap(screenDC, size, size);
    HBITMAP bmpWhite = CreateCompatibleBitmap(screenDC, size, size);

    HBITMAP oldBlack = (HBITMAP)SelectObject(dcBlack, bmpBlack);
    HBITMAP oldWhite = (HBITMAP)SelectObject(dcWhite, bmpWhite);

    RECT rect = {0, 0, size, size};
    FillRect(dcBlack, &rect, (HBRUSH)GetStockObject(BLACK_BRUSH));
    FillRect(dcWhite, &rect, (HBRUSH)GetStockObject(WHITE_BRUSH));

    HFONT font = CreateFont(-(size * 7 / 10), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    HFONT oldFontB = (HFONT)SelectObject(dcBlack, font);
    HFONT oldFontW = (HFONT)SelectObject(dcWhite, font);

    SetBkMode(dcBlack, TRANSPARENT);
    SetBkMode(dcWhite, TRANSPARENT);
    SetTextColor(dcBlack, color);
    SetTextColor(dcWhite, color);

    DrawText(dcBlack, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    DrawText(dcWhite, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    BITMAPINFO bmiRead = {0};
    bmiRead.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmiRead.bmiHeader.biWidth = size;
    bmiRead.bmiHeader.biHeight = -size;
    bmiRead.bmiHeader.biPlanes = 1;
    bmiRead.bmiHeader.biBitCount = 32;
    bmiRead.bmiHeader.biCompression = BI_RGB;

    RGBQUAD* bitsBlack = (RGBQUAD*)malloc(sizeof(RGBQUAD) * size * size);
    RGBQUAD* bitsWhite = (RGBQUAD*)malloc(sizeof(RGBQUAD) * size * size);

    if (bitsBlack && bitsWhite && pBits)
    {
        GetDIBits(dcBlack, bmpBlack, 0, size, bitsBlack, &bmiRead, DIB_RGB_COLORS);
        GetDIBits(dcWhite, bmpWhite, 0, size, bitsWhite, &bmiRead, DIB_RGB_COLORS);

        for (int i = 0; i < size * size; i++)
        {
            int dr = (int)bitsWhite[i].rgbRed - (int)bitsBlack[i].rgbRed;
            int dg = (int)bitsWhite[i].rgbGreen - (int)bitsBlack[i].rgbGreen;
            int db = (int)bitsWhite[i].rgbBlue - (int)bitsBlack[i].rgbBlue;
            int diff = (dr + dg + db) / 3;

            int alpha = 255 - diff;
            if (alpha < 0) alpha = 0;
            if (alpha > 255) alpha = 255;

            pBits[i].rgbReserved = (BYTE)alpha;
            pBits[i].rgbRed = bitsBlack[i].rgbRed;
            pBits[i].rgbGreen = bitsBlack[i].rgbGreen;
            pBits[i].rgbBlue = bitsBlack[i].rgbBlue;
        }
    }

    free(bitsBlack);
    free(bitsWhite);

    SelectObject(dcBlack, oldFontB);
    SelectObject(dcWhite, oldFontW);
    DeleteObject(font);

    SelectObject(dcBlack, oldBlack);
    SelectObject(dcWhite, oldWhite);
    DeleteObject(bmpBlack);
    DeleteObject(bmpWhite);
    DeleteDC(dcBlack);
    DeleteDC(dcWhite);

    // 1-bit mask (all zeros for 32-bit icon with alpha channel)
    HBITMAP mask = CreateBitmap(size, size, 1, 1, NULL);

    ICONINFO iconInfo = {0};
    iconInfo.fIcon = TRUE;
    iconInfo.hbmMask = mask;
    iconInfo.hbmColor = colorBitmap;
    HICON icon = CreateIconIndirect(&iconInfo);

    DeleteObject(colorBitmap);
    DeleteObject(mask);
    ReleaseDC(NULL, screenDC);

    return icon;
}

///////////////////////////////////////////////////////////////////////////////
// Replaces the tray icon with one that shows `text` and updates its tooltip
void SetTrayIconText(HWND hWnd, UINT uID, LPCWSTR text, COLORREF color, LPCWSTR pszToolTip)
{
    NOTIFYICONDATA nid = {0};
    nid.cbSize  = sizeof(nid);
    nid.hWnd    = hWnd;
    nid.uID     = uID;
    nid.uFlags  = NIF_ICON;
    nid.hIcon   = CreateTextIcon(hWnd, text, color);

    if (pszToolTip)
    {
        wcscpy_s(nid.szTip, _countof(nid.szTip), pszToolTip);
        nid.uFlags |= NIF_TIP;
    }

    if (nid.hIcon)
    {
        Shell_NotifyIcon(NIM_MODIFY, &nid);
        DestroyIcon(nid.hIcon);
    }
}
