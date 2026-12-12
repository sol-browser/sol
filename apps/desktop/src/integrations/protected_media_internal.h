#pragma once
// Shared by the two protected-tab engines (protected_media_host.cpp and
// protected_media_webview2.cpp). Not for other callers.

#include <windows.h>
#include <string>
#include <string_view>
#include "integrations/protected_media_host.h"

namespace red::protected_media_detail {
// The canonical host of an https URL without credentials on the default port, else empty.
std::string WebHost(const std::string& url);
// A page that opens in a protected tab for |service|.
bool PlayerHost(const ProtectedMediaService& service, std::string_view host);
// Rounds the engine surface's corners to the tab's radius.
void ShapeSurface(ProtectedMediaHost::Tab& tab, const RECT& bounds);
}  // namespace red::protected_media_detail

namespace red {
// Windows has a WebView2 Runtime that Sol can use (protected_media_webview2.cpp).
bool WebView2RuntimeAvailable();
}  // namespace red
