#include "windows/menu_model.h"
#include <array>
#include <cstdlib>

int main() {
  using red::MenuRowState;
  const std::array rows{MenuRowState{false, false}, MenuRowState{true, false},
                        MenuRowState{true, true}, MenuRowState{true, false}, MenuRowState{false, false}};
  if (red::StepMenuRow(rows, -1, 1) != 1 || red::StepMenuRow(rows, -1, -1) != 3 ||
      red::StepMenuRow(rows, 1, 1) != 3 || red::StepMenuRow(rows, 3, 1) != 1 ||
      red::StepMenuRow(rows, 3, -1) != 1 || red::StepMenuRow(rows, 1, -1) != 3 ||
      red::StepMenuRow(std::span(rows).first(1), -1, 1) != -1 || red::StepMenuRow({}, -1, -1) != -1)
    return EXIT_FAILURE;
  // The volume row: both ends, the middle notch, snapping to steps and clamping outside the track.
  const red::MenuSlider volume{0, 200, 5};
  const float middle = red::MenuSliderX(volume, 100, 43, 205);
  if (red::MenuSliderValue(volume, -20, 43, 205) != 0 || red::MenuSliderValue(volume, 900, 43, 205) != 200 || middle != 124.f ||
      red::MenuSliderValue(volume, middle, 43, 205) != 100 || red::MenuSliderValue(volume, middle + 3, 43, 205) != 105 ||
      red::MenuSliderValue(volume, red::MenuSliderX(volume, 35, 43, 205), 43, 205) != 35)
    return 5;
  const auto ordinary = red::MeasureMenuRow(20, 0, false, false);
  const auto long_row = red::MeasureMenuRow(1000, 95, true, false);
  const auto narrow = red::MeasureMenuRow(1000, 95, true, false, 240);
  const auto submenu = red::MeasureMenuRow(190, 0, true, true);
  if (ordinary.total != 180 || ordinary.ellipsized || long_row.total != 420 || !long_row.ellipsized ||
      long_row.shortcut != 95 || narrow.total != 240 || narrow.shortcut != 95 || !narrow.ellipsized ||
      narrow.label >= long_row.label || submenu.total != 290 || submenu.ellipsized) return EXIT_FAILURE;
}
