#pragma once
#include "app/state.h"
#include "app/content_blocker_bridge.h"
#include "extensions/pinned_extensions.h"
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace red {
class RecentDocuments;
class IntegrationCache;
struct BrowsingProfile {
  std::map<std::string, std::shared_ptr<RecentDocuments>> recent_documents;
  std::shared_ptr<IntegrationCache> integration_cache;
  // Views browser creation requires a fully initialized request context.
  bool initialized = false;
  std::vector<std::function<void()>> on_initialized;
  void WhenReady(std::function<void()> action) {
    if(initialized) action(); else on_initialized.push_back(std::move(action));
  }
  std::string id;
  std::filesystem::path path;
  CefRefPtr<CefRequestContext> context;
  std::shared_ptr<HistoryService> history;
  std::shared_ptr<FaviconCache> favicons;
  std::shared_ptr<ExtensionCatalog> extensions;
  std::shared_ptr<DownloadManager> downloads;
  std::shared_ptr<PinnedExtensions> pins;
  std::shared_ptr<ContentBlockerBridge> blocker;  // On demand (app/content_blocker_settings.h).
  CefRefPtr<CefRegistration> install_watch;
};
// A profile's Sol-side data: its history database and favicons. Cheap to open, and enough for
// icons and history in Sol's own UI; the Chromium profile (request context, extensions such as
// the built-in ad blocker, cookies) starts only when a page of the profile needs it.
struct BrowsingProfileData {
  std::shared_ptr<HistoryService> history;
  std::shared_ptr<FaviconCache> favicons;
};
// Owned by AppSession. All selection and lifetime operations run on TID_UI.
class BrowsingProfiles {
 public:
  void AdoptDefault(const std::shared_ptr<State>& state);
  // nullptr for a profile deleted in this session that was not loaded: its
  // folders are queued for removal and must not be created again.
  std::shared_ptr<BrowsingProfile> Get(const std::shared_ptr<State>& state, const std::string& id);
  // The profile's history and favicons without starting its Chromium profile: the loaded
  // profile's own, or opened on their own (and adopted by Get later). nullptr as for Get.
  // Sidebar icons and Sync use this; starting the profile for them kept a second profile and
  // its extensions running all session for three Favorites (docs/memory.md, 2026-12-05).
  std::optional<BrowsingProfileData> Data(const std::shared_ptr<State>& state, const std::string& id);
  // Workspace profile list changes (AppSession::PublishTree): a deleted id is
  // refused by Get; one that Sync brings back is allowed again.
  void Forget(const std::string& id);
  void Readmit(const std::string& id);
  std::shared_ptr<BrowsingProfile> ForContext(CefRefPtr<CefRequestContext> context) const;
  std::vector<std::shared_ptr<BrowsingProfile>> All() const;
  void Stop();
  std::optional<std::string> FaviconPng(std::string_view path) const;
 private:
  std::map<std::string,std::shared_ptr<BrowsingProfile>> profiles_;
  std::map<std::string,BrowsingProfileData> data_;  // Opened without their Chromium profile.
  BrowsingProfileData OpenData(const std::shared_ptr<State>& state, const std::string& id);
  std::set<std::string> deleted_;
  mutable std::mutex mutex_;
};
std::shared_ptr<BrowsingProfile> ProfileForBrowser(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> browser);
bool SelectBrowsingProfile(const std::shared_ptr<State>& state, const std::string& id);
std::shared_ptr<PinnedExtensions> ActiveProfilePins(const std::shared_ptr<State>& state);
}
