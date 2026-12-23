#pragma once
#include <string>
#include "app/state.h"
#include "easels/easel_store.h"
#include "include/wrapper/cef_message_router.h"

namespace red {
// Boards of this Sol profile: <profile>/BrowserData/Easels.
EaselStore EaselStoreOf(const State& state);

// The largest request a board's page may send: a picture as base64 text.
constexpr size_t kMaxEaselRequest = kMaxEaselPicture / 3 * 4 + 4096;

// IPC of the Easel pages (app/shell_queries.cpp checked the tab, its frame and its exact address).
// The list, in the shell's Library section (HandleEaselLibrary) and at sol://ui/easels.html:
//   easels.list {}                      {boards: [{id, title, updatedAt}]}
//   easels.create {}                    a new board, opened in a tab
//   easels.open | delete | restore {id}
// A board, sol://ui/easel/<id>.html. The board is always the one in the page's own address, never an
// id the page sends:
//   easel.load {}                       {title, revision, document}
//   easel.save {title, revision, document}   {revision}; 409 when another tab saved since
//   easel.addPicture {data}             base64 of a picture file; {id}
//   easel.openLink {url}                a web page in a new tab
//   easel.cards {}                      {cards: [json]}: page cards captured since, until easel.cardSaved
//   easel.cardSaved {picture}           the board with that card on it is saved
//   easel.refreshCard {url, profile, view, scroll, region}   a new picture of the page's region;
//                                       {picture, title, capturedAt}; codes in easels/easel_page.h
//   easel.dropPicture {picture}         a card's previous picture, once a save no longer uses it
//   easel.liveStart {url, profile, view, scroll, region, media?}   {live}: the card's website itself (easels/easel_live.h)
//   easel.liveInput {live, events}      pointer, wheel, keys
//   easel.liveMedia {live, action}      play, pause, previoustrack, nexttrack
//   easel.liveStop {live}               ends it; {picture, title, capturedAt, media?} from its last frame
//   easel.showAll {}                    the list (offered when a board is missing)
//   easel.export {data}                 a PNG or PDF of the board, saved where the person chooses
// Returns false for other methods.
bool HandleEaselCommand(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> browser, const std::string& url,
                        const std::string& method, CefRefPtr<CefDictionaryValue> data,
                        CefRefPtr<CefMessageRouterBrowserSide::Callback> callback);
// easels.* from the trusted shell, only while Library shows its Easels section. True when |method| was one.
bool HandleEaselLibrary(const std::shared_ptr<State>& state, const std::string& method, CefRefPtr<CefDictionaryValue> data,
                        bool persistent, CefRefPtr<CefMessageRouterBrowserSide::Callback> callback);
// A new board without a name: its id, or empty when it could not be written.
std::string NewEasel(const std::shared_ptr<State>& state);
// Makes a board and opens it (menus, the list). False with a toast when it could not be written.
bool OpenNewEasel(const std::shared_ptr<State>& state);
// One of a board's pictures by request path, "/easel-picture/<board>/<picture>". Any thread.
std::optional<EaselPicture> EaselPictureForPath(const State& state, const std::string& path);
}  // namespace red
