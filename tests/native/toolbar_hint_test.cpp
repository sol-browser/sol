#include "windows/toolbar_hint.h"
#include <climits>
#include <iostream>

int main() {
  using namespace red;
  int failures = 0;
  const auto check = [&](bool ok, const char* name) {
    if (!ok) { std::cerr << "FAIL: " << name << '\n'; ++failures; }
  };
  ToolbarHintToken token;
  const int first = token.Arm(), second = token.Arm();
  check(!token.Current(first) && token.Current(second), "old hide ignored");
  token.Clear();
  check(!token.Current(0) && !token.Current(second), "native clear before show");
  const int third = token.Arm();
  check(token.Current(third) && !token.Current(first) && !token.Current(second), "A B A");
  check(ValidHintAnchor({754, 0, 46, 31}, 800, 600), "window edge");
  for (auto bad : {HintBox{-1, 0, 1, 1}, {INT_MAX, 0, 1, 1}, {0, 0, 0, 1}, {0, 0, INT_MAX, 1}, {0, 580, 20, 30}})
    check(!ValidHintAnchor(bad, 800, 600), "invalid anchor");
  for (float scale : {1.f, 1.25f, 1.5f}) {
    const auto button = HintLimits(1200, 800, false, scale);
    const auto info = HintLimits(1200, 800, true, scale);
    check(button.width == 240 * scale && button.height == std::lround(66 * scale), "button limits");
    check(info.width == 320 * scale && info.height > button.height, "information wraps");
    const int margin = button.x;
    check(PlaceHint({0, 0, 24, 24}, 1200, 800, margin, 100, 25).x == margin, "left edge");
    check(PlaceHint({1154, 0, 46, 31}, 1200, 800, margin, 100, 25).x == 1100 - margin, "right edge");
    check(PlaceHint({0, 760, 40, 40}, 1200, 800, margin, 100, 25).y == 735 - margin, "flip above");
  }
  return failures ? 1 : 0;
}
