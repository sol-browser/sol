#pragma once
#include <algorithm>
#include <span>

namespace red {
struct MenuRowState {
  bool enabled = true;
  bool separator = false;
};

inline int StepMenuRow(std::span<const MenuRowState> rows, int selected, int direction) {
  const auto count = static_cast<int>(rows.size());
  if (!count) return -1;
  int row = selected >= 0 && selected < count ? selected : direction > 0 ? count - 1 : 0;
  for (int i = 0; i < count; ++i) {
    row = (row + direction + count) % count;
    if (rows[row].enabled && !rows[row].separator) return row;
  }
  return -1;
}

struct MenuRowWidths {
  float total, label, shortcut;
  bool ellipsized;
};

// Preserve the shortcut before giving the remaining width to the ellipsized label.
inline MenuRowWidths MeasureMenuRow(float label, float shortcut, bool icons, bool submenu, float maximum = 420) {
  const float fixed = 38.f + (icons ? 28.f : 0.f) + (submenu ? 34.f : 0.f) + (shortcut ? 28.f : 0.f);
  const float total = std::clamp(fixed + label + shortcut, std::min(180.f, maximum), maximum);
  const float label_area = std::max(0.f, total - fixed - shortcut);
  return {total, label_area, shortcut, label > label_area};
}
// A slider row (the tab menu's volume): values on a track from |left| to |right|, both in DIP.
struct MenuSlider { int minimum = 0, maximum = 100, step = 1; };
constexpr float kMenuSliderThumb = 7;  // Radius: the thumb's centre stays this far inside the track.
inline float MenuSliderX(const MenuSlider& slider, int value, float left, float right) {
  const float share = static_cast<float>(value - slider.minimum) / static_cast<float>(std::max(1, slider.maximum - slider.minimum));
  return left + kMenuSliderThumb + std::clamp(share, 0.f, 1.f) * std::max(0.f, right - left - 2 * kMenuSliderThumb);
}
inline int MenuSliderValue(const MenuSlider& slider, float x, float left, float right) {
  const float share = std::clamp((x - left - kMenuSliderThumb) / std::max(1.f, right - left - 2 * kMenuSliderThumb), 0.f, 1.f);
  const int steps = static_cast<int>(share * static_cast<float>(slider.maximum - slider.minimum) / static_cast<float>(slider.step) + .5f);
  return std::clamp(slider.minimum + steps * slider.step, slider.minimum, slider.maximum);
}
}  // namespace red
