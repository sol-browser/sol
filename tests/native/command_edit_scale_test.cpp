// The command bar's RichEdit text has the size of the rest of the bar on every display, also
// when the edit's window DPI is stale (command_edit_scale.h). A real Msftedit control in a
// per-monitor-aware v2 process is measured against the placeholder's GDI font at the DPI of the
// display the bar is drawn for.
#include "windows/command_edit_scale.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {
int failures = 0;
void Check(bool condition, const char* what) {
  if (condition) return;
  std::fprintf(stderr, "FAILED: %s\n", what);
  ++failures;
}

constexpr wchar_t kText[] = L"Search or Enter URL… фаыфва";
constexpr int kMeasured = static_cast<int>(std::size(kText)) - 2;  // Up to the last character.

// Width of the text before its last character, as RichEdit lays it out.
int EditWidth(HWND edit) {
  POINTL first{}, last{};
  SendMessageW(edit, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&first), 0);
  SendMessageW(edit, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&last), kMeasured);
  return last.x - first.x;
}

// The same text in the placeholder's font for that display.
int PlaceholderWidth(HWND edit, float dpi) {
  const HDC dc = GetDC(edit);
  const HFONT font = red::CreateCommandTextFont(dpi);
  const HGDIOBJ previous = SelectObject(dc, font);
  SIZE size{};
  GetTextExtentPoint32W(dc, kText, kMeasured, &size);
  SelectObject(dc, previous);
  DeleteObject(font);
  ReleaseDC(edit, dc);
  return size.cx;
}

bool Close(int a, int b) { return std::abs(a - b) <= std::max(3, b / 25); }

struct Display { RECT area; UINT dpi; };
BOOL CALLBACK Collect(HMONITOR monitor, HDC, LPRECT area, LPARAM data) {
  using Get = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
  static const auto get = reinterpret_cast<Get>(GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor"));
  UINT dpi = 96, unused = 0;
  if (get) get(monitor, 0, &dpi, &unused);
  reinterpret_cast<std::vector<Display>*>(data)->push_back({*area, dpi});
  return TRUE;
}
}  // namespace

int main() {
  // The ratio passed to EM_SETZOOM.
  Check(red::CommandEditZoomFor(120.f, 120) == red::CommandEditZoom{}, "same DPI: zoom off");
  Check(red::CommandEditZoomFor(120.f, 96) == red::CommandEditZoom{120, 96}, "125% display, edit stale at 96");
  Check(red::CommandEditZoomFor(96.f, 144) == red::CommandEditZoom{96, 144}, "100% display, edit stale at 144");
  Check(red::CommandEditZoomFor(0.f, 96) == red::CommandEditZoom{}, "no display DPI");
  Check(red::CommandEditZoomFor(96.f, 0) == red::CommandEditZoom{}, "no edit DPI");
  Check(red::kCommandTextTwips == 210, "14 DIP is 10.5 pt");

  // Sol runs per-monitor aware v2 (Chromium sets it at start); the edit is a RichEdit child.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  if (!LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
    std::fprintf(stderr, "FAILED: Msftedit.dll\n");
    return 1;
  }
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 2400, 60, nullptr, nullptr, instance, nullptr);
  const HWND edit = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 2400, 40, window, nullptr, instance, nullptr);
  Check(window && edit, "RichEdit created");
  if (!window || !edit) return 1;
  SendMessageW(edit, EM_SETTEXTMODE, TM_PLAINTEXT | TM_MULTILEVELUNDO, 0);
  CHARFORMATW format{};
  format.cbSize = sizeof(format);
  format.dwMask = CFM_FACE | CFM_SIZE;
  format.yHeight = red::kCommandTextTwips;
  wcscpy_s(format.szFaceName, L"Segoe UI");
  SendMessageW(edit, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
  SetWindowTextW(edit, kText);

  // Unzoomed, RichEdit text follows its window's DPI.
  const UINT own = GetDpiForWindow(edit);
  const int plain = EditWidth(edit);
  std::printf("edit window DPI %u: unzoomed edit %d px, placeholder %d px\n", own, plain, PlaceholderWidth(edit, static_cast<float>(own)));
  Check(Close(plain, PlaceholderWidth(edit, static_cast<float>(own))), "unzoomed text is sized by the edit's window DPI");
  // The bar drawn for displays at 100%, 125%, 150% and 200% while the edit's DPI stays: the
  // stale case. Text and placeholder agree, and applying the same zoom again changes nothing.
  for (const float dpi : {96.f, 120.f, 144.f, 192.f}) {
    red::ApplyCommandEditZoom(edit, dpi);
    const int typed = EditWidth(edit), placeholder = PlaceholderWidth(edit, dpi);
    red::ApplyCommandEditZoom(edit, dpi);
    std::printf("bar at %.0f DPI: edit %d px, placeholder %d px\n", dpi, typed, placeholder);
    Check(Close(typed, placeholder), "zoomed text matches the placeholder for the bar's display");
    Check(EditWidth(edit) == typed, "a repeated zoom keeps the layout");
  }
  red::ApplyCommandEditZoom(edit, static_cast<float>(own));
  Check(EditWidth(edit) == plain, "zoom off again at the edit's own DPI");

  // On this machine, a display with another scale: RichEdit follows the move itself, so the zoom
  // for that display is off and the text is neither unscaled nor scaled twice.
  std::vector<Display> displays;
  EnumDisplayMonitors(nullptr, nullptr, Collect, reinterpret_cast<LPARAM>(&displays));
  bool moved = false;
  for (const auto& display : displays) {
    if (display.dpi == own) continue;
    SetWindowPos(window, nullptr, display.area.left + 10, display.area.top + 10, 1200, 60, SWP_NOZORDER | SWP_NOACTIVATE);
    const UINT now = GetDpiForWindow(edit);
    const auto zoom = red::ApplyCommandEditZoom(edit, static_cast<float>(display.dpi));
    const int typed = EditWidth(edit), placeholder = PlaceholderWidth(edit, static_cast<float>(display.dpi));
    std::printf("moved to a %u DPI display (edit DPI %u): edit %d px, placeholder %d px\n", display.dpi, now, typed, placeholder);
    Check(now == display.dpi, "the moved edit takes the display's DPI");
    Check(zoom == red::CommandEditZoom{}, "no zoom once the edit's DPI is right");
    Check(Close(typed, placeholder), "on another display the text matches the placeholder");
    moved = true;
    break;
  }
  if (!moved) std::printf("not tested here: no display with another scale\n");

  DestroyWindow(window);
  if (failures) return 1;
  std::printf("command_edit_scale: all checks passed\n");
  return 0;
}
