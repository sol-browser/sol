#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "app/theme.h"
#include "windows/workspace_layout.h"
#include "include/cef_browser.h"
#include "include/cef_registration.h"
#include "include/cef_request_context.h"
#include "include/cef_values.h"
#include "include/views/cef_window.h"

namespace red {
class ContentBlockerBridge;
class TabProbe;
class AppSession;
struct WorkspaceData;
class EmbeddedContent;
class WorkspaceController;
class WindowClose;
class ToolbarProbe;
class CommandBar;
class SidebarMenu;
class DownloadManager;
class HistoryService;
class FaviconCache;
struct BrowsingProfile;
class PanelPopup;
class MenuPopup;
class ExtensionPopup;
class ExtensionCatalog;
class ExtensionsWindow;
class PasswordsWindow;
class SettingsWindow;
class WelcomeWindow;
class BoostWindow;
struct BoostScatter;
class UpdateWindow;
class CaptureWindow;
class SidebarPeek;
class TopBarReveal;
class DevToolsDock;
struct State {
  std::shared_ptr<AppSession> session;
  std::shared_ptr<WorkspaceData> workspace_data;
  bool standalone_window = false;
  bool little_window = false;
  // Ctrl+Alt+N: this Little Sol stays hidden while its command bar asks for an address.
  bool little_launcher = false;
  // Private (incognito) window (docs/private-windows.md): its own off-the-record web context, an
  // in-memory sidebar, and no history, favicon, download record or session written to disk.
  bool private_window = false;
  // This launch created the profile (no Chromium data yet): Sol shows its welcome
  // window first and this window once it finishes.
  bool fresh_profile = false;
  bool content_blocker = true;  // The engine registers uBlock Origin (read at startup; preferences.h).
  // Windows 11 system backdrop (engine patch 12, docs/acrylic.md). |translucent| is fixed when
  // the window is created; |backdrop| ("none", "mica", "acrylic") follows Settings live.
  bool translucent = false;
  std::string backdrop = "none";
  std::string backdrop_switch;  // Probe override (--probe-backdrop=mica|acrylic).
  CefRefPtr<CefRequestContext> web_context;
  std::string active_profile;
  std::map<int,std::shared_ptr<BrowsingProfile>> browser_profiles;
  // Selected Space's profile (or the private window's OTR context). Background
  // pages keep their own binding in browser_profiles across Space switches.
  CefRefPtr<CefRequestContext> WebContext() const { return web_context ? web_context : CefRequestContext::GetGlobalContext(); }
  std::string initial_title = "New tab";
  bool initial_custom_title = false;
  std::function<void()> detached_ready;
  bool secondary_window = false;
  // A later window that took over the saved size and position (window.json): the one opened while
  // no other window had it, e.g. Sol reopened from the notification area.
  bool remember_placement = false;
  // A first window started from the notification area (main_win.cpp FinishBackgroundStart):
  // hidden, closed once the Little Sol it was started for is open.
  enum class BackgroundStart { None, Links };
  BackgroundStart background_start = BackgroundStart::None;
  std::string initial_tab;
  // Set on a window opened for a tab moved live: called with the entry the
  // window would load, it moves the source's live page in (true) instead.
  std::function<bool(const std::string& node_id)> adopt_page;
  std::string initial_page_url, initial_space;
  CefRect initial_window_bounds;
  bool tab_dragging = false;
  bool ui_editing = false;
  int keyboard_target = -1;
  std::ofstream evidence;
  std::ofstream tab_trace;  // Opt-in normal-mode timing only; no URLs/titles/page contents.
  unsigned tab_trace_rows = 0;
  std::map<int, CefRefPtr<CefBrowser>> browsers;
  std::set<int> popup_browsers;
  std::map<int, int> devtools_targets;  // Frontend browser ID -> inspected page ID.
  // Developer mode: a DevTools panel to show once that page's new frontend has loaded (windows/developer_mode.h).
  std::map<int, std::string> devtools_panel_requests;
  // When a docked DevTools frontend last closed (GetTickCount64). CEF sends the
  // root window a close request when a docked frontend closes itself after its
  // renderer crashed; WindowClose ignores requests that follow it closely.
  unsigned long long docked_devtools_closed_ms = 0;
  std::shared_ptr<DevToolsDock> devtools_dock;
  std::set<std::pair<int, int>> popup_pending;
  CefRefPtr<CefBrowser> content;
  CefRefPtr<CefWindow> window;
  std::filesystem::path profile;
  std::filesystem::path evidence_directory;
  std::string initial_url;
  std::vector<std::string> external_urls;  // Validated OS launch arguments, never logged.
  std::atomic<int> shell_id{-1};
  std::shared_ptr<CommandBar> command_bar;
  std::atomic<int> panel_id{-1};
  std::atomic<int> integration_panel_id{-1};
  std::shared_ptr<PanelPopup> panel_popup;  // Archive/Downloads popover.
  std::shared_ptr<ExtensionPopup> extension_popup;
  std::shared_ptr<SidebarPeek> sidebar_peek;  // Floating sidebar while the docked one is hidden.
  // The title bar that opens above the page at the top edge in the sidebar address layout.
  std::shared_ptr<TopBarReveal> top_reveal_bar;
  std::shared_ptr<ExtensionsWindow> extensions_window;  // chrome://extensions, on demand.
  std::map<std::string, std::shared_ptr<PasswordsWindow>> password_windows;
  std::atomic<int> settings_id{-1};
  std::shared_ptr<SettingsWindow> settings_window;
  std::atomic<int> welcome_id{-1};
  std::shared_ptr<WelcomeWindow> welcome_window;
  std::atomic<int> boost_id{-1};
  std::atomic<bool> probe_ctrl_held{false};  // Probes: Ctrl counts as held (the switcher test has no keyboard).
  std::atomic<int> update_id{-1};
  std::atomic<int> capture_id{-1};
  std::shared_ptr<MenuPopup> menu_popup;
  std::shared_ptr<BoostWindow> boost_window;  // Boost editor, on demand.
  // Library → Boosts → Edit: "host/id" of the Boost whose editor opens once its site has loaded.
  std::string boost_pending_edit;
  long long boost_pending_since = 0;
  std::shared_ptr<UpdateWindow> update_window;  // Check for Updates, on demand.
  std::shared_ptr<CaptureWindow> capture_window;  // Capture (Ctrl+Shift+5), on demand.
  std::shared_ptr<ExtensionCatalog> extensions;  // Web profile extensions (site popover).
  // A private window's own uBlock Origin (Chromium runs it split, off the record).
  std::shared_ptr<ContentBlockerBridge> private_blocker;
  std::shared_ptr<SidebarMenu> sidebar_menu;
  bool probe = false;
  bool passwords_probe = false;
  bool probe_navigation = false;
  bool probe_tabs = false;
  bool native_tabs_reference = false;
  bool embedded_tabs_probe = false;
  bool workspace_mode = false;
  std::string spotify_probe_slot;  // Launcher-owned loopback mount for the signed ECS experiment.
  bool sidebar_visible = true;
  // Sidebar address layout (Settings > Appearance > Address bar): no top bar,
  // the page and sidebar start at the top inset (WorkspaceController::ApplyToolbarLayout).
  bool sidebar_address = false;
  // How far the revealed title bar pushes the page down (0..kToolbarHeight -
  // kContentInset DIP) while the pointer is at the top edge (TopBarReveal).
  int top_reveal = 0;
  // The page's top: below the top bar, or below the top inset plus the revealed bar.
  // The docked sidebar's address field (root client DIP), reported by the shell in that
  // layout: the command bar opens over it (Ctrl+L, a click), as Zen's address bar does.
  std::optional<CefRect> address_anchor;
  int PageTop() const { return WorkspaceTop(sidebar_address) + (sidebar_address ? top_reveal : 0); }
  bool library_open = false;
  std::string library_section = "archive";
  std::string_view VisibleLibrarySection() const { return library_open ? std::string_view(library_section) : std::string_view{}; }
  int library_spaces = 0;  // Spaces in this window's workspace: the Spaces board's width.
  int sidebar_width = 256;
  Theme theme;  // Shell theme; persisted in the workspace store.
  bool theme_dark = false;  // Resolved mode (System follows Windows).
  HWND theme_window = nullptr;
  cef_color_t theme_window_background = 0;
  COLORREF theme_caption = 0, theme_caption_text = 0;
  bool theme_window_dark = false;
  std::string theme_window_backdrop;
  // The applied theme for sol://ui/theme.css (served on the IO thread):
  // hue | intensity << 9 | noise << 17 | dark << 24.
  std::atomic<std::uint32_t> theme_packed{307u | 100u << 9};
  std::atomic<std::shared_ptr<const std::string>> theme_palette_css;
  bool workspace_probe = false;
  bool workspace_checks = false;
  bool organization_probe = false, organization_checks = false, organization_armed = false;
  bool input_probe = false;
  bool browsing_probe = false, browsing_checks = false, browsing_preserved = false;
  bool downloads_probe = false, downloads_checks = false;
  bool fullscreen_probe = false, fullscreen_checks = false;
  int fullscreen_phase = 0;
  std::string permissions_probe;  // Permission type requested by the probe.
  bool permissions_observed = false, permissions_started = false;
  bool site_probe = false, site_checks = false, site_stream_ready = false;
  std::string history_probe;  // record | restart
  bool history_checks = false;
  bool tab_actions_probe = false, tab_actions_checks = false;
  int tab_actions_phase = 0;
  bool audible_probe = false, audible_checks = false;
  bool video_frames_probe = false, video_frames_started = false, video_frames_done = false;
  CefRefPtr<CefBrowser> video_frames_page;
  HWND video_frames_cover = nullptr;
  bool web_audio_probe = false, web_audio_checks = false, web_audio_silent = false;
  int web_audio_phase = 0;
  std::string web_audio_selector;  // Live mode: the spinner to press and drag.
  CefRefPtr<CefBrowser> web_audio_page;
  bool tab_volume_probe = false, tab_volume_done = false;
  int tab_volume_phase = 0;
  CefRefPtr<CefBrowser> tab_volume_page;
  bool downloads_page_probe = false, downloads_page_checks = false;
  bool extension_popup_probe = false, extension_popup_done = false;
  std::string protocols_probe, protocols_start;  // Local PDF file URL; fixture start page.
  int protocols_phase = 0;
  bool protocols_done = false;
  bool close_motion_probe = false, close_motion_done = false;
  std::atomic<int> peek_id{-1};
  // Placement strips of separate DevTools windows (windows/devtools_window.cpp). The sol://ui
  // handler asks on the IO thread, the window registers on the UI thread: the set is private.
  bool IsDevToolsWindowUi(int id) const { std::lock_guard lock(devtools_window_ids_mutex_); return devtools_window_ids_.contains(id); }
  void SetDevToolsWindowUi(int id, bool registered) {
    std::lock_guard lock(devtools_window_ids_mutex_);
    if (registered) devtools_window_ids_.insert(id); else devtools_window_ids_.erase(id);
  }
  bool sidebar_peek_probe = false, sidebar_peek_done = false;
  bool google_integrations_probe = false, google_integrations_checks = false;
  bool live_folders_probe = false, live_folders_started = false;  // --probe-live-folders
  int google_integrations_phase = 0;
  bool sidebar_perf_probe = false, sidebar_perf_started = false, sidebar_perf_done = false;
  bool sidebar_perf_tracing = false;
  int sidebar_perf_tabs = 80;
  // How often this window rebuilds and sends workspace snapshots (memory
  // report and --probe-sidebar-perf; docs/performance-audit.md). UI thread only.
  struct SnapshotCounters {
    std::uint64_t publish_requests = 0;  // Publish() calls; |publishes| are the coalesced snapshots sent.
    std::uint64_t publishes = 0, layout_publishes = 0, theme_publishes = 0;
    std::uint64_t snapshots = 0, snapshot_microseconds = 0;
    std::uint64_t shell_messages = 0, shell_bytes = 0, peek_messages = 0, peek_bytes = 0;
    std::uint64_t last_bytes = 0;
  } snapshot_counters;
  bool pip_probe = false, pip_done = false;
  bool split_probe = false, split_done = false;  // --probe-split (experiments/split_probe.cpp).
  bool capture_mute_probe = false, capture_mute_done = false;
  bool theme_probe = false, theme_done = false;
  bool palette_probe=false,palette_checks=false;
  bool theme_preview_probe=false,theme_preview_checks=false;
  bool spaces_probe = false, spaces_done = false;
  bool link_headers_probe = false, link_headers_done = false;
  std::string import_probe;  // <source>|<path>|<types> (browser data import smoke)
  bool import_done = false;
  bool platform_codecs_probe = false;
  bool devtools_regression = false;
  bool link_headers_quick = false, link_headers_park = false, link_headers_minimize = false, link_headers_unload = false, link_headers_discard = false, link_headers_preload = false, link_headers_preload_open = false, link_headers_preload_fast = false, link_headers_preload_shown = false, link_headers_print = false, link_headers_menu = false, link_headers_tabmenu = false, link_headers_inspect = false, link_headers_zoom = false, link_headers_transfer = false;
  int link_headers_phase = 0, link_headers_cycles = 0;
  bool pin_probe = false, pin_started = false, pin_done = false;
  std::string pin_id;
  CefRefPtr<CefDictionaryValue> pin_result;
  bool private_probe = false, private_started = false, private_done = false;
  bool little_probe = false, little_external = false, little_launcher_probe = false, little_click_probe = false, little_started = false, little_links_started = false, little_done = false;
  bool menu_probe = false, menu_probe_started = false, menu_done = false, menu_page = false, menu_translate = false, menu_translate_now = false, menu_edges = false, menu_update = false, menu_update_restart = false, menu_screenshot = false, menu_recent = false, menu_capture = false, menu_capture_tiles = false, menu_settings = false, screenshot_ask_probe = false, menu_copy = false, menu_switcher = false, menu_switcher_empty = false, menu_switcher_again = false;
  int menu_loads = 0;
  bool menu_translate_offer = false;
  bool boost_probe = false, boost_done = false, boost_store = false, boost_pick = false, boost_dark = false;
  int boost_phase = 0;
  std::string boost_origin;
  CefRefPtr<CefRegistration> boost_observer;
  std::map<std::string, std::string> boost_seen;  // frame -> report line.
  std::shared_ptr<BoostScatter> boost_scatter;  // --probe-boost=pick: the scatter being played.
  std::string easel_board_probe;  // --probe-easel-board=first|again (experiments/easel_board_probe.h).
  int easel_board_phase = 0;
  bool easel_board_done = false;
  bool easel_probe = false, easel_done = false;  // --probe-easel (experiments/easel_probe.cpp).
  bool watch_probe = false, watch_done = false;  // --probe-watch (experiments/watch_probe.cpp).
  // --probe-reader (experiments/reader_probe.cpp).
  bool reader_probe = false, reader_done = false, reader_busy = false;
  int reader_index = -1, reader_generation = 0;
  std::vector<std::string> reader_urls;
  std::string reader_script;
  CefRefPtr<CefBrowser> reader_page;
  CefRefPtr<CefRegistration> reader_observer;
  std::map<int, int> reader_calls;  // DevTools message id -> step.
  std::chrono::steady_clock::time_point reader_sent;
  CefRefPtr<CefDictionaryValue> reader_last;
  std::string ua_brand_probe;  // Experiment brand name, "none" for the baseline.
  bool ua_brand_done = false;
  int ua_brand_phase = 0;
  int spaces_phase = 0;
  std::string spaces_base;
  int theme_phase = 0;
  int capture_mute_phase = 0;
  int pip_phase = 0;
  CefRefPtr<CefBrowser> pip_page;
  int sidebar_peek_phase = 0;
  int close_motion_phase = 0;
  std::vector<std::string> shell_drop_files;  // file:/// URLs of the OS drag over the shell.
  int extension_popup_phase = 0;
  int downloads_page_phase = 0;
  int audible_phase = 0;
  int history_phase = 0;
  int site_phase = 0;
  // Camera/microphone access by page browser ID (OnMediaAccessChange).
  std::map<int, std::pair<bool, bool>> media_access;
  // Website frames currently playing <video>/<audio> with sound, by page browser ID.
  std::map<int, std::set<std::string>> audible_frames;
  std::set<int> auto_pip_pages;  // Pages whose video Red put into PiP.
  // Button-over-videos script per website page (video_pip_button.cpp), and
  // the YouTube player volume sync registered with it.
  struct PipButtonScript {
    CefRefPtr<CefRegistration> observer; int pending = 0; std::string identifier;
    int volume_pending = 0; std::string volume_identifier;
  };
  std::map<int, PipButtonScript> pip_buttons;
  std::shared_ptr<HistoryService> history;
  std::shared_ptr<FaviconCache> favicons;  // Site icons by host (UI and IO threads).
  // Browser IDs of internal page tabs (trusted UI profile, page-specific IPC only).
  std::set<int> internal_pages;
  int x_unread_fixture = -1;  // Sidebar probe only: the X unread count instead of asking x.com.
  // Probes only: the GitHub Live Folder's search answers ("review", "mine") instead of asking github.com.
  std::map<std::string,std::string> live_github_fixture;
  int reddit_unread_fixture = -1;  // Sidebar probe only: Reddit's inbox count instead of asking reddit.com.
  CefRefPtr<CefRequestContext> ui_context;
  int organization_browser = -1, organization_unload_decisions = 0;
  std::shared_ptr<WorkspaceController> workspace;
  std::shared_ptr<DownloadManager> downloads;
  std::filesystem::path downloads_directory;  // Probe override; default is Windows Downloads.
  std::shared_ptr<WindowClose> window_close;
  bool lifecycle_probe = false, lifecycle_checks = false;
  std::string lifecycle_mode;
  std::set<int> lifecycle_armed;
  int lifecycle_inspections = 0, lifecycle_unload_decisions = 0;
  int window_close_cancelled = 0;
  // Enabled non-component extensions observed in the trusted Shell profile;
  // -1 if Chromium's extension preference could not be read.
  int shell_extensions = 0;
  bool shell_profile_failed = false;
  CefRefPtr<CefRegistration> extension_install_watch;
  unsigned long long last_extension_install_ms = 0;
  // Root windows Chrome created for foreign browsers; kept hidden until closed.
  std::set<HWND> suppressed_windows;
  CefRefPtr<CefRegistration> shell_extension_watch;
  std::shared_ptr<EmbeddedContent> embedded;
  std::shared_ptr<TabProbe> tabs;
  std::shared_ptr<ToolbarProbe> toolbar_probe;  // Experiment B (--probe-chrome-toolbar).
  int content_loads = 0;
  bool navigation_command = false;
  bool shell_ready = false;
  bool content_loaded = false;
  bool content_bridge_absent = false;
  bool shell_sandbox = false;
  bool content_sandbox = false;
  bool layout_ok = false;
  bool ipc_rejections = false;
  int exit_code = 0;
  int revision = 0;
  void Record(const std::string& event, CefRefPtr<CefDictionaryValue> details = nullptr);
 private:
  mutable std::mutex devtools_window_ids_mutex_;
  std::set<int> devtools_window_ids_;
};
}  // namespace red
