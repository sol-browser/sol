#pragma once
#include <algorithm>
#include <cmath>
#include <limits>

namespace red {
// A native clear also cancels a pending hover that hasn't painted yet.
class ToolbarHintToken {
 public:
  int Arm() {
    if (serial_ == std::numeric_limits<int>::max()) serial_ = 0;
    active_ = ++serial_;
    return active_;
  }
  bool Current(int token) const { return token > 0 && token == active_; }
  void Clear() { active_ = 0; }
 private:
  int serial_ = 0, active_ = 0;
};

struct HintBox { int x, y, width, height; };
inline bool ValidHintAnchor(HintBox box, int width, int height) {
  return box.x >= 0 && box.y >= 0 && box.width > 0 && box.width <= 1024 &&
         box.height > 0 && box.height <= 80 && box.x <= width - box.width && box.y <= height - box.height;
}
// Client pixels. Margins and the text limits are specified in DIPs.
inline HintBox HintLimits(int width, int height, bool information, float scale) {
  const int margin = std::lround(6 * scale);
  const int available = height - 2 * margin;
  return {margin, margin, std::min<int>(width - 2 * margin, std::lround((information ? 320 : 240) * scale)),
          information ? available : std::min<int>(available, std::lround(66 * scale))};
}
inline HintBox PlaceHint(HintBox anchor, int width, int height, int margin, int w, int h) {
  if (w <= 0 || h <= 0 || w > width - 2 * margin || h > height - 2 * margin) return {};
  const int x = std::clamp(anchor.x + (anchor.width - w) / 2, margin, width - margin - w);
  int y = anchor.y + anchor.height + margin;
  if (y + h > height - margin) y = anchor.y - margin - h;
  return y >= margin ? HintBox{x, y, w, h} : HintBox{};
}
}  // namespace red
