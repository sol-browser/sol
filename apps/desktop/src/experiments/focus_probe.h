#pragma once
#include <windows.h>

namespace red {
// A fixture launched from a background terminal may need to attach briefly to
// the foreground input queue. This does not synthesize keyboard or mouse input.
inline void FocusProbeWindow(HWND window) {
  if (SetForegroundWindow(window)) return;
  const HWND foreground = GetForegroundWindow();
  const auto foreground_thread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
  const auto thread = GetCurrentThreadId();
  if (!foreground_thread || foreground_thread == thread || !AttachThreadInput(thread, foreground_thread, TRUE)) return;
  BringWindowToTop(window);
  SetForegroundWindow(window);
  AttachThreadInput(thread, foreground_thread, FALSE);
}
}  // namespace red
