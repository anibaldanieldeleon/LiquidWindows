// The C interface (include/liquidwindows.h): glass for any window, kept in place without help from the app.
//
// DirectComposition can only draw above what a window paints itself, so glass put in a WPF, Qt or Tk window
// would cover its UI. The glass gets a window of its own instead, kept right behind the app's. `inside` skips
// that for apps drawn in a child window, as Electron's are.
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "engine.h"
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
    HWND behind = nullptr;  // null when the glass is inside the window
    HWINEVENTHOOK cloak = nullptr;
    DWORD affinity = WDA_NONE;  // the app's own capture setting, put back at the end
    DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_AUTO;  // and its own Mica or Acrylic
    bool hidden = false;
    bool moves = true;  // moves can be drawn ahead of time
    bool dragging = false;
    std::map<int, Glass> glasses;
};

// A window's state is touched on its own thread only.
thread_local std::map<HWND, Host> t_hosts;
thread_local std::string t_error;
std::atomic<int> g_nextId{ 1 };

int Fail(std::string why) {
    t_error = std::move(why);
    return 0;
}

// Real screen pixels, whatever DPI mode the app runs in: the engine reads and draws in those.
struct RealPixels {
    DPI_AWARENESS_CONTEXT before = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~RealPixels() { if (before) SetThreadDpiAwarenessContext(before); }
};

Host* Find(HWND window) {
    auto it = t_hosts.find(window);
    return it == t_hosts.end() ? nullptr : &it->second;
}

bool Visible(HWND window) {
    DWORD cloaked = 0;  // on another virtual desktop, for one
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return IsWindowVisible(window) && !IsIconic(window) && !cloaked;
}

bool FillsScreen(HWND window, const RECT& client) {
    MONITORINFO monitor{ sizeof(monitor) };
    return IsZoomed(window) || (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) &&
                                EqualRect(&client, &monitor.rcMonitor));
}

// Right behind the window, over its client area. Windows makes it topmost, or not, to match.
void PlaceBehind(HWND window, HWND behind, const RECT& at, bool visible) {
    const UINT flags = SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (!visible) {
        if (IsWindowVisible(behind)) SetWindowPos(behind, nullptr, 0, 0, 0, 0, flags | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_HIDEWINDOW);
        return;
    }
    SetWindowPos(behind, window, at.left, at.top, at.right - at.left, at.bottom - at.top, flags | SWP_SHOWWINDOW);
}

bool SameLook(const lw::Look& a, const lw::Look& b) {
    return a.radiusPx == b.radiusPx && a.blurPx == b.blurPx && a.strength == b.strength && a.saturation == b.saturation;
}

// Mica or Acrylic in the app's own window would cover glass behind it. Checked again at every change, because
// tools like Mica For Everyone put it on any window, some time after it opens.
DWM_SYSTEMBACKDROP_TYPE Backdrop(HWND window, DWM_SYSTEMBACKDROP_TYPE wanted) {
    DWM_SYSTEMBACKDROP_TYPE now = DWMSBT_AUTO;
    DwmGetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &now, sizeof(now));
    if (now != wanted) DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &wanted, sizeof(wanted));
    return now;
}

// The boxes in the panel's own pixels.
void Reshape(const Glass& glass, float scale) {
    std::vector<lw::Shape> shapes;
    for (const lw_box& b : glass.boxes) {
        shapes.push_back({ b.x * scale, b.y * scale, b.width * scale, b.height * scale, b.corner_radius * scale, b.clip_x * scale,
                           b.clip_y * scale, (b.clip_x + b.clip_width) * scale, (b.clip_y + b.clip_height) * scale, std::clamp(b.dim_bright, 0.0f, 1.0f) });
    }
    Engine::Get().Reshape(glass.panel, std::move(shapes));
}

// Makes every piece of glass match the window as it is now. Safe to call at any time.
bool Sync(HWND window) {
    Host* host = Find(window);
    if (!host) return false;
    RealPixels pixels;
    RECT client;
    if (!GetClientRect(window, &client)) return false;
    MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&client), 2);
    const bool visible = Visible(window) && !IsRectEmpty(&client);
    if (host->behind) {
        Backdrop(window, DWMSBT_NONE);
        PlaceBehind(window, host->behind, client, visible);
    }

    const UINT dpi = GetDpiForWindow(host->behind ? host->behind : window);
    const float scale = dpi / 96.0f;
    bool ok = true;
    for (auto& [id, glass] : host->glasses) {
        const lw_options& o = glass.options;
        const auto px = [scale](float dips) { return static_cast<LONG>(std::lround(dips * scale)); };
        RECT at{ client.left + px(o.x), client.top + px(o.y), client.right, client.bottom };
        if (o.width > 0) at.right = at.left + px(o.width);
        if (o.height > 0) at.bottom = at.top + px(o.height);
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
    return ok;
}

// The window is about to move without changing size: draw the glass for the new place, then take it there.
//
// Windows can show a frame in which only one of two windows has moved. Measured with plain windows at 60 Hz:
// 54 of 810 frames when they moved at a random moment, 0 of 540 right after a refresh. So a drag waits for the
// refresh. Other moves do not: an app that animates its own window would drop to half speed.
void MoveAhead(HWND window, const WINDOWPOS& to) {
    Host* host = Find(window);
    RECT now;
    if (!host || !host->moves || (to.flags & SWP_NOMOVE) || !Visible(window) || !GetWindowRect(window, &now)) return;
    const POINT by{ to.x - now.left, to.y - now.top };
    const bool sameSize = (to.flags & SWP_NOSIZE) || (to.cx == now.right - now.left && to.cy == now.bottom - now.top);
    if (!sameSize || (!by.x && !by.y)) return;
    const HWND behind = host->behind;
    for (auto& [id, glass] : host->glasses) OffsetRect(&glass.bounds, by.x, by.y);
    Engine::Get().BeforeMove(behind ? behind : window, by, behind && host->dragging);
    if (!behind) return;
    if (host->dragging) DwmFlush();
    RECT at;
    GetWindowRect(behind, &at);
    SetWindowPos(behind, nullptr, at.left + by.x, at.top + by.y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    Engine::Get().ShowHeld(behind);
}

LRESULT CALLBACK OnMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR);

void Forget(HWND window) {
    auto it = t_hosts.find(window);
    if (it == t_hosts.end()) return;
    Host host = std::move(it->second);
    t_hosts.erase(it);
    RemoveWindowSubclass(window, OnMessage, kHookId);
    if (host.cloak) UnhookWinEvent(host.cloak);
    for (const auto& [id, glass] : host.glasses) if (glass.panel) Engine::Get().Destroy(glass.panel);
    if (host.hidden) SetWindowDisplayAffinity(window, host.affinity);
    if (host.behind) {
        Backdrop(window, host.backdrop);
        DestroyWindow(host.behind);
    }
}

LRESULT CALLBACK OnMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_NCDESTROY) Forget(window);
    const LRESULT result = DefSubclassProc(window, message, wParam, lParam);  // the app may still change a move
    switch (message) {
        case WM_ENTERSIZEMOVE:
        case WM_EXITSIZEMOVE:
            if (Host* host = Find(window)) host->dragging = message == WM_ENTERSIZEMOVE;
            break;
        case WM_WINDOWPOSCHANGING: MoveAhead(window, *reinterpret_cast<const WINDOWPOS*>(lParam)); break;
        case WM_WINDOWPOSCHANGED:
        case WM_SHOWWINDOW:
        case WM_DPICHANGED:
        case WM_DISPLAYCHANGE: Sync(window); break;
    }
    return result;
}

void CALLBACK OnCloak(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD) {
    if (object == OBJID_WINDOW) Sync(window);
}

HWND MakeBehind() {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = kBehindClass;
    RegisterClassExW(&wc);  // fails harmlessly the second time
    // Layered and transparent: clicks fall through it, and it never shows up in Alt+Tab.
    const HWND behind = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW |
                                        WS_EX_NOACTIVATE, kBehindClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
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
    if (host.behind) host.backdrop = Backdrop(window, DWMSBT_NONE);
    // shortcut: an app that is not per-monitor DPI aware gets moves in scaled pixels, so its glass follows a
    // frame late instead of being drawn ahead. Convert the points if someone needs it.
    host.moves = GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(window)) == DPI_AWARENESS_PER_MONITOR_AWARE;
    host.cloak = SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, OnCloak, GetCurrentProcessId(),
                                 GetCurrentThreadId(), WINEVENT_OUTOFCONTEXT);
    t_hosts.emplace(window, std::move(host));
    return true;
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
    const DWORD thread = window ? GetWindowThreadProcessId(window, &process) : 0;
    if (!thread) return Fail("not a window");
    if (process != GetCurrentProcessId()) return Fail("the window belongs to another process");
    if (thread != GetCurrentThreadId()) return Fail("call this on the thread that made the window");
    lw_options options;
    if (!Read(from, &options) || !lw_supported()) return 0;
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
    if (!Sync(window)) {
        const std::string why = t_error;
        lw_detach(id);
        return Fail(why);
    }
    return id;
}

int32_t lw_update(int32_t id, const lw_options* from) {
    lw_options options;
    if (!Read(from, &options)) return 0;
    for (auto& [window, host] : t_hosts) {
        auto it = host.glasses.find(id);
        if (it == host.glasses.end()) continue;
        it->second.options = options;
        return Sync(window) ? 1 : 0;
    }
    return Fail("no such glass on this thread");
}

int32_t lw_boxes(int32_t id, const lw_box* boxes, int32_t count) {
    if (count < 0 || count > static_cast<int32_t>(lw::kMaxShapes) || (count && !boxes)) return Fail("between 0 and 64 boxes");
    for (int32_t i = 0; i < count; ++i) {
        const lw_box& b = boxes[i];
        for (float n : { b.x, b.y, b.width, b.height, b.corner_radius, b.clip_x, b.clip_y, b.clip_width, b.clip_height, b.dim_bright })
            if (!std::isfinite(n) || std::abs(n) > 32768) return Fail("a box has a number that is not usable");
        if (b.width <= 0 || b.height <= 0 || b.corner_radius < 0 || b.clip_width < 0 || b.clip_height < 0) return Fail("a box has no size");
    }
    for (auto& [window, host] : t_hosts) {
        auto it = host.glasses.find(id);
        if (it == host.glasses.end()) continue;
        it->second.boxes.assign(boxes, boxes + count);
        if (it->second.panel) Reshape(it->second, it->second.dpi / 96.0f);
        return 1;
    }
    return Fail("no such glass on this thread");
}

void lw_detach(int32_t id) {
    for (auto& [window, host] : t_hosts) {
        auto it = host.glasses.find(id);
        if (it == host.glasses.end()) continue;
        if (it->second.panel) Engine::Get().Destroy(it->second.panel);
        host.glasses.erase(it);
        if (host.glasses.empty()) Forget(window);
        return;
    }
}
