#include "windows/browser_dialogs.h"
#include <ctime>
#include "web_url.h"
#include "windows/page_animations.h"
#include "include/cef_command_line.h"
#include "workspace/controller.h"
#include "windows/menu_popup.h"
#include "translation/page_translator.h"
#include "app/windows_locale.h"
#include "interface_strings.h"
#include "app/updates.h"
#include "windows/pointer.h"
#include "app/session.h"
#include "integrations/protected_media_host.h"
#include "integrations/protected_media_installer.h"
#include "integrations/protected_media_layout.h"
#include "integrations/protected_media_title.h"
#include "app/browsing_profiles.h"
#include "app/auto_archive.h"
#include "app/sync_service.h"
#include "windows/boosts.h"
#include "navigation/shortcut_settings.h"
#include "navigation/shortcuts.h"
#include "navigation/page_zoom.h"
#include "navigation/development_page.h"
#include "windows/developer_mode.h"
#include "windows/tab_drag_preview.h"
#include "windows/top_bar_reveal.h"
#include "windows/devtools_dock.h"
#include "windows/motion.h"
#include "app/snapshot_counters.h"
#include "storage/profile_deletion.h"
#include "windows/preload_guard.h"
#include <windows.h>
#include <dwmapi.h>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <chrono>
#include <tuple>
#include <cwctype>
#include "include/base/cef_callback.h"
#include "include/base/cef_trace_event.h"
#include "include/cef_image.h"
#include "include/cef_navigation_entry.h"
#include "include/cef_parser.h"
#include "include/cef_path_util.h"
#include "include/wrapper/cef_closure_task.h"
#include "windows/display_pacer.h"
#include "windows/embedded_content.h"
#include "windows/page_corners.h"
#include "windows/window_corners.h"
#include "windows/workspace_layout.h"
#include "windows/sidebar_peek.h"
#include "workspace/tab_order.h"
#include "windows/focus.h"
#include "windows/command_bar.h"
#include "trust_policy.h"
#include "downloads/download_manager.h"
#include "windows/settings_window.h"
#include "windows/panel_popup.h"
#include "integrations/integration_previews.h"
#include "integrations/providers.h"
#include "integrations/x_unread.h"
#include "integrations/reddit_unread.h"
#include "integrations/whatsapp_unread.h"
#include "history/favicon_cache.h"
#include "history/favicon_url.h"
#include "reader/reader_mode.h"
#include "history/history_service.h"

namespace red {
namespace {
using SelectionClock = std::chrono::steady_clock;

struct SelectionTiming {
  SelectionClock::time_point requested, posted, worker_started, store_finished;
  TreeApplyTiming database;
  uint64_t id = 0;
  double rebase_ms = 0, worker_cpu_ms = 0;
  bool Enabled() const { return requested != SelectionClock::time_point{}; }
};

double SelectionThreadCpuMs() {
  FILETIME created{}, exited{}, kernel{}, user{};
  if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return 0;
  const auto ticks = [](FILETIME time) {
    return (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
  };
  return static_cast<double>(ticks(kernel) + ticks(user)) / 10000;
}

double SelectionMillis(SelectionClock::time_point from, SelectionClock::time_point to) {
  return std::chrono::duration<double, std::milli>(to - from).count();
}

void SetWorkspaceGeometry(CefRefPtr<CefDictionaryValue> snapshot, const std::shared_ptr<State>& state,
                          const CefRect& client) {
  const auto area = WorkspaceContentArea(client.width, client.height, state->sidebar_visible, state->sidebar_width,
                                         state->VisibleLibrarySection(), state->library_spaces, state->PageTop());
  auto bounds = CefDictionaryValue::Create();
  bounds->SetInt("x", area.x); bounds->SetInt("y", area.y);
  bounds->SetInt("width", area.width); bounds->SetInt("height", area.height);
  snapshot->SetDictionary("contentBounds", bounds);
  const int peek_top = SidebarPeekTop(state->embedded && state->embedded->IsBrowserFullscreen(), state->sidebar_address);
  if (state->sidebar_peek && client.width > kSidebarPeekInset && client.height > peek_top) {
    auto background = CefDictionaryValue::Create();
    background->SetInt("x", kSidebarPeekInset);
    background->SetInt("y", peek_top);
    background->SetInt("width", client.width); background->SetInt("height", client.height);
    snapshot->SetDictionary("sidebarBackground", background);
  }
}
bool UrlAllowed(const std::string& url) {
  if (url.size() > 4096 || url.find_first_of("\r\n") != std::string::npos || url.find('\0') != std::string::npos) return false;
  CefURLParts parts;
  return CefParseURL(url, parts) && parts.host.length && !parts.username.length && !parts.password.length &&
      (CefString(&parts.scheme) == "https" || CefString(&parts.scheme) == "http");
}
// What the person may type or create in the trusted UI: websites and local
// files. Website-initiated links (OpenLink) stay limited to UrlAllowed.
bool UserUrlAllowed(const std::string& url) { return UrlAllowed(url) || IsLocalFileUrl(url); }
// Saved and live page addresses may also be extension pages that an extension
// opened itself, and local files the person opened.
// Our history page is a saved tab too (created in the trusted UI profile).
bool PageUrlAllowed(const std::string& url) { return UserUrlAllowed(url) || IsExtensionPageUrl(url) || IsInternalPageUrl(url); }
bool SamePageUrl(const std::string& live, const std::string& saved) {
  if (live == saved) return true;
  CefURLParts parts;
  return CefParseURL(saved, parts) && CefString(&parts.spec) == live;
}
// Tab title for a local file: its decoded file name.
std::string FileTitle(const std::string& url) {
  const auto name = url.substr(url.find_last_of('/') + 1);
  const auto decoded = CefURIDecode(name, true, static_cast<cef_uri_unescape_rule_t>(UU_SPACES | UU_PATH_SEPARATORS | UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS)).ToString();
  return (decoded.empty() ? "Local file" : decoded).substr(0, 240);
}
// Saved themes only (not every frame of a drag in the theme editor).
void RememberTheme(const std::shared_ptr<State>& state) {
  if (!state->workspace_mode || state->standalone_window) return;
  const auto file = state->profile / "BrowserData" / "theme-cache";
  if (ReadThemeCache(file) != state->theme) WriteThemeCache(file, state->theme);
}
void KeepWindowSelection(TreeSnapshot& incoming, const TreeSnapshot& local) {
  if (std::any_of(incoming.spaces.begin(), incoming.spaces.end(), [&](const auto& s) { return s.id == local.active_space; }))
    incoming.active_space = local.active_space;
  incoming.active_id = local.active_id;
  for (auto& space : incoming.spaces) {
    space.active_id.clear();
    for (const auto& old : local.spaces) if (old.id == space.id) space.active_id = old.active_id;
  }
  const auto visible = OrderedTabsForSpace(incoming, incoming.active_space);
  if (std::find(visible.begin(), visible.end(), incoming.active_id) == visible.end()) incoming.active_id.clear();
}
// A split's members as the sidebar sees them: its row (the anchor), the pages
// in the order they appear on screen, and whether this member's own row hides.
void DescribeSplitMembership(CefRefPtr<CefDictionaryValue> row, const SplitGroup& split, bool hidden) {
  row->SetString("splitAnchor",split.anchor); row->SetString("splitTitle",split.title); row->SetBool("splitHidden",hidden);
  auto panes = CefListValue::Create();
  for (const int slot : SplitReadingOrder(split.layout))
    if (slot >= 0 && slot < static_cast<int>(split.pages.size())) panes->SetString(panes->GetSize(),split.pages[slot]);
  row->SetList("splitPanes",panes);
}
// Tab order without the hidden (non-anchor, non-Favorite) members of splits shown in it.
void WithoutHiddenSplitMembers(const TreeSnapshot& tree, std::vector<std::string>& order) {
  for (const auto& split : tree.splits) if (std::find(order.begin(),order.end(),split.anchor) != order.end())
    for (const auto& page : split.pages) {
      if (page == split.anchor) continue;
      const auto node = std::find_if(tree.nodes.begin(),tree.nodes.end(),[&](const auto& n) { return n.id == page; });
      if (node != tree.nodes.end() && !node->favorite) std::erase(order,page);
    }
}
}  // namespace
void WorkspaceController::PrepareSession() {
  const auto state = state_.lock();
  if (!state) return;
  session_ = state->session;
  if (!session_) {
    session_ = state->session = std::make_shared<AppSession>();
    session_->Register(state);
  }
  if (!session_->preferences) {
    session_->preferences = std::make_shared<BrowserPreferences>(state->profile / "BrowserData" / "settings.sqlite3");
    session_->interface_locale = ResolveInterfaceLanguage(session_->preferences->Get().interface_language,
        SystemInterfaceLocale(state->probe ? CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-interface-language").ToString() : ""));
  }
}
void WorkspaceController::Start() {
  const auto state = state_.lock();
  if (!state) return;
  PrepareSession();
  if (!session_->protected_media) {
    CefString exe;
    if (CefGetPath(PK_DIR_EXE, exe)) {
      const auto base = ProtectedMediaBase(std::filesystem::path(exe.ToWString()));
      session_->protected_media = std::make_shared<ProtectedMediaHost>(base, state->profile / "BrowserData" / "ProtectedMedia");
      // Private windows never offer the helper; probes never tidy or update it on their own.
      if (!state->private_window) {
        session_->protected_media_installer = std::make_shared<ProtectedMediaInstaller>(base, session_->protected_media);
        if (!state->probe) session_->protected_media_installer->Prepare();
      }
    }
  }
  data_ = state->workspace_data ? state->workspace_data : (state->workspace_data = session_->workspace);
  if (!session_->auto_archive) session_->auto_archive=AutoArchive::Start(session_);
  // Cloud sync belongs to the shared workspace of a regular window (docs/sync.md).
  if (!session_->sync && !state->probe && !state->private_window && !state->standalone_window && data_ == session_->workspace)
    session_->sync = SyncService::Start(session_, state->profile);
  LoadBoosts(*session_, state->profile / "BrowserData" / "boosts.json");
  if (!session_->pinned_extensions) {
    session_->pinned_extensions = std::make_shared<PinnedExtensions>();
    session_->pinned_extensions->Load(state->profile / "BrowserData" / "pinned_extensions.json");
  }
  if (data_->worker) {
    worker_ = data_->worker;
    if (data_->ready) ReceiveSharedTree(data_->tree);
    return;
  }
  worker_ = CefThread::CreateThread("Workspace database");
  if (!worker_) { error_ = "Cannot start database worker"; Publish(); return; }
  data_->worker = worker_;
  if (data_->path.empty()) data_->path = state->profile / "BrowserData" / "workspace.sqlite3";
  const auto path = data_->path;
  worker_->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce(
      [](std::shared_ptr<WorkspaceController> self, std::filesystem::path path, std::string initial_url, bool seed_default,
          std::string title, bool custom_title, bool standalone, Theme theme, bool main_scope, std::string locale, bool fresh) {
        std::error_code error;
        if (path != ":memory:") std::filesystem::create_directories(path.parent_path(), error);  // A private window's sidebar is in memory.
        self->data_->store = std::make_unique<TreeStore>();
        auto result = error ? TreeResult{500, "Cannot create workspace directory", {}, {}} : self->data_->store->Open(path, main_scope ? locale : "", fresh);
        // Folders of profiles deleted earlier, before any website profile loads (docs/profiles.md).
        if (result && main_scope) {
          std::set<std::string> live;
          for (const auto& profile : result.snapshot.profiles) live.insert(profile.id);
          const auto removal = RemoveDeletedProfileData(path.parent_path().parent_path(), live);
          if (removal.pending) LOG(WARNING) << removal.pending << " deleted profile folder(s) are still in use; retrying at the next start";
        }
        if (result && result.snapshot.nodes.empty() && seed_default) {
          TreeCommand seed{TreeAction::CreateTab}; seed.title = title; seed.url = initial_url; seed.value = true;
          seed.expected_revision = result.snapshot.revision; result = self->data_->store->Apply(seed);
          if (result && custom_title) {
            TreeCommand rename{TreeAction::Rename}; rename.id = result.created_id; rename.title = title;
            rename.expected_revision = result.snapshot.revision; result = self->data_->store->Apply(rename);
          }
          if (result && standalone) result = self->data_->store->SetTheme(theme.hue, theme.intensity, static_cast<int>(theme.mode), theme.noise,"",theme.palette);
        }
        // A private window starts empty (its first tab is a new tab) in its own colours; so does the
        // hidden Little Sol behind Ctrl+Alt+N, whose page comes from its command bar.
        if (result && path == ":memory:") result = self->data_->store->SetTheme(theme.hue, theme.intensity, static_cast<int>(theme.mode), theme.noise,"",theme.palette);
        CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, TreeResult result) {
          if (auto owner = weak.lock()) owner->Complete(std::move(result), {});
        }, std::weak_ptr<WorkspaceController>(self), std::move(result)));
      }, shared_from_this(), path, state->initial_url, external_pending_.empty() && !state->private_window && !state->little_launcher &&
          (state->probe || state->secondary_window || session_->preferences->Get().startup == "restore"),
      state->standalone_window ? state->initial_title : "Start", state->initial_custom_title, state->standalone_window, state->theme,
      data_ == session_->workspace && path != ":memory:", state->probe ? "" : session_->interface_locale, state->fresh_profile)));
}
void WorkspaceController::Stop() {
  stopped_ = true;
  if (integration_previews_) integration_previews_->Stop();
  if (x_unread_) x_unread_->Stop();
  for (auto& [profile, reader] : github_pulls_) if (reader) reader->Stop();
  if (reddit_unread_) reddit_unread_->Stop();
  if (whatsapp_unread_) whatsapp_unread_->Stop();
  CancelFolderRemoval();
  observer_ = {};
  // AppSession closes all data scopes on their worker threads after the last
  // window, including scopes whose standalone window was closed earlier.
  worker_ = nullptr;
  if (session_ && session_->protected_media) for (const auto& [id, browser] : sessions_)
    if (IsProtectedMedia(id)) session_->protected_media->Close(browser->GetIdentifier());
  protected_media_mounts_.clear();
  sessions_.clear(); browser_nodes_.clear();
}
void WorkspaceController::SetObserver(std::function<void(CefRefPtr<CefDictionaryValue>)> observer) {
  observer_ = std::move(observer);
  if (observer_) observer_(Snapshot());
}
// Coalesced: every change made in the same UI task, and any already queued
// behind it, shares one snapshot (a page load used to publish ~8 times,
// docs/performance-audit.md). The flush is the next UI task, not a timer, so
// nothing waits a frame. Replies to requests carry their own Snapshot().
void WorkspaceController::Publish() {
  if (const auto state = state_.lock()) ++state->snapshot_counters.publish_requests;
  if (shutting_down_ || stopped_) { FlushPublish(); return; }  // Closing: no later task.
  if (publish_pending_) return;
  publish_pending_ = true;
  CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak) {
    if (const auto self = weak.lock(); self && self->publish_pending_) self->FlushPublish();
  }, weak_from_this()));
}
// A reply never overtakes the snapshot of the change it reports: subscribers
// get the pending publish first, as when publishing was synchronous. (A shell
// acting right after another surface's reply would send a stale tree revision.)
WorkspaceController::Reply WorkspaceController::Ordered(Reply done) {
  return [weak = weak_from_this(), done = std::move(done)](int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) {
    if (const auto self = weak.lock(); self && self->publish_pending_) {
      self->FlushPublish();
      // Same state as the snapshot just published: carry its revision.
      if (snapshot && snapshot->IsValid() && snapshot->HasKey("revision")) snapshot->SetDouble("revision", self->revision_);
    }
    if (done) done(code, error, snapshot);
  };
}
void WorkspaceController::FlushPublish() {
  TRACE_EVENT0("cef.client", "Workspace.FlushPublish");
  publish_pending_ = false;
  // The Spaces board fits its columns: a new or deleted Space resizes it (gliding).
  if (const auto state = state_.lock(); state && !state->standalone_window &&
      state->library_spaces != static_cast<int>(tree_.spaces.size())) {
    state->library_spaces = static_cast<int>(tree_.spaces.size());
    if (state->library_open && state->library_section == "spaces") SetSidebarVisible(state->sidebar_visible, false, true);
  }
  ++revision_;
  if (const auto state = state_.lock()) ++state->snapshot_counters.publishes;
  UpdateIntegrationPreviews();
  UpdateLiveFolders();
  UpdateMedia();
  if (const auto state = state_.lock(); state && state->embedded && !shutting_down_ && !stopped_) {
    std::set<int> bars;
    if (!state->little_window && !state->standalone_window && DeveloperMode()) {
      const auto* split = SelectedSplit();
      const auto consider = [&](const std::string& id) {
        const auto page = LiveBrowser(id);
        if (page && !IsProtectedMedia(id) && !crashed_.contains(page->GetIdentifier()) &&
            DevelopmentPage(page->GetMainFrame()->GetURL().ToString())) bars.insert(page->GetIdentifier());
      };
      if (split) {
        for (const auto& id : split->pages) consider(id);
      } else consider(tree_.active_id);
    }
    state->embedded->SetDeveloperPages(std::move(bars));
  }
  const auto snapshot = Snapshot();
  if (auto state = state_.lock(); state && !state->protocols_probe.empty()) {
    auto data = CefDictionaryValue::Create(); data->SetBool("can_go_back", snapshot->GetBool("canGoBack"));
    state->Record("snapshot_published", data);
  }
  // Unload probe: an idle unload must never send a Today row the sidebar hides.
  if (auto state = state_.lock(); state && state->link_headers_unload) if (const auto nodes = snapshot->GetList("nodes"))
    for (size_t i = 0; i < nodes->GetSize(); ++i) if (const auto node = nodes->GetDictionary(i);
        node && node->GetBool("closing") && !node->GetBool("pinned") && !node->GetBool("favorite") && !node->GetBool("archived"))
      state->Record("unload_probe_hidden_row");
  // The floating sidebar shows the same snapshot. Copy it before the observer
  // takes ownership (CefValue detaches it) instead of building it again.
  CefRefPtr<CefDictionaryValue> peek;
  if (auto state = state_.lock(); state && state->sidebar_peek && state->sidebar_peek->wants_updates()) peek = snapshot->Copy(false);
  if (observer_) observer_(snapshot);
  if (auto state = state_.lock(); state && state->panel_popup) state->panel_popup->Publish();
  if (auto state = state_.lock(); state && state->sidebar_peek && peek) state->sidebar_peek->Publish(peek);
}
void WorkspaceController::PublishTheme() {
  // A pending full snapshot first carries the theme too: a theme delta must
  // never reach the UI before the snapshot of its Space.
  if (publish_pending_) { FlushPublish(); return; }
  ++revision_;
  if (const auto state = state_.lock()) ++state->snapshot_counters.theme_publishes;
  const auto theme=ThemeSnapshot();
  if(observer_)observer_(theme->Copy(false));
  if(auto state=state_.lock()) {
    if(state->panel_popup)state->panel_popup->Publish(theme);
    if(state->sidebar_peek)state->sidebar_peek->Publish(theme);
  }
}
void WorkspaceController::PublishLayout() {
  if (publish_pending_) { FlushPublish(); return; }  // The full snapshot has the layout too.
  ++revision_;
  if (const auto state = state_.lock()) ++state->snapshot_counters.layout_publishes;
  const auto layout=LayoutSnapshot();
  if(observer_)observer_(layout->Copy(false));
  if(auto state=state_.lock(); state && state->sidebar_peek)state->sidebar_peek->Publish(layout);
}
CefRefPtr<CefDictionaryValue> WorkspaceController::LayoutSnapshot() const {
  const auto state=state_.lock();
  auto result=CefDictionaryValue::Create();
  result->SetBool("layoutOnly",true);result->SetDouble("revision",revision_);
  if (state && state->window) {
    const auto client = state->window->GetClientAreaBoundsInScreen();
    result->SetInt("sidebarWidth", SidebarWidth(state->sidebar_width, client.width));
    SetWorkspaceGeometry(result, state, client);
  }
  result->SetBool("sidebarResizing", state && state->sidebar_peek && state->sidebar_peek->is_resizing());
  if (state && state->devtools_dock) if (auto dock = state->devtools_dock->Describe()) result->SetDictionary("devTools", dock);
  if (state && state->devtools_dock) if (auto device = state->devtools_dock->DescribeDevice()) result->SetDictionary("devicePreview", device);
  if (auto split = DescribeSplitView()) result->SetDictionary("splitView", split);
  return result;
}
CefRefPtr<CefDictionaryValue> WorkspaceController::ThemeSnapshot() const {
  const auto state=state_.lock();
  auto result=CefDictionaryValue::Create();
  result->SetBool("themeOnly",true);result->SetDouble("revision",revision_);
  result->SetString("activeSpace",tree_.active_space);
  if (state) {
    auto theme = CefDictionaryValue::Create();
    theme->SetInt("hue", state->theme.hue); theme->SetInt("intensity", state->theme.intensity);
    theme->SetString("mode", state->theme.mode == ThemeMode::Dark ? "dark" : state->theme.mode == ThemeMode::System ? "system" : "light");
    theme->SetInt("noise", state->theme.noise); theme->SetBool("dark", state->theme_dark);
    if (state->theme.palette) {
      const auto& p=*state->theme.palette;auto palette=CefDictionaryValue::Create();
      palette->SetInt("version",p.version);palette->SetInt("count",p.count);palette->SetInt("radius",p.radius);
      palette->SetInt("lightness",p.lightness);palette->SetInt("harmony",p.harmony);palette->SetInt("kind",p.kind);palette->SetInt("fill",p.fill);
      if(p.version==2){if(p.rotation!=0)palette->SetInt("rotation",p.rotation);auto circles=CefListValue::Create();for(size_t i=0;i<3;++i){auto c=CefDictionaryValue::Create();c->SetInt("hue",p.circles[i].hue);c->SetInt("distance",p.circles[i].distance);c->SetInt("size",p.circles[i].size);circles->SetDictionary(i,c);}palette->SetList("circles",circles);}
      theme->SetDictionary("palette",palette);
    }
    result->SetDictionary("theme", theme);
  }
  return result;
}
CefRefPtr<CefDictionaryValue> WorkspaceController::Snapshot() const {
  TRACE_EVENT0("cef.client", "Workspace.Snapshot");
  auto state = state_.lock();
  // Counts every full snapshot and its build time (not the JSON writing).
  struct Timer {
    State* state; std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ~Timer() {
      if (!state) return;
      ++state->snapshot_counters.snapshots;
      state->snapshot_counters.snapshot_microseconds += static_cast<std::uint64_t>(
          std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
    }
  } timer{state.get()};
  auto result = CefDictionaryValue::Create();
  result->SetInt("schemaVersion", 2); result->SetDouble("revision", revision_);
  result->SetDouble("treeRevision", static_cast<double>(tree_.revision));
  result->SetBool("workspaceEnabled", true); result->SetBool("ready", ready_);
  if (state && state->session && state->session->preferences) {
    // This window's layout, not the preference: Little Sol keeps its top bar.
    result->SetBool("sidebarAddressBar", state->sidebar_address);
    // The dedicated toolbar belongs to the active website.
    result->SetBool("developerPage", state->content && !state->little_window && !state->standalone_window && !ActiveProtectedMedia() &&
        DevelopmentPage(state->content->GetMainFrame()->GetURL().ToString()));
    result->SetString("searchEngine", state->session->preferences->Get().search_engine);
    result->SetDictionary("integrations", IntegrationSettingsDictionary(state->session->preferences->Get().integrations));
    result->SetBool("searchSuggestions", state->session->preferences->Get().search_suggestions);
    result->SetList("siteSearches", SiteSearchList(state->session->preferences->Get().site_searches));
    result->SetString("siteSearchActivation", state->session->preferences->Get().site_search_activation);
    result->SetDictionary("shortcutLabels", ShortcutLabels(state->session->preferences->Get()));
  }
  result->SetString("windowKind", state && state->standalone_window ? "standalone" : "workspace");
  if (state && state->little_window && session_) {
    auto destinations = CefListValue::Create();
    for (const auto& space : session_->workspace->tree.spaces) {
      auto item = CefDictionaryValue::Create();
      item->SetString("id", space.id);
      item->SetString("name", space.name);
      item->SetBool("sameProfile", space.profile == state->active_profile);
      destinations->SetDictionary(destinations->GetSize(), item);
    }
    auto little = CefDictionaryValue::Create();
    little->SetList("destinations", destinations);
    little->SetString("preferredSpace", state->initial_space);
    result->SetDictionary("littleWindow", little);
  }
  if (const auto update = ReadyUpdate(); !update.empty() && update.size() <= 40) result->SetString("updateReady", update);
  if (state && state->private_window) result->SetBool("privateWindow", true);
  if (state && state->translucent && state->backdrop != "none") {
    result->SetString("backdrop", state->backdrop);
    if (session_ && session_->preferences) result->SetInt("backdropTint", BackdropTint(session_->preferences->Get(), state->backdrop));
  }
  // Pinned extensions for the top bar (none in a private window: no extensions run there).
  const auto active_profile = ProfileForNode("");
  const auto pins = active_profile ? active_profile->pins : session_ ? session_->pinned_extensions : nullptr;
  if (state && !state->private_window && !ActiveProtectedMedia() && state->extensions && pins)
    result->SetList("pinnedExtensions", pins->Items(*state->extensions, state->WebContext()));
  result->SetBool("windowClosing", shutting_down_);
  result->SetBool("sidebarVisible", !state || state->sidebar_visible);
  result->SetBool("libraryOpen", state && state->library_open);
  if (state) result->SetString("librarySection", state->library_section);
  if (rail_pending_ || rail_running_) {
    // The page edge's glide for the shell's page card (page x in DIP, client area).
    auto glide = CefDictionaryValue::Create();
    auto easing = CefListValue::Create();
    glide->SetInt("id", rail_generation_);
    glide->SetInt("from", rail_from_ + kContentInset); glide->SetInt("to", rail_to_ + kContentInset);
    glide->SetInt("duration", kLibraryGlideMs);
    for (size_t i = 0; i < 4; ++i) easing->SetDouble(i, kLibraryGlideEasing[i]);
    glide->SetList("easing", easing);
    result->SetDictionary("libraryGlide", glide);
  }
  result->SetBool("sidebarResizing", state && state->sidebar_peek && state->sidebar_peek->is_resizing());
  result->SetInt("sidebarWidth", state && state->window ? SidebarWidth(state->sidebar_width,
      state->window->GetClientAreaBoundsInScreen().width) : kSidebarWidth);
  result->SetBool("windowMaximized", state && state->window && state->window->IsMaximized());
  result->SetBool("browserFullscreen",state && state->embedded && state->embedded->IsBrowserFullscreen());
  if (state && state->devtools_dock) if (auto dock = state->devtools_dock->Describe()) result->SetDictionary("devTools", dock);
  if (state && state->devtools_dock) if (auto device = state->devtools_dock->DescribeDevice()) result->SetDictionary("devicePreview", device);
  // Before the workspace worker returns, the Space list is still unknown.
  // Send it with the first ready snapshot so the shell can subscribe now.
  if (ready_) {
    auto spaces = CefListValue::Create();
    if (!state || !state->standalone_window) for (const auto& space : tree_.spaces) {
      auto row = CefDictionaryValue::Create();
      row->SetString("id", space.id); row->SetString("name", space.name); row->SetString("icon", space.icon);
      row->SetString("profileId", space.profile);
      row->SetInt("position", space.position); row->SetInt("hue", space.theme_hue); row->SetInt("intensity", space.theme_intensity);
      spaces->SetDictionary(spaces->GetSize(), row);
    }
    result->SetList("spaces", spaces); result->SetString("activeSpace", tree_.active_space);
  }
  result->SetString("activeProfile", state && state->standalone_window ? state->active_profile : BrowsingProfileId(tree_));
  auto profiles = CefListValue::Create();
  if (!state || !state->standalone_window) for (const auto& profile : tree_.profiles) {
    auto row = CefDictionaryValue::Create(); row->SetString("id",profile.id); row->SetString("name",profile.name);
    profiles->SetDictionary(profiles->GetSize(),row);
  }
  if (!state || !state->standalone_window) result->SetList("profiles",profiles);
  result->SetDictionary("theme", ThemeSnapshot()->GetDictionary("theme")->Copy(false));
  if (state && state->window) {
    const auto client = state->window->GetClientAreaBoundsInScreen();
    SetWorkspaceGeometry(result, state, client);
  }
  result->SetString("error", error_); result->SetString("activeId", tree_.active_id);
  result->SetString("notice", notice_); result->SetInt("noticeId", notice_id_);
  if (state && state->downloads) {
    result->SetList("downloads", state->downloads->List());
    result->SetInt("downloadsStarted", state->downloads->started());
  }
  if (state) result->SetInt("shellExtensions", state->shell_extensions);
  result->SetBool("probeMode", state && state->probe);
  result->SetBool("workspaceProbe", state && state->workspace_probe);
  result->SetBool("organizationProbe", state && state->organization_probe);
  result->SetBool("paletteProbe",state&&state->palette_probe);
  if (state && state->sidebar_perf_probe) result->SetDictionary("perfCounters", SnapshotCountersDictionary(*state));
  result->SetBool("browsingProbe", state && state->browsing_probe);
  result->SetBool("downloadsProbe", state && state->downloads_probe);
  if (state && state->probe && state->menu_translate_offer) result->SetBool("translationOfferProbe", true);
  if (state && state->lifecycle_probe) {
    result->SetString("lifecycleMode", state->lifecycle_mode);
    result->SetInt("lifecycleArmedCount", static_cast<int>(state->lifecycle_armed.size()));
    result->SetInt("lifecycleInspections", state->lifecycle_inspections);
    result->SetInt("windowCloseCancelled", state->window_close_cancelled);
  }
  result->SetBool("browsingPreserved", state && state->browsing_preserved);
  result->SetInt("popupCount", state ? static_cast<int>(state->popup_browsers.size()) : 0);
  result->SetBool("organizationArmed", state && state->organization_armed);
  result->SetInt("organizationUnloadDecisions", state ? state->organization_unload_decisions : 0);
  result->SetInt("newTabRequest", new_tab_request_);
  result->SetInt("addressRequest", address_request_);
  if (sidebar_request_) {
    auto request = CefDictionaryValue::Create(); request->SetInt("id", sidebar_request_); request->SetString("action", sidebar_action_);
    result->SetDictionary("sidebarRequest", request);
  }
  auto content = state ? state->content : nullptr;
  const auto mount = protected_media_mounts_.find(tree_.active_id);
  const bool protected_page = mount != protected_media_mounts_.end() && !HasLinkPeek();
  const auto player = protected_page && content && session_->protected_media
      ? session_->protected_media->Get(content->GetIdentifier()) : nullptr;
  if (auto peek=DescribeLinkPeek()) result->SetDictionary("linkPeek",peek);
  if (auto media=DescribeMedia()) result->SetList("media",media);
  if (integration_previews_ && state && !state->private_window) {
    const auto profile = BrowsingProfileId(tree_);
    auto meetings = CefListValue::Create();
    auto unread = CefListValue::Create();
    std::set<std::string> reminders;
    for (const auto& n : tree_.nodes) {
      if (!n.pinned || n.folder || n.archived || BrowsingProfileId(tree_, n.id) != profile) continue;
      const auto target = PreviewTarget(n.url);
      const auto provider = target ? LiveIntegration(*target) : std::nullopt;
      if (!provider || !BrowserIntegrationEnabled(state, provider->id)) continue;
      const auto cached = integration_previews_->SidebarIndicator(*target);
      if (!cached) continue;
      const auto entries = cached->GetList("items");
      if (provider->IsMail()) {
        if (unread->GetSize() < 96 && (cached->GetBool("unread") || (entries && entries->GetSize())))
          unread->SetString(unread->GetSize(), n.id);
        continue;
      }
      const bool restored = !cached->HasKey("revision");
      const bool actionable = !restored && n.favorite && reminders.insert(*target).second;
      for (size_t i = 0; entries && i < entries->GetSize(); ++i) {
        const auto item = entries->GetDictionary(i);
        if (!item || item->GetBool("reminderDismissed") || !item->HasKey("startAt") || item->GetDouble("endAt") <= item->GetDouble("startAt")) continue;
        auto meeting = CefDictionaryValue::Create();
        if (meetings->GetSize() >= 96) break;
        if (!actionable || !item->HasKey("join")) meeting->SetBool("tileOnly", true);
        meeting->SetString("id", n.id);
        meeting->SetString("title", item->GetString("title"));
        meeting->SetDouble("start", item->GetDouble("startAt"));
        meeting->SetDouble("end", item->GetDouble("endAt"));
        meeting->SetDouble("expires", restored ? (std::time(nullptr) + 90) * 1000.0 : cached->GetDouble("expiresAt"));
        meeting->SetInt("revision", cached->GetInt("revision"));
        meeting->SetInt("index", static_cast<int>(i));
        meetings->SetDictionary(meetings->GetSize(), meeting);
      }
    }
    if (unread->GetSize()) result->SetList("mailUnread", unread);
    if (meetings->GetSize()) result->SetList("meetings", meetings);
  }
  if (x_unread_) if (const auto count = x_unread_->count()) result->SetInt("xUnread", *count);
  if (reddit_unread_) if (const auto count = reddit_unread_->count()) result->SetInt("redditUnread", *count);
  if (whatsapp_unread_) if (const auto count = whatsapp_unread_->count()) result->SetInt("whatsappUnread", *count);
  result->SetBool("canGoBack", protected_page ? player && player->back : content && content->CanGoBack());
  result->SetBool("canGoForward", protected_page ? player && player->forward : content && content->CanGoForward());
  const bool crashed = content && crashed_.contains(content->GetIdentifier());
  result->SetBool("activeCrashed", crashed);
  result->SetBool("isLoading", protected_page ? !player || player->loading :
      content && !crashed && (content->IsLoading() || !loaded_.contains(content->GetIdentifier())));
  std::string address = protected_page ? (player ? player->url : mount->second) :
      crashed ? last_urls_.at(content->GetIdentifier()) : content ? content->GetMainFrame()->GetURL().ToString() : HasLinkPeek() ? link_peek_url_ : "";
  // A reader page shows its article's address (reader/reader_mode.h).
  if (content && !protected_page && !crashed && IsReaderUrl(address)) {
    if (const auto source = ReaderSourceUrl(content)) address = *source;
    result->SetBool("reader", true);
  }
  result->SetString("url", address);
  if (protected_page) result->SetBool("protectedMedia", true);
  // The active page's zoom when it is not 100% (the address bar's badge).
  if (content && !crashed && !protected_page) {
    if (auto offer = DescribePageTranslationOffer(state, content)) result->SetDictionary("translationOffer", offer);
    else if (KeepTranslationGlobeWhileChecking(state, content)) result->SetBool("translationPending", true);
    if (const auto zoom = PageZoomBadge(content->GetHost()->GetZoomLevel())) result->SetInt("zoom", *zoom);
  }
  auto nodes = CefListValue::Create();
  std::map<std::string,const SplitGroup*> split_members;
  const auto split_visible = OrderedTabsForSpace(tree_,tree_.active_space);
  for (const auto& split : tree_.splits) if (std::find(split_visible.begin(),split_visible.end(),split.anchor) != split_visible.end())
    for (const auto& page : split.pages) split_members[page] = &split;
  for (const auto& split:tree_.archived_splits) for (const auto& page : split.pages) split_members[page] = &split;
  if (auto split = DescribeSplitView()) result->SetDictionary("splitView",split);
  for (size_t i = 0; i < tree_.nodes.size(); ++i) {
    const auto& node = tree_.nodes[i]; auto row = CefDictionaryValue::Create();
    // Archived tabs are not part of the workspace on screen: the Archive panel
    // asks for them (ArchiveSnapshot). They made up most of a long-used tree.
    if (node.archived) continue;
    if (node.favorite && node.profile != BrowsingProfileId(tree_)) continue;
    row->SetString("id", node.id); row->SetString("parentId", node.parent); row->SetString("space", node.space);
    row->SetString("kind", node.folder ? "folder" : "tab"); row->SetString("title", node.title);
    if (const auto member = split_members.find(node.id); member != split_members.end())
      DescribeSplitMembership(row,*member->second,node.id != member->second->anchor && !node.favorite);
    row->SetString("url", node.url); row->SetInt("position", node.position);
    row->SetBool("pinned", node.pinned); row->SetBool("expanded", node.expanded);
    row->SetBool("favorite", node.favorite); row->SetBool("archived", node.archived); row->SetDouble("archivedAt", static_cast<double>(node.archived_at));
    if (node.x_badge_hidden) row->SetBool("xBadgeHidden", true);
    if (node.keep_loaded) row->SetBool("keepLoaded", true);
    if (node.folder && !node.icon.empty()) row->SetString("folderIcon", node.icon);
    if (node.folder && node.icon == kLiveGitHubIcon && node.pinned && !node.favorite) row->SetDictionary("liveFolder", DescribeLiveFolder(node));
    // A page loaded by a sidebar hover looks unloaded until it is opened (PreloadSaved).
    const auto live = preloading_.contains(node.id) ? sessions_.end() : sessions_.find(node.id);
    const bool failed = live != sessions_.end() && crashed_.contains(live->second->GetIdentifier());
    const auto protected_tab = IsProtectedMedia(node.id) && live != sessions_.end()
        ? session_->protected_media->Get(live->second->GetIdentifier()) : nullptr;
    const auto current = IsProtectedMedia(node.id) ? node.url : failed ? last_urls_.at(live->second->GetIdentifier()) :
        live != sessions_.end() ? PageAddress(live->second) : node.url;
    const bool reader = live != sessions_.end() && !failed && IsReaderUrl(live->second->GetMainFrame()->GetURL().ToString());
    row->SetBool("crashed", failed);
    if (live != sessions_.end() && !failed && !reader && !IsProtectedMedia(node.id) && DevelopmentPage(current))
      row->SetBool("developerPage", true);
    bool camera = false, microphone = false;  // Live camera/microphone use.
    if (live != sessions_.end() && state)
      if (const auto media = state->media_access.find(live->second->GetIdentifier()); media != state->media_access.end())
        std::tie(camera, microphone) = media->second;
    row->SetBool("mediaCamera", camera); row->SetBool("mediaMicrophone", microphone);
    row->SetBool("muted", protected_tab ? protected_tab->muted : live != sessions_.end() && live->second->GetHost()->IsAudioMuted());
    // A protected tab is audible when the helper reports sound. Playback counts
    // only while Sol muted the tab, so its muted icon stays to unmute it. Silent
    // previews (Netflix's autoplaying trailers) no longer show a sound icon.
    row->SetBool("audible", protected_tab ? protected_tab->audible ||
        (protected_tab->muted && protected_tab->media && protected_tab->media->GetBool("playing")) :
        live != sessions_.end() && state && state->audible_frames.contains(live->second->GetIdentifier()));
    row->SetBool("customTitle", node.custom_title);
    const auto title = page_titles_.find(node.id);
    if (protected_tab) {
      row->SetString("mediaService", protected_tab->service->id);
      row->SetBool("mediaPlaying", protected_tab->media ? protected_tab->media->GetBool("playing") : protected_tab->audible);
    }
    const auto track = protected_tab && protected_tab->media ? protected_tab->media->GetString("title") : CefString{};
    if (!track.empty()) {
      if (std::string_view(protected_tab->service->id) == "spotify") {
        row->SetString("pageTitle", CefString(ProtectedMediaTrackLabel(
            track.ToString16(), protected_tab->media->GetString("artist").ToString16())));
      } else {
        row->SetString("pageTitle", track);
      }
    } else if (live != sessions_.end() && title != page_titles_.end() && title->second.url == current)
      row->SetString("pageTitle", title->second.text);
    else if (current.empty() || current == "about:blank" || SamePageUrl(current, node.url))
      row->SetString("pageTitle", node.page_title);
    // Live documents have their own selection. Only saved or not-yet-committed
    // tabs use the host fallback directly.
    const auto favicons = FaviconsForNode(node.id);
    if (favicons) {
      std::optional<std::string> icon;
      if (live != sessions_.end() && !failed) {
        icon = favicons->PageUrl(live->second->GetIdentifier());
        if (!icon && (protected_tab || current.empty() || current == "about:blank" || reader)) icon = favicons->Url(FaviconKeyForCefUrl(node.url));
      } else {
        icon = favicons->EntryUrl(node.id, node.url);
        if (!icon) icon = favicons->Url(FaviconKeyForCefUrl(node.url));
      }
      if (icon) row->SetString("favicon", *icon);
    }
    row->SetString("currentUrl", current);
    // Still "closing" while its archive is being saved, so the row never
    // reappears between the page closing and the archived snapshot. An idle
    // unload (auto_closing_ alone) keeps its row, so it is not "closing":
    // the sidebar would hide the Today row until the page is gone. Auto
    // archive reserves its pages first, which covers that case.
    row->SetBool("closing", closing_.contains(node.id) || archiving_.contains(node.id) ||
      (session_ && session_->auto_archive && session_->auto_archive->Reserved(node.id)));
    // Arc: a tab with a Link Peek (shown or parked) carries the preview's icon.
    const auto parked = parked_peeks_.find(node.id);
    const std::string peek = node.id == link_peek_opener_ && HasLinkPeek() ? link_peek_id_ : parked != parked_peeks_.end() ? parked->second.id : "";
    if (const auto preview = peek.empty() ? nullptr : LiveBrowser(peek)) {
      const auto peek_title = page_titles_.find(peek); row->SetString("peekTitle", peek_title != page_titles_.end() ? peek_title->second.text : "");
      const auto peek_profile = ProfileForBrowser(state,preview);
      const auto peek_icons = peek_profile ? peek_profile->favicons : favicons;
      if (peek_icons) if (const auto url = peek_icons->PageUrl(preview->GetIdentifier())) row->SetString("peekFavicon", *url);
      row->SetBool("peek", true);
    }
    row->SetBool("live", live != sessions_.end()); nodes->SetDictionary(nodes->GetSize(), row);
  }
  result->SetList("nodes", nodes);
  return result;
}
// The one archive of every Space, for the Archive panel (and probes): rows in
// the snapshot's node format. Archived tabs have no page: nothing is live.
CefRefPtr<CefListValue> WorkspaceController::ArchiveSnapshot() const {
  const auto state = state_.lock();
  auto rows = CefListValue::Create();
  std::map<std::string,const SplitGroup*> split_members;
  for (const auto& split : tree_.archived_splits) for (const auto& page : split.pages) split_members[page] = &split;
  for (const auto& node : tree_.nodes) {
    if (!node.archived || node.folder) continue;
    auto row = CefDictionaryValue::Create();
    row->SetString("id", node.id); row->SetString("parentId", node.parent); row->SetString("space", node.space);
    row->SetString("kind", "tab"); row->SetString("title", node.title); row->SetString("url", node.url);
    row->SetInt("position", node.position); row->SetBool("pinned", false); row->SetBool("expanded", node.expanded);
    row->SetBool("favorite", false); row->SetBool("archived", true); row->SetDouble("archivedAt", static_cast<double>(node.archived_at));
    row->SetBool("live", false); row->SetBool("closing", false); row->SetString("currentUrl", node.url);
    row->SetBool("customTitle", node.custom_title); row->SetString("pageTitle", node.page_title);
    if (const auto member = split_members.find(node.id); member != split_members.end())
      DescribeSplitMembership(row,*member->second,node.id != member->second->anchor);
    const auto favicons = FaviconsForNode(node.id);
    if (favicons) if (const auto icon = favicons->Url(FaviconKeyForCefUrl(node.url))) row->SetString("favicon", *icon);
    rows->SetDictionary(rows->GetSize(), row);
  }
  return rows;
}
bool WorkspaceController::IsArchived(const std::string& id) const {
  return std::any_of(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id && n.archived && !n.folder; });
}
int WorkspaceController::ArchivedCount() const {
  return static_cast<int>(std::count_if(tree_.nodes.begin(), tree_.nodes.end(), [](const auto& n) { return n.archived && !n.folder; }));
}
void WorkspaceController::ReceiveSharedTree(const TreeSnapshot& incoming) {
  if (stopped_ || shutting_down_) return;
  TreeResult result; result.snapshot = incoming;
  if (ready_ || (state_.lock() && state_.lock()->secondary_window)) {
    KeepWindowSelection(result.snapshot, tree_);
  }
  if (!ready_) if (auto state = state_.lock(); state && !state->initial_space.empty())
    if (std::any_of(incoming.spaces.begin(), incoming.spaces.end(), [&](const auto& s) { return s.id == state->initial_space; }))
      result.snapshot.active_space = state->initial_space;
  if (!ready_) if (auto state = state_.lock(); state && !state->initial_tab.empty()) {
    const auto visible = OrderedTabsForSpace(incoming, result.snapshot.active_space);
    if (std::find(visible.begin(), visible.end(), state->initial_tab) != visible.end()) result.snapshot.active_id = state->initial_tab;
    else
    for (const auto& space : incoming.spaces) {
      const auto tabs = OrderedTabsForSpace(incoming, space.id);
      if (std::find(tabs.begin(), tabs.end(), state->initial_tab) != tabs.end()) {
        result.snapshot.active_space = space.id; result.snapshot.active_id = state->initial_tab; break;
      }
    }
  }
  Complete(std::move(result), {}, true);
}
void WorkspaceController::CompleteMetadata(TreeResult result, Reply done) {
  if (result) {
    session_->PublishTree(data_, result.snapshot, this);
    KeepWindowSelection(result.snapshot, tree_);
  }
  Complete(std::move(result), std::move(done), true);
}
void WorkspaceController::Complete(TreeResult result, Reply done, bool shared) {
  if (stopped_) return;
  if (!result) {
    if (!done) { error_ = result.error; Publish(); }
    else done(result.code, result.error, nullptr);
    return;
  }
  const bool initial = !ready_;
  if (!shared && session_) session_->PublishTree(data_, result.snapshot, this);
  const auto previous_space = tree_.ActiveSpace() ? *tree_.ActiveSpace() : Space{};
  if (!ready_ || result.snapshot.revision >= tree_.revision) tree_ = std::move(result.snapshot);
  if (const auto state = state_.lock(); state && !state->standalone_window && !SelectBrowsingProfile(state, BrowsingProfileId(tree_))) {
    error_ = "Cannot open this browsing profile"; Publish();
    if (done) done(500,error_,nullptr);
    return;
  }
  if (initial) if (auto state = state_.lock()) state->sidebar_width = tree_.sidebar_width;
  // Each space has its own theme: apply it on start and when the space changes.
  if (const auto* space = tree_.ActiveSpace(); space && (!preserve_theme_preview_ || space->id!=themed_space_) && (initial || space->id != themed_space_ ||
      std::tie(space->theme_hue, space->theme_intensity, space->theme_mode, space->theme_noise,space->theme_palette) !=
      std::tie(previous_space.theme_hue, previous_space.theme_intensity, previous_space.theme_mode, previous_space.theme_noise,previous_space.theme_palette))) if (auto state = state_.lock()) {
    themed_space_ = space->id;
    state->theme = {space->theme_hue, space->theme_intensity, static_cast<ThemeMode>(space->theme_mode), space->theme_noise,space->theme_palette};
    ApplyTheme(state); RememberTheme(state);
  }
  // Pages whose entries are gone (a deleted space) close without saving.
  std::vector<CefRefPtr<CefBrowser>> orphaned;
  for (const auto& [id, browser] : sessions_)
    if (!IsPeekPage(id) && !closing_.contains(id) && std::none_of(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; }))
      orphaned.push_back(browser);
  for (auto& browser : orphaned) CloseBrowserWithDialogs(state_, browser, true);
  // A parked preview goes with its source tab (closed, archived, deleted).
  std::vector<std::string> abandoned;
  for (const auto& [source, parked] : parked_peeks_)
    if (std::none_of(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == source && !n.archived; })) abandoned.push_back(source);
  for (const auto& source : abandoned) CloseParkedPeek(source);
  // A cold start loads no saved page: every startup mode begins on the empty tab ("restore" keeps
  // the sidebar and the space on screen; pages load when selected).
  if (initial) if (const auto state = state_.lock(); state && !state->probe && !state->secondary_window) tree_.active_id.clear();
  ready_ = true; error_.clear(); ApplyStartup(); EnsureActive(); Publish();
  if (initial) if (auto state = state_.lock()) {
    RefreshShortcuts(state);
    SetSidebarVisible(state->sidebar_visible);
    if (state->sidebar_peek) state->sidebar_peek->Preload();
  }
  if (done) { auto snapshot = Snapshot(); snapshot->SetString("createdId", result.created_id); done(0, "", snapshot); }
  DrainExternalUrls();
}
void WorkspaceController::ApplyStartup() {
  const auto state = state_.lock();
  if (startup_applied_ || !ready_ || !state || !state->embedded || !state->window || !session_ || !session_->preferences) return;
  startup_applied_ = true;
  if (state->probe || state->secondary_window || state->standalone_window || !external_pending_.empty()) return;
  const auto& preferences = session_->preferences->Get();
  if (preferences.startup == "newTab") { tree_.active_id.clear(); OpenNewTab(); }
  else if (preferences.startup == "homepage" && UrlAllowed(preferences.homepage)) {
    tree_.active_id.clear();
    const auto visible = OrderedTabsForSpace(tree_,tree_.active_space);
    for (const auto& node : tree_.nodes) if (node.url == preferences.homepage &&
        std::find(visible.begin(),visible.end(),node.id) != visible.end()) {
      TreeCommand activate{TreeAction::Activate}; activate.id = node.id; Dispatch(activate,{},true); return;
    }
    OpenLink(preferences.homepage,true);
  }
}
void WorkspaceController::ImportZen(const TreeSnapshot& incoming, Reply done, bool first_run) {
  auto state = state_.lock();
  if (state && state->standalone_window) { done(403, "Import requires a workspace window", nullptr); return; }
  if (!ready_ || stopped_ || shutting_down_ || !state || !worker_) { done(409, "Workspace is not ready", nullptr); return; }
  const auto stamp = std::to_string(GetTickCount64());
  const auto backup = state->profile / "BrowserData" / "import-backups" / stamp / "workspace.sqlite3";
  ++pending_commands_;
  worker_->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce([](std::shared_ptr<WorkspaceController> self, TreeSnapshot incoming, std::filesystem::path backup, Reply done, bool first_run) {
    auto result = self->data_->store->Import(incoming, backup, first_run);
    CefPostTask(TID_UI, base::BindOnce([](std::shared_ptr<WorkspaceController> self, TreeResult result, Reply done) {
      --self->pending_commands_; self->Complete(std::move(result), std::move(done));
    }, self, std::move(result), std::move(done)));
  }, shared_from_this(), incoming, backup, std::move(done), first_run)));
}
void WorkspaceController::AddWaitingTabs(std::vector<std::pair<std::string, std::string>> titles_and_urls, Reply done) {
  if (titles_and_urls.empty()) { done(0, "", Snapshot()); return; }
  if (!ready_ || stopped_ || shutting_down_ || !worker_) { done(409, "Workspace is not ready", nullptr); return; }
  // A new Today tab goes on top, so the last one is added first.
  TreeCommand command{TreeAction::CreateTab};
  command.title = std::move(titles_and_urls.back().first);
  command.url = std::move(titles_and_urls.back().second);
  titles_and_urls.pop_back();
  Dispatch(std::move(command), [weak = weak_from_this(), rest = std::move(titles_and_urls), done](
      int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) mutable {
    const auto self = weak.lock();
    if (code || !self || rest.empty()) { done(code, error, snapshot); return; }
    self->AddWaitingTabs(std::move(rest), std::move(done));
  }, true);
}
void WorkspaceController::ApplySyncedTree(TreeSnapshot next, std::int64_t revision, std::function<void(bool)> done) {
  auto state = state_.lock();
  if (!ready_ || stopped_ || shutting_down_ || !state || !worker_ || state->standalone_window || state->private_window) { done(false); return; }
  ++pending_commands_;
  worker_->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce([](std::shared_ptr<WorkspaceController> self, TreeSnapshot next,
                                                                            std::int64_t revision, std::function<void(bool)> done) {
    auto result = self->data_->store->ApplySynced(next, revision);
    CefPostTask(TID_UI, base::BindOnce([](std::shared_ptr<WorkspaceController> self, TreeResult result, std::function<void(bool)> done) {
      --self->pending_commands_;
      const bool ok = static_cast<bool>(result);
      self->CompleteMetadata(std::move(result), [done, ok](int, const std::string&, CefRefPtr<CefDictionaryValue>) { done(ok); });
    }, self, std::move(result), std::move(done)));
  }, shared_from_this(), std::move(next), revision, std::move(done))));
}
void WorkspaceController::Dispatch(TreeCommand command, Reply done, bool internal, bool exact_activation) {
  if (LittleWindowRejects(command)) { if (done) done(409, "Little Sol holds one page", nullptr); return; }
  if (command.action == TreeAction::SwitchSpace || command.action == TreeAction::DeleteSpace) {
    // A space opens on a page that is already loaded, or on the empty tab: after a cold start
    // nothing is loaded from the saved sidebar until you select it. A page loaded only by a
    // sidebar hover is not one: the user never opened it (user report 2026-11-26: point at a
    // pinned tab, switch spaces and back, and that tab was selected).
    command.live_nodes.emplace();
    for (const auto& [id, browser] : sessions_)
      if (!closing_.contains(id) && !preloading_.contains(id)) command.live_nodes->push_back(id);
  }
  const bool leaving=command.action==TreeAction::Activate || command.action==TreeAction::SwitchSpace || command.action==TreeAction::CreateSpace ||
    command.action==TreeAction::Restore || command.action==TreeAction::DeleteSpace || (command.action==TreeAction::CreateTab && command.value);
  if (HasLinkPeek() && leaving && !(link_peek_promoting_ && command.action==TreeAction::CreateTab && command.id==link_peek_id_)) {
    // Selecting the preview's own source tab keeps everything as it is.
    if (command.action==TreeAction::Activate && command.id==link_peek_opener_) { if (done) done(0,"",Snapshot()); return; }
  }
  // Leaving the source tab parks its preview with it; it returns with the tab.
  if (HasLinkPeek() && leaving && !(link_peek_promoting_ && command.action==TreeAction::CreateTab && command.id==link_peek_id_) && !ParkLinkPeek()) {
    DismissLinkPeek([weak=weak_from_this(),command,done,internal,exact_activation](bool closed) {
      if (auto self=weak.lock()) { if (closed) self->Dispatch(command,done,internal,exact_activation); else if (done) done(409,"Close cancelled; preview kept",self->Snapshot()); }
    }); return;
  }
  if (command.action == TreeAction::Activate && !exact_activation) for (const auto& split : tree_.splits) if (split.anchor == command.id) {
    const auto remembered = split_focus_.find(split.anchor);
    if (remembered != split_focus_.end() && split.Contains(remembered->second)) command.id = remembered->second;
    break;
  }
  SelectionTiming selection;
  if (command.action == TreeAction::Activate)
    if (auto s = state_.lock(); s && (s->evidence.is_open() || s->tab_trace.is_open())) {
      static uint64_t next_id = 0;  // All selections are dispatched on the UI thread.
      selection.id = ++next_id;
      selection.requested = SelectionClock::now();
      auto details = CefDictionaryValue::Create();
      details->SetDouble("switch_id", static_cast<double>(selection.id));
      s->Record("tab_switch_requested", details);
    }
  const auto node = command.action == TreeAction::Activate ? std::find_if(tree_.nodes.begin(), tree_.nodes.end(),
      [&](const auto& item) { return item.id == command.id; }) : tree_.nodes.end();
  const auto space = node == tree_.nodes.end() ? tree_.spaces.end() : std::find_if(tree_.spaces.begin(), tree_.spaces.end(),
      [&](const auto& item) { return item.id == tree_.active_space; });
  // Same-Space selection changes presentation and recovery metadata. A tree
  // change already in progress here still uses the serialized selection path.
  bool immediate = node != tree_.nodes.end() && space != tree_.spaces.end() &&
      (internal || command.expected_revision == tree_.revision) &&
      (command.space.empty() || command.space == space->id) && CanSelectInSpace(tree_, *node, *space) &&
      ready_ && !stopped_ && !shutting_down_ && !pending_commands_ && !closing_commits_ && !profile_changing_ &&
      !closing_.contains(command.id) && !moving_unloads_.contains(command.id) && !archiving_.contains(command.id) &&
      !auto_closing_.contains(command.id) && !profile_closing_.contains(command.id);
  if (immediate && session_) {
    // A shared tree edit or profile transition can invalidate this window's
    // view before the result has propagated to it.
    for (const auto& peer : session_->Windows()) {
      const auto* workspace = peer->workspace.get();
      if (peer->workspace_data == data_ && workspace && workspace != this &&
          (workspace->pending_commands_ || workspace->profile_changing_ || workspace->closing_commits_)) {
        immediate = false;
        break;
      }
    }
    if (data_ == session_->workspace && session_->auto_archive && session_->auto_archive->Reserved(command.id))
      immediate = false;
  }
  TreeSnapshot window;
  window.active_space = tree_.active_space;
  window.active_id = tree_.active_id;
  window.spaces = tree_.spaces;
  // The deferred write can revalidate this selection against a newer tree.
  if (immediate) command.expected_revision = tree_.revision;
  if (!command.url.empty()) {
    const auto title = page_titles_.find(command.id);
    if (title != page_titles_.end() && SamePageUrl(title->second.url, command.url)) command.page_title = title->second.text;
  }
  if (!immediate) ++pending_commands_;
  if (selection.Enabled()) selection.posted = SelectionClock::now();
  const bool queued = worker_->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce(
      [](std::shared_ptr<WorkspaceController> self, TreeCommand command, Reply done, bool rebase,
         bool immediate,
         SelectionTiming selection, TreeSnapshot window) {
        double cpu_before = 0;
        if (selection.Enabled()) {
          selection.worker_started = SelectionClock::now();
          cpu_before = SelectionThreadCpuMs();
        }
        if (rebase) command.expected_revision = self->data_->store->Read().snapshot.revision;
        if (selection.Enabled() && rebase)
          selection.rebase_ms = SelectionMillis(selection.worker_started, SelectionClock::now());
        auto result = self->data_->store->Apply(command, &window, selection.Enabled() ? &selection.database : nullptr, immediate);
        if (selection.Enabled()) {
          selection.store_finished = SelectionClock::now();
          selection.worker_cpu_ms = SelectionThreadCpuMs() - cpu_before;
        }
        if (immediate) {
          if (!selection.Enabled() && (result || result.code == 409)) return;
          result.snapshot = {};
        }
        CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, TreeResult result, Reply done,
            SelectionTiming selection, std::string changed_destination, bool immediate, std::string selected) {
          if (auto owner = weak.lock()) {
            if (selection.Enabled()) if (auto s = owner->state_.lock()) {
              const auto received = SelectionClock::now();
              auto details = CefDictionaryValue::Create();
              details->SetDouble("switch_id", static_cast<double>(selection.id));
              details->SetBool("presented_immediately", immediate);
              details->SetDouble("commit_ms", SelectionMillis(selection.requested, received));
              details->SetDouble("dispatch_ms", SelectionMillis(selection.requested, selection.posted));
              details->SetDouble("worker_queue_ms", SelectionMillis(selection.posted, selection.worker_started));
              details->SetDouble("store_ms", SelectionMillis(selection.worker_started, selection.store_finished));
              details->SetDouble("ui_queue_ms", SelectionMillis(selection.store_finished, received));
              details->SetDouble("worker_cpu_ms", selection.worker_cpu_ms);
              details->SetDouble("rebase_ms", selection.rebase_ms);
              details->SetDouble("db_begin_ms", selection.database.begin_ms);
              details->SetDouble("db_read_ms", selection.database.read_ms);
              details->SetDouble("db_load_validation_ms", selection.database.load_validation_ms);
              details->SetDouble("db_change_ms", selection.database.change_ms);
              details->SetDouble("db_validation_ms", selection.database.validation_ms);
              details->SetDouble("db_write_ms", selection.database.write_ms);
              details->SetDouble("db_commit_ms", selection.database.commit_ms);
              details->SetBool("success", static_cast<bool>(result)); s->Record("tab_switch_committed", details);
            }
            if (immediate) {
              if (!result && result.code != 409 && owner->tree_.active_id == selected && !owner->shutting_down_) {
                owner->error_ = "Cannot save tab selection"; owner->Publish();
              }
              return;
            }
            const bool saved = static_cast<bool>(result);
            --owner->pending_commands_; owner->Complete(std::move(result), std::move(done));
            if (saved && !changed_destination.empty()) owner->SavePageTitle(changed_destination);
          }
        }, std::weak_ptr<WorkspaceController>(self), std::move(result), std::move(done), selection,
            command.url.empty() ? std::string{} : command.id, immediate, immediate ? command.id : std::string{}));
      }, shared_from_this(), std::move(command), immediate ? Reply{} : done,
         internal && !immediate, immediate, selection, std::move(window))));
  if (!queued) {
    if (!immediate) --pending_commands_;
    if (done) done(503, "Workspace worker unavailable", nullptr);
    return;
  }
  if (immediate) {
    tree_.active_id = node->id;
    space->active_id = node->id;
    node->last_active_at = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if (selection.Enabled()) if (auto s = state_.lock()) {
      auto details = CefDictionaryValue::Create();
      details->SetDouble("switch_id", static_cast<double>(selection.id));
      details->SetDouble("accept_ms", SelectionMillis(selection.requested, SelectionClock::now()));
      s->Record("tab_switch_accepted", details);
    }
    error_.clear();
    EnsureActive(); Publish();
    if (done) {
      auto snapshot = Snapshot();
      snapshot->SetString("createdId", "");
      done(0, "", snapshot);
    }
  }
}
CefRefPtr<CefBrowser> WorkspaceController::LiveBrowser(const std::string& id) const {
  const auto found = sessions_.find(id); return found == sessions_.end() ? nullptr : found->second;
}
void WorkspaceController::OnPageActivationRequested(int browser_id) {
  const auto state = state_.lock();
  const auto binding = browser_nodes_.find(browser_id);
  if (!state || !state->window || !ready() || profile_changing_ || native_page_activation_pending_ || binding == browser_nodes_.end()) return;
  if (state->command_bar && state->command_bar->is_presented() &&
      GetForegroundWindow() == state->command_bar->window()) return;
  const auto id = binding->second;
  // A request posted before the switch may arrive while the new page is still painting.
  if (state->embedded && state->embedded->BlocksPageActivation(browser_id) && id != tree_.active_id) return;
  if (state->probe) {
    auto data = CefDictionaryValue::Create(); data->SetInt("browser_id", browser_id); data->SetBool("active", id == tree_.active_id);
    state->Record("page_activation_requested", data);
  }
  if (closing_.contains(id) || moving_unloads_.contains(id) || archiving_.contains(id) ||
      auto_closing_.contains(id) || crashed_.contains(browser_id) || IsPeekPage(id)) return;
  // A page loaded only by a sidebar hover cannot select itself: Chrome raises a
  // new child window after creating it, which reads as Activate() (user report
  // 2026-11-16: "pointed at it, it opened, the sidebar selection moved").
  if (preloading_.contains(id)) {
    if (state->probe) { auto data = CefDictionaryValue::Create(); data->SetString("id", id); state->Record("preload_activation_ignored", data); }
    return;
  }

  // The page on screen has nothing to raise while a popup of its window has the keyboard. The request is
  // posted: a click in the top bar focuses the page, and an extension popup opened by that click was up
  // before the request ran, lost activation to the window and closed (user report 2026-12-27).
  if (id == tree_.active_id && PopupOwnerIsForeground(state->window)) {
    if (state->probe) state->Record("page_activation_kept_popup");
    return;
  }
  if (state->window->IsMinimized()) state->window->Restore();
  if (GetForegroundWindow() != state->window->GetWindowHandle()) state->window->Activate();
  if (id == tree_.active_id) return;

  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& node) { return node.id == id; });
  if (node == tree_.nodes.end() || node->archived) return;
  TreeCommand activate{TreeAction::Activate};
  activate.id = id;
  if (node->favorite && node->profile != BrowsingProfileId(tree_)) {
    auto space = std::find_if(tree_.spaces.begin(), tree_.spaces.end(), [&](const auto& space) {
      return space.profile == node->profile && space.active_id == id;
    });
    if (space == tree_.spaces.end()) space = std::find_if(tree_.spaces.begin(), tree_.spaces.end(), [&](const auto& space) {
      return space.profile == node->profile;
    });
    if (space == tree_.spaces.end()) return;
    activate.space = space->id;
  }
  // The native request names a specific page, including a split anchor whose
  // sidebar row would normally reopen the last focused pane instead.
  if (const auto* split = SelectedSplit(); split && split->Contains(id) &&
      !expanded_split_pane_.empty() && expanded_split_pane_ != id) expanded_split_pane_.clear();
  native_page_activation_pending_ = true;
  Dispatch(std::move(activate), [weak = weak_from_this()](int, const std::string&, CefRefPtr<CefDictionaryValue>) {
    // CEF queues BrowserView focus while applying the selection. Keep its
    // resulting native activation messages within this same focus handoff.
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak) {
      if (const auto self = weak.lock()) self->native_page_activation_pending_ = false;
    }, weak));
  }, true, true);
}
std::shared_ptr<BrowsingProfile> WorkspaceController::ProfileForNode(const std::string& id) const {
  const auto state = state_.lock();
  if (!state || state->private_window || !session_ || !session_->profiles) return nullptr;
  if (IsPeekPage(id)) {
    if (const auto opener = LiveBrowser(link_peek_opener_)) return ProfileForBrowser(state,opener);
  }
  return session_->profiles->Get(state, state->standalone_window ? state->active_profile : BrowsingProfileId(tree_,id));
}
std::shared_ptr<FaviconCache> WorkspaceController::FaviconsForNode(const std::string& id) const {
  const auto state = state_.lock();
  if (!state) return nullptr;
  if (state->private_window || !session_ || !session_->profiles) return state->favicons;
  if (IsPeekPage(id)) {
    if (const auto opener = LiveBrowser(link_peek_opener_))
      if (const auto profile = ProfileForBrowser(state, opener)) return profile->favicons;
  }
  const auto data = session_->profiles->Data(state, state->standalone_window ? state->active_profile : BrowsingProfileId(tree_, id));
  return data ? data->favicons : state->favicons;
}
bool WorkspaceController::MoveToNewWindow(const std::string& id) {
  if (std::any_of(tree_.splits.begin(),tree_.splits.end(),[&](const auto& split) { return split.anchor == id; })) return false;
  auto state = state_.lock();
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id && !n.folder && !n.archived; });
  if (!state || !CanOpen() || node == tree_.nodes.end() || !session_ || !session_->new_window) return false;
  return session_->new_window(state, id);
}
std::optional<TreeNode> WorkspaceController::DetachedSeed(const std::string& id) const {
  const auto found = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id && !n.folder && !n.archived; });
  if (found == tree_.nodes.end()) return std::nullopt;
  auto seed = *found;
  if (IsProtectedMedia(id)) seed.url = ProtectedMediaUrl(id);
  else if (auto browser = LiveBrowser(id)) {
    const auto url = PageAddress(browser);
    if (PageUrlAllowed(url)) seed.url = url;
  }
  return seed;
}
std::optional<std::string> WorkspaceController::SavedPreview(const std::string& id) const {
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) {
    return n.id == id && n.pinned && !n.archived && !n.folder;
  });
  const auto target = node == tree_.nodes.end() ? std::nullopt : PreviewTarget(node->url);
  const auto provider = target ? LiveIntegration(*target) : std::nullopt;
  return provider && BrowserIntegrationEnabled(state_.lock(), provider->id) ? target : std::nullopt;
}
void WorkspaceController::UpdateIntegrationPreviews() {
  const auto state = state_.lock();
  if (!state || state->private_window || state->standalone_window ||
      (state->probe && !state->google_integrations_probe && !state->sidebar_peek_probe)) return;
  const auto profile = ready() && !stopped_ ? ProfileForNode("") : nullptr;
  // Mail and calendar previews run only for real use and their own probe; the sidebar probe
  // exercises the X count (with a fixture value) but no mailbox jobs.
  const bool previews = !state->probe || state->google_integrations_probe;
  std::vector<std::string> targets;
  if (profile && previews) {
    for (const bool favorites : {true, false}) {
      for (const auto& node : tree_.nodes) {
        if (!node.pinned || node.archived || node.folder || node.favorite != favorites) continue;
        const auto target = PreviewTarget(node.url);
        const auto provider = target ? LiveIntegration(*target) : std::nullopt;
        if (!target || BrowsingProfileId(tree_,node.id) != profile->id ||
            !provider || !BrowserIntegrationEnabled(state, provider->id) ||
            std::find(targets.begin(), targets.end(), *target) != targets.end()) continue;
        targets.push_back(*target);
        if (targets.size() == 12) break;
      }
      if (targets.size() == 12) break;
    }
  }
  if (!integration_previews_ && !targets.empty()) integration_previews_ = std::make_shared<IntegrationPreviews>(state);
  if (integration_previews_) integration_previews_->Update(profile, targets);
  // X's unread count (integrations/x_unread.h): wanted while this profile has a pinned X home tab
  // with its badge on. The X tab itself is no longer loaded for the badge.
  bool x_wanted = false;
  if (profile && BrowserIntegrationEnabled(state, "twitter"))
    for (const auto& node : tree_.nodes)
      if (node.pinned && !node.archived && !node.folder && BrowsingProfileId(tree_, node.id) == profile->id &&
          StartupBadgeFor(node.url, node.x_badge_hidden) == StartupBadgeSite::X) { x_wanted = true; break; }
  if (!x_unread_ && x_wanted)
    x_unread_ = std::make_shared<XUnread>(state, [weak = weak_from_this()] {
      // Count changes publish a new snapshot, never from inside the current Publish.
      CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> w) {
        if (const auto self = w.lock(); self && !self->stopped_) self->Publish();
      }, weak));
    });
  if (x_unread_) x_unread_->Update(profile, x_wanted);
  // Reddit's inbox count (integrations/reddit_unread.h): wanted while this profile has a pinned
  // Reddit inbox pin. Reddit tabs are never loaded for it.
  bool reddit_wanted = false;
  if (profile && BrowserIntegrationEnabled(state, "reddit"))
    for (const auto& node : tree_.nodes)
      if (node.pinned && !node.archived && !node.folder && BrowsingProfileId(tree_, node.id) == profile->id &&
          RedditInboxPin(node.url)) { reddit_wanted = true; break; }
  if (!reddit_unread_ && reddit_wanted)
    reddit_unread_ = std::make_shared<RedditUnread>(state, [weak = weak_from_this()] {
      CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> w) {
        if (const auto self = w.lock(); self && !self->stopped_) self->Publish();
      }, weak));
    }, [weak = weak_from_this()] {
      // A Reddit page is the active tab of this window.
      const auto self = weak.lock();
      if (!self) return false;
      const auto browser = self->LiveBrowser(self->ActiveNode());
      const auto address = browser ? IntegrationUrl(browser->GetMainFrame()->GetURL().ToString()) : std::nullopt;
      return address && RedditNotificationHost(address->host);
    });
  if (reddit_unread_) { reddit_unread_->Update(profile, reddit_wanted); reddit_unread_->FocusChanged(); }
  // WhatsApp (integrations/whatsapp_unread.h): checked in the background only while none of this
  // profile's WhatsApp tabs is loaded; a loaded one shows its own title.
  bool whatsapp_wanted = false, whatsapp_loaded = false;
  if (profile && BrowserIntegrationEnabled(state, "whatsapp"))
    for (const auto& node : tree_.nodes) {
      if (node.archived || node.folder || BrowsingProfileId(tree_, node.id) != profile->id) continue;
      if (node.pinned && StartupBadgeFor(node.url, false) == StartupBadgeSite::WhatsApp) whatsapp_wanted = true;
      if (const auto browser = LiveBrowser(node.id))
        if (const auto address = IntegrationUrl(browser->GetMainFrame()->GetURL().ToString()); address && address->host == "web.whatsapp.com")
          whatsapp_loaded = true;
    }
  if (!whatsapp_unread_ && whatsapp_wanted)
    whatsapp_unread_ = std::make_shared<WhatsAppUnread>(state, [weak = weak_from_this()] {
      CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> w) {
        if (const auto self = w.lock(); self && !self->stopped_) self->Publish();
      }, weak));
    });
  if (whatsapp_unread_) whatsapp_unread_->Update(profile, whatsapp_wanted, whatsapp_loaded);
}
void WorkspaceController::DetachedReady(const std::string& id) {
  const auto seed = DetachedSeed(id);
  if (!seed || seed->pinned || seed->favorite || shutting_down_) return;
  detached_removals_.insert(id);
  if (LiveBrowser(id) || creating_.contains(id)) UnloadForMove(id);
  else { detached_removals_.erase(id); RemoveDetachedToday(id); }
}
void WorkspaceController::RemoveDetachedToday(const std::string& id) {
  const auto seed = DetachedSeed(id);
  if (!seed || seed->pinned || seed->favorite || shutting_down_) return;
  TreeCommand remove{TreeAction::RemoveLeaf}; remove.id = id;
  Dispatch(std::move(remove), {}, true);
}
void WorkspaceController::OpenDetachedCopy(const TreeNode& seed, std::function<void()> ready) {
  if (!CanOpen() || !PageUrlAllowed(seed.url)) return;
  OpenPage(seed.url, seed.title, true, [weak = weak_from_this(), ready = std::move(ready), title = seed.title, custom = seed.custom_title](int code, const std::string&, CefRefPtr<CefDictionaryValue> snapshot) mutable {
    if (auto self = weak.lock(); self && !code && snapshot) {
      const auto id = snapshot->GetString("createdId").ToString();
      if (custom) { TreeCommand rename{TreeAction::Rename}; rename.id = id; rename.title = title; self->Dispatch(std::move(rename), {}, true); }
      if (self->LiveBrowser(id)) { if (ready) ready(); }
      else self->tab_ready_[id] = std::move(ready);
    }
  });
}
void WorkspaceController::UnloadForMove(const std::string& id) {
  const auto browser = LiveBrowser(id);
  if (!browser && !creating_.contains(id)) return;
  moving_unloads_.insert(id);
  if (tree_.active_id == id) {
    tree_.active_id.clear();
    for (const auto& candidate : OrderedTabsForSpace(tree_, tree_.active_space))
      if (candidate != id && sessions_.contains(candidate) && !preloading_.contains(candidate) && !moving_unloads_.contains(candidate)) { tree_.active_id = candidate; break; }
    for (auto& space : tree_.spaces) if (space.id == tree_.active_space) space.active_id = tree_.active_id;
  }
  EnsureActive(); Publish();
  if (browser) CloseBrowserWithDialogs(state_, browser, false);
}
void WorkspaceController::OpenMovedTab(const std::string& id, const std::string& url) {
  if (!CanOpen() || !PageUrlAllowed(url)) return;
  next_urls_[id] = url;
  UnloadForMove(id);
  TreeCommand activate{TreeAction::Activate}; activate.id = id;
  Dispatch(std::move(activate), {}, true);
}
bool WorkspaceController::CanTransfer(const std::string& id) const {
  if (profile_changing_) return false;
  if (removing_folder_nodes_.contains(id)) return false;
  const auto browser = LiveBrowser(id);
  return browser && !shutting_down_ && !creating_.contains(id) && !closing_.contains(id) && !moving_unloads_.contains(id) &&
      !archiving_.contains(id) && !auto_closing_.contains(id) && !IsPeekPage(id) &&
      !(HasLinkPeek() && link_peek_opener_ == id && (link_peek_closing_ || link_peek_promoting_)) && !crashed_.contains(browser->GetIdentifier()) &&
      std::none_of(tree_.splits.begin(), tree_.splits.end(), [&](const auto& split) { return split.Contains(id); });
}
CefRefPtr<CefBrowser> WorkspaceController::ReleaseForTransfer(const std::string& id, bool remove_entry) {
  if (!CanTransfer(id)) return nullptr;
  const auto browser = LiveBrowser(id);
  const int browser_id = browser->GetIdentifier();
  // The page leaves without unloading: forget it as OnClosed would, then show
  // another tab here.
  loaded_.erase(browser_id); last_urls_.erase(browser_id); media_sessions_.erase(browser_id);
  sessions_.erase(id); browser_nodes_.erase(browser_id); std::erase(recent_, id); thumbnails_.Forget(id);
  auto_archive_media_.erase(browser_id);
  page_titles_.erase(id);
  if (tree_.active_id == id) {
    tree_.active_id.clear();
    for (const auto& candidate : OrderedTabsForSpace(tree_, tree_.active_space))
      if (candidate != id && sessions_.contains(candidate) && !preloading_.contains(candidate) && !moving_unloads_.contains(candidate)) { tree_.active_id = candidate; break; }
    for (auto& space : tree_.spaces) if (space.id == tree_.active_space) space.active_id = tree_.active_id;
  }
  if (remove_entry) RemoveDetachedToday(id);
  EnsureActive(); Publish();
  return browser;
}
bool WorkspaceController::AdoptPage(CefRefPtr<CefBrowser> browser, const std::string& node_id, bool foreground) {
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == node_id && !n.folder && !n.archived; });
  if (!browser || shutting_down_ || node == tree_.nodes.end() || sessions_.contains(node_id)) return false;
  creating_.erase(node_id);
  sessions_[node_id] = browser; browser_nodes_[browser->GetIdentifier()] = node_id;
  if (!browser->IsLoading()) loaded_.insert(browser->GetIdentifier());
  OnTitleChanged(browser);
  if (foreground) {
    TreeCommand activate{TreeAction::Activate}; activate.id = node_id;
    Dispatch(std::move(activate), {}, true);
  }
  EnsureActive(); Publish();
  return true;
}
void WorkspaceController::HandleTabDrag(CefRefPtr<CefDictionaryValue> request, Reply done) {
  const auto state = state_.lock();
  const auto method = request->GetString("method");
  const auto start = method == "tab.dragStarted";
  const auto previous_type = request->GetType("previousId");
  if (!state || request->GetSize() != (start ? 3U : 2U) || request->GetType("id") != VTYPE_STRING ||
      request->GetString("id").length() != 36 ||
      (start && previous_type != VTYPE_NULL && (previous_type != VTYPE_STRING || request->GetString("previousId").length() != 36))) {
    done(400, "Invalid tab command", nullptr);
    return;
  }
  const auto id = request->GetString("id").ToString();
  if (start) {
    tab_drag_ = TabDrag{id, previous_type == VTYPE_STRING ? request->GetString("previousId").ToString() : "", tree_.active_space};
    state->tab_dragging = true;
    if (state->organization_probe) {
      auto details = CefDictionaryValue::Create();
      details->SetString("id", id);
      details->SetString("previous", tab_drag_->previous);
      details->SetString("active", tree_.active_id);
      state->Record("organization_tab_drag", details);
    }
    ShowTabDragPreview(state, id);
  } else if (method == "tab.dragCancel" && tab_drag_ && tab_drag_->id == id && PrimaryButtonDown() &&
             state->sidebar_peek && !state->sidebar_peek->is_open()) {
    // The floating sidebar slid away under a tab carried toward the pages and
    // lost the pointer. The button is still down: the drag goes on natively and
    // the drag preview finishes it at release (FinishTabDragAtRelease).
  } else if (method == "tab.dragEnded" || method == "tab.dragCancel") {
    FinishTabDrag(id, method == "tab.dragEnded");
  } else if (!MoveToNewWindow(id)) {
    done(409, "Tab cannot move right now", nullptr);
    return;
  }
  done(0, "", Snapshot());
}
void WorkspaceController::FinishTabDrag(const std::string& id, bool dropped) {
  const auto state = state_.lock();
  if (!state || !state->tab_dragging || !tab_drag_ || tab_drag_->id != id) return;
  POINT cursor{};
  const bool released = dropped && state->window && session_ && !(GetAsyncKeyState(VK_ESCAPE) & 0x8000) &&
    !PrimaryButtonDown() && GetCursorPos(&cursor);
  const auto split = released ? SplitDropAt(id, cursor) : std::nullopt;
  state->tab_dragging = false;
  tab_drag_.reset();
  if (split && !split->neutral) {
    // The layout preview stays over the pages until the drop is applied and the
    // pages had a moment to paint at their new size (no flash of the old ones).
    Dispatch(split->command,[weak = std::weak_ptr<State>(state)](int,const std::string&,CefRefPtr<CefDictionaryValue>) {
      CefPostDelayedTask(TID_UI,base::BindOnce([](std::weak_ptr<State> weak) {
        if (const auto state = weak.lock(); state && !state->tab_dragging) HideTabDragPreview(state);
      },weak),160);
    },true);
    return;
  }
  HideTabDragPreview(state);
  if (!released || split) return;
  RECT source{}; if (!GetWindowRect(state->window->GetWindowHandle(), &source)) return;
  InflateRect(&source, 12, 12);
  if (PtInRect(&source, cursor)) return;
  // A split is a composite sidebar item. Never tear out just its anchor page.
  if (std::any_of(tree_.splits.begin(),tree_.splits.end(),[&](const auto& split) { return split.anchor == id; })) return;
  const HWND hovered = GetAncestor(WindowFromPoint(cursor), GA_ROOT);
  for (const auto& target : session_->Windows()) {
    if (target == state || !target->window || !target->workspace || target->workspace->WindowClosing()) continue;
    if (hovered == target->window->GetWindowHandle()) {
      const auto browser = LiveBrowser(id);
      const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
      if (node == tree_.nodes.end()) return;
      if (target->workspace_data == state->workspace_data) {
        // Same data: the entry is already in the target window; its live page
        // moves there as it is (Pinned/Favorites stay listed here, unloaded).
        if (browser && session_->transfer_page && session_->transfer_page(state, target, id, id, false)) return;
        target->workspace->OpenMovedTab(id, browser ? PageAddress(browser) : node->url);
        if (!node->pinned && !node->favorite) UnloadForMove(id);
      } else if (const auto seed = DetachedSeed(id)) {
        std::function<void()> ready;
        if (!seed->pinned && !seed->favorite) ready = [weak = weak_from_this(), id] { if (auto source = weak.lock()) source->DetachedReady(id); };
        target->workspace->OpenDetachedCopy(*seed, std::move(ready));
      }
      return;
    }
  }
  MoveToNewWindow(id);
}
void WorkspaceController::EnsureActive() {
  // A hover-loaded page that is opened stays. Its animations start when it is
  // on screen: a page still loading waits off screen until it has painted.
  const auto opened = [this](const std::string& id) {
    if (!preloading_.erase(id)) return;
    const auto state = state_.lock(); const auto browser = LiveBrowser(id);
    if (state && state->embedded && browser) state->embedded->ReleaseAnimationsWhenShown(browser->GetIdentifier());
    else PausePageAnimations(browser, false);
  };
  opened(tree_.active_id);
  if (const auto* split = SelectedSplit()) for (const auto& page : split->pages) opened(page);
  if (profile_changing_) return;
  auto state = state_.lock();
  if (!state || !state->embedded || shutting_down_) return;
  if (HasLinkPeek()) { if (state->embedded) state->embedded->RaiseActive(); return; }
  if (session_ && session_->auto_archive && !state->standalone_window && state->window && !state->window->IsMinimized() && IsWindowVisible(state->window->GetWindowHandle())) {
    session_->auto_archive->Activity(tree_.active_id);
    if (const auto* split=SelectedSplit()) for (const auto& page : split->pages) session_->auto_archive->Activity(page);
  }
  if (const auto* split = SelectedSplit()) {
    split_focus_[split->anchor] = tree_.active_id;
    if (!split->Contains(expanded_split_pane_)) expanded_split_pane_.clear();
    std::vector<int> pages; CefRefPtr<CefBrowser> first;
    for (const auto& page : split->pages) {
      EnsurePage(page);
      const auto browser = LiveBrowser(page);
      pages.push_back(browser ? browser->GetIdentifier() : -1);
      if (!first && browser) first = browser;
    }
    const auto expanded = LiveBrowser(expanded_split_pane_);
    const bool previewing = split_preview_ && split_preview_->first == split->anchor &&
                            ValidSplitLayout(split_preview_->second,static_cast<int>(split->pages.size()));
    state->embedded->SetSplitPages(std::move(pages),previewing ? split_preview_->second : split->layout,split->linked,
      expanded_split_pane_.empty() ? -1 : expanded ? expanded->GetIdentifier() : -2,crashed_);
    auto focus = LiveBrowser(tree_.active_id); if (!focus) focus = first;
    if (focus) state->embedded->Activate(focus);
    if (focus) { std::erase(recent_,tree_.active_id); recent_.push_back(tree_.active_id); }
    return;
  }
  expanded_split_pane_.clear(); split_preview_.reset();
  const bool was_split = state->embedded->HasSplit();
  state->embedded->ClearSplit();
  if (tree_.active_id.empty()) { state->embedded->HideAll(); return; }
  if (closing_.contains(tree_.active_id) || moving_unloads_.contains(tree_.active_id)) return;
  const auto live = sessions_.find(tree_.active_id);
  if (live != sessions_.end()) {
    if (crashed_.contains(live->second->GetIdentifier())) { state->embedded->PresentCrash(live->second); return; }
    // Separate can keep the focused pane selected. Apply the single-page layout
    // even if that browser is already visible.
    if (was_split || state->embedded->HasPendingColdTab() || state->content != live->second ||
        !IsWindowVisible(live->second->GetHost()->GetWindowHandle())) {
      state->embedded->Activate(live->second, !loaded_.contains(live->second->GetIdentifier()));
      ControlProtectedMedia("focus");
      std::erase(recent_, tree_.active_id); recent_.push_back(tree_.active_id);
    }
    ResumeLinkPeek();
    return;
  }
  EnsurePage(tree_.active_id);
  if (creating_.contains(tree_.active_id)) state->embedded->ShowPendingColdTab();
  else state->embedded->CancelPendingColdTab();
}
void WorkspaceController::PreloadSaved(const std::string& id) {
  const auto state = state_.lock();
  if (!state || !state->embedded || !ready_ || shutting_down_ || stopped_ || profile_changing_ || HasLinkPeek()) return;
  if (!session_ || !session_->preferences || !session_->preferences->Get().preload_on_hover) return;
  // At most three at once: a pointer sweeping down the sidebar loads nothing more.
  if (id == tree_.active_id || sessions_.contains(id) || creating_.contains(id) || preloading_.size() >= 3) return;
  // Just unloaded (e.g. from its row's menu, the pointer is still on the row): not again at once.
  const unsigned long long cooldown = state->probe && CefCommandLine::GetGlobalCommandLine()->HasSwitch("probe-preload-ms") ? 500 : 10000;
  if (const auto closed = closed_at_.find(id); closed != closed_at_.end() && GetTickCount64() - closed->second < cooldown) return;
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
  if (node == tree_.nodes.end() || node->folder || node->archived || !(node->pinned || node->favorite) || !HasWebScheme(node->url)) return;
  if (RoutesProtectedMedia(node->url)) return;
  // Only while this window (or its floating sidebar, which it owns) is in front.
  // A loading page can ask for its window (window.focus()); Chrome answers with
  // SetForegroundWindow on the page (HWNDMessageHandler::Activate). From the
  // background Windows refuses that, flashes Sol's taskbar button and the shell
  // repaints as it is activated and deactivated (user report 2026-11-25). In
  // front, the request finds this window already active.
  // Test runs only (scripts/taskbar_flash_experiment.py): preload from the
  // background, to check that the engine no longer flashes the taskbar.
  const bool background_probe = state->probe && CefCommandLine::GetGlobalCommandLine()->HasSwitch("probe-preload-background");
  if (!state->window || (!background_probe && GetAncestor(GetForegroundWindow(), GA_ROOTOWNER) != state->window->GetWindowHandle())) {
    if (state->probe) { auto data = CefDictionaryValue::Create(); data->SetString("id", id); state->Record("tab_preload_background_skipped", data); }
    return;
  }
  preloading_.insert(id);
  EnsurePage(id);
  if (!creating_.contains(id) && !sessions_.contains(id)) { preloading_.erase(id); return; }
  if (state->probe) { auto data = CefDictionaryValue::Create(); data->SetString("id", id); state->Record("tab_preload_started", data); }
  // Probes shorten the lifetime (--probe-preload-ms=<ms>, scripts/preload_hover_experiment.py).
  int lifetime = kPreloadLifetimeMs;
  if (state->probe) if (const auto value = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-preload-ms").ToString(); !value.empty())
    lifetime = std::clamp(std::atoi(value.c_str()), 100, kPreloadLifetimeMs);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, std::string id) {
    if (const auto self = weak.lock()) self->ExpirePreload(id);
  }, weak_from_this(), id), lifetime);
}
// Chrome shows a new child window after creation, sometimes at its real place
// over the page on screen ("the tab opened when I only pointed at it", user
// report 2026-11-16). While it is a preload, hide it again: checked every
// 100 ms for the first |checks| times.
void WorkspaceController::KeepPreloadHidden(const std::string& id, int checks) {
  if (!preloading_.contains(id) || shutting_down_ || stopped_ || checks <= 0) return;
  if (const auto browser = LiveBrowser(id); browser && IsWindowVisible(browser->GetHost()->GetWindowHandle())) {
    ShowWindow(browser->GetHost()->GetWindowHandle(), SW_HIDE);
    if (const auto state = state_.lock(); state && state->probe) {
      auto data = CefDictionaryValue::Create(); data->SetString("id", id); state->Record("preload_window_rehidden", data);
    }
  }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, std::string id, int left) {
    if (const auto self = weak.lock()) self->KeepPreloadHidden(id, left);
  }, weak_from_this(), id, checks - 1), 100);
}
void WorkspaceController::ExpirePreload(const std::string& id) {
  if (!preloading_.erase(id) || shutting_down_ || stopped_) return;  // Opened meanwhile.
  if (id == tree_.active_id) return;
  if (const auto* split = SelectedSplit(); split && split->Contains(id)) return;
  if (!LiveBrowser(id)) return;
  const auto state = state_.lock();
  UnloadPreload(id, [weak = std::weak_ptr<State>(state), self_weak = weak_from_this(), id](bool closed) {
    if (const auto s = weak.lock(); s && s->probe) {
      auto data = CefDictionaryValue::Create(); data->SetString("id", id); data->SetBool("closed", closed); s->Record("tab_preload_expired", data);
    }
    // Refused for now (another page is closing or the tree is changing): it
    // stays a preload and tries again, instead of staying loaded.
    const auto self = self_weak.lock();
    if (closed || !self || self->shutting_down_ || self->stopped_ || !self->LiveBrowser(id) || id == self->tree_.active_id) return;
    if (const auto* split = self->SelectedSplit(); split && split->Contains(id)) return;
    self->preloading_.insert(id);
    const auto s = weak.lock();
    const int retry = s && s->probe && CefCommandLine::GetGlobalCommandLine()->HasSwitch("probe-preload-ms") ? 1000 : 30000;
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, std::string id) {
      if (const auto again = weak.lock()) again->ExpirePreload(id);
    }, self_weak, id), retry);
  });
}
void WorkspaceController::EnsurePage(const std::string& id) {
  if (profile_changing_) return;
  if (removing_folder_nodes_.contains(id)) return;
  if (session_) for (const auto& window:session_->Windows())
    if (window->workspace && window->workspace->data_==data_ && window->workspace->removing_folder_nodes_.contains(id)) return;
  if (session_ && session_->auto_archive && session_->auto_archive->Reserved(id)) return;
  const auto state = state_.lock(); if (!state || !state->embedded || sessions_.contains(id) || creating_.contains(id) ||
      closing_.contains(id) || moving_unloads_.contains(id) || archiving_.contains(id)) return;
  for (const auto& node : tree_.nodes) if (node.id == id && !node.folder && !node.archived) {
    if (!PageUrlAllowed(node.url)) { error_ = "Saved URL is not allowed"; return; }
    creating_.insert(node.id);
    std::string url = node.url;
    if (auto pending = next_urls_.find(node.id); pending != next_urls_.end()) { url = std::move(pending->second); next_urls_.erase(pending); }
    if (state->initial_tab == node.id && !state->initial_page_url.empty()) { url = std::move(state->initial_page_url); state->initial_page_url.clear(); }
#if RED_CEF_NAVIGATION_STATE
    // A page unloaded for memory comes back with its history, unless something
    // else asked for another address or its saved address changed since. Sol's
    // own pages load anew: only their address gives them the trusted UI profile.
    if (auto saved = discarded_.extract(node.id); saved && saved.mapped().url == url && url == node.url && !state->adopt_page &&
        !IsInternalPageUrl(url) && !RoutesProtectedMedia(url)) {
      if (state->embedded->Create("", node.id)) { restoring_[node.id] = std::move(saved.mapped()); return; }
      creating_.erase(node.id); error_ = "Cannot create page"; return;
    }
#endif
    // A window opened for a tab moved live takes that page instead of loading.
    if (state->adopt_page) {
      auto adopt = std::move(state->adopt_page); state->adopt_page = {};
      creating_.erase(node.id);
      if (adopt(node.id)) return;
      creating_.insert(node.id);
    }
    if (!CreateLive(url, node.id)) { creating_.erase(node.id); error_ = "Cannot create page"; }
    return;
  }
}
bool WorkspaceController::RoutesProtectedMedia(const std::string& url) const {
  const auto state = state_.lock();
  return state && !state->private_window && session_ && session_->protected_media &&
      IsProtectedMediaPlayerUrl(url) && session_->protected_media->Available();
}
bool WorkspaceController::IsProtectedMediaBrowser(int browser_id) const {
  const auto binding = browser_nodes_.find(browser_id);
  return binding != browser_nodes_.end() && IsProtectedMedia(binding->second);
}
std::string WorkspaceController::ProtectedMediaUrl(const std::string& node) const {
  const auto mount = protected_media_mounts_.find(node);
  if (mount == protected_media_mounts_.end()) return {};
  const auto browser = LiveBrowser(node);
  const auto player = browser ? session_->protected_media->Get(browser->GetIdentifier()) : nullptr;
  return player && !player->sign_in && IsProtectedMediaPlayerUrl(player->url) ? player->url : mount->second;
}
bool WorkspaceController::ControlProtectedMedia(const std::string& action) {
  if (!ActiveProtectedMedia() || HasLinkPeek()) return false;
  if (const auto browser = LiveBrowser(tree_.active_id)) session_->protected_media->Control(browser->GetIdentifier(), action);
  Publish();
  return true;
}
void WorkspaceController::OnProtectedMediaChanged(int browser_id) {
  const auto binding = browser_nodes_.find(browser_id);
  const auto player = session_->protected_media->Get(browser_id);
  if (binding == browser_nodes_.end() || !player || shutting_down_) return;
  const auto& id = binding->second;
  if (!player->favicon.empty()) {
    if (const auto browser = LiveBrowser(id)) RequestTabFavicon(browser, player->service->player_host, player->favicon);
  }
  if (const auto state = state_.lock(); state && state->probe) {
    auto status = CefDictionaryValue::Create();
    status->SetInt("browser_id", browser_id);
    status->SetString("profile", player->profile);
    status->SetBool("mounted", player->child && IsWindowVisible(player->child));
    status->SetBool("loading", player->loading);
    status->SetBool("failed", player->failed);
    status->SetBool("committed", player->committed);
    status->SetBool("playing", player->media && player->media->GetBool("playing"));
    // Which engine plays it, and its window under the mount (protected_media_smoke.py checks both).
    status->SetString("engine", session_->protected_media->SystemEngine() ? "system" : "helper");
    status->SetString("surface", std::to_string(reinterpret_cast<uintptr_t>(player->child)));
    state->Record("protected_media_tab", status);
  }
  if (id == tree_.active_id && player->failed && !player->loading) {
    Notify("Streaming DRM could not load this tab. Try reloading it.");
  }
  if (player->media && !player->media->GetBool("playing")) protected_media_paused_.insert(id);
  if (player->media && player->media->GetBool("playing") && protected_media_paused_.erase(id)) media_dismissed_.erase(id);
  Publish();
  if (player->sign_in || !IsProtectedMediaPlayerUrl(player->url) ||
      saving_urls_.contains(id) || !closing_.empty() || closing_commits_) return;
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
  if (node == tree_.nodes.end() || node->pinned || node->favorite || node->archived || node->url == player->url) return;
  TreeCommand command{TreeAction::SetUrl};
  command.id = id;
  command.url = player->url;
  saving_urls_[id] = command.url;
  Dispatch(command, [weak = weak_from_this(), id](int, const std::string&, CefRefPtr<CefDictionaryValue>) {
    if (const auto self = weak.lock()) self->saving_urls_.erase(id);
  }, true);
}
bool WorkspaceController::CreateLive(const std::string& url, const std::string& id) {
  TRACE_EVENT0("cef.client", "Workspace.CreateLive");
  const auto state = state_.lock(); if (!state || !state->embedded) return false;
  if (RoutesProtectedMedia(url) && ProfileForNode(id)) {
    link_initiators_.erase(id);
    link_initiator_by_url_.erase(url);
    protected_media_mounts_[id] = url;
    if (state->embedded->Create("about:blank", id)) return true;
    protected_media_mounts_.erase(id);
    return false;
  }
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
  if (auto by_url = link_initiator_by_url_.find(url); by_url != link_initiator_by_url_.end() && !link_initiators_.contains(id)) {
    link_initiators_[id] = {url, by_url->second}; link_initiator_by_url_.erase(by_url);
  }
  if (auto link = link_initiators_.find(id); link != link_initiators_.end()) {
    link->second.first = url;
    if (state->embedded->Create("", id)) return true;  // Empty: no navigation until OnCreated.
    link_initiators_.erase(link); return false;
  }
#endif
  return state->embedded->Create(url, id);
}
void WorkspaceController::OnCreated(CefRefPtr<CefBrowser> browser, const std::string& node_id) {
  if (!creating_.erase(node_id)) { link_initiators_.erase(node_id); protected_media_mounts_.erase(node_id); browser->GetHost()->CloseBrowser(false); return; }
  sessions_[node_id] = browser; browser_nodes_[browser->GetIdentifier()] = node_id;
  if (const auto mount = protected_media_mounts_.find(node_id); mount != protected_media_mounts_.end()) {
    const auto profile = ProfileForNode(node_id);
    if (profile) session_->protected_media->Open(browser->GetIdentifier(), browser->GetHost()->GetWindowHandle(), profile->id, mount->second,
      [weak = weak_from_this(), id = browser->GetIdentifier()] {
        if (const auto owner = weak.lock(); owner && !owner->stopped_) owner->OnProtectedMediaChanged(id);
      }, [weak = weak_from_this(), node_id](const std::string& action) {
        if (const auto owner = weak.lock(); owner && owner->ActiveNode() == node_id) {
          if (const auto state = owner->state_.lock())
            if (const auto shortcut = ShortcutNamed(action)) ExecuteShortcut(state, *shortcut);
        }
      }, [weak = weak_from_this(), node_id, id = browser->GetIdentifier(), profile_id = profile->id](const std::string& url) {
        // An old player must never open a link in a newly selected profile.
        const auto owner = weak.lock();
        if (!owner || owner->stopped_ || owner->ActiveNode() != node_id || !UrlAllowed(url)) return;
        const auto source = owner->LiveBrowser(node_id);
        if (!source || source->GetIdentifier() != id || owner->HasLinkPeek()) return;
        const auto& tree = owner->tree_;
        const auto* space = tree.ActiveSpace();
        if (!space || space->profile != profile_id || BrowsingProfileId(tree, node_id) != profile_id) return;
        CefURLParts parts;
        if (!CefParseURL(url, parts)) return;
        const auto* service = owner->RoutesProtectedMedia(url) ? ProtectedMediaForUrl(url) : nullptr;
        owner->OpenPage(url, service ? service->title : CefString(&parts.host).ToString().substr(0, 240),
                        true, {}, {}, node_id, space->id);
      }, [weak = weak_from_this(), node_id, id = browser->GetIdentifier()](bool fullscreen) {
        const auto owner = weak.lock();
        if (!owner || owner->stopped_) return;
        const auto state = owner->state_.lock();
        const auto source = owner->LiveBrowser(node_id);
        if (!state || !state->embedded || !source || source->GetIdentifier() != id) return;
        if (fullscreen && (owner->ActiveNode() != node_id || owner->HasLinkPeek() ||
                           !state->content || state->content->GetIdentifier() != id)) {
          owner->session_->protected_media->Control(id, "exit-fullscreen");
          return;
        }
        if (state->embedded->IsFullscreenPage(id) == fullscreen) return;
        state->embedded->SetFullscreen(source, fullscreen);
        if (state->embedded->HasSplit() || state->embedded->HasLinkPeek()) owner->Refresh();
      });
    OnProtectedMediaChanged(browser->GetIdentifier());
  }
  if (preloading_.contains(node_id)) {
    PausePageAnimations(browser, true);
    // Its window cannot be shown while it is a preload (windows/preload_guard.h); the polling
    // below hides it if Chrome showed it before this hook was set.
    KeepPreloadWindowHidden(browser->GetHost()->GetWindowHandle(), [weak = weak_from_this(), node_id] {
      const auto self = weak.lock();
      return self && self->preloading_.contains(node_id);
    });
    KeepPreloadHidden(node_id, 30);
  }
#if RED_CEF_NAVIGATION_STATE
  if (auto saved = restoring_.extract(node_id)) {
    auto& page = saved.mapped();
    Readers().Return(std::move(page.articles), browser->GetIdentifier());
    // A reader page whose article is gone would be a dead address: its article's page loads instead.
    const bool restored = (page.reader.empty() || Readers().Allowed(page.reader, browser->GetIdentifier())) &&
        browser->GetHost()->RestoreNavigationState(page.state);
    if (const auto state = state_.lock(); state && state->probe) {
      auto data = CefDictionaryValue::Create(); data->SetString("id", node_id); data->SetBool("restored", restored);
      state->Record("tab_history_restored", data);
    }
    if (!restored) {
      const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == node_id; });
      if (node != tree_.nodes.end()) browser->GetMainFrame()->LoadURL(node->url);
    }
  }
#endif
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
  if (auto link = link_initiators_.find(node_id); link != link_initiators_.end()) {
    const auto [url, initiator] = link->second; link_initiators_.erase(link);
    browser->GetHost()->LoadURLFromInitiator(url, initiator);
  }
#endif
  if (node_id==link_peek_id_) {
    CefPostTask(TID_UI,base::BindOnce([](std::weak_ptr<WorkspaceController> weak,CefRefPtr<CefBrowser> browser,std::string id) {
      if (auto self=weak.lock(); self && self->link_peek_id_==id) {
        if (self->link_peek_closing_ || self->shutting_down_) { browser->GetHost()->CloseBrowser(false); return; }
        if (const auto state=self->state_.lock(); state && state->embedded) state->embedded->SetLinkPeek(browser->GetIdentifier());
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
        browser->GetHost()->NotifyTabActivated();
#endif
        FocusBrowser(browser); self->Publish();
      }
    },weak_from_this(),browser,node_id)); return;
  }
  if (moving_unloads_.contains(node_id)) {
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page) { page->GetHost()->CloseBrowser(false); }, browser));
  }
  // Chrome's child window shows itself after OnAfterCreated returns. Let that
  // finish at the parked bounds before positioning/stacking it for presentation.
  // Resolve the current selection in the task, not the one that began creation.
  CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak) {
    if (auto self = weak.lock(); self && !self->stopped_) {
      self->EnsureActive(); self->Publish();
      if (auto state = self->state_.lock(); state && state->window && !self->shutting_down_ && state->detached_ready) {
        auto ready = std::move(state->detached_ready); state->detached_ready = {}; ready();
      }
      for (auto it = self->tab_ready_.begin(); it != self->tab_ready_.end();) {
        if (self->LiveBrowser(it->first)) {
          auto ready = std::move(it->second); it = self->tab_ready_.erase(it); if (ready) ready();
        } else ++it;
      }
      if (self->session_) for (const auto& state : self->session_->Windows())
        if (state->workspace_data == self->data_ && state->workspace && state->workspace.get() != self.get()) state->workspace->AttachContent();
    }
  }, weak_from_this()));
}
void WorkspaceController::OnClosed(int browser_id, const std::string& cef_url) {
  if (const auto state = state_.lock()) {
    const auto profile = state->browser_profiles.find(browser_id);
    const auto icons = profile == state->browser_profiles.end() ? state->favicons : profile->second->favicons;
    // The entry keeps its page's icon when the page was still at the entry's address.
    std::string entry, address;
    if (const auto bound = browser_nodes_.find(browser_id); bound != browser_nodes_.end()) {
      const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const TreeNode& n) { return n.id == bound->second; });
      if (node != tree_.nodes.end() && SamePageUrl(cef_url, node->url)) { entry = node->id; address = node->url; }
      else if (icons) icons->ForgetEntry(bound->second);
    }
    if (icons)
      if (const auto promoted = icons->ForgetPage(browser_id, entry, address); promoted && !state->private_window)
        if (const auto history = profile == state->browser_profiles.end() ? state->history : profile->second->history)
          history->SaveFavicon(promoted->key, promoted->png);
  }
  // Every map keyed by this browser forgets it (media artwork stayed forever).
  loaded_.erase(browser_id); last_urls_.erase(browser_id); media_sessions_.erase(browser_id);
  const auto binding = browser_nodes_.find(browser_id);
  if (binding == browser_nodes_.end()) return;
  const auto id = binding->second;
  auto last_url = cef_url;
  if (auto mount = protected_media_mounts_.extract(id)) {
    const auto player = session_->protected_media->Get(browser_id);
    last_url = player && !player->sign_in && IsProtectedMediaPlayerUrl(player->url) ? player->url : mount.mapped();
    session_->protected_media->Close(browser_id);
    protected_media_paused_.erase(id);
    media_dismissed_.erase(id);
  }
  provisional_web_tabs_.erase(id);
  crashed_.erase(browser_id);
  sessions_.erase(id); browser_nodes_.erase(binding); std::erase(recent_, id); thumbnails_.Forget(id);
  auto_archive_media_.erase(browser_id);
  closed_at_[id] = GetTickCount64();  // PreloadSaved leaves a page just unloaded alone.
  if (closing_peeks_.erase(id) || std::erase_if(parked_peeks_, [&](const auto& entry) { return entry.second.id == id; })) {
    page_titles_.erase(id); Publish(); return;
  }
  if (id==link_peek_id_) {
    const auto state=state_.lock(); const int delay=state && state->embedded && !shutting_down_ ? state->embedded->LinkPeekReturnDelay() : 0;
    if (delay) {
      link_peek_closing_=true; Publish();
      CefPostDelayedTask(TID_UI,base::BindOnce([](std::weak_ptr<WorkspaceController> weak,std::string id) {
        if (const auto self=weak.lock(); self && self->link_peek_id_==id) self->FinishLinkPeekClose();
      },weak_from_this(),id),delay);
    } else FinishLinkPeekClose();
    return;
  }
  auto& unload_callbacks=profile_closing_.contains(id)?profile_closing_:auto_closing_;
  if (const auto automatic=unload_callbacks.find(id); automatic!=unload_callbacks.end()) {
    auto done=std::move(automatic->second); unload_callbacks.erase(automatic);
    if (shutting_down_ || !PageUrlAllowed(last_url)) { page_titles_.erase(id); done(false); return; }
    if (const auto kept = discarded_.find(id); kept != discarded_.end()) kept->second.articles = Readers().Take(browser_id);
    // Pinned/Favorites keep their saved address (unloaded only while on it).
    if (const auto node=std::find_if(tree_.nodes.begin(),tree_.nodes.end(),[&](const auto& n) { return n.id==id; });
        node!=tree_.nodes.end() && (node->pinned || node->favorite)) {
      page_titles_.erase(id);
      // The user can select a page while its background close is in flight.
      if (const auto* split = SelectedSplit(); tree_.active_id == id || (split && split->Contains(id))) EnsureActive();
      done(true); Publish(); return;
    }
    TreeCommand update{TreeAction::SetUrl}; update.id=id; update.url=last_url;
    Dispatch(update,[done=std::move(done)](int code,const std::string&,CefRefPtr<CefDictionaryValue>) { done(code==0); },true);
    page_titles_.erase(id);
    Publish(); return;
  }
  if (moving_unloads_.erase(id)) {
    page_titles_.erase(id);
    if (detached_removals_.erase(id)) RemoveDetachedToday(id);
    EnsureActive(); Publish(); return;
  }
  if (shutting_down_) { page_titles_.erase(id); closing_.erase(id); Publish(); return; }
  auto pending = closing_.find(id);
  if (pending != closing_.end()) {
    auto action = std::move(pending->second); closing_.erase(pending);
    FinishClose(id, action.first, std::move(action.second), last_url);
  } else {
    const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
    if (node != tree_.nodes.end()) FinishClose(id, !node->pinned, {}, last_url);
  }
  page_titles_.erase(id);
  Publish();
}
void WorkspaceController::Close(const std::string& id, bool archive, Reply done) {
  // Only the preview's source (or a pane shown beside it) takes the preview
  // along; any other tab closes behind it.
  if (HasLinkPeek() && (id == link_peek_opener_ || id == link_peek_id_ || id == tree_.active_id ||
      std::any_of(tree_.splits.begin(), tree_.splits.end(), [&](const auto& split) { return split.Contains(id) && split.Contains(link_peek_opener_); }))) {
    DismissLinkPeek([weak=weak_from_this(),id,archive,done](bool closed) {
      if (auto self=weak.lock()) { if (closed) self->Close(id,archive,done); else if (done) done(409,"Close cancelled; preview kept",self->Snapshot()); }
    }); return;
  }
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
  if (!ready_ || shutting_down_ || node == tree_.nodes.end() || node->folder || node->archived || creating_.contains(id) || !closing_.empty() || closing_commits_) {
    if (done) done(409, "Page cannot close in its current state", nullptr); return;
  }
  const auto live = sessions_.find(id);
  if (live == sessions_.end()) {
      FinishClose(id, archive || !node->pinned, std::move(done)); return;
  }
  closing_[id] = {archive || !node->pinned, std::move(done)}; Publish();
  CloseBrowserWithDialogs(state_, live->second, false);
}
void WorkspaceController::CancelClose(int browser_id) {
  const auto binding = browser_nodes_.find(browser_id);
  if (binding == browser_nodes_.end()) return;
  if (binding->second==link_peek_id_) {
    if (const auto state=state_.lock(); state && state->embedded) state->embedded->DiscardLinkPeekClose();
    link_peek_closing_=false; auto after=std::move(link_peek_after_); Publish();
    FocusBrowser(LiveBrowser(link_peek_id_)); if (after) after(false); return;
  }
  auto& unload_callbacks=profile_closing_.contains(binding->second)?profile_closing_:auto_closing_;
  if (const auto automatic=unload_callbacks.find(binding->second); automatic!=unload_callbacks.end()) {
    auto done=std::move(automatic->second); unload_callbacks.erase(automatic); Publish(); done(false); return;
  }
  if (moving_unloads_.erase(binding->second)) {
    detached_removals_.erase(binding->second);
    tree_.active_id = binding->second; EnsureActive(); Publish(); return;
  }
  auto pending = closing_.find(binding->second);
  if (pending != closing_.end()) {
    auto done = std::move(pending->second.second); closing_.erase(pending); Publish();
    if (done) done(409, "Close cancelled; page kept", nullptr);
  }
}
void WorkspaceController::FinishClose(const std::string& id, bool archive, Reply done, const std::string& last_url) {
  TRACE_EVENT0("cef.client", "Workspace.FinishClose");
  TreeCommand command{archive ? TreeAction::Archive : TreeAction::Unload}; command.id = id;
  if (PageUrlAllowed(last_url)) command.url = last_url;
  // The next page is never one hidden in a collapsed folder: unloading the
  // active peek of a collapsed folder dismisses that branch, and closing any
  // other page does not pull a page out of a collapsed folder either.
  const auto ordered = OrderedTabsForSpace(tree_, tree_.active_space, {}, /*skip_collapsed=*/true);
  for (auto i = recent_.rbegin(); i != recent_.rend(); ++i)
    if (*i != id && !removing_folder_nodes_.contains(*i) && sessions_.contains(*i) && !preloading_.contains(*i) && std::find(ordered.begin(), ordered.end(), *i) != ordered.end()) { command.next_active = *i; break; }
  // A live page that was never shown (opened in the background) still beats the empty page,
  // but an unloaded entry is never reloaded just to fill the view: with no live page left the
  // window shows its empty new-tab state (active_id empty) instead. A page loaded only by a
  // sidebar hover (preloading_) counts as unloaded: the user has not opened it.
  if (command.next_active.empty()) for (const auto& candidate : ordered)
    if (candidate != id && !removing_folder_nodes_.contains(candidate) && sessions_.contains(candidate) && !preloading_.contains(candidate)) { command.next_active = candidate; break; }
  ++closing_commits_;
  if (archive) archiving_.insert(id);
  Dispatch(command, [weak = weak_from_this(), id, done = std::move(done)](int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) {
    if (auto self = weak.lock()) {
      --self->closing_commits_;
      self->archiving_.erase(id);
      if (code) { self->error_ = "Page closed; its saved entry was kept because saving failed"; self->Publish(); }
    }
    if (done) done(code, error, snapshot);
  }, true);
}
void WorkspaceController::OnPageChanged(CefRefPtr<CefBrowser> browser) {
  if (IsProtectedMediaBrowser(browser->GetIdentifier())) return;
  const auto url = browser->GetMainFrame()->GetURL().ToString();
  // A reader page is never a tab's address: its article's page is (reader/reader_mode.h).
  if (!crashed_.contains(browser->GetIdentifier()) && PageUrlAllowed(url) && !IsReaderUrl(url)) last_urls_[browser->GetIdentifier()] = url;
  if (IsLinkPeekBrowser(browser->GetIdentifier())) { link_peek_url_=url; Publish(); return; }
  Publish();
  if (stopped_ || shutting_down_ || !closing_.empty() || closing_commits_ || browser->IsLoading() || !loaded_.contains(browser->GetIdentifier())) return;
  const auto binding = browser_nodes_.find(browser->GetIdentifier());
  if (binding == browser_nodes_.end()) return;
  const auto id = binding->second;
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
  if (node == tree_.nodes.end() || node->pinned || node->archived || node->url == url || !PageUrlAllowed(url) || IsReaderUrl(url) || saving_urls_.contains(id)) return;
  saving_urls_[id] = url;
  TreeCommand command{TreeAction::SetUrl}; command.id = id; command.url = url;
  Dispatch(command, [weak = weak_from_this(), id](int code, const std::string&, CefRefPtr<CefDictionaryValue>) {
    if (auto self = weak.lock()) {
      self->saving_urls_.erase(id);
      const auto live = self->sessions_.find(id);
      // A pin/archive queued first may legitimately reject this write. Never
      // overwrite its home URL or retry a failed storage operation in a loop.
      if (!code && live != self->sessions_.end()) self->OnPageChanged(live->second);
    }
  }, true);
}
void WorkspaceController::OnLoadFinished(CefRefPtr<CefBrowser> browser) {
  loaded_.insert(browser->GetIdentifier());
  // A picture for the Ctrl+Tab switcher once the page has settled, if it is the one in front.
  if (const auto node = browser_nodes_.find(browser->GetIdentifier()); node != browser_nodes_.end())
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, CefRefPtr<CefBrowser> page, std::string id) {
      const auto self = weak.lock();
      const auto state = self ? self->state_.lock() : nullptr;
      if (self && state && !self->shutting_down_ && self->tree_.active_id == id && state->content && state->content->IsSame(page)) self->thumbnails_.Capture(page, id);
    }, weak_from_this(), browser, node->second), 1500);
  if (const auto state = state_.lock(); state && state->embedded) {
    if (IsLinkPeekBrowser(browser->GetIdentifier())) state->embedded->LinkPeekPageReady(browser);
    else state->embedded->OnPresentationLoadFinished(browser);
  }
  OnPageChanged(browser);
}
void WorkspaceController::OnTitleChanged(CefRefPtr<CefBrowser> browser) {
  const auto binding = browser_nodes_.find(browser->GetIdentifier());
  if (binding == browser_nodes_.end()) return;
  const auto entry = browser->GetHost()->GetVisibleNavigationEntry();
  if (!entry || !entry->IsValid() || entry->GetURL() != browser->GetMainFrame()->GetURL()) return;
  const auto url = PageAddress(browser);
  if (!PageUrlAllowed(url)) return;
  const auto raw = entry->GetTitle().ToString();
  // Page titles are untrusted text: no control characters, bounded length.
  size_t end = std::min<size_t>(raw.size(), 240);
  while (end < raw.size() && end > 0 && (static_cast<unsigned char>(raw[end]) & 0xC0) == 0x80) --end;  // UTF-8 boundary.
  std::string title;
  for (unsigned char c : raw.substr(0, end)) title += c < 32 || c == 127 ? ' ' : static_cast<char>(c);
  if (title.find_first_not_of(' ') == std::string::npos) title.clear();
  if (title.empty() && browser->IsLoading()) return;
  const PageTitle page{url, std::move(title)};
  const auto old = page_titles_.find(binding->second);
  if (old != page_titles_.end() && old->second == page) return;
  page_titles_[binding->second] = page;
  Publish();
  if (IsPeekPage(binding->second)) return;
  SavePageTitle(binding->second);
}
void WorkspaceController::SavePageTitle(const std::string& id) {
  if (stopped_ || shutting_down_ || !worker_) return;
  const auto title = page_titles_.find(id);
  if (title == page_titles_.end()) return;
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
  if (node == tree_.nodes.end() || !SamePageUrl(title->second.url, node->url)) return;
  if (node->page_title == title->second.text && !pending_titles_.contains(id)) return;
  pending_titles_[id] = {node->url, title->second.text};
  FlushPageTitle(id);
}
void WorkspaceController::FlushPageTitle(const std::string& id) {
  if (stopped_ || shutting_down_ || !worker_ || !saving_titles_.insert(id).second) return;
  // Coalesce rapid script-driven title changes; don't write every intermediate
  // notification. PrepareShutdown flushes the latest titles before confirming.
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, std::string id) {
    auto self = weak.lock(); if (!self || self->stopped_) return;
    if (self->shutting_down_) { self->saving_titles_.erase(id); return; }
    const auto title = self->pending_titles_.at(id);
    self->worker_->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce(
        [](std::shared_ptr<WorkspaceController> self, std::string id, PageTitle title) {
          auto result = self->data_->store->SetPageTitle(id, title.url, title.text);
          CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, std::string id,
              PageTitle title, TreeResult result) {
            if (auto owner = weak.lock()) {
              owner->saving_titles_.erase(id);
              const bool saved = static_cast<bool>(result);
              owner->CompleteMetadata(std::move(result), {});
              if (saved && owner->pending_titles_.at(id) == title) owner->pending_titles_.erase(id);
              else if (saved) owner->FlushPageTitle(id);
            }
          }, std::weak_ptr<WorkspaceController>(self), id, title, std::move(result)));
        }, self, id, title)));
  }, weak_from_this(), id), 200);
}
void WorkspaceController::OnDocumentStarted(int browser, const CefString& url) {
  // A github.com page in this window: the user may have opened, reviewed or merged a pull
  // request there, so a Live Folder asks again (reused for two minutes, docs/live-folders.md).
  if (url.ToString().starts_with("https://github.com/") && browser_nodes_.contains(browser)) RefreshLiveFolders(false);
  if (url != "about:blank") {
    if (const auto node = browser_nodes_.find(browser); node != browser_nodes_.end()) provisional_web_tabs_.erase(node->second);
  }
  // A hover-loaded page's new document gets the paused animation clock again:
  // a navigation to another process starts with fresh DevTools state, so the
  // pause sent when the browser was created no longer applies there.
  if (const auto node = browser_nodes_.find(browser); node != browser_nodes_.end() && preloading_.contains(node->second))
    PausePageAnimations(LiveBrowser(node->second), true);
  if (const auto state = state_.lock()) {
    const auto profile = state->browser_profiles.find(browser);
    const auto icons = profile == state->browser_profiles.end() ? state->favicons : profile->second->favicons;
    if (icons) icons->StartDocument(browser, FaviconKeyForCefUrl(url));
  }
}
void WorkspaceController::OnTopLevelNavigation(int browser, const CefString& url, bool redirect) {
  if (redirect || url == "about:blank") return;
  const auto node = browser_nodes_.find(browser);
  if (node == browser_nodes_.end() || !provisional_web_tabs_.contains(node->second)) return;
  const auto initial = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == node->second; });
  if (initial == tree_.nodes.end() || !SamePageUrl(url.ToString(), initial->url)) provisional_web_tabs_.erase(node->second);
}
void WorkspaceController::OnDownloadCompleted(CefRefPtr<CefBrowser> browser, const std::string& original_url) {
  const auto state = state_.lock();
  if (!state || !state->window || shutting_down_ || !browser || !browser->IsValid()) return;
  const auto binding = browser_nodes_.find(browser->GetIdentifier());
  if (binding == browser_nodes_.end() || !provisional_web_tabs_.contains(binding->second)) return;
  const auto id = binding->second;
  if (closing_.contains(id) || moving_unloads_.contains(id) || auto_closing_.contains(id) || profile_closing_.contains(id)) return;
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
  const auto frame = browser->GetMainFrame();
  // Only a new, still-empty Today entry that was opened for this exact request.
  if (node == tree_.nodes.end() || node->folder || node->archived || node->pinned || node->favorite ||
      !node->parent.empty() || !SamePageUrl(original_url, node->url) || !frame ||
      (!frame->GetURL().empty() && frame->GetURL() != "about:blank")) return;
  provisional_web_tabs_.erase(id);
  if (state->little_window) {
    state->Record("download_only_little_close_requested");
    state->window->Close();
  } else {
    state->Record("download_only_tab_close_requested");
    DetachedReady(id);  // Close and discard the temporary Today entry without archiving it.
  }
}
void WorkspaceController::OnFaviconChanged(CefRefPtr<CefBrowser> browser, const std::vector<CefString>& urls) {
  const auto host = FaviconKeyForCefUrl(browser->GetMainFrame()->GetURL());
  for (const auto& url : urls) {
    if (host.starts_with("loopback:") || host.starts_with("origin:")) {
      CefURLParts parts;
      if (!CefParseURL(url, parts) || CefString(&parts.scheme) == "sol" || CefString(&parts.scheme) == "chrome") continue;
    }
    RequestTabFavicon(browser, host, url);
    break;
  }
}
void WorkspaceController::RequestTabFavicon(CefRefPtr<CefBrowser> browser, const std::string& host, const CefString& url) {
  const auto state = state_.lock();
  const int id = browser->GetIdentifier();
  const auto profile = ProfileForBrowser(state,browser);
  const auto icons = profile ? profile->favicons : state ? state->favicons : nullptr;
  if (!state || !icons || !browser_nodes_.contains(id) || host.empty()) return;
  const auto token = icons->Begin(id, url.ToString());
  if (!token) return;
  class Done final : public CefDownloadImageCallback {
   public:
    Done(std::weak_ptr<FaviconCache> cache, std::weak_ptr<AppSession> session, std::weak_ptr<HistoryService> history,
         std::string host, int browser, uint64_t token)
      : cache_(std::move(cache)), session_(std::move(session)), history_(std::move(history)),
        host_(std::move(host)), browser_(browser), token_(token) {}
    void OnDownloadImageFinished(const CefString&, int, CefRefPtr<CefImage> image) override {
      const auto cache = cache_.lock();
      if (!cache) return;
      int width = 0, height = 0;
      const auto png = image && !image->IsEmpty() ? image->GetAsPNG(1.0f, true, width, height) : nullptr;
      // A 32 px icon is a few KB; refuse anything larger.
      std::string bytes;
      if (png && png->GetSize() <= 12 * 1024) {
        bytes.resize(png->GetSize());
        if (png->GetData(bytes.data(), bytes.size(), 0) != bytes.size()) bytes.clear();
      }
      const auto result = cache->Complete(browser_, token_, host_, bytes);
      if (result.seeded) if (const auto history = history_.lock()) history->SaveFavicon(host_, bytes);
      if (!result.changed) return;
      // A live page can move to another window while the image is in flight.
      if (const auto session = session_.lock()) for (const auto& window : session->Windows()) {
        if (!window->workspace || !window->workspace->browser_nodes_.contains(browser_)) continue;
        if (window->probe && window->workspace->IsProtectedMediaBrowser(browser_)) window->Record("protected_media_favicon");
        window->workspace->Publish();
        break;
      }
    }
   private:
    std::weak_ptr<FaviconCache> cache_;
    std::weak_ptr<AppSession> session_;
    std::weak_ptr<HistoryService> history_;
    std::string host_;
    int browser_; uint64_t token_;
    IMPLEMENT_REFCOUNTING(Done);
  };
  // The browser downloads with the page's own context; nothing reaches the shell's network.
  browser->GetHost()->DownloadImage(url, true, 32, false,
      new Done(icons, session_, state->private_window ? nullptr : profile ? profile->history : state->history, host, id, *token));
}
bool WorkspaceController::PrepareShutdown(std::function<void(bool)> done) {
  CancelFolderRemoval();
  if (!ready_ || shutting_down_ || !creating_.empty() || !closing_.empty() || closing_commits_ || pending_commands_) {
    error_ = "Please wait for the current tab operation before closing the window"; Publish(); return false;
  }
  shutting_down_ = true; Publish();
  worker_->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce(
      [](std::shared_ptr<WorkspaceController> self, std::map<std::string, PageTitle> titles, std::function<void(bool)> done) {
        auto result = self->data_->store->Read();
        for (const auto& [id, title] : titles) {
          if (!result) break;
          result = self->data_->store->SetPageTitle(id, title.url, title.text);
        }
        CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, TreeResult result, std::function<void(bool)> done) {
          if (auto owner = weak.lock()) {
            if (!result) { owner->error_ = "Cannot verify saved session; window kept open"; owner->Publish(); }
            done(static_cast<bool>(result));
          }
        }, std::weak_ptr<WorkspaceController>(self), std::move(result), std::move(done)));
      }, shared_from_this(), pending_titles_, std::move(done))));
  return true;
}
void WorkspaceController::CancelShutdown() {
  shutting_down_ = false;
  for (const auto& [id, title] : pending_titles_) FlushPageTitle(id);
  Publish(); EnsureActive();
}
bool WorkspaceController::OnCrashed(CefRefPtr<CefBrowser> browser) {
  const auto id = browser->GetIdentifier();
  const auto binding = browser_nodes_.find(id);
  if (binding == browser_nodes_.end()) return false;
  if (shutting_down_ || closing_.contains(binding->second)) return true;
  if (!last_urls_.contains(id)) {
    const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == binding->second; });
    last_urls_[id] = node != tree_.nodes.end() ? node->url : "";
  }
  crashed_.insert(id); loaded_.erase(id);
  if (IsLinkPeekBrowser(id)) { if (const auto state=state_.lock(); state && state->embedded) state->embedded->PresentCrash(browser); Publish(); return true; }
  EnsureActive(); Publish(); return true;
}
bool WorkspaceController::DeveloperMode() const {
  if (!session_ || !session_->preferences || !session_->preferences->Get().developer_mode) return false;
  // Smoke tests serve their pages from 127.0.0.1 and expect ordinary tabs there (unloading,
  // archiving, cached reloads); a probe gets developer mode only when it asks for it.
  const auto state = state_.lock();
  return !state || !state->probe || CefCommandLine::GetGlobalCommandLine()->HasSwitch("probe-developer-mode");
}
bool WorkspaceController::DevelopmentPage(const std::string& url) const {
  return DeveloperMode() && DeveloperSiteEnabled(session_->preferences->Get(), url);
}
void WorkspaceController::Reload(bool bypass) {
  if (shutting_down_ || !closing_.empty()) return;
  if (ControlProtectedMedia("reload")) return;
  auto state = state_.lock();
  if (!state || !state->content) return;
  auto page = state->content;
  const auto id = page->GetIdentifier();
  if (crashed_.contains(id)) {
    const auto url = last_urls_[id];
    if (!PageUrlAllowed(url)) { error_ = "This page has no recoverable website address"; Publish(); return; }
    crashed_.erase(id); loaded_.erase(id);
    if (IsLinkPeekBrowser(id)) state->embedded->SetLinkPeek(id);
    else if (SelectedSplit()) EnsureActive(); else state->embedded->Activate(page);
    page->GetMainFrame()->LoadURL(url);
  } else if (bypass || DevelopmentPage(page->GetMainFrame()->GetURL().ToString())) {
    page->ReloadIgnoreCache();  // Developer mode: a local site always reloads its newest files.
  } else page->Reload();
  FocusBrowser(page);
  Publish();
}
void WorkspaceController::NavigateHistory(bool forward) {
  if (shutting_down_ || !closing_.empty()) return;
  if (ControlProtectedMedia(forward ? "forward" : "back")) return;
  auto state = state_.lock();
  if (!state || !state->content) return;
  auto page = state->content;
  if (forward ? !page->CanGoForward() : !page->CanGoBack()) return;
  if (crashed_.erase(page->GetIdentifier())) {
    loaded_.erase(page->GetIdentifier());
    if (IsLinkPeekBrowser(page->GetIdentifier())) state->embedded->SetLinkPeek(page->GetIdentifier());
    else if (SelectedSplit()) EnsureActive(); else state->embedded->Activate(page);
  }
  if (forward) page->GoForward(); else page->GoBack();
  FocusBrowser(page);
  Publish();
}
void WorkspaceController::OpenNewTab() {
  if (!ready_ || shutting_down_ || !closing_.empty() || closing_commits_) return;
  if (auto state = state_.lock()) {
    if (state->little_window) { FocusAddress(); return; }
    if (state->command_bar) state->command_bar->Open(true);
  }
  ++new_tab_request_; Publish();
}
void WorkspaceController::FocusAddress() {
  if (shutting_down_) return;
  if (auto state = state_.lock()) {
    if (state->command_bar) state->command_bar->Open(false);
  }
  ++address_request_; Publish();
}
void WorkspaceController::RequestSidebar(const std::string& action) {
  if (shutting_down_ || (action != "newSpace" && action != "newSpaceFromLibrary" && action != "editSpace" && action != "newFolder")) return;
  if (const auto state = state_.lock(); state && state->library_open) SetLibraryOpen(false);
  sidebar_action_ = action; ++sidebar_request_; Publish();
}
void WorkspaceController::CloseActive() {
  if (auto state = state_.lock(); state && state->little_window && state->window) { state->window->Close(); return; }
  if (HasLinkPeek()) { DismissLinkPeek(); return; }
  if (!tree_.active_id.empty()) Close(tree_.active_id, false);
}
void WorkspaceController::ReopenProtected(const std::string& url) {
  if (!RoutesProtectedMedia(url)) return;
  // Opening first: no page opens while a close is still in progress.
  OpenLink(url, true, [weak = weak_from_this(), old = tree_.active_id](int code, const std::string&, CefRefPtr<CefDictionaryValue>) {
    const auto self = weak.lock();
    if (self && !code && !old.empty() && !self->IsProtectedMedia(old)) self->Close(old, false);
  });
}
void WorkspaceController::CycleTab(bool reverse) {
  if (!ready_ || shutting_down_ || !closing_.empty() || closing_commits_) return;
  auto order = OrderedTabsForSpace(tree_, tree_.active_space);
  WithoutHiddenSplitMembers(tree_,order);
  if (order.empty()) return;
  auto current = pending_selections_ ? selection_cursor_ : tree_.active_id;
  for (const auto& split : tree_.splits) if (split.Contains(current) && std::find(order.begin(),order.end(),current) == order.end()) current = split.anchor;
  const auto found = std::find(order.begin(), order.end(), current);
  const auto index = found == order.end() ? (reverse ? 0 : order.size() - 1) : static_cast<size_t>(found - order.begin());
  selection_cursor_ = order[(index + (reverse ? order.size() - 1 : 1)) % order.size()];
  TreeCommand command{TreeAction::Activate}; command.id = selection_cursor_; ++pending_selections_;
  Dispatch(command, [weak = weak_from_this()](int, const std::string&, CefRefPtr<CefDictionaryValue>) {
    if (auto self = weak.lock()) {
      --self->pending_selections_;
      if (self->pending_selections_ == 0) self->selection_cursor_.clear();
    }
  }, true);
}
void WorkspaceController::CycleRecentTab(bool reverse) {
  if (!ready_ || shutting_down_ || !closing_.empty() || closing_commits_) {
    if (const auto state = state_.lock()) {
      auto details = CefDictionaryValue::Create();
      details->SetBool("ready", ready_); details->SetBool("closing", !closing_.empty()); details->SetBool("commits", closing_commits_);
      state->Record("recent_cycle_refused", details);
    }
    return;
  }
  auto order = OrderedTabsForSpace(tree_, tree_.active_space);
  WithoutHiddenSplitMembers(tree_,order);
  const bool starting = !recent_cycle_.active;
  auto current = pending_selections_ ? selection_cursor_ : tree_.active_id;
  for (const auto& split : tree_.splits) if (split.Contains(current) && std::find(order.begin(),order.end(),current) == order.end()) current = split.anchor;
  std::vector<UsedAt> saved;
  for (const auto& id : order) {
    const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
    if (node != tree_.nodes.end()) saved.push_back({id, node->last_active_at, node->closed_at});
  }
  const auto target = RecentCycleStep(recent_cycle_, RecentHistory(recent_, std::move(saved)), order, current, reverse);
  if (target.empty()) { if (starting) recent_cycle_.active = false; return; }
  const auto state = state_.lock();
  if (state) {
    auto details = CefDictionaryValue::Create();
    details->SetBool("starting", starting); details->SetBool("reverse", reverse);
    details->SetInt("index", static_cast<int>(recent_cycle_.index)); details->SetInt("count", static_cast<int>(recent_cycle_.order.size()));
    state->Record("recent_cycle_step", details);
  }
  // Nothing is switched while Ctrl is down: the selection moves (on the strip, once it shows) and the tab
  // changes when Ctrl is let go, as in Arc.
  if (!starting) { if (strip_shown_ && state && state->embedded) state->embedded->SelectTabSwitcher(static_cast<int>(recent_cycle_.index)); return; }
  recent_cycle_started_ = GetTickCount64();
  strip_shown_ = false;
  // A picture of the tab being left, for its card: it is still in front now.
  if (state && state->content && !tree_.active_id.empty()) thumbnails_.Capture(state->content, tree_.active_id);
  // The strip shows once Ctrl has been held a moment (a quick tap just switches); the cycle ends when Ctrl
  // is let go (a key bound to something else ends it at once).
  const auto poll = std::make_shared<std::function<void()>>();
  *poll = [weak = weak_from_this(), poll] {
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, std::shared_ptr<std::function<void()>> poll) {
      const auto self = weak.lock();
      if (!self || !self->recent_cycle_.active) return;
      const auto held = self->state_.lock();
      if (!(GetAsyncKeyState(VK_CONTROL) & 0x8000) && !(held && held->probe_ctrl_held)) { self->EndRecentCycle(); return; }
      if (!self->strip_shown_ && GetTickCount64() - self->recent_cycle_started_ >= 180) self->ShowRecentStrip();
      (*poll)();
    }, weak, poll), 30);
  };
  (*poll)();
}
std::vector<PageCorners::SwitcherCard> WorkspaceController::SwitcherCards() {
  std::vector<PageCorners::SwitcherCard> cards;
  const auto state = state_.lock();
  for (const auto& id : recent_cycle_.order) {
    PageCorners::SwitcherCard card;
    const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
    if (node != tree_.nodes.end()) {
      const auto live = sessions_.find(id);
      const auto url = live != sessions_.end() ? PageAddress(live->second) : node->url;
      std::string title;
      const auto page_title = page_titles_.find(id);
      if (node->custom_title) title = node->title;
      else if (live != sessions_.end() && page_title != page_titles_.end() && page_title->second.url == url) title = page_title->second.text;
      else if (!node->page_title.empty() && (url.empty() || url == "about:blank" || SamePageUrl(url, node->url))) title = node->page_title;
      if (title.empty()) title = node->title;
      std::string host;
      if (const size_t scheme = url.find("://"); scheme != std::string::npos) {
        const auto end = url.find_first_of("/?#", scheme + 3);
        host = url.substr(scheme + 3, end == std::string::npos ? std::string::npos : end - scheme - 3);
        if (host.starts_with("www.")) host.erase(0, 4);
      }
      card.title = CefString(title.empty() ? host : title).ToWString();
      const auto first = card.title.find_first_not_of(L" \t");
      card.letter = first == std::wstring::npos ? L"?" : std::wstring(1, static_cast<wchar_t>(towupper(card.title[first])));
      const auto profile = ProfileForNode(id);
      const auto favicons = profile ? profile->favicons : state ? state->favicons : nullptr;
      if (favicons) {
        std::optional<std::string> icon;
        if (live != sessions_.end()) icon = favicons->PageUrl(live->second->GetIdentifier());
        if (!icon) icon = favicons->EntryUrl(id, node->url);
        if (!icon) icon = favicons->Url(FaviconKeyForCefUrl(node->url));
        constexpr std::string_view kUi = "sol://ui";
        if (icon && icon->starts_with(kUi))
          if (const auto png = favicons->PngForPath(std::string_view(*icon).substr(kUi.size()))) card.icon = *png;
      }
      card.thumb = thumbnails_.Get(id);
    }
    card.current = id == tree_.active_id;
    cards.push_back(std::move(card));
  }
  return cards;
}
void WorkspaceController::ShowRecentStrip() {
  const auto state = state_.lock();
  if (!state || !state->embedded || !recent_cycle_.active) return;
  strip_shown_ = true;  // Once per cycle: without composition there is no strip, and no retry every 30 ms.
  state->embedded->ShowTabSwitcher(SwitcherCards(), static_cast<int>(recent_cycle_.index));
}
void WorkspaceController::EndRecentCycle() {
  if (!recent_cycle_.active) return;
  const auto state = state_.lock();
  if (state) state->Record("recent_cycle_end");
  if (state && state->embedded) state->embedded->HideTabSwitcher();
  strip_shown_ = false;
  const auto target = recent_cycle_.index < recent_cycle_.order.size() ? recent_cycle_.order[recent_cycle_.index] : std::string();
  recent_cycle_ = {};
  if (target.empty() || target == tree_.active_id) return;
  // The picture of the tab being left (taken when the cycle began) needs no wait: a surface capture also
  // answers for a page that is no longer in front.
  CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, std::string target) {
    const auto self = weak.lock();
    if (!self || self->shutting_down_ || !self->closing_.empty() ||
        std::none_of(self->tree_.nodes.begin(), self->tree_.nodes.end(), [&](const auto& n) { return n.id == target; })) return;
    self->selection_cursor_ = target;
    TreeCommand command{TreeAction::Activate}; command.id = target; ++self->pending_selections_;
    self->Dispatch(command, [weak](int, const std::string&, CefRefPtr<CefDictionaryValue>) {
      if (auto self = weak.lock()) {
        --self->pending_selections_;
        if (self->pending_selections_ == 0) self->selection_cursor_.clear();
      }
    }, true);
  }, weak_from_this(), target));
}
bool WorkspaceController::CloseCycleSelection() {
  const auto state = state_.lock();
  if (!recent_cycle_.active || !strip_shown_ || !state || !state->embedded) return false;
  const size_t index = recent_cycle_.index;
  if (index >= recent_cycle_.order.size()) return true;
  const auto id = recent_cycle_.order[index];
  if (id == tree_.active_id) return true;  // The tab in front is closed the usual way, not from the strip.
  recent_cycle_.order.erase(recent_cycle_.order.begin() + static_cast<std::ptrdiff_t>(index));
  recent_cycle_.index = std::min(index, recent_cycle_.order.size() - 1);
  Close(id, false);
  state->embedded->ShowTabSwitcher(SwitcherCards(), static_cast<int>(recent_cycle_.index));
  return true;
}
void WorkspaceController::CopyActiveLink(LinkFormat format) {
  if (!ready_ || shutting_down_ || tree_.active_id.empty()) return;
  std::string error;
  if (const int code = CopyTabLink(tree_.active_id, error, format); code && !error.empty()) Notify(error);
}
void WorkspaceController::SwitchSpaceAt(int index) {
  if (!ready_ || shutting_down_ || !closing_.empty() || closing_commits_ || index < 0) return;
  auto spaces = tree_.spaces;
  std::sort(spaces.begin(), spaces.end(), [](const auto& a, const auto& b) { return a.position < b.position; });
  if (index >= static_cast<int>(spaces.size()) || spaces[index].id == tree_.active_space) return;
  TreeCommand command{TreeAction::SwitchSpace}; command.id = spaces[index].id;
  Dispatch(command, {}, true);
}
void WorkspaceController::QueueExternalUrls(const std::vector<std::string>& urls, bool os_launch) {
  for (const auto& url : urls) {
    if (external_pending_.size() >= 16) break;
    if (UrlAllowed(url) || IsLocalFileUrl(url)) external_pending_.push_back({url, os_launch});
  }
  DrainExternalUrls();
}
void WorkspaceController::DrainExternalUrls() {
  DrainLittleSolLinks();
  const auto state = state_.lock();
  if (external_opening_ || external_pending_.empty() || !CanOpen() || !state || !state->embedded || !state->window) return;
  auto [url, os_launch] = std::move(external_pending_.front());
  external_pending_.erase(external_pending_.begin());
  const auto destination = os_launch && session_ ? ResolveExternalLink(*session_, url) : kLinkRecentSpace;
  if (destination == kLinkLittleSol && session_->new_little_window && session_->new_little_window(state, url)) {
    DrainExternalUrls();
    return;
  }
  external_opening_ = true;
  auto done = [weak = weak_from_this()](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
    if (const auto self = weak.lock()) {
      self->external_opening_ = false;
      if (code) self->Notify(error);
      self->DrainExternalUrls();
    }
  };
  if (destination == kLinkRecentSpace || destination == kLinkLittleSol) {
    OpenTyped(url, std::move(done));
  } else {
    CefURLParts parts;
    CefParseURL(url, parts);
    OpenPage(url, CefString(&parts.host).ToString().substr(0, 240), true, std::move(done), "", "", std::string(destination));
  }
}
void WorkspaceController::OpenLink(const std::string& url, bool foreground, Reply done, const std::string& initiator,
                                   CefRefPtr<CefBrowser> opener) {
  if (!UrlAllowed(url)) { if (done) done(409, "Cannot open this link now", nullptr); return; }
  CefURLParts parts; CefParseURL(url, parts);
  std::string after;
  if (opener) for (const auto& [id, browser] : sessions_) if (browser->IsSame(opener)) after = id;
  if (after.empty()) link_opener_.clear();
  else if (after != link_opener_) { link_opener_ = after; link_last_.clear(); }
  else if (std::any_of(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == link_last_ && !n.archived && !n.pinned && n.parent.empty(); }))
    after = link_last_;  // The next link from the same tab goes below the previous one.
  const auto* service = RoutesProtectedMedia(url) ? ProtectedMediaForUrl(url) : nullptr;
  OpenPage(url, service ? service->title : CefString(&parts.host).ToString().substr(0, 240),
      foreground, std::move(done), initiator, after);
}
void WorkspaceController::OpenFile(const std::string& url, bool foreground) {
  if (!IsLocalFileUrl(url) || !CanOpen()) return;
  OpenPage(url, FileTitle(url), foreground, {});
}
void WorkspaceController::OpenTyped(const std::string& url, Reply done) {
  if (const auto state = state_.lock(); state && !state->spotify_probe_slot.empty() &&
      (url == "https://open.spotify.com/" || url == "https://open.spotify.com")) {
    const auto existing = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& node) {
      return !node.archived && node.space == tree_.active_space && node.url == state->spotify_probe_slot;
    });
    if (existing != tree_.nodes.end()) {
      TreeCommand activate{TreeAction::Activate};
      activate.id = existing->id;
      Dispatch(activate, std::move(done), true);
      return;
    }
    OpenPage(state->spotify_probe_slot, "Spotify", true, std::move(done));
    return;
  }
  if (IsLocalFileUrl(url)) OpenPage(url, FileTitle(url), true, std::move(done)); else OpenLink(url, true, std::move(done));
}
bool WorkspaceController::AdoptExtensionPage(const std::string& url, const std::string& profile) {
  // Never route website-initiated navigation here: a browser-initiated load of
  // a chrome-extension:// page would bypass web_accessible_resources checks.
  if (!PageUrlAllowed(url) || !CanOpen()) return false;
  if (!profile.empty() && profile != BrowsingProfileId(tree_)) {
    const auto space = std::find_if(tree_.spaces.begin(),tree_.spaces.end(),[&](const auto& s) { return s.profile == profile; });
    if (space == tree_.spaces.end()) return false;
    TreeCommand command; command.action = TreeAction::SwitchSpace; command.id = space->id; command.expected_revision = tree_.revision;
    Dispatch(command,[weak=weak_from_this(),url,profile](int code,const std::string&,CefRefPtr<CefDictionaryValue>) {
      if (const auto self=weak.lock(); self && !code) self->AdoptExtensionPage(url,profile);
    });
    return true;
  }
  std::string title = "Extension page";
  if (UrlAllowed(url)) { CefURLParts parts; CefParseURL(url, parts); title = CefString(&parts.host).ToString().substr(0, 240); }
  OpenPage(url, title, true, {});
  return true;
}
void WorkspaceController::ReopenClosed() {
  if (!ready_ || shutting_down_) return;
  const TreeNode* latest = nullptr;
  for (const auto& node : tree_.nodes)
    if (!node.folder && node.archived && node.archived_at > 0 && (!latest || node.archived_at > latest->archived_at)) latest = &node;
  if (!latest) { Notify(InterfaceText(session_ ? session_->interface_locale : "en", InterfaceMessage::WindowNoRecent)); return; }
  auto command = CefDictionaryValue::Create(); command->SetString("method", "tree.restore");
  command->SetString("id", latest->id); command->SetDouble("expectedRevision", static_cast<double>(tree_.revision));
  Handle(command, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
}
int WorkspaceController::Duplicate(const std::string& id, std::string& error) {
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
  if (node == tree_.nodes.end() || node->folder || node->archived) { error = "Tab is not available"; return 404; }
  // The page's current address, not only the saved one.
  const auto live = sessions_.find(id);
  std::string url = node->url;
  if (live != sessions_.end() && !crashed_.contains(live->second->GetIdentifier())) {
    const auto current = PageAddress(live->second);
    if (PageUrlAllowed(current)) url = current;
  }
  if (IsInternalPageUrl(url)) { OpenInternalPage(url, node->title); return 0; }  // One tab per internal page.
  if (!PageUrlAllowed(url)) { error = "This tab cannot be duplicated"; return 409; }
  if (!CanOpen()) { error = "Cannot open a tab now"; return 409; }
  const auto live_title = page_titles_.find(id);
  const auto title = live_title != page_titles_.end() && live_title->second.url == url && !live_title->second.text.empty() ? live_title->second.text :
      SamePageUrl(url, node->url) && !node->page_title.empty() ? node->page_title : node->title;
  OpenPage(url, title.substr(0, 240), true, {});
  return 0;
}
int WorkspaceController::SetMuted(const std::string& id, bool muted, std::string& error) {
  const auto live = sessions_.find(id);
  if (live == sessions_.end()) { error = "Tab is not open"; return 409; }
  if (IsProtectedMedia(id)) {
    if (!session_->protected_media->Control(live->second->GetIdentifier(), "set-muted", muted ? 1 : 0)) {
      error = "Protected Media is unavailable"; return 409;
    }
  } else live->second->GetHost()->SetAudioMuted(muted);
  Publish();
  return 0;
}
void WorkspaceController::OpenInternalPage(std::string_view url, const std::string& title) {
  // Reuse an open tab of that page instead of stacking copies.
  for (const auto& node : tree_.nodes) {
    // A board has one tab in the whole window: two would save over each other.
    if (node.folder || node.archived || node.url != url ||
        (EaselIdFromUrl(url).empty() && BrowsingProfileId(tree_,node.id) != BrowsingProfileId(tree_))) continue;
    auto command = CefDictionaryValue::Create(); command->SetString("method", "tree.activate");
    command->SetString("id", node.id); command->SetDouble("expectedRevision", static_cast<double>(tree_.revision));
    Handle(command, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
    return;
  }
  OpenPage(std::string(url), title, true, {});
}
void WorkspaceController::Notify(const std::string& text) {
  notice_ = text.substr(0, 240); ++notice_id_; Publish();
  // Without a top bar the shell has nowhere to show it: the window's toast instead.
  if (const auto state = state_.lock(); state && state->sidebar_address && state->embedded)
    state->embedded->Notify("notice", CefString(notice_).ToWString(), {}, L"", 6000);
}
bool WorkspaceController::CanOpen() const {
  return ready_ && !shutting_down_ && !profile_changing_ && !folder_removal_ && closing_.empty() && !closing_commits_ && opening_links_ + creating_.size() < 16;
}
void WorkspaceController::RegisterNamedTab(CefRefPtr<CefBrowser> browser, const std::string& url, int opener_id, bool foreground) {
  const auto state = state_.lock();
  CefURLParts parts;
  if (!state || !CanOpen() || !UrlAllowed(url) || !CefParseURL(url, parts) ||
      !browser->GetHost()->GetRequestContext()->IsSharingWith(state->WebContext())) {
    browser->GetHost()->CloseBrowser(true);
    return;
  }

  // Write an inactive entry first. The browser already exists and Chromium
  // owns its navigation, so EnsureActive must not create a replacement.
  TreeCommand create{TreeAction::CreateTab};
  create.url = url;
  create.title = CefString(&parts.host).ToString().substr(0, 240);
  if (const auto opener = browser_nodes_.find(opener_id); opener != browser_nodes_.end()) create.after = opener->second;
  ++opening_links_;
  Dispatch(std::move(create), [weak = weak_from_this(), browser, foreground](int code, const std::string&, CefRefPtr<CefDictionaryValue> snapshot) {
    const auto self = weak.lock();
    if (!self) return;
    --self->opening_links_;
    const auto state = self->state_.lock();
    const bool live = state && browser->IsValid() && state->browsers.contains(browser->GetIdentifier());
    if (!code && snapshot) {
      const auto id = snapshot->GetString("createdId").ToString();
      const auto profile = self->ProfileForNode(id);
      if (live && browser->GetHost()->GetRequestContext()->IsSharingWith(profile ? profile->context : state->WebContext()) &&
          self->AdoptPage(browser, id, foreground)) {
        self->OnPageChanged(browser);
        state->Record("named_link_tab_created");
        return;
      }
      self->RemoveDetachedToday(id);
    }
    if (live) browser->GetHost()->CloseBrowser(true);
  }, true);
}
void WorkspaceController::OpenPage(const std::string& url, const std::string& title, bool foreground, Reply done, const std::string& initiator,
                                   const std::string& after, const std::string& space) {
  if (!CanOpen()) { if (done) done(409, "Cannot open this link now", nullptr); return; }
  // Little Sol keeps its one page: a link, an internal page or an extension page goes to a Space.
  if (LittleWindowHasPage()) { OpenFromLittleWindow(url, title, foreground, std::move(done), initiator); return; }
  // Registered before the tab exists: a foreground page is created while the
  // command completes, before the reply below runs.
  // Both ends must be websites: LoadURLFromInitiator loads nothing otherwise.
  const auto web = [](const std::string& value) { return HasWebScheme(value); };
  if (web(initiator) && web(url)) link_initiator_by_url_[url] = initiator;
  TreeCommand command{TreeAction::CreateTab}; command.url = url;
  command.title = title; command.value = foreground; command.after = after; command.space = space;
  ++opening_links_;
  Dispatch(command, [weak = weak_from_this(), foreground, url, done = std::move(done)](int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) {
    if (auto self = weak.lock()) {
      --self->opening_links_;
      // Consumed by the page's creation below or above; never kept stale.
      struct Forget { WorkspaceController* self; std::string url; ~Forget() { self->link_initiator_by_url_.erase(url); } } forget{self.get(), url};
      auto state = self->state_.lock();
      if (!code && state && !self->shutting_down_) {
        const auto id = snapshot->GetString("createdId").ToString();
        if (!self->link_opener_.empty() && !id.empty()) self->link_last_ = id;
        const auto node = std::find_if(self->tree_.nodes.begin(), self->tree_.nodes.end(), [&](const auto& n) { return n.id == id; });
        if (node != self->tree_.nodes.end() && HasWebScheme(url)) self->provisional_web_tabs_.insert(id);
        if (!foreground && node != self->tree_.nodes.end() && !self->creating_.contains(id)) {
          self->creating_.insert(id);
          if (!self->CreateLive(node->url, id)) {
            self->creating_.erase(id); self->provisional_web_tabs_.erase(id);
            self->error_ = "Cannot create page"; self->Publish();
          }
        }
      } else if (code && !done) { self->error_ = error; self->Publish(); }
    }
    if (done) done(code, error, snapshot);
  }, true);
}
void WorkspaceController::ResizeWindow(bool size_only) {
  const auto state = state_.lock();
  if (!state) return;
  // Link Peek has its own bounds in the full snapshot. Interrupting a Library
  // glide also needs that snapshot to clear the shell's matching animation.
  const bool layout_only = size_only && !HasLinkPeek() && !rail_pending_ && !rail_running_;
  SetSidebarVisible(state->sidebar_visible, layout_only);
}
void WorkspaceController::SetSidebarVisible(bool visible, bool live, bool animate) {
  auto state = state_.lock();
  if (!state || !state->window || !state->embedded || shutting_down_) return;
  if (state->little_window) visible = false;
  state->sidebar_visible = visible;
  // The page changes width once, never per frame (resizing a Chrome page every
  // frame shows unrendered strips). Showing docks the shape at once and the
  // shell slides its content in (Arc). Hiding is instant (user decision after
  // two animated variants stuttered).
  const auto client = state->window->GetClientAreaBoundsInScreen();
  const int width = WorkspaceRailWidth(client.width, visible, state->sidebar_width, state->VisibleLibrarySection(), state->library_spaces);
  LARGE_INTEGER frequency, t0, t1, t2, t3; QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&t0);
  if (state->sidebar_peek) state->sidebar_peek->SetEnabled((!visible && !state->library_open) || state->embedded->IsBrowserFullscreen());
  QueryPerformanceCounter(&t1);
  // A live resize publishes only the layout delta; the DevTools dock follows
  // the page without queuing its own workspace refresh.
  if (live && state->devtools_dock) state->devtools_dock->SetLive(true);
  const int from = state->embedded->Bounds().x - kContentInset;
  // Any other layout settles a running Library glide at once.
  ++rail_generation_; rail_pending_ = rail_running_ = false;
  // Only a lone page glides: split panes, Link Peek, docked DevTools and
  // fullscreen keep their own layouts and move at once.
  if (animate && !live && from >= 0 && from != width && NativeMotionEnabled() && !state->embedded->HasSplit() &&
      !state->embedded->HasLinkPeek() && !state->embedded->IsFullscreen() &&
      !(state->devtools_dock && state->devtools_dock->Describe()))
    BeginRail(from, width);
  else LayoutSidebar(width, true);
  if (live && state->devtools_dock) state->devtools_dock->SetLive(false);
  QueryPerformanceCounter(&t2);
  if (live) PublishLayout(); else Publish();
  QueryPerformanceCounter(&t3);
  if (state->probe) {
    auto ms = [&](LARGE_INTEGER a, LARGE_INTEGER b) { return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / frequency.QuadPart; };
    auto data = CefDictionaryValue::Create(); data->SetBool("visible", visible);
    data->SetDouble("peek_ms", ms(t0, t1)); data->SetDouble("layout_ms", ms(t1, t2)); data->SetDouble("publish_ms", ms(t2, t3));
    state->Record("sidebar_visible_timing", data);
  }
}
bool WorkspaceController::SetLibraryOpen(bool open) {
  const auto state = state_.lock();
  if (!ready_ || shutting_down_ || !state || !state->window || !state->embedded || state->standalone_window ||
      state->private_window || (open && state->embedded->IsFullscreen())) return false;
  if (state->library_open == open) return true;
  // Moving between the floating sidebar and the Library retires the old
  // text input target. The floating browser may still exist off-screen.
  state->ui_editing = false;
  state->library_open = open;
  SetSidebarVisible(state->sidebar_visible, false, true);
  if (open || !state->content) FocusShell(state);
  else FocusBrowser(state->content);
  return true;
}
void WorkspaceController::OpenDownloads(bool toggle) {
  const auto state = state_.lock();
  if (!state) return;
  if (toggle && state->library_open && state->library_section == "downloads") { SetLibraryOpen(false); return; }
  if (SetLibraryOpen(true) && SetLibrarySection("downloads")) return;
  OpenDownloadsPage();
}
void WorkspaceController::OpenEasels() {
  if (!SetLibraryOpen(true) || !SetLibrarySection("easels")) OpenInternalPage(kEaselsUrl, "Easels");
}
bool WorkspaceController::SetLibrarySection(const std::string& section) {
  const auto state = state_.lock();
  if (!state || !state->library_open || (section != "spaces" && section != "archive" && section != "downloads" && section != "routes" && section != "boosts" && section != "easels")) return false;
  if (section == state->library_section) return true;
  state->library_section = section;
  SetSidebarVisible(state->sidebar_visible, false, true);
  return true;
}
void WorkspaceController::LayoutSidebar(double width, bool settled) {
  auto state = state_.lock();
  if (!state || !state->window || !state->embedded) return;
  const auto client = state->window->GetClientAreaBoundsInScreen();
  const int x = static_cast<int>(std::lround(width)) + kContentInset;
  // Library shifts the page by its width and keeps the sidebar layout's size.
  const int beside = state->library_open ? WorkspaceRailWidth(client.width, state->sidebar_visible, state->sidebar_width, {}) + kContentInset : x;
  const int top = state->PageTop();
  state->embedded->Resize(CefRect(x, top, std::max(1, client.width - beside - kContentInset),
                                  std::max(1, client.height - top - kContentInset)));
  if (!settled) return;
  state->embedded->QueueRaise();
  // Probe evidence once the animation has settled and the page is revealed
  // (a cold page's input is held until its first frame; up to ~2 s).
  if (state->probe) RecordSidebarLayout(state_, 40);
}
// The Library glide only moves the page: Library keeps the page at its
// sidebar-layout size (WorkspaceContentArea), so open, close and section
// changes never resize it, and the window edge cuts off what does not fit.
//
// The shell's page card (the rounded card with the page's shadow) must travel
// with the page edge. Timed apart they did not (user report 2026-11-26,
// measured by library_smoke.py): the page started when the command arrived,
// the card's CSS `left` transition only once the snapshot reached the shell
// (12-27 ms later), and the shell then presented no frame for 46-300 ms at a
// time (the Library's blurred entrance), so the card froze while the page moved
// on, up to 193 px apart. Now the snapshot carries the glide (libraryGlide:
// from, to, kLibraryGlideMs, the easing), the shell plays it as a compositor
// transform that keeps moving while its main thread is busy and reports when it
// started, and the page starts on that clock, one step per display frame.
void WorkspaceController::BeginRail(int from, int to) {
  LARGE_INTEGER now; QueryPerformanceCounter(&now);
  rail_from_ = from; rail_to_ = to; rail_requested_ = now.QuadPart; rail_frames_ = 0;
  rail_pending_ = true; rail_running_ = false;
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, int generation) {
    if (const auto state = weak.lock(); state && state->workspace) state->workspace->StartRail(generation, -1);
  }, state_, rail_generation_), kLibraryGlideHandshakeMs);
}
void WorkspaceController::StartLibraryGlide(int id, double elapsed_ms) {
  StartRail(id, std::clamp(elapsed_ms, 0.0, static_cast<double>(kLibraryGlideMs)));
}
bool WorkspaceController::StartRail(int generation, double elapsed_ms) {
  const auto state = state_.lock();
  const bool acknowledged = elapsed_ms >= 0;
  // A card that starts after the page gave up waiting still sets the clock
  // (a step back of a few ms, near the curve's gentle start).
  const bool late = acknowledged && rail_running_ && !rail_acknowledged_;
  if (generation != rail_generation_ || !(rail_pending_ || late) || shutting_down_ || !state) return false;
  LARGE_INTEGER now, frequency; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&frequency);
  const double waited = static_cast<double>(now.QuadPart - rail_requested_) * 1000.0 / frequency.QuadPart;
  // A move reaches the screen with the next composed frame, while the card's
  // compositor frame is timed for when it is shown: run one display frame
  // ahead, or the page trails the card by a frame (~8 px mid-glide, probe).
  double lead = 0;
  DWM_TIMING_INFO timing{}; timing.cbSize = sizeof(timing);
  if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.qpcRefreshPeriod)
    lead = std::clamp(timing.qpcRefreshPeriod * 1000.0 / frequency.QuadPart, 0.0, 20.0);
  // Unacknowledged: the page glides alone, from its start (a card that has
  // not drawn yet cannot have moved).
  const double elapsed = (acknowledged ? elapsed_ms : 0) + lead;
  rail_started_ = now.QuadPart - static_cast<long long>(elapsed * frequency.QuadPart / 1000.0);
  rail_acknowledged_ = acknowledged;
  if (late) {
    if (state->probe) {
      auto data = CefDictionaryValue::Create(); data->SetInt("id", generation); data->SetDouble("waited_ms", waited);
      state->Record("library_rail_late_card", data);
    }
    return true;  // The running pacer continues on the new clock.
  }
  rail_pending_ = false; rail_running_ = true;
  if (state->probe) {
    auto data = CefDictionaryValue::Create();
    data->SetInt("id", generation); data->SetBool("acknowledged", acknowledged);
    data->SetDouble("elapsed_ms", elapsed - lead); data->SetDouble("lead_ms", lead); data->SetDouble("waited_ms", waited);
    state->Record("library_rail_start", data);
  }
  // Paced by the display, like the card's compositor animation: a timer step
  // (~15.6 ms) left the page up to 45 px behind the card on a fast display.
  if (StepRail(generation))
    StartDisplayPacer([weak = state_, generation] {
      const auto state = weak.lock();
      return state && state->workspace && state->workspace->StepRail(generation);
    });
  return true;
}
bool WorkspaceController::StepRail(int generation) {
  const auto state = state_.lock();
  if (generation != rail_generation_ || !rail_running_ || shutting_down_ || !state || !state->window || !state->embedded) return false;
  LARGE_INTEGER now, frequency; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&frequency);
  const double t = std::clamp(static_cast<double>(now.QuadPart - rail_started_) * 1000.0 / frequency.QuadPart / kLibraryGlideMs, 0.0, 1.0);
  if (t >= 1 || state->embedded->HasSplit() || state->embedded->HasLinkPeek() || state->embedded->IsFullscreen()) {
    ++rail_generation_; rail_running_ = false;
    LayoutSidebar(rail_to_, true);
    if (state->probe) {
      auto data = CefDictionaryValue::Create();
      data->SetInt("from", rail_from_); data->SetInt("to", rail_to_); data->SetInt("frames", rail_frames_);
      state->Record("library_rail_animation", data);
    }
    return false;
  }
  if (state->probe && state->content) {
    // Probe evidence of what the screen shows, not only what was asked: the
    // page window's left edge and where the composited screen shows the
    // page's colour (scripts/library_smoke.py paints its fixture #e0115f).
    RECT page{}; POINT origin{0, 0};
    GetWindowRect(state->content->GetHost()->GetWindowHandle(), &page); ClientToScreen(state->window->GetWindowHandle(), &origin);
    RECT client{}; GetClientRect(state->window->GetWindowHandle(), &client);
    int visible = -1, card = -1;
    // One row of the composited screen, copied in a single blit (per-pixel reads take ~1 ms each).
    if (HDC screen = GetDC(nullptr)) {
      const int width = client.right, y = origin.y + client.bottom / 2;
      HDC memory = CreateCompatibleDC(screen);
      BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(info.bmiHeader); info.bmiHeader.biWidth = width;
      info.bmiHeader.biHeight = -1; info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
      void* bits = nullptr;
      if (HBITMAP row = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0); row && bits) {
        const auto old = SelectObject(memory, row);
        BitBlt(memory, 0, 0, width, 1, screen, origin.x, y, SRCCOPY);
        GdiFlush();
        const auto* pixels = static_cast<const unsigned char*>(bits);  // BGRA
        // The probe paints the shell's page card #00d46a: its left edge shows
        // wherever the card is behind (left of) the native page.
        for (int x = 0; x < width; ++x) {
          const unsigned char b = pixels[x * 4], g = pixels[x * 4 + 1], r = pixels[x * 4 + 2];
          if (card < 0 && r < 90 && g > 150 && b < 150) card = x;
          if (r > 200 && g < 60 && b > 70 && b < 130) { visible = x; break; }
        }
        SelectObject(memory, old); DeleteObject(row);
      }
      DeleteDC(memory); ReleaseDC(nullptr, screen);
    }
    auto frame = CefDictionaryValue::Create();
    frame->SetDouble("t", t); frame->SetInt("asked", state->embedded->Bounds().x);
    frame->SetInt("from", rail_from_); frame->SetInt("to", rail_to_);
    frame->SetInt("window", page.left - origin.x); frame->SetInt("screen", visible); frame->SetInt("card", card);
    frame->SetDouble("scale", state->window->GetDisplay()->GetDeviceScaleFactor());
    state->Record("library_rail_frame", frame);
  }
  // A gentle start (kLibraryGlideEasing). Ease-out quart moved ~70% of the way
  // in the first third and read as a jump (probe).
  const auto& curve = kLibraryGlideEasing;
  const double eased = CubicBezier(curve[0], curve[1], curve[2], curve[3], t);
  const double rail = rail_from_ + (rail_to_ - rail_from_) * eased;
  const auto client = state->window->GetClientAreaBoundsInScreen();
  const int x = static_cast<int>(std::lround(rail)) + kContentInset;
  const int width = std::max(1, client.width - WorkspaceRailWidth(client.width, state->sidebar_visible, state->sidebar_width, {}) - 2 * kContentInset);
  const int top = state->PageTop();
  state->embedded->Resize(CefRect(x, top, width, std::max(1, client.height - top - kContentInset)));
  ++rail_frames_;
  return true;
}
void WorkspaceController::RecordSidebarLayout(std::weak_ptr<State> weak, int attempts) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, int attempts) {
    auto state = weak.lock();
    if (!state || !state->embedded || !state->content) return;
    if (state->embedded->Presenting() && attempts > 0) { RecordSidebarLayout(weak, attempts - 1); return; }
    auto data = CefDictionaryValue::Create();
    data->SetBool("visible", state->sidebar_visible);
    data->SetBool("native_geometry", state->embedded->ActiveMatchesBounds());
    data->SetBool("native_input", state->embedded->ActiveOwnsInputArea());
    state->Record("sidebar_native_layout", data);
  }, weak, attempts), attempts == 40 ? 0 : 50);
}
void WorkspaceController::SetSidebarWidth(int width, bool save, Reply done) {
  auto state = state_.lock();
  if (!ready_ || shutting_down_ || !state || !state->window || !state->embedded) {
    done(409, "Workspace is not ready to resize", nullptr); return;
  }
  state->sidebar_width = width;
  // Live drag moves (!save): layout delta only, no tree snapshot to every UI.
  if (state->sidebar_visible && !state->embedded->IsBrowserFullscreen()) SetSidebarVisible(true, !save);
  else if (save) Publish(); else PublishLayout();  // Floating resize leaves the native website viewport alone.
  // DOM pointer capture/focus in Alloy does not transfer the Win32 keyboard
  // target away from an embedded Chrome page. Resize is a Shell interaction.
  if (state->sidebar_visible && (!state->sidebar_peek || !state->sidebar_peek->is_open())) FocusShell(state);
  if (!save) { done(0, "", LayoutSnapshot()); return; }
  ++pending_commands_;
  worker_->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce(
      [](std::shared_ptr<WorkspaceController> self, int width, Reply done) {
        auto result = self->data_->store->SetSidebarWidth(width);
        CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, TreeResult result, Reply done) {
          if (auto owner = weak.lock()) { --owner->pending_commands_; owner->CompleteMetadata(std::move(result), std::move(done)); }
        }, std::weak_ptr<WorkspaceController>(self), std::move(result), std::move(done)));
      }, shared_from_this(), width, std::move(done))));
}
bool WorkspaceController::WantsSidebarAddress(const std::shared_ptr<State>& state) {
  return state && state->workspace_mode && !state->little_window && state->session && state->session->preferences &&
      state->session->preferences->Get().sidebar_address_bar;
}
void WorkspaceController::ApplyToolbarLayout() {
  const auto state = state_.lock();
  if (!state || shutting_down_) return;
  const bool sidebar_address = WantsSidebarAddress(state);
  if (sidebar_address == state->sidebar_address) return;
  state->sidebar_address = sidebar_address;
  // The floating sidebar's top moved with the layout; it slides in again on the next edge visit.
  if (state->sidebar_peek) state->sidebar_peek->Hide();
  state->top_reveal = 0;
  if (state->top_reveal_bar) state->top_reveal_bar->SetEnabled(sidebar_address);
  SetSidebarVisible(state->sidebar_visible);  // Lays the page out at the new top and publishes.
  auto details = CefDictionaryValue::Create(); details->SetBool("sidebar_address", sidebar_address);
  state->Record("toolbar_layout_applied", details);
}
void WorkspaceController::LayoutPageTop(bool settled) {
  const auto state = state_.lock();
  if (!state || !state->window || !state->embedded || shutting_down_) return;
  // A running Library glide places the page on its own frames; it reads PageTop() too.
  if (!rail_running_ && !rail_pending_) {
    const auto client = state->window->GetClientAreaBoundsInScreen();
    LayoutSidebar(WorkspaceRailWidth(client.width, state->sidebar_visible, state->sidebar_width,
                                     state->VisibleLibrarySection(), state->library_spaces), settled);
  }
  if (settled) Publish(); else PublishLayout();
}
void WorkspaceController::ApplyTheme(const std::shared_ptr<State>& state) {
  state->theme_dark = ResolveDark(state->theme.mode, SystemPrefersDark());
  state->theme_palette_css.store(std::make_shared<const std::string>(PaletteCss(state->theme,state->theme_dark)));
  state->theme_packed = static_cast<std::uint32_t>(state->theme.hue) | static_cast<std::uint32_t>(state->theme.intensity) << 9 |
                        static_cast<std::uint32_t>(state->theme.noise) << 17 | static_cast<std::uint32_t>(state->theme_dark) << 24;
  SetWorkspaceBackgroundTheme(state->theme, state->theme_dark, state->window ? state->window->GetWindowHandle() : nullptr);
  if (!state->window) return;
  // Authored light colors: the window behind the shell and the caption (only
  // visible while the shell paints), see style.css :root.
  const auto background = state->theme.palette?PaletteBackgroundAt(state->theme,state->theme_dark,.5,.5):Themed({231, 222, 237}, state->theme, state->theme_dark, true);
  const auto text = Themed({54, 45, 64}, state->theme, state->theme_dark);
  const HWND window=state->window->GetWindowHandle();
  const bool first=state->theme_window!=window;
  const auto window_background=WindowBackground(state);
  if(first||window_background!=state->theme_window_background)state->window->SetBackgroundColor(window_background);
  // A system backdrop: no caption fill, or DWM paints it over the backdrop's top strip.
  const COLORREF caption = state->translucent ? DWMWA_COLOR_NONE : RGB(background.r, background.g, background.b), caption_text = RGB(text.r, text.g, text.b);
  if(first||caption!=state->theme_caption)DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
  if(first||caption_text!=state->theme_caption_text)DwmSetWindowAttribute(window, DWMWA_TEXT_COLOR, &caption_text, sizeof(caption_text));
  const BOOL dark = state->theme_dark;
  if(first||state->theme_dark!=state->theme_window_dark)DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
  if(state->translucent&&(first||state->backdrop!=state->theme_window_backdrop))ApplySystemBackdrop(window,state->backdrop);
  state->theme_window=window;state->theme_window_background=window_background;
  state->theme_caption=caption;state->theme_caption_text=caption_text;
  state->theme_window_dark=state->theme_dark;state->theme_window_backdrop=state->backdrop;
  if(state->embedded)state->embedded->RefreshTheme();
  if (state->menu_popup) state->menu_popup->RefreshTheme();
  if (state->settings_window) state->settings_window->RefreshTheme();
}
cef_color_t WorkspaceController::WindowBackground(const std::shared_ptr<State>& state) {
  // With a system backdrop the window stays transparent and the UI paints a translucent tint.
  const auto background = state->theme.palette?PaletteBackgroundAt(state->theme,state->theme_dark,.5,.5):Themed({231, 222, 237}, state->theme, state->theme_dark, true);
  if(state->translucent&&state->backdrop!="none")return CefColorSetARGB(0,0,0,0);
  return CefColorSetARGB(255,background.r,background.g,background.b);
}
bool WorkspaceController::ParseThemeCommand(CefRefPtr<CefDictionaryValue> d, Theme& theme, bool& save) {
  if (!d || d->GetSize() != 6+size_t(d->HasKey("palette"))+size_t(d->HasKey("spaceId")) || d->GetType("hue") != VTYPE_INT || d->GetType("intensity") != VTYPE_INT ||
      d->GetType("mode") != VTYPE_STRING || d->GetType("noise") != VTYPE_INT || d->GetType("save") != VTYPE_BOOL) return false;
  const auto mode = d->GetString("mode").ToString();
  const int mode_value = mode == "light" ? 0 : mode == "dark" ? 1 : mode == "system" ? 2 : -1;
  if (!ValidTheme(d->GetInt("hue"), d->GetInt("intensity"), mode_value, d->GetInt("noise"))) return false;
  theme = {d->GetInt("hue"), d->GetInt("intensity"), static_cast<ThemeMode>(mode_value), d->GetInt("noise")};
  if (d->HasKey("spaceId") && (d->GetType("spaceId") != VTYPE_STRING || d->GetString("spaceId").length()!=36)) return false;
  if (d->HasKey("palette")) {
    if (!d->HasKey("spaceId") || d->GetType("palette")!=VTYPE_DICTIONARY) return false;
    const auto p=d->GetDictionary("palette");if(p->GetSize()!=(p->GetInt("version")==2?8+size_t(p->HasKey("rotation")):7)) return false;
    for(const auto* key:{"version","count","radius","lightness","harmony","kind","fill"})if(p->GetType(key)!=VTYPE_INT)return false;
    ThemePalette value{p->GetInt("version"),p->GetInt("count"),p->GetInt("radius"),p->GetInt("lightness"),p->GetInt("harmony"),p->GetInt("kind"),p->GetInt("fill")};
    if(value.version==2){if(p->HasKey("rotation")){if(p->GetType("rotation")!=VTYPE_INT)return false;value.rotation=p->GetInt("rotation");}
      if(p->GetType("circles")!=VTYPE_LIST)return false;const auto list=p->GetList("circles");if(list->GetSize()!=3)return false;
      for(size_t i=0;i<3;++i){if(list->GetType(i)!=VTYPE_DICTIONARY)return false;const auto c=list->GetDictionary(i);if(c->GetSize()!=3)return false;
        for(const auto* key:{"hue","distance","size"})if(c->GetType(key)!=VTYPE_INT)return false;
        value.circles[i]={c->GetInt("hue"),c->GetInt("distance"),c->GetInt("size")};}}
    if(!ValidPalette(value))return false;
    theme.palette=value;
  }
  save = d->GetBool("save");
  return true;
}
void WorkspaceController::SetTheme(const Theme& theme, bool save, Reply done, const std::string& space) {
  auto state = state_.lock();
  if (!ready_ || shutting_down_ || !state) { done(409, "Workspace is not ready", nullptr); return; }
  const auto target=space.empty()?tree_.active_space:space;
  const bool active=target==tree_.active_space;
  if (std::none_of(tree_.spaces.begin(),tree_.spaces.end(),[&](const auto& item){return item.id==target;})) {done(404,"Space no longer exists",nullptr);return;}
  if (!active&&!save) {done(409,"Space changed; reopen the theme editor",nullptr);return;}
  if (!ValidTheme(theme.hue,theme.intensity,static_cast<int>(theme.mode),theme.noise) || (theme.palette&&!ValidPalette(*theme.palette))) {done(400,"Invalid theme",nullptr);return;}
  const auto started=std::chrono::steady_clock::now();
  auto applied=started,published=started;
  if(active){++theme_generation_;state->theme=theme;ApplyTheme(state);applied=std::chrono::steady_clock::now();if(save)Publish();else PublishTheme();published=std::chrono::steady_clock::now();}
  if (!save) {
    auto snapshot=ThemeSnapshot();
    if(state->palette_probe||state->theme_preview_probe){
      const auto elapsed=[](auto a,auto b){return std::chrono::duration<double,std::milli>(b-a).count();};
      auto data=CefDictionaryValue::Create();data->SetDouble("apply_ms",elapsed(started,applied));
      data->SetDouble("publish_ms",elapsed(applied,published));data->SetDouble("snapshot_ms",elapsed(published,std::chrono::steady_clock::now()));
      data->SetInt("nodes",static_cast<int>(tree_.nodes.size()));state->Record("theme_preview_timing",data);
    }
    done(0, "", snapshot); return;
  }
  if(active)RememberTheme(state);
  ++pending_commands_;
  worker_->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce(
      [](std::shared_ptr<WorkspaceController> self, Theme theme, Reply done, std::string space,uint64_t generation) {
        auto result = self->data_->store->SetTheme(theme.hue, theme.intensity, static_cast<int>(theme.mode), theme.noise, space,theme.palette);
        CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, TreeResult result, Reply done,std::string space,uint64_t generation) {
          if (auto owner = weak.lock()) {
            --owner->pending_commands_;owner->preserve_theme_preview_=space==owner->tree_.active_space&&generation!=owner->theme_generation_;
            owner->CompleteMetadata(std::move(result),std::move(done));owner->preserve_theme_preview_=false;
          }
        }, std::weak_ptr<WorkspaceController>(self), std::move(result), std::move(done),space,generation));
      }, shared_from_this(), theme, std::move(done),target,theme_generation_)));
}
void WorkspaceController::RevertThemePreview() {
  auto state = state_.lock(); const auto* space = tree_.ActiveSpace();
  if (!ready_ || shutting_down_ || !state || !space) return;
  const Theme saved{space->theme_hue, space->theme_intensity, static_cast<ThemeMode>(space->theme_mode), space->theme_noise, space->theme_palette};
  ++theme_generation_; state->theme = saved; ApplyTheme(state); PublishTheme();
}
void WorkspaceController::TogglePin() {
  if (auto state = state_.lock(); state && state->standalone_window) return;
  if (!ready_ || shutting_down_ || !closing_.empty() || closing_commits_) return;
  const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == tree_.active_id; });
  if (node == tree_.nodes.end()) return;
  TreeCommand command{TreeAction::Pin}; command.id = node->id; command.value = !node->pinned;
  const auto live = sessions_.find(node->id);
  if (live != sessions_.end()) {
    const auto url = PageAddress(live->second);
    if (PageUrlAllowed(url)) command.url = url;
  }
  Dispatch(command, {}, true);
}
void WorkspaceController::NavigatePinned(const std::string& id, const std::string& url, Reply done) {
  const auto node = std::find_if(tree_.nodes.begin(),tree_.nodes.end(),[&](const auto& n) {
    return n.id == id && n.pinned && !n.archived && !n.folder;
  });
  if (!ready_ || shutting_down_ || tree_.active_id != id || node == tree_.nodes.end() ||
      !closing_.empty() || closing_commits_ || folder_removal_ || !UserUrlAllowed(url)) {
    done(409,"Pinned tab changed",nullptr);
    return;
  }
  const auto browser = LiveBrowser(id);
  const auto frame = browser ? browser->GetMainFrame() : nullptr;
  if (!frame) {
    done(409,"Pinned tab is still opening",nullptr);
    return;
  }
  if (crashed_.erase(browser->GetIdentifier())) {
    if (SelectedSplit()) EnsureActive();
    else if (const auto state = state_.lock()) state->embedded->Activate(browser);
  }
  frame->LoadURL(url);
  FocusBrowser(browser);
  Publish();
  done(0,"",Snapshot());
}
void WorkspaceController::Navigate(const std::string& url, Reply done) {
  if (done) done = Ordered(std::move(done));
  if (!ready_ || shutting_down_ || folder_removal_ || !closing_.empty() || closing_commits_ || !UserUrlAllowed(url)) { done(400, "Invalid active tab or URL", nullptr); return; }
  if (RoutesProtectedMedia(url) || ActiveProtectedMedia()) { OpenTyped(url, std::move(done)); return; }
  if (const auto state = state_.lock(); state && !state->spotify_probe_slot.empty() &&
      (url == "https://open.spotify.com/" || url == "https://open.spotify.com")) {
    OpenTyped(url, std::move(done));
    return;
  }
  if (HasLinkPeek()) {
    const auto browser=LiveBrowser(link_peek_id_); if (!browser || link_peek_closing_) { done(409,"Link preview is opening",nullptr); return; }
    browser->GetMainFrame()->LoadURL(url); FocusBrowser(browser); Publish(); done(0,"",Snapshot()); return;
  }
  const auto open = [&] { OpenTyped(url, std::move(done)); };
  if (tree_.active_id.empty()) { open(); return; }
  const auto active = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == tree_.active_id; });
  // The history page never navigates away; an address typed there opens a tab.
  if (active != tree_.nodes.end() && IsInternalPageUrl(active->url)) { open(); return; }
  if (const auto state = state_.lock(); state && !state->spotify_probe_slot.empty() &&
      active != tree_.nodes.end() && active->url == state->spotify_probe_slot) { open(); return; }
  if (active != tree_.nodes.end() && active->pinned) {
    NavigatePinned(active->id,url,std::move(done)); return;
  }
  TreeCommand command{TreeAction::SetUrl}; command.id = tree_.active_id; command.url = url;
  const auto id = command.id;
  Dispatch(command, [weak = weak_from_this(), id, url, done = std::move(done)](int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) {
    if (auto self = weak.lock(); self && !code) {
      auto session = self->sessions_.find(id);
      if (session != self->sessions_.end()) {
        if (self->crashed_.erase(session->second->GetIdentifier())) { if (self->SelectedSplit()) self->EnsureActive(); else if (auto state = self->state_.lock()) state->embedded->Activate(session->second); }
        session->second->GetMainFrame()->LoadURL(url); FocusBrowser(session->second);
      }
    }
    if (done) done(code, error, snapshot);
  }, true);
}
void WorkspaceController::Handle(CefRefPtr<CefDictionaryValue> request, Reply done) {
  if (done) done = Ordered(std::move(done));
  if (profile_changing_) { done(409,"Finish changing the profile first",nullptr); return; }
  if (folder_removal_) { done(409,"Finish removing the folder first",nullptr); return; }
  if (shutting_down_) { done(409, "Window is closing", nullptr); return; }
  if (!ready_) { done(503, error_.empty() ? "Workspace is loading" : error_, nullptr); return; }
  if (shutting_down_ || !closing_.empty() || closing_commits_) { done(409, "Finish closing the page first", nullptr); return; }
  const auto method = request->GetString("method").ToString();
  if (HandleLinkPeek(request,done)) return;
  if (HandleMedia(request,done)) return;
  if (HandleLiveFolder(request,done)) return;
  if (HandleSplit(request,done)) return;
  if (auto state = state_.lock(); state && state->standalone_window &&
      (method.starts_with("space.") || method == "tree.createFolder" || method == "tree.pin" || method == "tree.moveToSpace" ||
       (method == "tree.place" && request->GetString("section") != "today"))) {
    done(403, "This window contains only local tabs", nullptr); return;
  }
  auto reject = [&done]() { done(400, "Invalid workspace command", nullptr); };
  const auto revision_type = request->GetType("expectedRevision");
  if (revision_type != VTYPE_INT && revision_type != VTYPE_DOUBLE) { reject(); return; }
  const double revision = revision_type == VTYPE_INT ? request->GetInt("expectedRevision") : request->GetDouble("expectedRevision");
  if (!std::isfinite(revision) || revision < 0 || revision > 9007199254740991.0 || std::floor(revision) != revision) { reject(); return; }
  TreeCommand command{TreeAction::Activate}; command.expected_revision = static_cast<std::int64_t>(revision);
  size_t fields = 0;
  auto text = [&](const char* name, size_t maximum, std::string& target) {
    if (request->GetType(name) != VTYPE_STRING || request->GetString(name).length() > maximum) return false;
    target = request->GetString(name).ToString(); return true;
  };
  if (method == "split.create") {
    command.action = TreeAction::CreateSplit; fields = 5;
    if (!text("id",36,command.id) || !text("otherId",36,command.parent) || request->GetType("vertical") != VTYPE_BOOL) { reject(); return; }
    command.value = request->GetBool("vertical");
  } else if (method == "split.remove") {
    command.action = TreeAction::RemoveSplit; fields = 3;
    if (!text("id",36,command.id)) { reject(); return; }
  } else if (method == "split.swap") {
    // Two panes swap without naming them; three or four name both pages.
    command.action = TreeAction::SwapSplit; fields = request->HasKey("a") ? 5 : 3;
    if (!text("id",36,command.id) || (fields == 5 && (!text("a",36,command.parent) || !text("b",36,command.split_pane)))) { reject(); return; }
  } else if (method == "split.removePane") {
    command.action = TreeAction::RemoveSplitPane; fields = 4;
    if (!text("id",36,command.id) || !text("page",36,command.parent)) { reject(); return; }
  } else if (method == "split.rename") {
    command.action = TreeAction::RenameSplit; fields = 4;
    if (!text("id",36,command.id) || !text("title",240,command.title)) { reject(); return; }
  } else if (method == "profile.create" || method == "profile.rename") {
    if (const auto state = state_.lock(); !state || state->private_window || state->standalone_window) { done(409,"Profiles are managed in the main browser",nullptr); return; }
    command.action = method == "profile.create" ? TreeAction::CreateProfile : TreeAction::RenameProfile;
    fields = method == "profile.create" ? 3 : 4;
    if (!text("title",40,command.title) || (method == "profile.rename" && !text("id",36,command.id))) { reject(); return; }
    if (method=="profile.create" && request->HasKey("spaceIds")) {
      ++fields;
      if (request->GetType("spaceIds")!=VTYPE_LIST) { reject(); return; }
      const auto spaces=request->GetList("spaceIds");
      if (spaces->GetSize()>24) { reject(); return; }
      for (size_t i=0;i<spaces->GetSize();++i) {
        if (spaces->GetType(i)!=VTYPE_STRING || spaces->GetString(i).length()!=36) { reject(); return; }
        command.spaces.push_back(spaces->GetString(i));
      }
    }
  } else if (method == "profile.delete") {
    // Its Spaces and Favorites move to |profileId|; the default profile stays.
    if (const auto state = state_.lock(); !state || state->private_window || state->standalone_window) { done(409,"Profiles are managed in the main browser",nullptr); return; }
    command.action = TreeAction::DeleteProfile; fields = 4;
    if (!text("id",36,command.id) || !ValidBrowsingProfileId(command.id) || command.id == "default" ||
        !text("profileId",36,command.profile) || !ValidBrowsingProfileId(command.profile) || command.profile == command.id) { reject(); return; }
  } else if (method=="space.export") {
    command.action=TreeAction::ExportSpace; fields=4;
    if (!text("id",36,command.id) || !text("space",36,command.space)) { reject(); return; }
  } else if (method == "space.profile") {
    command.action = TreeAction::SetSpaceProfile; fields = 4;
    if (!text("id",36,command.id) || !text("profileId",36,command.profile) || !ValidBrowsingProfileId(command.profile)) { reject(); return; }
  } else if (method == "space.create") {
    command.action = TreeAction::CreateSpace; fields = 4;
    if (!text("title", 40, command.title) || !text("icon", 16, command.icon)) { reject(); return; }
    if (request->HasKey("profileId")) {
      ++fields;
      if (!text("profileId",36,command.profile) || !ValidBrowsingProfileId(command.profile)) { reject(); return; }
    }
  } else if (method == "tree.createFolder" || method == "tree.createTab") {
    command.action = method == "tree.createFolder" ? TreeAction::CreateFolder : TreeAction::CreateTab;
    fields = method == "tree.createFolder" ? 4 : 5;
    if (!text("parentId", 36, command.parent) || !text("title", 240, command.title)) { reject(); return; }
    if (command.action == TreeAction::CreateTab) {
      if (!text("url", 4096, command.url) || !UserUrlAllowed(command.url)) { reject(); return; }
      command.value = true;
    }
  } else {
    if (!text("id", 36, command.id)) { reject(); return; }
    if (method == "tree.rename") {
      command.action = TreeAction::Rename; fields = 4;
      if (!text("title", 240, command.title)) { reject(); return; }
    } else if (method == "tree.setFolderIcon") {
      // "" removes the glyph; the store checks the entry is a folder in this sidebar.
      command.action = TreeAction::SetFolderIcon; fields = 4;
      if (!text("icon", 32, command.icon) || !ValidFolderIcon(command.icon)) { reject(); return; }
      // Live Folder glyphs (workspace/live_folders.h) are set and cleared only by live.* commands.
      const auto target = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const TreeNode& n) { return n.id == command.id; });
      if (IsLiveFolderIcon(command.icon) || (target != tree_.nodes.end() && IsLiveFolderIcon(target->icon))) {
        done(409, "Live Folders keep their own icon", nullptr); return;
      }
    } else if (method == "tree.move" || method == "tree.place") {
      command.action = method == "tree.move" ? TreeAction::Move : TreeAction::Place; fields = method == "tree.move" ? 5 : 6;
      if (!text("parentId", 36, command.parent) || request->GetType("position") != VTYPE_INT) { reject(); return; }
      command.position = request->GetInt("position");
      if (method == "tree.place" && !text("section", 12, command.section)) { reject(); return; }
    } else if (method == "tree.pin" || method == "tree.expand") {
      command.action = method == "tree.pin" ? TreeAction::Pin : TreeAction::Expand; fields = 4;
      if (request->GetType("value") != VTYPE_BOOL) { reject(); return; }
      command.value = request->GetBool("value");
    } else if (method == "tree.usePageTitle") { command.action = TreeAction::AutomaticTitle; fields = 3; }
    else if (method == "tree.activate") { command.action = TreeAction::Activate; fields = 3; }
    else if (method == "tree.restore") { command.action = TreeAction::Restore; fields = 3; }
    else if (method == "tree.moveToSpace") {
      // Optional "unload": the user confirmed moving live pages to a Space of
      // another profile; they are unloaded first and reload there.
      command.action = TreeAction::MoveToSpace; fields = 4 + size_t(request->HasKey("unload"));
      if (!text("space", 36, command.space) || (request->HasKey("unload") && request->GetType("unload") != VTYPE_BOOL)) { reject(); return; }
      command.value = request->HasKey("unload") && request->GetBool("unload");
      if (request->HasKey("placement")) {
        ++fields;
        const auto placement = request->GetDictionary("placement");
        if (!placement || placement->GetSize() != 3 || placement->GetType("targetId") != VTYPE_STRING ||
            placement->GetString("targetId").length() > 36) { reject(); return; }
        const auto mode = placement->GetString("mode").ToString();
        const auto section = placement->GetString("section").ToString();
        if ((mode != "before" && mode != "after" && mode != "inside") ||
            (section != "pinned" && section != "today")) { reject(); return; }
        command.placement = SpacePlacement{placement->GetString("targetId").ToString(),
          mode == "inside" ? SpaceDropMode::Inside : mode == "before" ? SpaceDropMode::Before : SpaceDropMode::After,
          section == "pinned"};
      }
      // If the page on screen leaves, show the next one of this space.
      const auto moved = FolderNodeIds(tree_, command.id);
      const auto order = OrderedTabsForSpace(tree_, tree_.active_space);
      for (const auto& candidate : order) if (candidate != command.id && !std::binary_search(moved.begin(), moved.end(), candidate)) {
        command.next_active = candidate; break;
      }
    }
    else if (method == "space.edit") {
      command.action = TreeAction::EditSpace; fields = 5;
      if (!text("title", 40, command.title) || !text("icon", 16, command.icon)) { reject(); return; }
    }
    else if (method == "space.delete") { command.action = TreeAction::DeleteSpace; fields = 3; }
    else if (method == "space.switch") { command.action = TreeAction::SwitchSpace; fields = 3; }
    else if (method == "space.move") {
      command.action = TreeAction::MoveSpace; fields = 4;
      if (request->GetType("position") != VTYPE_INT) { reject(); return; }
      command.position = request->GetInt("position");
    }
    else if (method == "tree.removeFolder") {
      command.action = TreeAction::RemoveLeaf; fields = 3;
      const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == command.id; });
      if (node == tree_.nodes.end() || !node->folder) { reject(); return; }
      if (request->HasKey("confirmation")) {
        if (request->GetSize()!=4 || request->GetType("confirmation")!=VTYPE_DICTIONARY) { reject(); return; }
        const auto confirmation=request->GetDictionary("confirmation");
        if (confirmation->GetSize()!=2 || confirmation->GetType("tabs")!=VTYPE_INT ||
            (confirmation->GetType("revision")!=VTYPE_INT && confirmation->GetType("revision")!=VTYPE_DOUBLE)) { reject(); return; }
        const double approved=confirmation->GetType("revision")==VTYPE_INT ? confirmation->GetInt("revision") : confirmation->GetDouble("revision");
        if (approved!=revision || command.expected_revision!=tree_.revision) { done(409,"Workspace changed; review folder removal again",nullptr); return; }
        command.confirmed_nodes=FolderNodeIds(tree_,command.id);
        const std::set<std::string> ids(command.confirmed_nodes.begin(),command.confirmed_nodes.end());
        const auto tabs=std::count_if(tree_.nodes.begin(),tree_.nodes.end(),[&](const auto& n) { return !n.folder && ids.contains(n.id); });
        if (confirmation->GetInt("tabs")!=tabs) { done(409,"Folder contents changed; review removal again",nullptr); return; }
        command.action=TreeAction::RemoveFolder; RemoveFolder(std::move(command),std::move(done)); return;
      }
    }
    else if (method == "tree.close" || method == "tree.archive" || method == "tree.reset") {
      if (request->GetSize() != 3) { reject(); return; }
      if (command.expected_revision != tree_.revision) { done(409, "Workspace changed; retry", nullptr); return; }
      const auto node = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& n) { return n.id == command.id; });
      if (node == tree_.nodes.end() || node->folder || node->archived) { reject(); return; }
      // Live Folders: unloading a pull request's tab brings its row back (the row holds its title
      // and link), instead of leaving a sleeping copy in the folder (user decision, 2026-12-14).
      if (method == "tree.close" && IsLiveRowTab(*node)) {
        const auto id = node->id;
        Close(id, false, [weak = weak_from_this(), id, done = std::move(done)](int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) mutable {
          const auto self = weak.lock();
          if (!self || code) { if (done) done(code, error, snapshot); return; }
          TreeCommand remove{TreeAction::RemoveLeaf}; remove.id = id;
          self->Dispatch(std::move(remove), std::move(done), true);
        });
        return;
      }
      if (method != "tree.reset") { Close(command.id, method == "tree.archive", std::move(done)); return; }
      if (!node->pinned || !PageUrlAllowed(node->url)) { reject(); return; }
      const auto url = node->url, id = node->id;
      Dispatch(command, [weak = weak_from_this(), id, url, done = std::move(done)](int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) {
        if (auto self = weak.lock(); self && !code) {
          const auto live = self->sessions_.find(id);
          if (live != self->sessions_.end()) live->second->GetMainFrame()->LoadURL(url);
        }
        if (done) done(code, error, snapshot);
      }); return;
    }
    else { done(404, "Unknown workspace method", nullptr); return; }
  }
  if (request->GetSize() != fields) { reject(); return; }
  if (command.placement) {
    if (command.expected_revision != tree_.revision) { done(409, "Workspace changed; retry", nullptr); return; }
    if (!ResolveSpacePlacement(tree_, command)) { done(400, "Invalid destination for this entry", nullptr); return; }
    const auto source = std::find_if(tree_.nodes.begin(), tree_.nodes.end(), [&](const auto& node) { return node.id == command.id; });
    if (source->pinned != command.placement->pinned) if (auto live = LiveBrowser(command.id)) {
      auto url = PageAddress(live);
      if (PageUrlAllowed(url)) command.url = std::move(url);
    }
  }
  if (command.action==TreeAction::SetSpaceProfile || command.action==TreeAction::CreateProfile || command.action==TreeAction::ExportSpace ||
      command.action==TreeAction::DeleteProfile) {
    ChangeProfile(std::move(command),std::move(done)); return;
  }
  if (command.action == TreeAction::MoveToSpace || command.action == TreeAction::Place || command.action == TreeAction::Move) {
    std::string destination = BrowsingProfileId(tree_);
    if (command.action == TreeAction::MoveToSpace) {
      const auto space = std::find_if(tree_.spaces.begin(),tree_.spaces.end(),[&](const auto& s) { return s.id == command.space; });
      if (space != tree_.spaces.end()) destination = space->profile;
    } else if (!command.parent.empty()) destination = BrowsingProfileId(tree_,command.parent);
    if (destination != BrowsingProfileId(tree_,command.id)) {
      auto ids = FolderNodeIds(tree_,command.id); if (ids.empty()) ids.push_back(command.id);
      for (const auto& split : tree_.splits) if (std::any_of(split.pages.begin(),split.pages.end(),[&](const auto& page) {
            return std::find(ids.begin(),ids.end(),page) != ids.end(); }))
        ids.insert(ids.end(),split.pages.begin(),split.pages.end());
      bool live = false;
      for (const auto& window : session_->Windows()) if (window->workspace_data == data_ && window->workspace)
        for (const auto& id : ids) live = live || window->workspace->LiveBrowser(id) || window->workspace->creating_.contains(id) || window->workspace->parked_peeks_.contains(id);
      if (live && command.action == TreeAction::MoveToSpace && command.value) {
        if (command.expected_revision != tree_.revision) { done(409, "Workspace changed; retry", nullptr); return; }
        const std::set<std::string> selected(ids.begin(), ids.end());
        UnloadThenDispatch([selected](WorkspaceController&, const TreeNode& node) { return selected.contains(node.id); }, std::move(command), std::move(done),
            "Close the Link Peek of this tab before moving it to another profile", "Move cancelled; the tab was kept");
        return;
      }
      if (live) { done(409,"Unload these tabs and close their Link Peeks before moving to another profile",nullptr); return; }
    }
  }
  if (command.action == TreeAction::Pin || command.action == TreeAction::Place || command.action == TreeAction::Move) {
    const auto live = sessions_.find(command.id);
    if (live != sessions_.end()) {
      auto url = PageAddress(live->second);
      if (PageUrlAllowed(url)) command.url = std::move(url);
    }
  }
  Dispatch(std::move(command), std::move(done));
}
}  // namespace red
