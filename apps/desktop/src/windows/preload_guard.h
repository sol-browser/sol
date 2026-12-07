#pragma once
#include <windows.h>
#include <functional>

namespace red {
// Keeps a hover-loaded page's window from being shown while |held| says it is still a preload.
// Chrome shows a new child window by itself, and a relayout can move a shown one over the page
// on screen: one frame of another tab (user reports 2026-11-16 and 2026-12-07). While held,
// every move or show of the window lands outside the parent's clip (the show itself stays: a
// stripped show leaves Chromium rendering a page it believes visible; the caller's polling hides
// it for real). The first window change after |held| turns false removes the hook. Same thread as the window only;
// false when the hook could not be set (the caller's polling then remains the only guard).
bool KeepPreloadWindowHidden(HWND window, std::function<bool()> held);
}  // namespace red
