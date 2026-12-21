#include "follow.h"

#include <commctrl.h>

#include <map>

#include "engine.h"

namespace lw {
namespace {

constexpr UINT_PTR kHookId = 0x6C71776E;  // "lqwn"

std::map<HWND, int>& Watched() {  // the windows' thread only
    static std::map<HWND, int> watched;
    return watched;
}

LRESULT CALLBACK OnWindowMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, OnWindowMessage, kHookId);
        Watched().erase(window);
        return DefSubclassProc(window, message, wParam, lParam);
    }
    if (message != WM_WINDOWPOSCHANGING) return DefSubclassProc(window, message, wParam, lParam);

    // Everyone below gets to adjust the move first (Electron clamps and snaps here); the glass follows
    // whatever position comes out.
    const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
    const auto* pos = reinterpret_cast<const WINDOWPOS*>(lParam);
    RECT now;
    if (pos && !(pos->flags & SWP_NOMOVE) && !IsIconic(window) && GetWindowRect(window, &now)) {
        const bool sameSize = (pos->flags & SWP_NOSIZE) ||
                              (pos->cx == now.right - now.left && pos->cy == now.bottom - now.top);
        const POINT delta{ pos->x - now.left, pos->y - now.top };
        // A resize redraws through setPanelBounds: the glass changes size, not only place.
        if (sameSize && (delta.x || delta.y)) Engine::Get().BeforeMove(window, delta);
    }
    return result;
}

}  // namespace

bool Follow(HWND window) {
    auto& watched = Watched();
    auto found = watched.find(window);
    if (found != watched.end()) {
        ++found->second;
        return true;
    }
    if (!SetWindowSubclass(window, OnWindowMessage, kHookId, 0)) return false;  // another thread's window
    watched.emplace(window, 1);
    return true;
}

void Unfollow(HWND window) {
    auto& watched = Watched();
    auto found = watched.find(window);
    if (found == watched.end() || --found->second > 0) return;
    RemoveWindowSubclass(window, OnWindowMessage, kHookId);
    watched.erase(found);
}

void UnfollowAll() {
    for (const auto& [window, count] : Watched()) RemoveWindowSubclass(window, OnWindowMessage, kHookId);
    Watched().clear();
}

}  // namespace lw
