#pragma once
// One text size for the command bar's RichEdit and the rest of the bar on every display.
//
// The bar draws its card, icons and placeholder for the DPI of the display it opens on (from
// CefDisplay). Msftedit lays its text out by its own window's DPI (GetDpiForWindow), which it
// follows when the window moves between displays. That window DPI can be stale: the bar window
// is created once and stays hidden between uses, and a hidden window does not learn of a change
// of Windows display scaling. In the running Sol after a scale change from 100% to 125%, the
// hidden bar and its RichEdit on the 125% display still reported 96 DPI, so typed text was 14 px
// in a card drawn at 125%, and the RichEdit's repaint of that smaller line left the lower edge of
// the 17.5 px placeholder showing under it (2026-12-15). EM_SETZOOM with the display's DPI over
// the edit's window DPI brings the text back to the bar's size; with matching DPIs zoom is off.
#include <windows.h>
#include <richedit.h>
#include <cmath>

namespace red {

// command-bar.css: 14px input text; the RichEdit default format is 14 DIP in twips.
constexpr int kCommandTextDip = 14;
constexpr LONG kCommandTextTwips = kCommandTextDip * 1440 / 96;

// EM_SETZOOM arguments; 0/0 turns zoom off (1:1).
struct CommandEditZoom {
  WPARAM numerator = 0;
  LPARAM denominator = 0;
  bool operator==(const CommandEditZoom&) const = default;
};

inline CommandEditZoom CommandEditZoomFor(float display_dpi, UINT edit_dpi) {
  const long target = std::lround(display_dpi), own = static_cast<long>(edit_dpi);
  if (own <= 0 || target <= 0 || target == own) return {};
  // RichEdit accepts 1/64 < ratio <= 64.
  if (target * 64 <= own || target > 64L * own) return {};
  return {static_cast<WPARAM>(target), static_cast<LPARAM>(own)};
}

// Sets the zoom for the display the bar is on; leaves an already matching zoom alone, since
// EM_SETZOOM lays the text out again. Returns the zoom in effect.
inline CommandEditZoom ApplyCommandEditZoom(HWND edit, float display_dpi) {
  const auto wanted = CommandEditZoomFor(display_dpi, GetDpiForWindow(edit));
  int numerator = 0, denominator = 0;
  SendMessageW(edit, EM_GETZOOM, reinterpret_cast<WPARAM>(&numerator), reinterpret_cast<LPARAM>(&denominator));
  // EM_GETZOOM reports 0/0 when zoom is off; compare the ratios.
  const bool off = numerator <= 0 || denominator <= 0 || numerator == denominator;
  const bool same = wanted == CommandEditZoom{} ? off :
      !off && static_cast<long long>(numerator) * static_cast<long long>(wanted.denominator) ==
              static_cast<long long>(denominator) * static_cast<long long>(wanted.numerator);
  if (!same) SendMessageW(edit, EM_SETZOOM, wanted.numerator, wanted.denominator);
  return wanted;
}

// The placeholder's font: the input text size on the bar's display, in device pixels.
inline HFONT CreateCommandTextFont(float display_dpi) {
  return CreateFontW(-MulDiv(kCommandTextDip, static_cast<int>(std::lround(display_dpi)), 96), 0, 0, 0, FW_NORMAL,
      FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
      L"Segoe UI");
}

}  // namespace red
