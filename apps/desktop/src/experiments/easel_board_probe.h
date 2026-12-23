#pragma once
#include "app/state.h"
namespace red {
// --probe-easel-board=first|again|card|live (scripts/easel_board_smoke.py, easel_card_smoke.py, easel_live_smoke.py): the real board page in its tab.
// first: makes a board, checks that other pages' commands are refused and that the page cannot leave
// its address, pastes a text, a link and a picture, waits for the save and reads the file back.
// again: the same profile after a restart; the board's tab comes back with everything on it, and the
// list names the board.
// card: an area of the page goes to a new board from the capture window, then its card is updated three times.
// live: the same card, but its page is woken, clicked, typed into, put to sleep and left out of sight.
// site: a real page with a player (scripts/easel_site_check.py).
void OnEaselBoardProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url);
void ObserveEaselBoardProbe(const std::shared_ptr<State>& state, const std::string& message);
}  // namespace red
