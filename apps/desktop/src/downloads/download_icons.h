#pragma once
#include <memory>
#include <string>
#include "downloads/download_icon_path.h"
#include "include/cef_browser.h"
#include "include/cef_resource_handler.h"

namespace red {
struct State;

// sol://ui/download-icon/<s|r|w><id>/<px>[/<tag>] for the trusted UI: the
// picture of one download as File Explorer shows it (a preview for pictures,
// video and PDF, otherwise the file's own icon, as Chrome shows .exe icons).
// "s" is a download of this session (snapshot id), "r" a saved one (downloads
// page id), "w" a Windows screenshot listed in Library (screenshots.h). The UI never learns the path; the id is resolved natively, on the
// UI thread, against the caller's profile. A trailing segment only lets the UI
// ask again once a download has finished. Unknown ids answer 404 and the UI
// keeps its extension badge. Null for a malformed path (see ParseDownloadIconPath).
CefRefPtr<CefResourceHandler> CreateDownloadIconResource(std::shared_ptr<State> state, CefRefPtr<CefBrowser> browser,
                                                         const std::string& path);
}  // namespace red
