// Watches each window that holds glass for moves Windows is about to make, so the engine can draw the glass
// for the new place first. Call on the window's own thread (JavaScript's, for an Electron window).
#pragma once
#include <windows.h>

namespace lw {

// Counted per window: the hook goes when the last panel of that window lets go, or with the window.
bool Follow(HWND window);
void Unfollow(HWND window);
void UnfollowAll();

}  // namespace lw
