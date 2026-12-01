#pragma once
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include "include/cef_browser.h"
#include "include/wrapper/cef_message_router.h"

namespace red {
// Windows' Screenshots folder (FOLDERID_Screenshots), empty if it has none.
std::filesystem::path ScreenshotsDirectory();
// Probes only (--probe-screenshots-dir): a disposable folder instead of the
// user's own. Set once at startup.
void SetScreenshotsDirectoryForProbe(std::filesystem::path folder);

// IPC of Library > Downloads for the user's Windows screenshots (shell only,
// while that section is open; main_win.cpp checks the caller):
//   screenshots.page {before}      newest pictures first: {items, more, folder}
//   screenshots.file {id, action}  open | show | copy | recycle | drag
// Items carry an opaque id, name, size and last-write time; ids are assigned
// natively for this run and resolved back to paths only here (and for their
// pictures, download_icons.cpp). Returns false for other methods.
bool HandleScreenshotsCommand(const std::string& method, CefRefPtr<CefDictionaryValue> d,
                              CefRefPtr<CefMessageRouterBrowserSide::Callback> cb, CefRefPtr<CefBrowser> browser);

// The file behind a listed screenshot id (UI thread).
std::optional<std::filesystem::path> ScreenshotPath(int64_t id);
}  // namespace red
