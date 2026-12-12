#pragma once
// Developer mode (docs/developer-mode.md): sites you build get their full
// address, DevTools panels above the page, reload without the cache,
// and are never unloaded or archived.

#include <functional>
#include <memory>
#include <string>
#include "app/preferences.h"
#include "app/state.h"
#include "include/cef_browser.h"
#include "include/internal/cef_types_wrappers.h"
#include "windows/menu_popup.h"

namespace red {
// The host developer mode is decided for: an http(s) page's host, else empty.
std::string DeveloperHost(const std::string& url);
// Developer mode applies to |url| under |prefs|: the person's own choice for its
// origin (developerSites), then legacy host choices and local defaults.
// Ignores the global switch, which callers check first.
bool DeveloperSiteEnabled(const Preferences& prefs, const std::string& url);
// Turns developer mode on or off for the active page's site and republishes every
// window. False in private windows, without a web page, or when the switch is off.
bool ToggleDeveloperSite(const std::shared_ptr<State>& state);
bool SetDeveloperSite(const std::shared_ptr<State>& state, const std::string& url, bool enabled,
                      std::function<void(const std::string& error)> done = nullptr);
// DevTools for |page|, on "console", "network", "inspect" (picking an element) or
// as it was (""). A frontend that is still loading gets the panel when it has loaded.
bool ShowPageDevToolsPanel(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& panel);
// Called when a DevTools frontend of |target| finished loading its document.
void RunDevToolsPanelRequest(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> frontend, int target);
// Developer submenu in the main browser menu.
void AddDeveloperItems(MenuPopup::Builder& menu, const std::shared_ptr<State>& state);
}  // namespace red
