// The C interface (include/liquidwindows.h): glass for any window, kept in place without help from the app.
//
// DirectComposition can only draw above what a window paints itself, so glass put in a WPF, Qt or Tk window
// would cover its UI. The glass gets a window of its own instead, kept right behind the app's. `inside` skips
// that for apps drawn in a child window, as Electron's are.
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "engine.h"
#include "layout.h"
#include "os_compat.h"
#define LW_BUILD
#include "../include/liquidwindows.h"

namespace {

using lw::Engine;

constexpr UINT_PTR kHookId = 0x6C776874;  // "lwht"
constexpr wchar_t kBehindClass[] = L"LiquidWindowsGlass";

struct Glass {
    lw_options options;
    int panel = 0;
    bool shown = false;
    UINT dpi = 0;
    RECT bounds{};
    lw::Look look;
    std::vector<lw_box> boxes;
};

struct Host {
    HWND behind = nullptr;  // null when the glass is inside the app
    bool staging = false;
    RECT stage{};           // screen rect of `behind`
    RECT lastClient{};      // last synced drawn rect of the app window (for OnWatch)
    HWINEVENTHOOK cloak = nullptr;
    DWORD affinity = WDA_NONE;  // the app's own capture setting, put back at the end
    DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_AUTO;  // and its own Mica or Acrylic
    bool hidden = false;
    bool watched = false;  // UpdateLayeredWindow draws it, so OnWatch looks where it is
    bool clicks = false;  // the glass takes the clicks the see-through window lets through
    bool dragging = false;
    std::map<int, Glass> glasses;
};

// A window's state is touched on its own thread only.
thread_local std::map<HWND, Host> t_hosts;
thread_local std::string t_error;
std::atomic<int> g_nextId{ 1 };
std::mutex g_windowsLock;
std::map<int, HWND> g_windows;  // glass id -> its window, for calls from other threads

int Fail(std::string why) {
    t_error = std::move(why);
    return 0;
}

using lw::RealPixels;

Host* Find(HWND window) {
    auto it = t_hosts.find(window);
    return it == t_hosts.end() ? nullptr : &it->second;
}

bool Visible(HWND window) {
    DWORD cloaked = 0;  // on another virtual desktop, for one
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return IsWindowVisible(window) && !IsIconic(window) && !cloaked;
}

// UpdateLayeredWindow draws over the whole window, and moves it without telling it: its client area stays where the
// last SetWindowPos put it.
bool DrawnWhole(HWND window) {
    DWORD flags = 0;  // none before its first picture, and no answer after it
    return (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_LAYERED) && (!GetLayeredWindowAttributes(window, nullptr, nullptr, &flags) || !flags);
}

// The part of the window the app draws, on the screen.
bool Drawn(HWND window, RECT* drawn) {
    if (DrawnWhole(window)) return GetWindowRect(window, drawn);
    if (!GetClientRect(window, drawn)) return false;
    MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(drawn), 2);
    return true;
}

bool FillsScreen(HWND window, const RECT& client) {
    MONITORINFO monitor{ sizeof(monitor) };
    return IsZoomed(window) || (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) &&
                                EqualRect(&client, &monitor.rcMonitor));
}

RECT StageRect() {
    const int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    return { x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN) };
}

// Keeps the stage window still over the virtual screen right behind the app (no SetWindowPos on normal moves).
// Windows makes it topmost, or not, to match the app.
void PlaceBehind(HWND window, Host& host, bool visible) {
    const UINT flags = SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    const HWND behind = host.behind;
    if (!visible) {
        if (IsWindowVisible(behind)) SetWindowPos(behind, nullptr, 0, 0, 0, 0, flags | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_HIDEWINDOW);
        return;
    }
    const RECT want = host.staging ? StageRect() : host.lastClient;
    const bool shown = IsWindowVisible(behind) != 0;
    const bool sameRect = EqualRect(&host.stage, &want) != 0;
    const bool sameTop = ((GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) ==
                         ((GetWindowLongPtrW(behind, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
    const bool rightOrder = GetWindow(window, GW_HWNDNEXT) == behind && sameTop;
    if (shown && sameRect && rightOrder) return;
    UINT posFlags = flags | SWP_SHOWWINDOW;
    if (sameRect) posFlags |= SWP_NOMOVE | SWP_NOSIZE;
    if (SetWindowPos(behind, window, want.left, want.top, want.right - want.left, want.bottom - want.top, posFlags))
        host.stage = want;
}

bool SameLook(const lw::Look& a, const lw::Look& b) {
    return a.radiusPx == b.radiusPx && a.blurPx == b.blurPx && a.strength == b.strength && a.saturation == b.saturation;
}

// Mica or Acrylic in the app's own window would cover glass behind it. Checked again at every change, because
// tools like Mica For Everyone put it on any window, some time after it opens. Only exists on Windows 11 22H2+;
// returns false when the attribute is unsupported so callers skip restoring it on older Windows builds.
bool SetBackdrop(HWND window, DWM_SYSTEMBACKDROP_TYPE wanted, DWM_SYSTEMBACKDROP_TYPE* previous = nullptr) {
    if (lw::OsBuildNumber() > 0 && lw::OsBuildNumber() < 22621) return false;
    DWM_SYSTEMBACKDROP_TYPE now = DWMSBT_AUTO;
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &now, sizeof(now)))) return false;
    if (previous) *previous = now;
    if (now != wanted) DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &wanted, sizeof(wanted));
    return true;
}

// A window that is see-through by a color key (Tk, WinForms) lets clicks on those pixels through to whatever is
// behind it. There the glass takes them and hands them on (OnBehind). It covers the glass only: around it, a
// click still belongs to the window below.
void TakeClicks(HWND window, Host& host) {
    DWORD flags = 0;
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    const bool wanted = (style & WS_EX_LAYERED) && !(style & WS_EX_TRANSPARENT) &&
                        GetLayeredWindowAttributes(window, nullptr, nullptr, &flags) && (flags & LWA_COLORKEY);
    if (wanted != host.clicks) {
        const LONG_PTR behind = GetWindowLongPtrW(host.behind, GWL_EXSTYLE);
        SetWindowLongPtrW(host.behind, GWL_EXSTYLE, wanted ? behind & ~WS_EX_TRANSPARENT : behind | WS_EX_TRANSPARENT);
        SetWindowLongPtrW(host.behind, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(wanted ? window : nullptr));
        if (!wanted) SetWindowRgn(host.behind, nullptr, FALSE);
        host.clicks = wanted;
    }
    if (!wanted) return;
    const HRGN all = CreateRectRgn(0, 0, 0, 0);
    for (const auto& [id, glass] : host.glasses) {
        if (!glass.shown) continue;
        const RECT& b = glass.bounds;
        const HRGN piece = CreateRectRgn(b.left - host.stage.left, b.top - host.stage.top,
                                         b.right - host.stage.left, b.bottom - host.stage.top);
        CombineRgn(all, all, piece, RGN_OR);
        DeleteObject(piece);
    }
    const HRGN now = CreateRectRgn(0, 0, 0, 0);
    if (GetWindowRgn(host.behind, now) != ERROR && EqualRgn(now, all)) DeleteObject(all);
    else SetWindowRgn(host.behind, all, FALSE);  // takes the region over
    DeleteObject(now);
}

void CALLBACK OnWatch(HWND behind, UINT, UINT_PTR, DWORD);

// The boxes in the panel's own pixels.
void Reshape(const Glass& glass, float scale) {
    std::vector<lw::Shape> shapes;
    for (const lw_box& b : glass.boxes) {
        shapes.push_back({ b.x * scale, b.y * scale, b.width * scale, b.height * scale, b.corner_radius * scale, b.clip_x * scale,
                           b.clip_y * scale, (b.clip_x + b.clip_width) * scale, (b.clip_y + b.clip_height) * scale, std::clamp(b.dim_bright, 0.0f, 1.0f) });
    }
    Engine::Get().Reshape(glass.panel, std::move(shapes));
}

void CommitPieces(Host& host) {
    std::vector<std::pair<int, RECT>> pieces;
    pieces.reserve(host.glasses.size());
    for (const auto& [id, glass] : host.glasses)
        if (glass.panel && glass.shown) pieces.emplace_back(glass.panel, glass.bounds);
    Engine::Get().CommitStage(host.behind, {host.stage.left, host.stage.top}, pieces);
}

// Makes every piece of glass match the window as it is now. Safe to call at any time.
bool Sync(HWND window) {
    Host* host = Find(window);
    if (!host) return false;
    RealPixels pixels;
    RECT client;
    if (!Drawn(window, &client)) return false;
    const bool visible = Visible(window) && !IsRectEmpty(&client);
    const RECT previous = host->stage;
    host->lastClient = client;
    if (host->behind) {
        if (!host->dragging) SetBackdrop(window, DWMSBT_NONE);
        PlaceBehind(window, *host, visible);
        if (!host->watched && DrawnWhole(window)) host->watched = SetTimer(host->behind, 1, 15, OnWatch) != 0;
    }

    const UINT dpi = lw::WindowDpi(window);
    const float scale = dpi / 96.0f;
    bool ok = true;
    for (auto& [id, glass] : host->glasses) {
        const lw_options& o = glass.options;
        RECT at = lw::PieceOn(client, scale, o.x, o.y, o.width, o.height);
        const bool whole = EqualRect(&at, &client);
        if (!visible || !IntersectRect(&at, &at, &client)) {
            if (glass.shown) Engine::Get().Show(glass.panel, false);
            glass.shown = false;
            continue;
        }
        lw::Look look;
        look.radiusPx = whole && FillsScreen(window, client) ? 0 : std::round(o.corner_radius * scale);
        look.blurPx = std::max(o.blur * scale, 1.07f);  // the least the two blur passes can do
        look.strength = o.bend;
        look.saturation = o.saturation;
        look.dpr = scale;
        if (glass.panel && glass.dpi != dpi) {  // a panel keeps the scale it was made with
            Engine::Get().Destroy(glass.panel);
            glass.panel = 0;
            glass.shown = false;
        }
        if (!glass.panel) {
            lw::PanelSpec spec;
            spec.anchor = host->behind ? host->behind : window;
            spec.above = window;
            spec.bounds = at;
            spec.look = look;
            spec.capturable = !host->hidden;
            glass.panel = Engine::Get().Create(spec, &t_error);
            if (!glass.panel) {
                ok = false;
                continue;
            }
            Reshape(glass, scale);
        } else {
            if (!EqualRect(&at, &glass.bounds)) Engine::Get().Place(glass.panel, at);
            if (!SameLook(look, glass.look)) Engine::Get().Restyle(glass.panel, look);
        }
        glass.dpi = dpi;
        glass.bounds = at;
        glass.look = look;
        if (!glass.shown) Engine::Get().Show(glass.panel, true);
        glass.shown = true;
    }
    if (host->behind) {
        if (visible && !EqualRect(&previous, &host->stage)) CommitPieces(*host);
        TakeClicks(window, *host);
    }
    return ok;
}

// UpdateLayeredWindow moves and resizes a window without a message or an event, so those get looked at.
void CALLBACK OnWatch(HWND behind, UINT, UINT_PTR, DWORD) {
    for (const auto& [window, host] : t_hosts) {
        if (host.behind != behind) continue;
        RECT drawn;
        const bool moved = GetWindowRect(window, &drawn) && !EqualRect(&drawn, &host.lastClient);
        if (Visible(window) && (moved || !IsWindowVisible(behind))) Sync(window);
        return;
    }
}

// Return the backing window to the client area once the app stops moving.
void CALLBACK EndStage(HWND behind, UINT, UINT_PTR timer, DWORD) {
    KillTimer(behind, timer);
    for (auto& [window, host] : t_hosts) {
        if (host.behind != behind || !host.staging) continue;
        host.staging = false;
        Sync(window);
        return;
    }
}

void MoveAhead(HWND window, const WINDOWPOS& to) {
    Host* host = Find(window);
    RECT now;  // in the units of the app's own DPI mode, as `to` is
    if (!host || (to.flags & SWP_NOMOVE) || !Visible(window) || !GetWindowRect(window, &now)) return;
    const bool sameSize = (to.flags & SWP_NOSIZE) || (to.cx == now.right - now.left && to.cy == now.bottom - now.top);
    if (!sameSize || (to.x == now.left && to.y == now.top)) return;
    POINT from{ now.left, now.top }, place{ to.x, to.y };
    lw::ToPhysicalPoint(window, &from);  // to real pixels; no change for a per-monitor aware app
    lw::ToPhysicalPoint(window, &place);
    const POINT by{ place.x - from.x, place.y - from.y };
    const HWND behind = host->behind;
    // Color-key hit testing and capture protection must stay confined to the app.
    // Keep the backing window still only during motion, and move the visual instead.
    if (behind && !host->hidden && !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_LAYERED) &&
        SetTimer(behind, 2, 250, EndStage)) {
        if (!host->staging) {
            RealPixels pixels;
            host->staging = true;
            PlaceBehind(window, *host, true);
            CommitPieces(*host);
        }
    }
    for (auto& [id, glass] : host->glasses) OffsetRect(&glass.bounds, by.x, by.y);
    Engine::Get().BeforeMove(behind ? behind : window, by, behind && (host->staging || host->dragging));
    if (!behind) return;
    // Wait after rendering, so the move and commit land together near the start of a frame.
    if (host->dragging) DwmFlush();
    if (host->staging) return;
    RealPixels pixels;
    RECT at;
    if (GetWindowRect(behind, &at) && SetWindowPos(behind, nullptr, at.left + by.x, at.top + by.y, 0, 0,
            SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOSENDCHANGING)) {
        OffsetRect(&at, by.x, by.y);
        host->stage = at;
    }
    Engine::Get().ShowHeld(behind);
}

LRESULT CALLBACK OnMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR);

void Forget(HWND window) {
    auto it = t_hosts.find(window);
    if (it == t_hosts.end()) return;
    Host host = std::move(it->second);
    t_hosts.erase(it);
    {
        std::lock_guard<std::mutex> lock(g_windowsLock);
        for (const auto& [id, glass] : host.glasses) g_windows.erase(id);
    }
    RemoveWindowSubclass(window, OnMessage, kHookId);
    if (host.cloak) UnhookWinEvent(host.cloak);
    for (const auto& [id, glass] : host.glasses) if (glass.panel) Engine::Get().Destroy(glass.panel);
    if (host.hidden) SetWindowDisplayAffinity(window, host.affinity);
    if (host.behind) {
        SetBackdrop(window, host.backdrop);
        DestroyWindow(host.behind);
    }
}

LRESULT CALLBACK OnMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_NCDESTROY) Forget(window);
    // Commit before the app handles WM_MOVE or repaints, while the previous frame is still held.
    if (message == WM_WINDOWPOSCHANGED) {
        Host* host = Find(window);
        if (host && host->staging) {
            CommitPieces(*host);
            Engine::Get().ShowHeld(host->behind);
        }
    }
    const LRESULT result = DefSubclassProc(window, message, wParam, lParam);  // the app may still change a move
    switch (message) {
        case WM_ENTERSIZEMOVE:
        case WM_EXITSIZEMOVE:
            if (Host* host = Find(window)) host->dragging = message == WM_ENTERSIZEMOVE;
            break;
        case WM_WINDOWPOSCHANGING: MoveAhead(window, *reinterpret_cast<const WINDOWPOS*>(lParam)); break;
        case WM_WINDOWPOSCHANGED:
            Sync(window);
            break;
        case WM_SHOWWINDOW:
        case WM_DPICHANGED:
        case WM_DISPLAYCHANGE: Sync(window); break;
    }
    return result;
}

void CALLBACK OnCloak(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD) {
    if (object == OBJID_WINDOW) Sync(window);
}

// The control at a point on the screen, or the window itself. ChildWindowFromPointEx finds none in a window with a
// color key.
HWND ControlAt(HWND window, POINT at) {
    for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        RECT r;
        if (IsWindowVisible(child) && IsWindowEnabled(child) && !(GetWindowLongPtrW(child, GWL_EXSTYLE) & WS_EX_TRANSPARENT) &&
            GetWindowRect(child, &r) && PtInRect(&r, at)) return ControlAt(child, at);
    }
    return window;
}

// The glass's own window. While it takes clicks, they go on to the app: to the control under the pointer, or to
// the window's frame when the app says that spot is its title bar.
LRESULT CALLBACK OnBehind(HWND behind, UINT message, WPARAM wParam, LPARAM lParam) {
    const HWND app = reinterpret_cast<HWND>(GetWindowLongPtrW(behind, GWLP_USERDATA));
    if (!app) return DefWindowProcW(behind, message, wParam, lParam);
    if (message == WM_MOUSEACTIVATE) {
        if (!(GetWindowLongPtrW(app, GWL_EXSTYLE) & WS_EX_NOACTIVATE)) SetForegroundWindow(app);
        return MA_NOACTIVATE;
    }
    const bool wheel = message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL;
    if (message != WM_SETCURSOR && (message < WM_MOUSEFIRST || message > WM_MOUSELAST)) return DefWindowProcW(behind, message, wParam, lParam);
    POINT at;
    if (message == WM_SETCURSOR) GetCursorPos(&at);
    else at = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    if (message != WM_SETCURSOR && !wheel) ClientToScreen(behind, &at);
    const LRESULT spot = SendMessageW(app, WM_NCHITTEST, 0, MAKELPARAM(at.x, at.y));
    const HWND to = ControlAt(app, at);
    if (message == WM_SETCURSOR) return SendMessageW(to, message, reinterpret_cast<WPARAM>(to), MAKELPARAM(spot, HIWORD(lParam)));
    if (!wheel && spot != HTCLIENT && spot != HTNOWHERE && spot != HTTRANSPARENT && to == app)
        return SendMessageW(app, message - WM_MOUSEMOVE + WM_NCMOUSEMOVE, spot, MAKELPARAM(at.x, at.y));
    if (!wheel) ScreenToClient(to, &at);
    return PostMessageW(to, message, wParam, MAKELPARAM(at.x, at.y));
}

HWND MakeBehind() {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = OnBehind;
    wc.hInstance = instance;
    wc.lpszClassName = kBehindClass;
    RegisterClassExW(&wc);  // fails harmlessly the second time
    const HWND behind = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW |
                                        WS_EX_NOACTIVATE, kBehindClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                        instance, nullptr);
    if (!behind) return nullptr;
    SetLayeredWindowAttributes(behind, 0, 255, LWA_ALPHA);
    const BOOL off = TRUE;
    DwmSetWindowAttribute(behind, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
    return behind;
}

bool Read(const lw_options* from, lw_options* to) {
    lw_defaults(to);
    if (!from) return true;
    if (from->size != sizeof(lw_options)) return Fail("options.size is wrong: fill the options with lw_defaults first");
    for (float n : { from->x, from->y, from->width, from->height, from->corner_radius, from->blur, from->bend, from->saturation })
        if (!std::isfinite(n) || std::abs(n) > 32768) return Fail("an option is not a usable number");
    *to = *from;
    to->corner_radius = std::max(to->corner_radius, 0.0f);
    to->bend = std::clamp(to->bend, 0.0f, 4.0f);
    to->saturation = std::clamp(to->saturation, 0.0f, 4.0f);
    return true;
}

bool MakeHost(HWND window, const lw_options& options) {
    RealPixels pixels;
    Host host;
    if (!options.inside && !(host.behind = MakeBehind())) return Fail("Windows refused the window for the glass");
    if (options.hide_from_capture) {
        // Earlier Windows versions accept 0x11 but silently apply WDA_MONITOR instead.
        if (lw::OsBuildNumber() > 0 && lw::OsBuildNumber() < 19041) {
            if (host.behind) DestroyWindow(host.behind);
            return Fail("hide_from_capture needs Windows 10 2004 (build 19041) or later");
        }
        GetWindowDisplayAffinity(window, &host.affinity);
        if (!SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE) ||
            (host.behind && !SetWindowDisplayAffinity(host.behind, WDA_EXCLUDEFROMCAPTURE))) {
            SetWindowDisplayAffinity(window, host.affinity);
            if (host.behind) DestroyWindow(host.behind);
            return Fail("Windows refused to hide this window from capture");
        }
        host.hidden = true;
    }
    if (!SetWindowSubclass(window, OnMessage, kHookId, 0)) {
        if (host.hidden) SetWindowDisplayAffinity(window, host.affinity);
        if (host.behind) DestroyWindow(host.behind);
        return Fail("Windows refused to watch this window");
    }
    if (host.behind) SetBackdrop(window, DWMSBT_NONE, &host.backdrop);
    host.cloak = SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, OnCloak, GetCurrentProcessId(),
                                 GetCurrentThreadId(), WINEVENT_OUTOFCONTEXT);
    t_hosts.emplace(window, std::move(host));
    return true;
}

// ---- Calls from another thread of the app run on the window's own thread: a hook there answers one message.

struct Errand {
    std::function<int32_t()> run;
    int32_t result = 0;
    std::string error;
};

UINT ErrandMessage() {
    static const UINT message = RegisterWindowMessageW(L"LiquidWindowsErrand");
    return message;
}

LRESULT CALLBACK OnHook(int code, WPARAM wParam, LPARAM lParam) {
    const auto* sent = reinterpret_cast<const CWPSTRUCT*>(lParam);
    if (code == HC_ACTION && sent->message == ErrandMessage() && sent->wParam == GetCurrentProcessId()) {
        const std::unique_ptr<std::shared_ptr<Errand>> errand(reinterpret_cast<std::shared_ptr<Errand>*>(sent->lParam));
        Errand& e = **errand;
        e.result = e.run();
        e.error = t_error;
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

int32_t OnThreadOf(HWND window, std::function<int32_t()> run) {
    const DWORD thread = GetWindowThreadProcessId(window, nullptr);
    if (!thread) return Fail("the window is gone");
    if (thread == GetCurrentThreadId()) return run();
    static std::mutex oneAtATime;  // two hooks on one thread would both answer
    std::unique_lock<std::mutex> lock(oneAtATime, std::defer_lock);
    while (!lock.try_lock()) {  // keep answering messages: the window's thread may be waiting for this one
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        Sleep(1);
    }
    const HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, OnHook, nullptr, thread);
    if (!hook) return Fail("Windows refused to reach the window's thread");
    auto errand = std::make_shared<Errand>();
    errand->run = std::move(run);
    auto* sent = new std::shared_ptr<Errand>(errand);  // the hook deletes it
    DWORD_PTR ignored;
    // Past the timeout the window may still be busy with it, so the errand owns everything it needs.
    const LRESULT answered = SendMessageTimeoutW(window, ErrandMessage(), GetCurrentProcessId(), reinterpret_cast<LPARAM>(sent), SMTO_NORMAL, 5000, &ignored);
    UnhookWindowsHookEx(hook);
    if (!answered) return Fail("the window did not answer");
    t_error = errand->error;
    return errand->result;
}

HWND WindowOf(int32_t id) {
    std::lock_guard<std::mutex> lock(g_windowsLock);
    auto it = g_windows.find(id);
    return it == g_windows.end() ? nullptr : it->second;
}

int32_t Attach(HWND window, const lw_options& options) {
    // The engine's thread runs this code until the process ends, so the DLL must not unload.
    HMODULE self;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&lw_attach), &self);
    Host* host = Find(window);
    if (host && (host->hidden != !!options.hide_from_capture || !host->behind != !!options.inside))
        return Fail("every piece of glass in one window needs the same hide_from_capture and inside");
    if (!host && !MakeHost(window, options)) return 0;
    const int id = g_nextId++;
    Find(window)->glasses[id].options = options;
    {
        std::lock_guard<std::mutex> lock(g_windowsLock);
        g_windows[id] = window;
    }
    if (!Sync(window)) {
        const std::string why = t_error;
        lw_detach(id);
        return Fail(why);
    }
    return id;
}

// Runs `run` with the glass on its window's thread.
int32_t WithGlass(int32_t id, std::function<int32_t(HWND, Host&, Glass&)> run) {
    const HWND window = WindowOf(id);
    if (!window) return Fail("no such glass");
    return OnThreadOf(window, [id, window, run = std::move(run)]() -> int32_t {
        Host* host = Find(window);
        if (!host || !host->glasses.count(id)) return Fail("no such glass");
        return run(window, *host, host->glasses[id]);
    });
}

}  // namespace

int32_t lw_supported(void) {
    return Engine::Get().Start(&t_error) ? 1 : 0;
}

void lw_defaults(lw_options* options) {
    if (options) *options = { sizeof(lw_options), 0, 0, 0, 0, 8, 1.7f, 1, 1.08f, 0, 0 };
}

const char* lw_error(void) {
    return t_error.c_str();
}

int32_t lw_attach(void* handle, const lw_options* from) {
    const HWND window = GetAncestor(static_cast<HWND>(handle), GA_ROOT);  // some kits hand out a child window
    DWORD process = 0;
    if (!window || !GetWindowThreadProcessId(window, &process)) return Fail("not a window");
    if (process != GetCurrentProcessId()) return Fail("the window belongs to another process");
    lw_options options;
    if (!Read(from, &options) || !lw_supported()) return 0;
    return OnThreadOf(window, [window, options] { return Attach(window, options); });
}

int32_t lw_update(int32_t id, const lw_options* from) {
    lw_options options;
    if (!Read(from, &options)) return 0;
    return WithGlass(id, [options](HWND window, Host&, Glass& glass) {
        glass.options = options;
        return Sync(window) ? 1 : 0;
    });
}

int32_t lw_boxes(int32_t id, const lw_box* boxes, int32_t count) {
    if (count < 0 || count > static_cast<int32_t>(lw::kMaxShapes) || (count && !boxes)) return Fail("between 0 and 64 boxes");
    for (int32_t i = 0; i < count; ++i) {
        const lw_box& b = boxes[i];
        for (float n : { b.x, b.y, b.width, b.height, b.corner_radius, b.clip_x, b.clip_y, b.clip_width, b.clip_height, b.dim_bright })
            if (!std::isfinite(n) || std::abs(n) > 32768) return Fail("a box has a number that is not usable");
        if (b.width <= 0 || b.height <= 0 || b.corner_radius < 0 || b.clip_width < 0 || b.clip_height < 0) return Fail("a box has no size");
    }
    return WithGlass(id, [list = std::vector<lw_box>(boxes, boxes + count)](HWND, Host&, Glass& glass) {
        glass.boxes = list;
        if (glass.panel) Reshape(glass, glass.dpi / 96.0f);
        return 1;
    });
}

int32_t lw_state(int32_t id) {
    return WithGlass(id, [](HWND, Host&, Glass& glass) {
        return glass.panel && Engine::Get().Plain(glass.panel) ? LW_PLAIN : LW_LIVE;
    });
}

void lw_detach(int32_t id) {
    WithGlass(id, [id](HWND window, Host& host, Glass& glass) {
        if (glass.panel) Engine::Get().Destroy(glass.panel);
        host.glasses.erase(id);
        {
            std::lock_guard<std::mutex> lock(g_windowsLock);
            g_windows.erase(id);
        }
        if (host.glasses.empty()) Forget(window);
        else Sync(window);
        return 1;
    });
}
