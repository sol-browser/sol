#include "windows/top_bar_reveal.h"

#include <algorithm>
#include <cmath>

#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "windows/embedded_content.h"
#include "windows/pointer.h"
#include "windows/workspace_layout.h"
#include "workspace/controller.h"

namespace red {
namespace {
constexpr int kFastPoll = 15, kIdlePoll = 60, kBlockedPoll = 150;
constexpr int kNear = 64;          // DIP below the top edge that polls fast.
constexpr int kHideAfterMs = 360;  // Away from the bar and the edge this long, it closes.
// Open, an overshoot past the window's top or right edge (onto another monitor or the desktop)
// keeps it open, as SidebarPeek's left-edge allowance does (DIP; 50 by the user's choice, 2026-12-04).
constexpr int kOvershoot = 50;
constexpr double kOpenMs = 180, kCloseMs = 150;

// The band is shown at |point| when it is inside it and the window there is Sol's (not another
// app covering it).
bool OnBand(POINT point, const RECT& band, HWND root) {
  return PtInRect(&band, point) && GetAncestor(WindowFromPoint(point), GA_ROOT) == root;
}
// The straight path |from| → |to| passes through the band: a quick flick crosses the 8 DIP
// band between two polls (it is checked where the path crosses the band's middle line).
bool Crosses(POINT from, POINT to, const RECT& band, HWND root) {
  if (OnBand(from, band, root) || OnBand(to, band, root)) return true;
  const LONG y = band.top + (band.bottom - band.top) / 2;
  if (from.y == to.y || (from.y - y) * (to.y - y) > 0) return false;
  const double fraction = static_cast<double>(y - from.y) / (to.y - from.y);
  return OnBand(POINT{static_cast<LONG>(std::lround(from.x + fraction * (to.x - from.x))), y}, band, root);
}
// The pointer crossed the band since the last poll |since| (GetTickCount), from its path or,
// for a hit-and-return between two polls, from Windows' mouse history (display points, signed
// coordinates normalised as Microsoft documents). The same approach as SidebarPeek's left edge.
bool CrossedSince(POINT previous, POINT cursor, const RECT& band, HWND root, DWORD since, DWORD now) {
  if (Crosses(previous, cursor, band, root)) return true;
  const int left = GetSystemMetrics(SM_XVIRTUALSCREEN), top = GetSystemMetrics(SM_YVIRTUALSCREEN);
  if (left < -32768 || top < -32768 || left + GetSystemMetrics(SM_CXVIRTUALSCREEN) > 32768 ||
      top + GetSystemMetrics(SM_CYVIRTUALSCREEN) > 32768) return false;
  MOUSEMOVEPOINT input{cursor.x & 0xffff, cursor.y & 0xffff, 0, 0}, history[64]{};
  const int count = GetMouseMovePointsEx(sizeof(input), &input, history, 64, GMMP_USE_DISPLAY_POINTS);
  POINT newer = cursor;
  const LONG window = static_cast<LONG>(std::min<DWORD>(now - since + 15, 150));
  for (int i = 0; i < count; ++i) {
    const LONG age = static_cast<LONG>(now - history[i].time);
    if (age > window) break;
    if (age < -15) continue;
    const POINT older{history[i].x > 32767 ? history[i].x - 65536 : history[i].x,
                      history[i].y > 32767 ? history[i].y - 65536 : history[i].y};
    if (Crosses(older, newer, band, root)) return true;
    newer = older;
  }
  return false;
}

double Now() {
  LARGE_INTEGER counter, frequency; QueryPerformanceCounter(&counter); QueryPerformanceFrequency(&frequency);
  return counter.QuadPart * 1000.0 / frequency.QuadPart;
}
}  // namespace

void TopBarReveal::SetEnabled(bool enabled) {
  if (shutdown_ || enabled == enabled_) return;
  enabled_ = enabled; away_ms_ = 0; probe_hold_ = false;
  if (enabled) { Watch(++watch_); return; }
  ++watch_; ++motion_; from_ = target_ = 0;
  Apply(0, true);
}

void TopBarReveal::Shutdown() {
  shutdown_ = true; enabled_ = false; ++watch_; ++motion_;
  if (const auto s = state_.lock()) s->top_reveal = 0;
}

bool TopBarReveal::Blocked(const std::shared_ptr<State>& s) const {
  return !s || !s->window || !s->workspace || !s->window->IsVisible() || s->window->IsMinimized() || s->window->IsFullscreen() ||
      (s->embedded && (s->embedded->IsPageFullscreen() || s->embedded->IsBrowserFullscreen())) || s->workspace->WindowClosing();
}

void TopBarReveal::Watch(unsigned generation) {
  const auto s = state_.lock();
  if (generation != watch_ || !enabled_ || shutdown_ || !s) return;
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<TopBarReveal> weak, unsigned generation) {
    if (auto self = weak.lock()) self->Watch(generation);
  }, weak_from_this(), generation), poll_ms_);
  if (Blocked(s)) {
    poll_ms_ = kBlockedPoll; away_ms_ = 0; sample_valid_ = false;
    // No motion in fullscreen or while minimized: the page goes straight back up.
    if ((target_ > 0 || s->top_reveal) && !probe_hold_) { ++motion_; from_ = target_ = 0; Apply(0, true); }
    return;
  }
  // Probe runs open and close it themselves: the pointer is the person's, not the test's.
  if (probe_hold_ || s->sidebar_peek_probe) { poll_ms_ = kIdlePoll; return; }
  POINT cursor{};
  if (!GetCursorPos(&cursor)) { poll_ms_ = kIdlePoll; return; }
  const HWND root = s->window->GetWindowHandle();
  RECT client{}; GetClientRect(root, &client);
  POINT origin{0, 0}; ClientToScreen(root, &origin); OffsetRect(&client, origin.x, origin.y);
  const float scale = s->window->GetDisplay()->GetDeviceScaleFactor();
  const auto px = [scale](double dip) { return static_cast<LONG>(std::lround(dip * scale)); };
  const bool ours = GetAncestor(WindowFromPoint(cursor), GA_ROOT) == root;
  const bool inside_x = cursor.x >= client.left && cursor.x < client.right;
  // The bar belongs to the page column: above the sidebar the top inset only drags the window.
  const LONG page_left = client.left + px(std::max(0, (s->embedded ? s->embedded->Bounds().x : kContentInset) - kContentInset));
  const bool over_page_x = cursor.x >= page_left && cursor.x < client.right;
  const LONG dy = cursor.y - client.top;
  // The top inset above the page, or a little more under the corner where the
  // window buttons appear (where the pointer goes to close a window out of habit).
  const bool edge = ours && over_page_x && dy >= 0 &&
      (dy < px(kEdge) || (cursor.x >= client.right - px(kCornerWidth) && dy < px(kCorner)));
  poll_ms_ = target_ > 0 || (inside_x && dy > -px(kNear) && dy < px(kNear)) ? kFastPoll : kIdlePoll;
  const DWORD checked = GetTickCount();
  const RECT band{page_left, client.top, client.right, client.top + px(kEdge)};
  // A quick flick up through the band (often on past the window's top) lands between polls.
  const bool swept = target_ == 0 && !edge && sample_valid_ && checked - previous_check_ <= 150 &&
      CrossedSince(previous_cursor_, cursor, band, root, previous_check_, checked);
  previous_cursor_ = cursor; previous_check_ = checked; sample_valid_ = true;
  if (target_ == 0) {
    // Not while a button is held: a window drag from the top inset or a text selection.
    if ((edge || swept) && !PrimaryButtonDown()) {
      away_ms_ = 0; Reveal(true);
      if (swept && s->probe) s->Record("top_bar_swept_entry");
    }
    return;
  }
  // Open, the bar is part of the window above the page: the pointer may roam it.
  const bool over_bar = ours && over_page_x && dy >= 0 && dy < px(s->PageTop() + 6);
  // Past the top or right window edge, beside the bar: not a reason to close it yet.
  const bool outside = dy < 0 || cursor.x >= client.right;
  const bool overshoot = outside && cursor.x >= page_left && cursor.x < client.right + px(kOvershoot) &&
      dy >= -px(kOvershoot) && dy < px(s->PageTop() + 6);
  if (edge || over_bar || overshoot || (PrimaryButtonDown() && ours)) { away_ms_ = 0; return; }
  away_ms_ += poll_ms_;
  if (away_ms_ >= kHideAfterMs) Reveal(false);
}

void TopBarReveal::ProbeReveal(bool open) {
  probe_hold_ = open;
  if (!open) { Reveal(false); return; }
  if (const auto s = state_.lock(); !Blocked(s)) Reveal(true);
}

void TopBarReveal::Reveal(bool open) {
  const double target = open ? 1 : 0;
  if (target == target_) return;
  const auto s = state_.lock();
  if (!s) return;
  from_ = static_cast<double>(s->top_reveal) / kReveal; target_ = target; started_ = Now();
  if (s->probe) s->Record(open ? "top_bar_opened" : "top_bar_closed");
  Step(++motion_);
}

// One step of the page's move, placed where it should be at this moment
// (ease-out cubic), then the next once the page has drawn at that size.
void TopBarReveal::Step(unsigned motion) {
  const auto s = state_.lock();
  if (motion != motion_ || !s || shutdown_) return;
  const double duration = target_ > from_ ? kOpenMs : kCloseMs;
  const double t = std::clamp((Now() - started_) / duration, 0.0, 1.0);
  const double eased = 1 - std::pow(1 - t, 3);
  const int reveal = static_cast<int>(std::lround(kReveal * (from_ + (target_ - from_) * eased)));
  const bool done = t >= 1;
  Apply(reveal, done);
  if (done || !s->embedded) return;
  // AfterPageFrame answers at once when there is no page to wait for (an empty Space, a page
  // not shown yet): the next step then waits about a frame as its own task. Calling it from
  // here recursed for the whole motion and overflowed the stack (crash, 2026-12-04).
  const auto waiting = std::make_shared<bool>(true);
  s->embedded->AfterPageFrame([weak = weak_from_this(), motion, waiting] {
    const auto next = [](std::weak_ptr<TopBarReveal> weak, unsigned motion) { if (auto self = weak.lock()) self->Step(motion); };
    if (*waiting) CefPostDelayedTask(TID_UI, base::BindOnce(next, weak, motion), 8);
    else next(weak, motion);
  }, 40);
  *waiting = false;
}

void TopBarReveal::Apply(int reveal, bool settled) {
  const auto s = state_.lock();
  if (!s || !s->workspace) return;
  const bool changed = reveal != s->top_reveal;
  s->top_reveal = reveal;
  if (changed || settled) s->workspace->LayoutPageTop(settled);
}
}  // namespace red
