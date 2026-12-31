#include "windows/page_corners.h"
#include <cmath>
#include <iostream>

// A hidden composition target exercises the real layout and paint path without
// needing the foreground. The toolbar smoke test checks final screen pixels.
int main() {
  HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1200, 800, nullptr, nullptr, nullptr, nullptr);
  red::PageCorners corners;
  const RECT panes[] = {{264, 31, 650, 792}, {658, 31, 1192, 792}};
  if (!window || !corners.ShowFrames(window, panes, 8)) {
    std::cerr << "DirectComposition unavailable\n";
    return 77;
  }
  const auto focus = GetFocus();
  const std::wstring privacy = L"Приватне вікно. Після закриття історія, файли cookie й дані сайтів із цього вікна "
      L"видаляються. Сайти й ваша мережа все одно можуть бачити вашу активність. Завантажені файли залишаються.";
  for (float scale : {1.f, 1.25f, 1.5f}) {
    for (bool dark : {false, true}) {
      for (const auto& label : {std::wstring(L"Copy Link"), std::wstring(400, L'W'), privacy}) {
        const bool info = label == privacy;
        RECT bounds{};
        const bool shown = corners.ShowToolbarHint(window, {642, 3, 666, 27}, scale, label, info, {}, dark, bounds);
        const auto width = bounds.right - bounds.left;
        const auto height = bounds.bottom - bounds.top;
        if (!shown || !corners.visible() || bounds.left >= 650 || bounds.right <= 658 ||
            width > (info ? 320 : 240) * scale || height < 24 * scale ||
            (info ? height < 54 * scale : height > std::lround(66 * scale)) || GetFocus() != focus) {
          std::cerr << "Draw failed for length " << label.size() << " scale " << scale
                    << " dark " << dark << " size " << width << 'x' << height << '\n';
          return 1;
        }
        corners.HideToolbarHint();
      }
    }
  }
  DestroyWindow(window);
}
