// Checks liquidwindows.dll with real windows: run test\dll.cmd. They open on a hidden desktop; `dll-test.exe here`
// opens them on the screen. `dll-test.exe drag` slides a window for filming, `glide` does so without a mouse drag,
// `boxes` does that with a box in the glass.
// `dll-test.exe hidden` checks glass that is hidden from capture, on every screen: small boxes for three seconds.
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <fcntl.h>
#include <io.h>
#include <tlhelp32.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <tuple>
#include <thread>
#include <vector>
#include "../include/liquidwindows.h"
#include "../src/mag_capture.h"

static int failures = 0;
#define CHECK(ok) do { if (!(ok)) { ++failures; printf("FAIL line %d: %s  [%s]\n", __LINE__, #ok, lw_error()); } } while (0)

static void Pump(int ms) {
    const ULONGLONG until = GetTickCount64() + ms;
    for (MSG m; GetTickCount64() < until; Sleep(2))
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
}

static HBRUSH g_fill;  // null: see-through
struct Mouse { HWND window; UINT message; int x, y; };
static std::vector<Mouse> g_mouse;  // what the windows heard from the mouse
static LRESULT CALLBACK OnMessage(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) g_mouse.push_back({ w, m, GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
    if (m != WM_ERASEBKGND) return DefWindowProcW(w, m, wp, lp);
    RECT r;
    GetClientRect(w, &r);
    const int pattern = static_cast<int>(GetWindowLongPtrW(w, GWLP_USERDATA));  // 0 see-through, 1 stripes, else a shade of grey
    if (pattern > 1) {
        SetDCBrushColor(reinterpret_cast<HDC>(wp), RGB(pattern, pattern, pattern));
        FillRect(reinterpret_cast<HDC>(wp), &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        return 1;
    }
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

static HWND Make(int x, int y, int w, int h, int pattern) {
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

static void Paint(HWND window, int shade) {
    SetWindowLongPtrW(window, GWLP_USERDATA, shade);
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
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
    RECT a, b, inter;
    GetWindowRect(window, &a);
    GetWindowRect(behind, &b);
    return IsWindowVisible(behind) && IntersectRect(&inter, &a, &b) && EqualRect(&inter, &a) && GetWindow(window, GW_HWNDNEXT) == behind;
}

// The colour on screen, 0 (black) to 255. Over 40 px stripes, glass is grey where the bare screen is black or white.
// GetPixel sees nothing on a hidden desktop, and Windows gives screen reads to one thread per process: the glass's.
// So a second process looks.
static FILE *g_ask, *g_answer;
static int Shade(int x, int y) {
    int shade = -1;
    fprintf(g_ask, "%d %d\n", x, y);
    fflush(g_ask);
    return fscanf(g_answer, "%d", &shade) == 1 ? shade : -1;
}

static int Camera() {
    MagCapturer camera;
    for (int x, y; scanf("%d %d", &x, &y) == 2; fflush(stdout)) {
        int shade = -1, before = -2;
        for (int i = 0; i < 8 && shade != before && camera.Initialize(); ++i) {  // Windows can answer with the picture it gave last
            before = shade;
            camera.Capture({ x - 8, y - 8, x + 8, y + 8 }, {}, [&](const uint8_t* bgra, UINT stride, UINT, UINT) { shade = bgra[8 * stride + 8 * 4 + 1]; });
            Sleep(20);
        }
        printf("%d\n", shade);
    }
    return 0;
}

static bool Start(const wchar_t* mode, wchar_t* desktop, HANDLE in, HANDLE out, PROCESS_INFORMATION* process) {
    wchar_t self[MAX_PATH], command[MAX_PATH + 16];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(command, MAX_PATH + 16, L"\"%s\" %s", self, mode);
    STARTUPINFOW start{ sizeof(start) };
    start.lpDesktop = desktop;
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdInput = in;
    start.hStdOutput = out;
    start.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    return CreateProcessW(nullptr, command, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, process) != 0;
}

static void OpenCamera() {
    SECURITY_ATTRIBUTES pass{ sizeof(pass), nullptr, TRUE };
    HANDLE in[2], out[2];
    PROCESS_INFORMATION camera{};
    CreatePipe(&in[0], &in[1], &pass, 0);
    CreatePipe(&out[0], &out[1], &pass, 0);
    SetHandleInformation(in[1], HANDLE_FLAG_INHERIT, 0);  // so the camera ends with this process
    SetHandleInformation(out[0], HANDLE_FLAG_INHERIT, 0);
    Start(L"camera", nullptr, in[0], out[1], &camera);
    CloseHandle(in[0]);
    CloseHandle(out[1]);
    g_ask = _fdopen(_open_osfhandle(reinterpret_cast<intptr_t>(in[1]), 0), "w");
    g_answer = _fdopen(_open_osfhandle(reinterpret_cast<intptr_t>(out[0]), 0), "r");
}

// Runs `what` on another thread while this one answers messages.
template <class F> static void Elsewhere(F what) {
    std::atomic<bool> done{ false };
    std::thread other([&] { what(); done = true; });
    while (!done) Pump(1);
    other.join();
}

// Runs the whole test on a desktop of its own, which Windows draws like any other but nobody sees.
static int OnHiddenDesktop() {
    const HDESK desk = CreateDesktopW(L"LiquidWindowsTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    wchar_t name[] = L"LiquidWindowsTest";
    PROCESS_INFORMATION process{};
    DWORD code = 99;
    if (Start(L"here", name, GetStdHandle(STD_INPUT_HANDLE), GetStdHandle(STD_OUTPUT_HANDLE), &process)) {
        if (WaitForSingleObject(process.hProcess, 120000) != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 98);
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseDesktop(desk);
    if (code > 90) printf("FAILED: the test ended with %lx\n", code);
    return static_cast<int>(code);
}

// Stops the thread that reads the screen for the glass, for a while and between two reads.
static std::atomic<bool> g_stalled{ false };
static LRESULT CALLBACK Stall(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && reinterpret_cast<const CWPSTRUCT*>(lParam)->message == WM_APP + 77) {
        g_stalled = true;
        Sleep(1500);
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

static bool StallReads() {
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"LiquidWindowsMagnifierHost", nullptr)) != nullptr;) {
        DWORD process;
        const DWORD thread = GetWindowThreadProcessId(w, &process);
        if (process != GetCurrentProcessId()) continue;
        return SetWindowsHookExW(WH_CALLWNDPROC, Stall, nullptr, thread) && SendNotifyMessageW(w, WM_APP + 77, 0, 0);
    }
    return false;
}

static void StopOtherThreads() {
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{ sizeof(entry) };
    for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == GetCurrentThreadId()) continue;
        const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID);
        SuspendThread(thread);
        CloseHandle(thread);
    }
    CloseHandle(all);
}

// Hidden glass shows what is behind it now, on every screen, across two of them, and next to glass that is not
// hidden. The change comes while it is hidden. Then the engine stops, so the glass cannot see itself, and the
// camera gets to see it.
static int HiddenGlass() {
    std::vector<RECT> places;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, RECT*, LPARAM to) -> BOOL {
        MONITORINFO info{ sizeof(info) };
        GetMonitorInfoW(monitor, &info);
        const RECT& r = info.rcMonitor;
        auto& all = *reinterpret_cast<std::vector<RECT>*>(to);
        all.push_back({ r.left + 60, r.top + 60, r.left + 360, r.top + 220 });
        if (r.left > GetSystemMetrics(SM_XVIRTUALSCREEN)) all.push_back({ r.left - 150, r.top + 260, r.left + 150, r.top + 420 });
        return TRUE;
    }, reinterpret_cast<LPARAM>(&places));
    places.push_back({ places[0].left, places[0].bottom + 240, places[0].right, places[0].bottom + 400 });  // this one stays in captures
    struct Pair { HWND field, window; int glass; };
    std::vector<Pair> pairs;
    for (const RECT& r : places) {
        const int w = r.right - r.left, h = r.bottom - r.top;
        Pair pair{ Make(r.left, r.top, w, h, 60), Make(r.left + 20, r.top + 20, w - 40, h - 40, 0), 0 };
        lw_options o;
        lw_defaults(&o);
        o.hide_from_capture = pairs.size() + 1 < places.size();
        for (HWND w2 : { pair.field, pair.window }) SetWindowPos(w2, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        pair.glass = lw_attach(pair.window, &o);
        CHECK(pair.glass);
        pairs.push_back(pair);
    }
    Pump(700);
    for (const Pair& pair : pairs) Paint(pair.field, 200);
    Pump(400);
    for (const Pair& pair : pairs) CHECK(lw_state(pair.glass) == LW_LIVE);
    StopOtherThreads();
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"LiquidWindowsGlass", nullptr)) != nullptr;) SetWindowDisplayAffinity(w, WDA_NONE);
    for (size_t i = 0; i < pairs.size(); ++i) {
        DWORD affinity = 0;
        GetWindowDisplayAffinity(pairs[i].window, &affinity);
        CHECK(affinity == static_cast<DWORD>(i + 1 < pairs.size() ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE));
        SetWindowDisplayAffinity(pairs[i].window, WDA_NONE);
    }
    Pump(80);
    const RECT& last = places.back();
    const int normal = Shade(last.left + 60, (last.top + last.bottom) / 2);  // the glass lightens what is behind it a little
    CHECK(normal > 180);
    for (size_t i = 0; i < pairs.size(); ++i) {
        const RECT& r = places[i];
        const int y = (r.top + r.bottom) / 2, a = Shade(r.left + 60, y), b = Shade(r.right - 60, y);
        printf("%s glass at %ld,%ld: %d %d (behind it: 200, before 60)\n", i + 1 < pairs.size() ? "hidden" : "normal", r.left, r.top, a, b);
        CHECK(std::abs(a - normal) < 3 && std::abs(b - normal) < 3);
    }
    puts(failures ? "FAILED hidden" : "PASS hidden");
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), failures);  // the stopped threads would keep it open
    return failures;
}

static bool Fails(const char* why) { return strstr(lw_error(), why) != nullptr; }

int main(int argc, char** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode.empty()) return OnHiddenDesktop();
    if (mode == "camera") return Camera();
    OpenCamera();
    if (mode == "hidden") return HiddenGlass();
    const bool drag = mode == "drag" || mode == "glide" || mode == "boxes";
    const int X = argc > 2 ? atoi(argv[2]) : 100, Y = 200;
    if (drag) g_fill = CreateSolidBrush(RGB(255, 0, 255));
    const HWND back = Make(X, Y, 1200, 500, 1);
    ShowWindow(back, SW_SHOWNA);
    HWND window = Make(X + 100, Y + 100, 400, 200, false);
    lw_options o;
    lw_defaults(&o);

    if (drag) {
        o.corner_radius = 0;
        const int glass = lw_attach(window, &o);
        const lw_box box{ 100, 40, 200, 120, 16, 0, 0, 400, 200, 1 };
        CHECK(glass && (mode != "boxes" || lw_boxes(glass, &box, 1)));
        ShowWindow(window, SW_SHOWNA);
        Pump(1500);
        if (mode == "drag") SendMessageW(window, WM_ENTERSIZEMOVE, 0, 0);
        for (int i = 0; i < 300; ++i) {  // five seconds at 60 Hz, up to 24 px a frame
            SetWindowPos(window, nullptr, X + 400 + static_cast<int>(300 * std::sin(i / 12.0)), Y + 100, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            DwmFlush();
            const ULONGLONG until = GetTickCount64() + rand() % 14;  // a mouse moves at any moment
            while (GetTickCount64() < until) Sleep(0);
        }
        if (mode == "drag") SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
        return failures;
    }

    // Wrong use says so.
    CHECK(lw_supported());
    CHECK(!lw_attach(nullptr, nullptr) && Fails("not a window"));
    if (GetShellWindow()) CHECK(!lw_attach(GetShellWindow(), nullptr) && Fails("another process"));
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
    const bool hasBackdrop = SUCCEEDED(DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &mica, sizeof(mica))) &&
                             SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &now, sizeof(now))) && now == mica;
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
    CHECK(Follows(window, behind));
    if (GetShellWindow()) CHECK(GetWindowLongPtrW(behind, GWL_EXSTYLE) & WS_EX_TOPMOST);  // a hidden desktop keeps the order without the flag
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

    // From another thread everything works the same, and a thousand calls in a row do too.
    Elsewhere([&] {
        lw_options p = o;
        p.width = 60;
        const int other = lw_attach(window, &p);
        CHECK(other && lw_state(other) == LW_LIVE);
        for (int i = 0; i < 1000; ++i) {
            p.x = static_cast<float>(i % 100);
            CHECK(lw_update(other, &p));
        }
        p.blur = NAN;
        CHECK(!lw_update(other, &p) && Fails("usable number"));
        lw_detach(other);
        CHECK(lw_state(other) == LW_GONE && !lw_update(other, &o) && Fails("no such glass"));
    });
    CHECK(lw_state(glass) == LW_LIVE);

    // When the reads stop coming, as in some remote sessions, the glass turns into a plain tint and says so.
    raise(HWND_TOPMOST);
    CHECK(StallReads());
    for (int i = 0; i < 500 && !g_stalled; ++i) Pump(10);
    const ULONGLONG stalled = GetTickCount64();
    while (lw_state(glass) != LW_PLAIN && GetTickCount64() - stalled < 1400) Pump(10);
    const int plainAfter = static_cast<int>(GetTickCount64() - stalled);
    Pump(180);  // give DWM a moment on busy CI runners to compose the plain-tint frame before Camera reads both sides
    const int black = Shade(X + 340, Y + 200), white = Shade(X + 380, Y + 200);
    printf("plain after %d ms, looked at until %d ms: %d %d\n", plainAfter, static_cast<int>(GetTickCount64() - stalled), black, white);
    CHECK(lw_state(glass) == LW_PLAIN && plainAfter < 800 && std::abs(black - white) < 3);  // later when the engine is behind with its work
    const ULONGLONG recoverStart = GetTickCount64();
    while (lw_state(glass) != LW_LIVE && GetTickCount64() - recoverStart < 2200) Pump(20);
    Pump(150);
    CHECK(lw_state(glass) == LW_LIVE && std::abs(Shade(X + 340, Y + 200) - Shade(X + 380, Y + 200)) > 100);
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
    if (hasBackdrop) {
        now = DWMSBT_NONE;
        CHECK(SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &now, sizeof(now))));
        CHECK(now == mica);
        now = DWMSBT_NONE;
        DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &now, sizeof(now));
    }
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

    // Drawn, moved and resized with UpdateLayeredWindow, which sends the window no messages.
    window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, L"DllTest", L"", WS_POPUP, X, Y, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    const HDC paper = CreateCompatibleDC(nullptr);
    const BITMAPINFO info{ { sizeof(BITMAPINFOHEADER), 400, 300, 1, 32 } };
    void* bits;
    SelectObject(paper, CreateDIBSection(paper, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    CHECK(lw_attach(window, nullptr));
    ShowWindow(window, SW_SHOWNA);
    for (int i = 1; i <= 3; ++i) {
        POINT to{ X + 100 * i, Y + 50 * i }, from{};
        SIZE size{ 100 * i, 60 * i };
        CHECK(UpdateLayeredWindow(window, nullptr, &to, &size, paper, &from, 0, &blend, ULW_ALPHA));
        Pump(100);
        CHECK(Behinds(&behind) == 1 && Follows(window, behind));
    }
    DestroyWindow(window);
    DeleteDC(paper);

    // See-through by a color key, as Tk is: Windows lets clicks there through, so the glass takes them for the app.
    window = Make(X, Y, 400, 300, false);
    SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) | WS_EX_LAYERED);
    SetLayeredWindowAttributes(window, RGB(0, 0, 0), 0, LWA_COLORKEY);
    const HWND child = CreateWindowExW(0, L"DllTest", L"", WS_CHILD | WS_VISIBLE, 40, 30, 50, 50, window, nullptr, GetModuleHandleW(nullptr), nullptr);
    lw_defaults(&o);
    o.width = 200;
    CHECK(lw_attach(window, &o));
    ShowWindow(window, SW_SHOWNA);
    raise(HWND_TOPMOST);
    Pump(300);
    CHECK(Behinds(&behind) == 1 && WindowFromPoint({ X + 20, Y + 20 }) == behind && WindowFromPoint({ X + 300, Y + 20 }) != behind);
    g_mouse.clear();
    for (const auto& [message, x, y] : { std::tuple{ WM_LBUTTONDOWN, 10, 12 }, { WM_MOUSEMOVE, 11, 13 }, { WM_LBUTTONUP, 11, 13 }, { WM_LBUTTONDOWN, 45, 37 } }) {
        POINT p{ X + x, Y + y };
        ScreenToClient(behind, &p);  // mouse messages arrive in the glass window's own client coordinates
        SendMessageW(behind, message, MK_LBUTTON, MAKELPARAM(p.x, p.y));
    }
    SendMessageW(behind, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(X + 10, Y + 12));  // its place is in screen pixels
    Pump(100);
    const Mouse heard[] = { { window, WM_LBUTTONDOWN, 10, 12 }, { window, WM_MOUSEMOVE, 11, 13 }, { window, WM_LBUTTONUP, 11, 13 }, { child, WM_LBUTTONDOWN, 5, 7 }, { window, WM_MOUSEWHEEL, X + 10, Y + 12 } };
    CHECK(g_mouse.size() == 5);
    for (size_t i = 0; i < g_mouse.size() && i < 5; ++i)
        CHECK(g_mouse[i].window == heard[i].window && g_mouse[i].message == heard[i].message && g_mouse[i].x == heard[i].x && g_mouse[i].y == heard[i].y);
    DestroyWindow(window);

    // As wide as all screens together. With two screens, Windows' magnifier used to end the process here; now it is
    // read in pieces, and every piece shows what is behind it now.
    const int left = GetSystemMetrics(SM_XVIRTUALSCREEN), wide = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const HWND field = Make(left, Y, wide, 200, 60);
    window = Make(left, Y, wide, 200, false);
    CHECK(lw_attach(window, nullptr));
    for (HWND w : { field, window }) SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Pump(500);
    CHECK(Behinds() == 1);
    int dark = 0;
    for (int shade : { 60, 200 }) {
        Paint(field, shade);
        Pump(300);
        const int first = Shade(left + 60, Y + 100);  // the glass lightens what is behind it a little
        printf("%d px wide over %d:", wide, shade);
        for (int x : { left + 60, left + wide / 4, left + wide / 2 - 30, left + wide / 2 + 30, left + wide * 3 / 4, left + wide - 60 }) {
            const int here = Shade(x, Y + 100);
            printf(" %d", here);
            CHECK(std::abs(here - first) < 3);
        }
        puts("");
        CHECK(first > dark + 50);
        dark = first;
    }
    DestroyWindow(window);
    DestroyWindow(field);
    puts(failures ? "FAILED" : "PASS liquidwindows.dll");
    return failures;
}
