// Checks liquidwindows.dll with real windows: run test\dll.cmd. `dll-test.exe drag` slides a window for filming.
#include <windows.h>
#include <dwmapi.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include "../include/liquidwindows.h"

static int failures = 0;
#define CHECK(ok) do { if (!(ok)) { ++failures; printf("FAIL line %d: %s  [%s]\n", __LINE__, #ok, lw_error()); } } while (0)

static void Pump(int ms) {
    const ULONGLONG until = GetTickCount64() + ms;
    for (MSG m; GetTickCount64() < until; Sleep(2))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
}

static HBRUSH g_fill;  // null: see-through
static LRESULT CALLBACK OnMessage(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m != WM_ERASEBKGND) return DefWindowProcW(w, m, wp, lp);
    RECT r;
    GetClientRect(w, &r);
    const bool pattern = GetWindowLongPtrW(w, GWLP_USERDATA) != 0;
    if (!pattern) {
        FillRect(reinterpret_cast<HDC>(wp), &r, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        if (g_fill) FrameRect(reinterpret_cast<HDC>(wp), &r, g_fill);
        return 1;
    }
    for (int x = 0; x < r.right; x += 40) {
        RECT stripe{ x, 0, x + 40, r.bottom };
        FillRect(reinterpret_cast<HDC>(wp), &stripe, static_cast<HBRUSH>(GetStockObject(g_fill ? GRAY_BRUSH : x / 40 % 2 ? WHITE_BRUSH : BLACK_BRUSH)));
    }
    return 1;
}

static HWND Make(int x, int y, int w, int h, bool pattern) {
    static const ATOM once = [] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = OnMessage;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"DllTest";
        return RegisterClassW(&wc);
    }();
    const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, MAKEINTRESOURCEW(once), L"", WS_POPUP, x, y, w, h, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    SetWindowLongPtrW(window, GWLP_USERDATA, pattern);
    if (!pattern) {
        DWM_BLURBEHIND blur{ DWM_BB_ENABLE | DWM_BB_BLURREGION, TRUE, CreateRectRgn(0, 0, -1, -1), FALSE };
        DwmEnableBlurBehindWindow(window, &blur);
        DeleteObject(blur.hRgnBlur);
    }
    return window;
}

static int Behinds(HWND* found = nullptr) {  // this process's glass windows
    int n = 0;
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"LiquidWindowsGlass", nullptr)) != nullptr;) {
        DWORD process;
        GetWindowThreadProcessId(w, &process);
        if (process != GetCurrentProcessId()) continue;
        ++n;
        if (found) *found = w;
    }
    return n;
}

static bool Follows(HWND window, HWND behind) {
    RECT a, b;
    GetWindowRect(window, &a);
    GetWindowRect(behind, &b);
    return IsWindowVisible(behind) && EqualRect(&a, &b) && GetWindow(window, GW_HWNDNEXT) == behind;
}

// The colour on screen, 0 (black) to 255. Over 40 px stripes, glass is grey where the bare screen is black or white.
static int Shade(int x, int y) {
    HDC screen = GetDC(nullptr);
    const COLORREF c = GetPixel(screen, x, y);
    ReleaseDC(nullptr, screen);
    return GetGValue(c);
}

static bool Fails(const char* why) { return strstr(lw_error(), why) != nullptr; }

int main(int argc, char** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool drag = argc > 1 && std::string(argv[1]) == "drag";
    const int X = argc > 2 ? atoi(argv[2]) : 100, Y = 200;
    if (drag) g_fill = CreateSolidBrush(RGB(255, 0, 255));
    const HWND back = Make(X, Y, 1200, 500, true);
    ShowWindow(back, SW_SHOWNA);
    HWND window = Make(X + 100, Y + 100, 400, 200, false);
    lw_options o;
    lw_defaults(&o);

    if (drag) {
        o.corner_radius = 0;
        CHECK(lw_attach(window, &o));
        ShowWindow(window, SW_SHOWNA);
        Pump(1500);
        SendMessageW(window, WM_ENTERSIZEMOVE, 0, 0);
        for (int i = 0; i < 300; ++i) {  // five seconds at 60 Hz, up to 24 px a frame
            SetWindowPos(window, nullptr, X + 400 + static_cast<int>(300 * std::sin(i / 12.0)), Y + 100, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            DwmFlush();
            const ULONGLONG until = GetTickCount64() + rand() % 14;  // a mouse moves at any moment
            while (GetTickCount64() < until) Sleep(0);
        }
        SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
        return failures;
    }

    // Wrong use says so.
    CHECK(lw_supported());
    CHECK(!lw_attach(nullptr, nullptr) && Fails("not a window"));
    CHECK(!lw_attach(GetShellWindow(), nullptr) && Fails("another process"));
    std::thread([&] { CHECK(!lw_attach(window, nullptr) && Fails("thread")); }).join();
    lw_options bad = o;
    bad.size = 4;
    CHECK(!lw_attach(window, &bad) && Fails("lw_defaults"));
    bad = o;
    bad.blur = NAN;
    CHECK(!lw_attach(window, &bad) && Fails("usable number"));
    CHECK(!lw_update(12345, &o));
    lw_detach(12345);
    CHECK(Behinds() == 0);

    // Attached before the window shows, then followed through everything.
    DWM_SYSTEMBACKDROP_TYPE mica = DWMSBT_MAINWINDOW, now{};
    DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &mica, sizeof(mica));
    int glass = lw_attach(window, nullptr);
    CHECK(glass);
    HWND behind = nullptr;
    CHECK(Behinds(&behind) == 1 && !IsWindowVisible(behind));
    ShowWindow(window, SW_SHOWNA);
    Pump(600);
    CHECK(Follows(window, behind));
    const auto raise = [&](HWND to) {  // over any app that covers the test
        for (HWND w : { back, window }) SetWindowPos(w, to, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        Pump(100);
    };
    raise(HWND_TOPMOST);
    CHECK(Shade(X + 90, Y + 200) == 0 && Shade(X + 340, Y + 200) > 10);  // a bare black stripe, then glass over one
    raise(HWND_NOTOPMOST);
    SetWindowPos(window, nullptr, X + 200, Y + 150, 500, 250, SWP_NOZORDER | SWP_NOACTIVATE);
    Pump(50);
    CHECK(Follows(window, behind));
    SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    CHECK(Follows(window, behind) && GetWindowLongPtrW(behind, GWL_EXSTYLE) & WS_EX_TOPMOST);
    SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    CHECK(Follows(window, behind) && !(GetWindowLongPtrW(behind, GWL_EXSTYLE) & WS_EX_TOPMOST));
    ShowWindow(window, SW_HIDE);
    CHECK(!IsWindowVisible(behind));
    ShowWindow(window, SW_SHOWNA);
    CHECK(Follows(window, behind));
    ShowWindow(window, SW_SHOWMINNOACTIVE);
    CHECK(!IsWindowVisible(behind));
    ShowWindow(window, SW_SHOWNOACTIVATE);
    Pump(400);
    CHECK(Follows(window, behind));
    BOOL cloak = TRUE;  // what a switch to another virtual desktop does
    DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof(cloak));
    Pump(100);
    CHECK(!IsWindowVisible(behind));
    cloak = FALSE;
    DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof(cloak));
    Pump(100);
    CHECK(Follows(window, behind));

    // A box bends like a lens of its own: just inside its left edge the stripe from further in shows.
    raise(HWND_TOPMOST);
    const float scale = GetDpiForWindow(window) / 96.0f;
    lw_box box{ 85 / scale, 60 / scale, 260 / scale, 120 / scale, 12, 0, 0, 500 / scale, 250 / scale, 0 };
    const int edge = X + 200 + 86, middle = X + 200 + 215, row = Y + 150 + 120;
    const int bare = Shade(edge, row), centre = Shade(middle, row);
    CHECK(lw_boxes(glass, &box, 1));
    Pump(150);
    CHECK(std::abs(Shade(edge, row) - bare) > 100 && std::abs(Shade(middle, row) - centre) < 8);
    SetWindowPos(window, nullptr, X + 200, Y + 150, 500, 240, SWP_NOZORDER | SWP_NOACTIVATE);
    Pump(150);
    CHECK(std::abs(Shade(edge, row) - bare) > 100);  // it stays through a resize
    SetWindowPos(window, nullptr, X + 200, Y + 150, 500, 250, SWP_NOZORDER | SWP_NOACTIVATE);
    box.clip_x = 100 / scale;
    CHECK(lw_boxes(glass, &box, 1));
    Pump(150);
    CHECK(std::abs(Shade(edge, row) - bare) < 8);  // scrolled out of its list, its edge is cut away
    box.clip_x = 0;
    CHECK(lw_boxes(glass, &box, 1) && lw_boxes(glass, nullptr, 0));
    Pump(150);
    CHECK(std::abs(Shade(edge, row) - bare) < 8);
    box.width = NAN;
    CHECK(!lw_boxes(glass, &box, 1) && Fails("usable") && !lw_boxes(glass, &box, 65) && !lw_boxes(12345, nullptr, 0));
    raise(HWND_NOTOPMOST);

    // A second piece, only over part of the window; then the pieces go one by one.
    o.x = 20; o.y = 20; o.width = 100; o.height = 60; o.bend = 0;
    const int piece = lw_attach(window, &o);
    CHECK(piece && Behinds() == 1);
    o.width = 140;
    CHECK(lw_update(piece, &o));
    lw_options inside = o;
    inside.inside = 1;
    CHECK(!lw_attach(window, &inside) && Fails("same"));
    lw_detach(glass);
    raise(HWND_TOPMOST);
    Pump(100);
    CHECK(Behinds() == 1 && Shade(X + 260, Y + 200) > 10);  // the piece stays
    lw_detach(piece);
    CHECK(Behinds() == 0 && !lw_update(piece, &o));
    DwmGetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &now, sizeof(now));
    CHECK(now == mica);
    now = DWMSBT_NONE;
    DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &now, sizeof(now));
    Pump(300);
    CHECK(Shade(X + 260, Y + 200) == 0);  // with Mica off again too, the bare stripe is back

    // Hidden from capture, and put back after.
    lw_defaults(&o);
    o.hide_from_capture = 1;
    DWORD affinity = 0;
    glass = lw_attach(window, &o);
    GetWindowDisplayAffinity(window, &affinity);
    CHECK(glass && affinity == WDA_EXCLUDEFROMCAPTURE);
    lw_detach(glass);
    GetWindowDisplayAffinity(window, &affinity);
    CHECK(affinity == WDA_NONE);

    // Inside the window: no second window. Closing the window with glass on it cleans up.
    lw_defaults(&o);
    o.inside = 1;
    CHECK(lw_attach(window, &o) && Behinds() == 0);
    Pump(300);
    CHECK(Shade(X + 500, Y + 275) > 10);
    DestroyWindow(window);
    for (int i = 0; i < 20; ++i) {
        window = Make(X + 100, Y + 100, 300, 150, false);
        CHECK(lw_attach(window, nullptr));
        ShowWindow(window, SW_SHOWNA);
        Pump(10);
        DestroyWindow(window);
    }
    CHECK(Behinds() == 0);

    // As wide as all screens together. With two screens, Windows' magnifier used to end the process here.
    window = Make(GetSystemMetrics(SM_XVIRTUALSCREEN), Y, GetSystemMetrics(SM_CXVIRTUALSCREEN), 200, false);
    CHECK(lw_attach(window, nullptr));
    ShowWindow(window, SW_SHOWNA);
    Pump(500);
    CHECK(Behinds() == 1);
    DestroyWindow(window);
    puts(failures ? "FAILED" : "PASS liquidwindows.dll");
    return failures;
}
