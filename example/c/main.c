/* A plain Windows program with glass behind it. Drag it anywhere; Esc closes it.
 * cl main.c /I..\..\include ..\..\prebuilds\win32-x64\liquidwindows.lib user32.lib gdi32.lib dwmapi.lib */
#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>
#include "liquidwindows.h"

static LRESULT CALLBACK OnMessage(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
        case WM_NCHITTEST: return HTCAPTION;
        case WM_KEYDOWN: if (w == VK_ESCAPE) DestroyWindow(window); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        case WM_PAINT: {
            PAINTSTRUCT paint;
            HDC dc = BeginPaint(window, &paint);
            /* On a see-through window plain black is clear glass, and GDI text over it stays readable when bold. */
            FillRect(dc, &paint.rcPaint, (HBRUSH)GetStockObject(BLACK_BRUSH));
            HFONT font = CreateFontW(-28, 0, 0, 0, FW_BOLD, 0, 0, 0, 0, 0, 0, NONANTIALIASED_QUALITY, 0, L"Segoe UI");
            HGDIOBJ old = SelectObject(dc, font);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            TextOutW(dc, 24, 24, L"Plain C", 7);
            SelectObject(dc, old);
            DeleteObject(font);
            EndPaint(window, &paint);
            return 0;
        }
    }
    return DefWindowProcW(window, message, w, l);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE before, LPSTR line, int show) {
    WNDCLASSW wc = { 0 };
    (void)before; (void)line;
    wc.lpfnWndProc = OnMessage;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = L"GlassInC";
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"LiquidWindows in C", WS_POPUP, 300, 300, 440, 200, NULL, NULL, instance, NULL);

    /* See-through: blur-behind over an empty region gives the window real per-pixel alpha. */
    DWM_BLURBEHIND blur = { DWM_BB_ENABLE | DWM_BB_BLURREGION, TRUE, CreateRectRgn(0, 0, -1, -1), FALSE };
    DwmEnableBlurBehindWindow(window, &blur);
    DeleteObject(blur.hRgnBlur);

    lw_options options;
    lw_defaults(&options);
    options.corner_radius = 20;
    if (!lw_attach(window, &options)) MessageBoxA(window, lw_error(), "LiquidWindows", MB_OK);
    ShowWindow(window, show);

    MSG message;
    while (GetMessageW(&message, NULL, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
    return 0;
}
