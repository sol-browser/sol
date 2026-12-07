#pragma once
#include <memory>
#include "include/cef_browser.h"
namespace red {
struct State;

// Resets |page|'s zoom to 100% and shows the level, like the address bar's
// zoom badge in the top bar.
void ResetPageZoom(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page);

namespace main_detail {
void ZoomPage(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, cef_zoom_command_t command, const char* source);
void InstallPageZoomWatch(const std::shared_ptr<State>& state);
}  // namespace main_detail
}  // namespace red
