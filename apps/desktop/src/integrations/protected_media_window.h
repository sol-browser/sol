#pragma once

#include <windows.h>
#include <functional>

namespace red::protected_media_detail {
// The only child we position, raise and clip. The runtime owns everything below it.
class PlayerWindow {
 public:
  PlayerWindow() = default;
  PlayerWindow(const PlayerWindow&) = delete;
  PlayerWindow& operator=(const PlayerWindow&) = delete;
  ~PlayerWindow();

  bool Create(HWND parent, std::function<void()> changed);
  HWND Handle() const { return window_; }
  void Schedule();
  bool Layout(RECT& bounds, bool& visible, bool& moved);

 private:
  static LRESULT CALLBACK Message(HWND, UINT, WPARAM, LPARAM);
  static LRESULT CALLBACK Observe(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
  HWND parent_ = nullptr, root_ = nullptr, window_ = nullptr;
  POINT origin_{};
  bool scheduled_ = false;
  std::function<void()> changed_;
};
}  // namespace red::protected_media_detail
