#pragma once
#include <functional>
#include <optional>
#include <string>
#include "app/state.h"

namespace red {
// Page cards of an Easel (docs/easels.md): a region of a web page, kept as a picture. UI thread only.

// Where the region is. CSS pixels; the region is measured from the corner of the view once the page is
// scrolled to (scroll_x, scroll_y).
struct EaselRegion {
  std::string url;
  std::string profile;  // The browsing profile the page was open in.
  double view_width = 0, view_height = 0;
  double scroll_x = 0, scroll_y = 0;
  double x = 0, y = 0, width = 0, height = 0;
};
// A web address, a view of a sensible size and a region inside it.
bool ValidEaselRegion(const EaselRegion& region);
// The region for an area of a document (its top left is 0, 0) as the capture window picks it. |scrolled_to|:
// the area was picked with the page where it was (scroll_x, scroll_y), so the card keeps that place; otherwise
// the page is put so that the area is near the top of the view.
EaselRegion EaselRegionForArea(EaselRegion page, double page_height, bool scrolled_to, double x, double y, double width, double height);

// Where the page's player was, to go on from there; 0 when it is not worth keeping.
struct EaselMediaPlace { double at = 0, duration = 0; };

struct EaselRegionPicture {
  int code = 0;  // 0; 404 no such profile, 409 the site led elsewhere (often a sign-in page), 429 another card
                 // is being taken, 502 the page did not load, 503 little memory, 504 nothing was drawn in time.
  std::string png, title;
  EaselMediaPlace media;  // Only from a live card.
};
// Loads the address in a page without a window (no sound, prompts, popups or downloads), takes the region and
// closes it. One at a time in the whole app. |done| always runs, later.
void TakeEaselRegion(const std::shared_ptr<State>& state, const EaselRegion& region, std::function<void(EaselRegionPicture)> done);

// Leaves a new card with its picture for |board|; an open tab of the board takes it at once, otherwise the board
// does when it opens. False when it could not be written.
bool AddEaselCard(const std::shared_ptr<State>& state, const std::string& board, const EaselRegion& region,
                  const std::string& title, const std::string& png);
}  // namespace red
