#pragma once
#include <windows.h>

#include <memory>

#include "app/state.h"

namespace red {
// The title bar of the sidebar address layout (docs/address-bar-layout.md).
// That layout has no top bar: the page reaches the window's top inset, as in
// Zen's single toolbar. While the pointer touches the top edge, a title bar
// opens above the page as in Zen: the page moves down by the top bar's height
// and the shell draws the bar (window buttons, drag area) in the space it left.
// Once the pointer leaves, the page moves back up.
//
// Edge detection polls the pointer natively (like SidebarPeek), so the page
// keeps every pixel and click of its own until the bar opens. Each step of
// the page's move waits for the page's frame (EmbeddedContent::AfterPageFrame),
// as live sidebar resizing does, so its content always matches its edge.
class TopBarReveal : public std::enable_shared_from_this<TopBarReveal> {
 public:
  explicit TopBarReveal(std::weak_ptr<State> state) : state_(std::move(state)) {}
  // Starts or stops watching the top edge (the layout was turned on or off).
  void SetEnabled(bool enabled);
  void Shutdown();
  bool enabled() const { return enabled_; }
  bool open() const { return target_ > 0; }
  // Probe: open or close without a pointer (the person's pointer is not the test's).
  void ProbeReveal(bool open);

  // DIP. The bar's height when open matches the top bar's.
  static constexpr int kReveal = kToolbarHeight - kContentInset;
  static constexpr int kEdge = kContentInset;  // Top band that opens the bar.
  static constexpr int kCorner = 16;           // Near the window buttons' corner the band is taller.
  static constexpr int kCornerWidth = 3 * 46;  // The window buttons' width.

 private:
  void Watch(unsigned generation);
  void Reveal(bool open);
  void Step(unsigned motion);
  void Apply(int reveal, bool settled);
  bool Blocked(const std::shared_ptr<State>& state) const;

  std::weak_ptr<State> state_;
  bool enabled_ = false, shutdown_ = false, probe_hold_ = false;
  unsigned watch_ = 0, motion_ = 0;
  int poll_ms_ = 60, away_ms_ = 0;
  // The last pointer sample, to find a quick pass through the edge band between polls.
  POINT previous_cursor_{};
  DWORD previous_check_ = 0;
  bool sample_valid_ = false;
  // Open fraction (0..1) the motion started from, where it is heading, and when it started.
  double from_ = 0, target_ = 0, started_ = 0;
};
}  // namespace red
