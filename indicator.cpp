#include "stdafx.h"
#include "indicator.h"

#define INDICATOR_CLASS L"RecapsIndicatorClass"
#define IDT_INDICATOR_HIDE 101
#define HIDE_DELAY_MS 750

static HWND s_hIndicatorWnd = NULL;
static WCHAR s_text[16] = L"";
static BOOL s_darkTheme = TRUE;
static unsigned char* s_pClickWav = NULL;
static DWORD s_clickWavSize = 0;

static void GenerateClickWav()
{
    if (s_pClickWav != NULL)
        return;

    const int sampleRate = 44100;
    const int durationMs = 15;
    const int numSamples = (sampleRate * durationMs) / 1000;
    const int dataSize = numSamples * sizeof(short);
    const int totalSize = 44 + dataSize;

    s_pClickWav = (unsigned char*)malloc(totalSize);
    if (!s_pClickWav)
        return;

    s_clickWavSize = totalSize;

    // RIFF Header
    memcpy(&s_pClickWav[0], "RIFF", 4);
    DWORD chunkSize = totalSize - 8;
    memcpy(&s_pClickWav[4], &chunkSize, 4);
    memcpy(&s_pClickWav[8], "WAVEfmt ", 8);
    DWORD subchunk1Size = 16;
    memcpy(&s_pClickWav[16], &subchunk1Size, 4);
    WORD audioFormat = 1; // PCM
    memcpy(&s_pClickWav[20], &audioFormat, 2);
    WORD numChannels = 1; // mono
    memcpy(&s_pClickWav[22], &numChannels, 2);
    DWORD sampleRateDword = sampleRate;
    memcpy(&s_pClickWav[24], &sampleRateDword, 4);
    DWORD byteRate = sampleRate * sizeof(short);
    memcpy(&s_pClickWav[28], &byteRate, 4);
    WORD blockAlign = sizeof(short);
    memcpy(&s_pClickWav[32], &blockAlign, 2);
    WORD bitsPerSample = 16;
    memcpy(&s_pClickWav[34], &bitsPerSample, 2);

    // data subchunk
    memcpy(&s_pClickWav[36], "data", 4);
    DWORD subchunk2Size = dataSize;
    memcpy(&s_pClickWav[40], &subchunk2Size, 4);

    short* samples = (short*)&s_pClickWav[44];
    const double pi = 3.14159265358979323846;
    const double freq = 1600.0; // gentle key click tone

    for (int i = 0; i < numSamples; i++)
    {
        double t = (double)i / (double)sampleRate;
        // exponential decaying sine wave for pleasant keyboard-like click
        double envelope = exp(-t * 280.0);
        double val = sin(2.0 * pi * freq * t) * envelope;
        samples[i] = (short)(val * 24000.0);
    }
}

void PlaySwitchSound()
{
    GenerateClickWav();
    if (s_pClickWav)
    {
        PlaySound((LPCWSTR)s_pClickWav, NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    }
}

static LRESULT CALLBACK IndicatorWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
    case WM_TIMER:
        if (wParam == IDT_INDICATOR_HIDE)
        {
            KillTimer(hWnd, IDT_INDICATOR_HIDE);
            ShowWindow(hWnd, SW_HIDE);
            return 0;
        }
        break;

    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);

            RECT rc;
            GetClientRect(hWnd, &rc);

            COLORREF bg = s_darkTheme ? RGB(32, 32, 32) : RGB(248, 248, 248);
            COLORREF border = s_darkTheme ? RGB(80, 80, 80) : RGB(200, 200, 200);
            COLORREF fg = s_darkTheme ? RGB(255, 255, 255) : RGB(20, 20, 20);

            HBRUSH hBgBrush = CreateSolidBrush(bg);
            HPEN hBorderPen = CreatePen(PS_SOLID, 1, border);
            HBRUSH hOldBrush = (HBRUSH)SelectObject(hdc, hBgBrush);
            HPEN hOldPen = (HPEN)SelectObject(hdc, hBorderPen);

            RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 8, 8);

            SelectObject(hdc, hOldBrush);
            SelectObject(hdc, hOldPen);
            DeleteObject(hBgBrush);
            DeleteObject(hBorderPen);

            HFONT hFont = CreateFont(-(rc.bottom * 6 / 10), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            HFONT hOldFont = (HFONT)SelectObject(hdc, hFont);

            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, fg);
            DrawText(hdc, s_text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            SelectObject(hdc, hOldFont);
            DeleteObject(hFont);

            EndPaint(hWnd, &ps);
            return 0;
        }

    case WM_ERASEBKGND:
        return 1;
    }

    return DefWindowProc(hWnd, uMsg, wParam, lParam);
}

void InitIndicator(HINSTANCE hInstance)
{
    if (s_hIndicatorWnd != NULL)
        return;

    WNDCLASSEX wc = {0};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = IndicatorWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = INDICATOR_CLASS;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassEx(&wc);

    s_hIndicatorWnd = CreateWindowEx(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        INDICATOR_CLASS, L"", WS_POPUP,
        0, 0, 46, 26, NULL, NULL, hInstance, NULL);

    if (s_hIndicatorWnd)
    {
        SetLayeredWindowAttributes(s_hIndicatorWnd, 0, 235, LWA_ALPHA);
    }
}

void ShowCaretIndicator(LPCWSTR text, BOOL darkTheme)
{
    if (!s_hIndicatorWnd || !text || text[0] == L'\0')
        return;

    wcscpy_s(s_text, _countof(s_text), text);
    s_darkTheme = darkTheme;

    // Determine position near caret or cursor
    POINT pt = {0};
    BOOL foundCaret = FALSE;

    HWND fg = GetForegroundWindow();
    if (fg != NULL)
    {
        DWORD threadId = GetWindowThreadProcessId(fg, NULL);
        GUITHREADINFO gti = {0};
        gti.cbSize = sizeof(gti);
        if (GetGUIThreadInfo(threadId, &gti) && gti.hwndCaret != NULL)
        {
            pt.x = gti.rcCaret.left;
            pt.y = gti.rcCaret.bottom + 4;
            ClientToScreen(gti.hwndCaret, &pt);
            foundCaret = TRUE;
        }
    }

    if (!foundCaret)
    {
        GetCursorPos(&pt);
        pt.x += 14;
        pt.y += 20;
    }

    // DPI scale window dimensions
    HMODULE hUser32 = GetModuleHandle(L"user32.dll");
    UINT dpi = 96;
    if (hUser32)
    {
        typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
        GetDpiForWindowFn pGetDpiForWindow = (GetDpiForWindowFn)GetProcAddress(hUser32, "GetDpiForWindow");
        if (pGetDpiForWindow)
        {
            dpi = pGetDpiForWindow(s_hIndicatorWnd);
            if (dpi == 0) dpi = 96;
        }
    }

    int width = MulDiv(44, dpi, 96);
    int height = MulDiv(24, dpi, 96);

    // Keep on screen
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    if (hMon)
    {
        MONITORINFO mi = { sizeof(mi) };
        if (GetMonitorInfo(hMon, &mi))
        {
            if (pt.x + width > mi.rcWork.right)
                pt.x = mi.rcWork.right - width - 4;
            if (pt.y + height > mi.rcWork.bottom)
                pt.y = pt.y - height - 30; // show above caret if bottom clipped
            if (pt.x < mi.rcWork.left)
                pt.x = mi.rcWork.left + 4;
            if (pt.y < mi.rcWork.top)
                pt.y = mi.rcWork.top + 4;
        }
    }

    // Set rounded region
    HRGN hRgn = CreateRoundRectRgn(0, 0, width + 1, height + 1, MulDiv(8, dpi, 96), MulDiv(8, dpi, 96));
    SetWindowRgn(s_hIndicatorWnd, hRgn, TRUE);

    SetWindowPos(s_hIndicatorWnd, HWND_TOPMOST, pt.x, pt.y, width, height,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);

    InvalidateRect(s_hIndicatorWnd, NULL, TRUE);
    SetTimer(s_hIndicatorWnd, IDT_INDICATOR_HIDE, HIDE_DELAY_MS, NULL);
}

void HideCaretIndicator()
{
    if (s_hIndicatorWnd)
    {
        KillTimer(s_hIndicatorWnd, IDT_INDICATOR_HIDE);
        ShowWindow(s_hIndicatorWnd, SW_HIDE);
    }
}

void DestroyIndicator()
{
    if (s_hIndicatorWnd)
    {
        DestroyWindow(s_hIndicatorWnd);
        s_hIndicatorWnd = NULL;
    }
    if (s_pClickWav)
    {
        free(s_pClickWav);
        s_pClickWav = NULL;
    }
}
