#include "app/browsing_profiles.h"
#include "integrations/profile_cache.h"
#include "app/chrome_session_restore.h"
#include "app/session.h"
#include "app/windows_locale.h"
#include "storage/tree_store.h"
#include "history/history_service.h"
#include "history/favicon_cache.h"
#include "extensions/extension_catalog.h"
#include "downloads/download_manager.h"
#include "windows/extension_popup.h"
#include "windows/extensions_window.h"
#include "workspace/controller.h"
#include "include/cef_request_context_handler.h"

namespace red {
namespace {
class ProfileReady final : public CefRequestContextHandler {
 public:
  explicit ProfileReady(std::weak_ptr<BrowsingProfile> profile) : profile_(std::move(profile)) {}
  void OnRequestContextInitialized(CefRefPtr<CefRequestContext> context) override {
    // Every Chrome profile has its own preferences. Suppress Chrome's toolbar
    // bubble here as well: Sol supplies the downloads popover for these pages.
    auto off=CefValue::Create(); off->SetBool(false); CefString error;
    if (context->CanSetPreference("download_bubble.partial_view_enabled"))
      context->SetPreference("download_bubble.partial_view_enabled",off,error);
    SuppressChromeSessionRestore(context);
    if(auto profile=profile_.lock()) {
      profile->initialized=true;
      auto actions=std::move(profile->on_initialized);
      for(auto& action:actions) action();
    }
  }
 private:
  std::weak_ptr<BrowsingProfile> profile_;
  IMPLEMENT_REFCOUNTING(ProfileReady);
};
}
void BrowsingProfiles::AdoptDefault(const std::shared_ptr<State>& state) {
  std::lock_guard lock(mutex_);
  auto profile = std::make_shared<BrowsingProfile>();
  profile->initialized = true;
  profile->id = "default"; profile->path = state->profile / "Default";
  profile->context = CefRequestContext::GetGlobalContext();
  profile->history = state->history; profile->favicons = state->favicons;
  profile->extensions = std::make_shared<ExtensionCatalog>(profile->path);
  profile->downloads = state->downloads;
  profile->downloads->SetHistory(profile->history);
  profile->pins = state->session->pinned_extensions;
  profile->install_watch = state->extension_install_watch;
  if (!state->private_window)
    profile->integration_cache = IntegrationCache::Open(profile->history, state->profile / "BrowserData", profile->id);
  profiles_.emplace(profile->id, profile);
}
std::shared_ptr<BrowsingProfile> BrowsingProfiles::Get(const std::shared_ptr<State>& state, const std::string& id) {
  std::lock_guard lock(mutex_);
  if (const auto found = profiles_.find(id); found != profiles_.end()) return found->second;
  if (!ValidBrowsingProfileId(id) || id == "default" || deleted_.contains(id)) return nullptr;
  auto profile = std::make_shared<BrowsingProfile>();
  profile->id = id;
  // Chrome Runtime requires a direct child of root_cache_path.
  profile->path = state->profile / ("Profile-" + id);
  CefRequestContextSettings settings;
  CefString(&settings.cache_path) = profile->path.wstring();
  settings.persist_session_cookies = true;
  CefString(&settings.accept_language_list) = ReadWindowsBrowserLocale().accept_languages;
  profile->context = CefRequestContext::CreateContext(settings, new ProfileReady(profile));
  if (!profile->context) return nullptr;
  const auto data = state->profile / "BrowserData" / ("Profile-" + id);
  // The history and favicons opened earlier for the sidebar or Sync, if any.
  auto opened = data_.extract(id);
  const auto store = opened ? std::move(opened.mapped()) : OpenData(state, id);
  profile->history = store.history;
  profile->favicons = store.favicons;
  profile->extensions = std::make_shared<ExtensionCatalog>(profile->path);
  profile->downloads = std::make_shared<DownloadManager>(state, state->downloads_directory.empty() ? DownloadManager::DefaultDirectory() : state->downloads_directory);
  profile->downloads->SetHistory(profile->history);
  profile->pins = std::make_shared<PinnedExtensions>(); profile->pins->Load(data / "pinned_extensions.json");
  if (!state->private_window)
    profile->integration_cache = IntegrationCache::Open(profile->history, data, id);
  profiles_.emplace(id, profile);
  return profile;
}
BrowsingProfileData BrowsingProfiles::OpenData(const std::shared_ptr<State>& state, const std::string& id) {
  BrowsingProfileData store;
  const auto data = state->profile / "BrowserData" / ("Profile-" + id);
  store.history = std::make_shared<HistoryService>(state);
  store.history->Start(data / "history.sqlite3", [](std::vector<DownloadRecord>) {});
  store.favicons = std::make_shared<FaviconCache>();
  store.history->LoadFavicons([icons = store.favicons, session=std::weak_ptr<AppSession>(state->session)](std::vector<std::pair<std::string,std::string>> saved) {
    for (const auto& [host,png] : saved) icons->Seed(host,png);
    // The sidebar asks for these icons (Data) and shows them once they are here.
    if (const auto owner=session.lock()) for (const auto& window : owner->Windows())
      if (window->workspace) window->workspace->Refresh();
  });
  return store;
}
std::optional<BrowsingProfileData> BrowsingProfiles::Data(const std::shared_ptr<State>& state, const std::string& id) {
  std::lock_guard lock(mutex_);
  if (const auto found = profiles_.find(id); found != profiles_.end()) return BrowsingProfileData{found->second->history, found->second->favicons};
  if (const auto found = data_.find(id); found != data_.end()) return found->second;
  if (!ValidBrowsingProfileId(id) || id == "default" || deleted_.contains(id)) return std::nullopt;
  return data_.emplace(id, OpenData(state, id)).first->second;
}
void BrowsingProfiles::Forget(const std::string& id) {
  std::lock_guard lock(mutex_);
  if (id != "default") {
    deleted_.insert(id);
    if (const auto found = profiles_.find(id); found != profiles_.end()) {
      found->second->recent_documents.clear();
      if (auto cache = found->second->integration_cache) { cache->ClearFiles(); cache->ClearAvatars(); }
      found->second->integration_cache.reset();
    }
  }
}
void BrowsingProfiles::Readmit(const std::string& id) {
  std::lock_guard lock(mutex_);
  deleted_.erase(id);
}
std::shared_ptr<BrowsingProfile> BrowsingProfiles::ForContext(CefRefPtr<CefRequestContext> context) const {
  std::lock_guard lock(mutex_);
  for (const auto& [id,profile] : profiles_) if (context && profile->context->IsSharingWith(context)) return profile;
  return nullptr;
}
std::vector<std::shared_ptr<BrowsingProfile>> BrowsingProfiles::All() const {
  std::lock_guard lock(mutex_);
  std::vector<std::shared_ptr<BrowsingProfile>> all;
  for (const auto& [id,profile] : profiles_) all.push_back(profile);
  return all;
}
void BrowsingProfiles::Stop() {
  std::lock_guard lock(mutex_);
  for (const auto& [id,profile] : profiles_) {
    // Clean exit (app/chrome_session_restore.h). The default profile is the global context.
    if (profile->context && profile->initialized) KeepSessionCookiesForNextStart(profile->context);
    profile->recent_documents.clear();
    profile->install_watch = nullptr;
    if (profile->blocker) { profile->blocker->Stop(); profile->blocker = nullptr; }
    profile->history->Stop();
  }
  for (const auto& [id, store] : data_) store.history->Stop();
  data_.clear();
  profiles_.clear();
}
std::optional<std::string> BrowsingProfiles::FaviconPng(std::string_view path) const {
  std::lock_guard lock(mutex_);
  for (const auto& [id,profile] : profiles_) if (auto png = profile->favicons->PngForPath(path)) return png;
  for (const auto& [id,store] : data_) if (auto png = store.favicons->PngForPath(path)) return png;
  return std::nullopt;
}
std::shared_ptr<BrowsingProfile> ProfileForBrowser(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> browser) {
  if (!state || state->private_window || !state->session || !state->session->profiles || !browser) return nullptr;
  if (const auto found = state->browser_profiles.find(browser->GetIdentifier()); found != state->browser_profiles.end()) return found->second;
  return state->session->profiles->ForContext(browser->GetHost()->GetRequestContext());
}
std::shared_ptr<PinnedExtensions> ActiveProfilePins(const std::shared_ptr<State>& state) {
  if (!state->session) return nullptr;
  if (state->session->profiles && !state->private_window) {
    const auto profile = state->session->profiles->Get(state,state->active_profile);
    if (profile) return profile->pins;
  }
  return state->session->pinned_extensions;
}
bool SelectBrowsingProfile(const std::shared_ptr<State>& state, const std::string& id) {
  if (!state || state->private_window || !state->session || !state->session->profiles) return true;
  const auto profile = state->session->profiles->Get(state,id);
  if (!profile) return false;
  if (state->active_profile == id) return true;
  if (state->extension_popup) state->extension_popup->Close();
  if (state->extensions_window) state->extensions_window->Close();
  state->active_profile = id;
  state->web_context = profile->context;
  state->history = profile->history; state->favicons = profile->favicons;
  state->extensions = profile->extensions; state->downloads = profile->downloads;
  return true;
}
}
