#include "windows/preload_guard.h"
#include <commctrl.h>

namespace red {
namespace {
constexpr UINT_PTR kGuardId = 0x50524C44;  // 'PRLD'
LRESULT CALLBACK Guard(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR data) {
  auto* held = reinterpret_cast<std::function<bool()>*>(data);
  if (message == WM_NCDESTROY) {
    RemoveWindowSubclass(window, Guard, kGuardId);
    delete held;
  } else if (message == WM_WINDOWPOSCHANGING && lparam) {
    if ((*held)()) {
      // The show itself goes through: Chromium marks the page visible from its own call and
      // learns it is hidden only from a real hide (the caller's polling). Stripping the show
      // left a page Chromium rendered as visible. It goes outside the parent's clip instead.
      auto* pos = reinterpret_cast<WINDOWPOS*>(lparam);
      if (!(pos->flags & SWP_NOMOVE) || (pos->flags & SWP_SHOWWINDOW)) {
        RECT rect{};
        GetWindowRect(window, &rect);
        const int width = (pos->flags & SWP_NOSIZE) ? rect.right - rect.left : pos->cx;
        const int height = (pos->flags & SWP_NOSIZE) ? rect.bottom - rect.top : pos->cy;
        pos->x = -width - 32;
        pos->y = -height - 32;
        pos->flags &= ~SWP_NOMOVE;
      }
    } else {
      // Opened (or unloaded): the hook is done. Removing it here is allowed; this message
      // still reaches the window below.
      RemoveWindowSubclass(window, Guard, kGuardId);
      delete held;
    }
  }
  return DefSubclassProc(window, message, wparam, lparam);
}
}  // namespace

bool KeepPreloadWindowHidden(HWND window, std::function<bool()> held) {
  if (!window || !held) return false;
  // Held again (a preload that expired and was kept): the old condition is replaced.
  if (DWORD_PTR old = 0; GetWindowSubclass(window, Guard, kGuardId, &old)) delete reinterpret_cast<std::function<bool()>*>(old);
  auto* data = new std::function<bool()>(std::move(held));
  if (SetWindowSubclass(window, Guard, kGuardId, reinterpret_cast<DWORD_PTR>(data))) return true;
  delete data;
  return false;
}
}  // namespace red
