#pragma once
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include "include/cef_thread.h"
#include "include/cef_values.h"
#include "navigation/external_launch.h"
#include "navigation/site_search.h"
#include "integrations/providers.h"
#include "reader/reader_page.h"
#include "windows/little_sol_hotkey.h"

namespace red {
struct Preferences {
  Preferences() = default;
  Preferences(const Preferences&) = default;
  Preferences(Preferences&&) noexcept = default;
  Preferences& operator=(const Preferences&) = default;
  Preferences& operator=(Preferences&&) noexcept = default;
  ~Preferences() = default;
  std::string search_engine = "google";
  std::string interface_language = "system";
  std::string translation_target = "system";
  bool translation_offers = true;
  std::set<std::string> translation_known_languages;
  std::set<std::string> translation_excluded_sites;
  std::string notes_provider = "googleDocs";
  IntegrationSettings integrations;
  std::filesystem::path download_directory;
  bool ask_download = false;
  bool search_suggestions = true;
  bool sidebar_address_bar = false;
  // Spaces 1-9 by Alt+number instead of Ctrl+number (Settings > Keyboard).
  bool space_shortcuts_alt = false;
  std::vector<SiteSearch> site_searches = DefaultSiteSearches();
  std::string site_search_activation = "spaceOrTab";
  int auto_archive_hours = 12;  // 0 disables it; shared by all Spaces/windows.
  bool auto_pip = false;  // Video pops out when you leave its tab (default off).
  std::map<std::string, bool> auto_pip_sites;  // Per-site override (origin -> on/off).
  // Per-site tab volume in percent (origin -> 0..200, never 100); site/site_volume.h.
  std::map<std::string, int> volume_sites;
  bool pip_button = true;  // Picture-in-picture button over website videos.
  bool little_sol_links = true;  // Website links from other apps open in Little Sol (Arc default).
  LinkRouting link_routing;
  bool little_sol_click = true;  // Ctrl+Alt+click on a link opens it in Little Sol.
  bool little_sol_hotkey = true;  // Global opening shortcut and notification-area mode.
  KeyBinding little_sol_binding = kDefaultLittleSolHotkey;
  int unload_minutes = 60;  // Idle tabs leave memory (0: never).
  bool preload_on_hover = true;  // Hovering an unloaded Pinned/Favorite starts loading it.
  // Local sites: full address, DevTools button, reload without cache, never unloaded
  // or archived (docs/developer-mode.md).
  bool developer_mode = true;
  // Canonical origins override legacy host choices, then the local default.
  std::map<std::string, bool> developer_sites;
  bool content_blocker = true;  // Built-in uBlock Origin (engine component); applies at the next start.
  // Times on History and Downloads: "system" (the Windows short time format), "12" or "24".
  std::string clock = "system";
  std::string backdrop = "none";  // Window background: "none", "mica" or "acrylic" (Windows 11).
  // Opacity of the theme tint over each backdrop, in percent (ValidBackdropTint).
  int acrylic_tint = 60, mica_tint = 50;
  // Windows screenshots in Library > Downloads: "ask" (Library offers it once, the folder is not read),
  // "show" or "hide" (user decision 2026-12-01: never read the Screenshots folder without asking).
  std::string library_screenshots = "ask";
  std::string startup = "restore", homepage = "https://www.google.com/";
  std::map<std::string, KeyBinding> shortcuts;
  ReaderSettings reader;  // Reader mode pages (Site controls in reader mode; docs/reader-mode.md).
};
// Reader settings as {font, size, width, spacing, theme}, and back (null when anything is invalid).
CefRefPtr<CefDictionaryValue> ReaderSettingsDictionary(const ReaderSettings& value);
std::optional<ReaderSettings> ReaderSettingsFrom(CefRefPtr<CefDictionaryValue> value);
// One per profile, shared by all window kinds. Only Settings may mutate it.
// A save is acknowledged/published after its SQLite transaction commits.
class BrowserPreferences : public std::enable_shared_from_this<BrowserPreferences> {
 public:
  using Reply = std::function<void(const std::string&)>;
  explicit BrowserPreferences(std::filesystem::path path);
  const Preferences& Get() const { return value_; }
  const std::string& error() const { return error_; }
  bool busy() const { return busy_; }
  int link_routing_revision() const { return link_routing_revision_; }
  CefRefPtr<CefDictionaryValue> LinkRoutingSnapshot() const;
  void SaveLinkRouting(CefRefPtr<CefDictionaryValue> value, int expected_revision,
                       std::function<void(int, const std::string&)> done);
  void Save(Preferences next, Reply done);
  void Stop();
  static CefRefPtr<CefDictionaryValue> ToDictionary(const Preferences& value);
 private:
  std::filesystem::path path_;
  Preferences value_;
  std::string error_;
  CefRefPtr<CefThread> worker_;
  bool busy_ = false;
  int link_routing_revision_ = 0;
};
bool ValidSearchEngine(const std::string& engine);
std::optional<KeyBinding> ReadKeyBinding(CefRefPtr<CefDictionaryValue> binding);
CefRefPtr<CefDictionaryValue> IntegrationSettingsDictionary(const IntegrationSettings& settings);
bool ReadTranslationKnownLanguages(CefRefPtr<CefListValue> list, std::set<std::string>& languages);
CefRefPtr<CefListValue> SiteSearchList(const std::vector<SiteSearch>& sites);
bool ValidAutoArchiveHours(int hours);
bool ValidUnloadMinutes(int minutes);
// The engine reads the content blocker setting at startup, before Settings'
// database opens: a marker file next to it records "off" (docs/ublock-origin.md).
std::filesystem::path ContentBlockerOffMarker(const std::filesystem::path& profile);
void WriteContentBlockerMarker(const std::filesystem::path& settings_database, bool enabled);
bool ValidHomepage(const std::string& url);
bool ValidBackdrop(const std::string& backdrop);
// 20-90 in steps of 5: below 20 sidebar text gets lost on busy wallpapers, above 90 the
// backdrop barely shows.
bool ValidBackdropTint(int percent);
// The tint for |backdrop| ("mica" or "acrylic"; 100 for anything else).
int BackdropTint(const Preferences& preferences, const std::string& backdrop);
bool ValidClock(const std::string& clock);
bool ValidLibraryScreenshots(const std::string& value);
// Whether Windows shows the short time with AM/PM (Region > Short time).
bool SystemTwelveHourClock();
bool TwelveHourClock(const std::string& clock);
std::string SearchEngineName(const std::string& engine);
}  // namespace red
