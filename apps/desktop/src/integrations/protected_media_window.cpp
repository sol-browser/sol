#include "integrations/protected_media_window.h"

#include <commctrl.h>
#include <utility>

namespace red::protected_media_detail {
namespace {
constexpr wchar_t kClass[] = L"SolProtectedMediaHost";
constexpr UINT kSync = WM_APP + 1;
}

PlayerWindow::~PlayerWindow() {
  const auto key = reinterpret_cast<UINT_PTR>(this);
  if (parent_) RemoveWindowSubclass(parent_, Observe, key);
  if (root_) RemoveWindowSubclass(root_, Observe, key);
  if (window_) DestroyWindow(window_);
}

bool PlayerWindow::Create(HWND parent, std::function<void()> changed) {
  static const ATOM registered = [] {
    WNDCLASSW wc{};
    wc.lpfnWndProc = Message;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    return RegisterClassW(&wc);
  }();
  if (!registered || !IsWindow(parent)) return false;
  parent_ = parent;
  root_ = GetAncestor(parent, GA_ROOT);
  changed_ = std::move(changed);
  RECT bounds{};
  if (!root_ || !GetClientRect(parent, &bounds)) return false;
  window_ = CreateWindowExW(0, kClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
      0, 0, bounds.right, bounds.bottom, parent, nullptr, GetModuleHandleW(nullptr), this);
  const auto key = reinterpret_cast<UINT_PTR>(this);
  return window_ && SetWindowSubclass(parent_, Observe, key, 0) &&
      (root_ == parent_ || SetWindowSubclass(root_, Observe, key, 0));
}

void PlayerWindow::Schedule() {
  if (window_ && !scheduled_) scheduled_ = !!PostMessageW(window_, kSync, 0, 0);
}

LRESULT CALLBACK PlayerWindow::Observe(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR key, DWORD_PTR) {
  auto* self = reinterpret_cast<PlayerWindow*>(key);
  if (msg == WM_NCDESTROY) {
    RemoveWindowSubclass(hwnd, Observe, key);
    if (hwnd == self->parent_) self->parent_ = nullptr;
    if (hwnd == self->root_) self->root_ = nullptr;
  } else if (msg == WM_WINDOWPOSCHANGED || msg == WM_SHOWWINDOW || msg == WM_DPICHANGED ||
             msg == WM_SIZE || msg == WM_MOVE || (msg == WM_PARENTNOTIFY && hwnd == self->parent_)) {
    // Defer COM calls until after the window procedure. Coalesce layout bursts.
    self->Schedule();
  }
  return DefSubclassProc(hwnd, msg, w, l);
}

LRESULT CALLBACK PlayerWindow::Message(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
  if (msg == WM_NCCREATE)
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
  auto* self = reinterpret_cast<PlayerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self && msg == WM_NCDESTROY) {
    self->window_ = nullptr;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
  } else if (self && msg == kSync) {
    self->scheduled_ = false;
    const auto changed = self->changed_;
    if (changed) changed();
    return 0;
  }
  return DefWindowProcW(hwnd, msg, w, l);
}

bool PlayerWindow::Layout(RECT& bounds, bool& visible, bool& moved) {
  if (!parent_ || !root_ || !window_ || GetParent(window_) != parent_ || !GetClientRect(parent_, &bounds)) return false;
  visible = IsWindowVisible(parent_) && !IsIconic(root_) && bounds.right > 0 && bounds.bottom > 0;
  if (!visible) return true;
  RECT current{};
  if (!GetClientRect(window_, &current)) return false;
  if (!EqualRect(&current, &bounds) || GetWindow(parent_, GW_CHILD) != window_) {
    if (!SetWindowPos(window_, HWND_TOP, 0, 0, bounds.right, bounds.bottom, SWP_NOACTIVATE)) return false;
  }
  POINT origin{};
  if (ClientToScreen(window_, &origin)) {
    moved = origin.x != origin_.x || origin.y != origin_.y;
    origin_ = origin;
  }
  return true;
}
}  // namespace red::protected_media_detail
