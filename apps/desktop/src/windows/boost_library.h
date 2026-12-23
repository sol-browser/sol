#pragma once
#include <functional>
#include <memory>
#include <string>
#include "app/state.h"
#include "include/cef_browser.h"
#include "include/wrapper/cef_message_router.h"
#include "site/boost_store.h"

namespace red {
// Library → Boosts (after Zen's Library section, docs/boosts.md): every Boost of the profile with its
// switch, Delete, Save to file and Edit (the site opens in a tab; the editor follows once it loaded).
// Only while the Library is open. True when |method| was one of its commands.
bool HandleBoostLibrary(const std::shared_ptr<State>& state, const std::string& method, CefRefPtr<CefDictionaryValue> data,
                        bool persistent, CefRefPtr<CefMessageRouterBrowserSide::Callback> callback);
// After a main-frame load: opens the editor the Library asked for, once its site is on screen.
void OpenPendingBoostEditor(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page);
// The Boost file ({format: "sol-boost", name, host, boost}) through |dialog|'s Save dialog (a page's
// browser: the editor's own Alloy-style browser shows none). |done(saved, error)|; cancelling is
// (false, "").
void SaveBoostFile(CefRefPtr<CefBrowser> dialog, const std::string& host, const BoostEntry& entry,
                   std::function<void(bool, std::string)> done);
// Sol's toast after a Boost file was saved or loaded.
void BoostToast(const std::shared_ptr<State>& state, bool saved);
}  // namespace red
