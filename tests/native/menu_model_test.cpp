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
  const auto ordinary = red::MeasureMenuRow(20, 0, false, false);
  const auto long_row = red::MeasureMenuRow(1000, 95, true, false);
  const auto narrow = red::MeasureMenuRow(1000, 95, true, false, 240);
  const auto submenu = red::MeasureMenuRow(190, 0, true, true);
  if (ordinary.total != 180 || ordinary.ellipsized || long_row.total != 420 || !long_row.ellipsized ||
      long_row.shortcut != 95 || narrow.total != 240 || narrow.shortcut != 95 || !narrow.ellipsized ||
      narrow.label >= long_row.label || submenu.total != 290 || submenu.ellipsized) return EXIT_FAILURE;
}
