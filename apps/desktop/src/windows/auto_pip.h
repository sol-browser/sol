#pragma once
#include <memory>
#include "app/state.h"
#include "include/cef_browser.h"

namespace red {
// YouTube's hover/feed preview players (CSS selector). Their videos never pop
// out automatically and never become the sidebar player's media.
inline constexpr char kVideoPreviewSelector[] =
    "#inline-preview-player,ytd-video-preview,#video-preview,ytd-moving-thumbnail-renderer";
// Built-in Picture-in-Picture (Alt+P, like Google's extension): the page's
// video pops out (playing first, then largest), or the page's PiP closes.
void TogglePictureInPicture(CefRefPtr<CefBrowser> page);
// Whether leaving |page| may pop its video out: the site's switch, else the
// profile default (off).
bool AutoPipEnabled(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page);
// Arc-style automatic Picture-in-Picture. Chrome's own auto-PiP needs a tab
// strip and a media-session "enterpictureinpicture" handler (not YouTube), so
// Sol triggers it itself (docs/auto-pip.md). BeginAutoPip runs when the page that was on
// screen is about to be hidden (EmbeddedContent::HidePage): if it plays a video with sound, or
// a muted main player (at least half the viewport wide), that <video> enters PiP through a
// DevTools user gesture while the page is held (parked off screen); then the page is hidden.
// Returns whether the page is held. OnPageShown closes the PiP Sol opened (or cancels one
// still opening) when the page is shown again.
bool BeginAutoPip(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> left);
void OnPageShown(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> shown);
// Firefox-style button over videos on websites (video_pip_button.cpp):
// installed in an isolated world of each new website page when enabled.
void InstallVideoPipButton(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page);
void RefreshPipIntegrations(const std::shared_ptr<State>& state);
bool SitePipIntegrationEnabled(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page);
}  // namespace red
