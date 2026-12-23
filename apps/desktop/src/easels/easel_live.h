#pragma once
#include <functional>
#include <memory>
#include <string>
#include "app/state.h"
#include "easels/easel_page.h"

namespace red {
// Live page cards of an Easel (docs/easels.md): the card's website runs in a page without a window. The board
// draws the card's region from its frames, and sends the pointer and keys back. A live card belongs to the board
// page that started it and ends with it. UI thread, except EaselLiveFrame.
constexpr int kMaxLiveEasels = 4;  // In the whole app; the board puts its oldest to sleep before that.

// The new card's number, or 0 with |code| as in EaselRegionPicture (429: kMaxLiveEasels are running).
// |media|: where its player was when it last slept. It goes there once the same media plays again.
int StartLiveEasel(const std::shared_ptr<State>& state, int board, const EaselRegion& region, EaselMediaPlace media, int& code);
// Pointer, wheel, key and text events, in the region's CSS pixels. False when |live| is not this board's.
bool SendLiveEasel(int board, int live, CefRefPtr<CefListValue> events);
// A media session action: play, pause, previoustrack, nexttrack.
bool LiveEaselMedia(int board, int live, const std::string& action);
// Ends it; |done| gets its last frame as the card's picture.
bool StopLiveEasel(int board, int live, std::function<void(EaselRegionPicture)> done);
// The board's page closed or loaded again.
void StopLiveEasels(int board);

// What /easel-frame/<live>/<seen> answers to the board |board|: a length (4 bytes, little endian), that many bytes
// of JSON {seq, width, height, cursor, title, artist, session, playing, previous, next, audible, ended}, then RGBA
// rows when there is a newer frame than |seen|. Null for another board's card. Any thread.
std::shared_ptr<const std::string> EaselLiveFrame(int board, const std::string& path);
}  // namespace red
