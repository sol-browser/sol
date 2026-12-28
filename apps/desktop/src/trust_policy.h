#pragma once
#include "web_url.h"
#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace red {
inline constexpr std::string_view kUiUrl = "sol://ui/index.html";
inline constexpr std::string_view kPanelUrl = "sol://ui/panel.html";
inline constexpr std::string_view kSettingsUrl = "sol://ui/settings.html";
// The first-run welcome (windows/welcome_window.cpp).
inline constexpr std::string_view kWelcomeUrl = "sol://ui/welcome.html";
inline bool IsSettingsUi(int browser, int trusted, bool main_frame, std::string_view url) {
  return trusted > 0 && browser == trusted && main_frame && url == kSettingsUrl;
}
// Boost editor window: edits the Boost of the host it was opened for.
inline constexpr std::string_view kBoostUrl = "sol://ui/boost.html";
inline bool IsBoostUi(int browser, int trusted, bool main_frame, std::string_view url) {
  return trusted > 0 && browser == trusted && main_frame && url == kBoostUrl;
}
inline constexpr std::string_view kUpdateUrl = "sol://ui/update.html";
inline bool IsUpdateUi(int browser, int trusted, bool main_frame, std::string_view url) {
  return trusted > 0 && browser == trusted && main_frame && url == kUpdateUrl;
}
inline constexpr std::string_view kCaptureUrl = "sol://ui/capture.html";
inline bool IsCaptureUi(int browser, int trusted, bool main_frame, std::string_view url) {
  return trusted > 0 && browser == trusted && main_frame && url == kCaptureUrl;
}
// Floating sidebar shown from the left edge while the docked one is hidden.
inline constexpr std::string_view kPeekUrl = "sol://ui/peek.html";
inline bool IsPeekUi(int browser, int trusted, bool main_frame, std::string_view url) {
  return trusted > 0 && browser == trusted && main_frame && url == kPeekUrl;
}
// The separate DevTools window's placement strip (windows/devtools_window.cpp).
inline constexpr std::string_view kDevToolsWindowUrl = "sol://ui/devtools.html";
inline bool IsDevToolsWindowUi(int browser, int trusted, bool main_frame, std::string_view url) {
  return trusted > 0 && browser == trusted && main_frame && url == kDevToolsWindowUrl;
}
// Internal pages (history, downloads): workspace tabs created in the trusted
// UI profile, each limited to its own IPC commands.
inline constexpr std::string_view kHistoryUrl = "sol://ui/history.html";
inline constexpr std::string_view kDownloadsUrl = "sol://ui/downloads.html";
// Easels (docs/easels.md): the list of boards, and one address per board with its id in the path.
inline constexpr std::string_view kEaselsUrl = "sol://ui/easels.html";
inline constexpr std::string_view kEaselPrefix = "sol://ui/easel/", kEaselSuffix = ".html";
// The board's id (a lowercase UUID), or empty for any other address.
inline std::string_view EaselIdFromUrl(std::string_view url) {
  if (url.size() != kEaselPrefix.size() + 36 + kEaselSuffix.size() || !url.starts_with(kEaselPrefix) || !url.ends_with(kEaselSuffix)) return {};
  const auto id = url.substr(kEaselPrefix.size(), 36);
  for (std::size_t i = 0; i < id.size(); ++i) {
    const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
    if (dash ? id[i] != '-' : !((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) return {};
  }
  return id;
}
inline std::string EaselUrl(std::string_view id) { return std::string(kEaselPrefix) + std::string(id) + std::string(kEaselSuffix); }
inline bool IsInternalPageUrl(std::string_view url) {
  return url == kHistoryUrl || url == kDownloadsUrl || url == kEaselsUrl || !EaselIdFromUrl(url).empty();
}
// The short addresses the address bar shows and accepts for them.
inline std::string_view InternalPageForAddress(std::string_view address) {
  return address == "sol://history" ? kHistoryUrl : address == "sol://downloads" ? kDownloadsUrl :
      address == "sol://easels" ? kEaselsUrl : std::string_view{};
}
// What Copy link puts on the clipboard: the short address for those pages.
inline std::string_view ShownAddress(std::string_view url) {
  return url == kHistoryUrl ? "sol://history" : url == kDownloadsUrl ? "sol://downloads" : url == kEaselsUrl ? "sol://easels" : url;
}
inline bool IsInternalPageUi(bool registered_page, bool main_frame, std::string_view url) {
  return registered_page && main_frame && IsInternalPageUrl(url);
}
inline bool IsPanelUi(int browser, int trusted, bool main_frame, std::string_view url) {
  return trusted > 0 && browser == trusted && main_frame && url == kPanelUrl;
}
// chrome-extension://<32 chars a-p>/path. The fixed-length ID followed by '/'
// leaves no room for credentials or a port.
inline bool IsExtensionPageUrl(std::string_view url) {
  constexpr std::string_view prefix = "chrome-extension://";
  if (!url.starts_with(prefix) || url.size() < prefix.size() + 33 || url.size() > 4096 || url[prefix.size() + 32] != '/') return false;
  const auto id = url.substr(prefix.size(), 32);
  return std::all_of(id.begin(), id.end(), [](char c) { return c >= 'a' && c <= 'p'; }) &&
      std::none_of(url.begin(), url.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
// A local file the person opened (typed path or a file dropped on a page):
// file:/// only, no UNC host (file://server/ would send Windows credentials).
// Websites cannot navigate here: Chrome blocks web-to-file navigation, and our
// link/popup routing (OpenLink) never accepts it.
inline bool IsLocalFileUrl(std::string_view url) {
  return url.starts_with("file:///") && url.size() > 8 && url.size() <= 4096 &&
      std::none_of(url.begin(), url.end(), [](unsigned char c) { return c < 32 || c == 127 || c == '\\'; });
}
// Schemes the browser itself handles. Anything else is an external protocol
// (mailto:, tg:, zoommtg:, ...) that Chrome may hand to a Windows app after its
// own checks (denied schemes such as shell:/vbscript:, gesture, prompt).
inline bool IsBrowserScheme(std::string_view scheme) {
  for (auto known : {"http", "https", "file", "about", "data", "blob", "javascript", "chrome", "chrome-extension",
                     "chrome-untrusted", "chrome-search", "chrome-error", "devtools", "view-source", "filesystem",
                     "ws", "wss", "ftp", "sol", "isolated-app"})
    if (scheme == known) return true;
  return false;
}
inline bool IsExternalProtocolScheme(std::string_view scheme) {
  return !scheme.empty() && scheme.size() <= 64 && !IsBrowserScheme(scheme) &&
      std::isalpha(static_cast<unsigned char>(scheme[0])) &&
      std::all_of(scheme.begin(), scheme.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.'; });
}
// A browser Chrome created on an extension's behalf (tabs.create, onboarding,
// options page). The host never adopts it in place; it reopens the address as
// a workspace page or rejects it visibly.
inline bool IsPasswordManagerUrl(std::string_view url) {
  return url == "chrome://password-manager" || url.starts_with("chrome://password-manager/");
}
// "Passwords for This Page" searches the password manager for the page's site:
// the host of an http(s) address without a leading "www.", only when it is a
// plain lowercase DNS name (Chromium's GURL lowercases it; IDN is punycode).
// The term goes into chrome://password-manager/passwords?q= as is.
inline std::string PasswordSearchForUrl(std::string_view url) {
  const auto scheme = WebSchemeLength(url);
  if (!scheme) return {};
  auto host = url.substr(scheme);
  host = host.substr(0, host.find_first_of("/?#"));
  if (host.find('@') != std::string_view::npos) return {};
  if (const auto port = host.rfind(':'); port != std::string_view::npos) host = host.substr(0, port);
  if (host.starts_with("www.")) host.remove_prefix(4);
  if (host.empty() || host.size() > 253 || host.front() == '.' || host.back() == '.') return {};
  for (const char c : host)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) return {};
  return std::string(host);
}
enum class ForeignPage { Wait, Adopt, NewTab, Passwords, Reject };
inline ForeignPage ClassifyForeignPage(std::string_view url) {
  if (url.empty() || url == "about:blank") return ForeignPage::Wait;
  // Chromium 154 loads its new tab page as chrome://new-tab-page/.
  if (url.starts_with("chrome://newtab") || url.starts_with("chrome://new-tab-page")) return ForeignPage::NewTab;
  if (IsPasswordManagerUrl(url)) return ForeignPage::Passwords;
  if (IsExtensionPageUrl(url) || HasWebScheme(url)) return ForeignPage::Adopt;
  return ForeignPage::Reject;
}
// Installs the user made: kInternal = 1 (Web Store/CRX), kUnpacked = 4
// (chrome://extensions). These can open Chrome's post-install new-tab window.
inline bool IsTrackedExtensionInstallLocation(int location) { return location == 1 || location == 4; }
// Chromium ManifestLocation values: kComponent = 5, kExternalComponent = 10.
// The trusted UI profile may hold only built-in or disabled extensions.
// Sol's built-in content blocker, uBlock Origin: a component that engine patch
// red_17 registers in web profiles only (docs/ublock-origin.md).
inline constexpr char kContentBlockerExtensionId[] = "fkgkibajhfbepljeaefdnfnegdcjomkh";
inline bool AllowedInTrustedProfile(int location, bool enabled) {
  return location == 5 || location == 10 || !enabled;
}
// The content blocker is a component but runs website-facing code: never in Shell.
inline bool AllowedInTrustedProfile(std::string_view id, int location, bool enabled) {
  return (id != kContentBlockerExtensionId || !enabled) && AllowedInTrustedProfile(location, enabled);
}
inline bool IsTrustedUi(int browser, int trusted_browser, bool main_frame,
                        std::string_view url) {
  return trusted_browser > 0 && browser == trusted_browser && main_frame && url == kUiUrl;
}
inline bool IsAllowedMethod(std::string_view method) {
  return method == "browser.getSnapshot" || method == "navigation.load" ||
         method == "navigation.back" || method == "navigation.forward" ||
         method == "navigation.reload" || method == "navigation.stop";
}
inline bool IsTreeMethod(std::string_view method) {
  if (method=="linkPeek.control" || method=="media.control") return true;
  // GitHub Live Folders (workspace/live_folder_controller.cpp): native checks the window, folder and row key.
  if (method == "live.create" || method == "live.refresh" || method == "live.convert" || method == "live.open") return true;
  // Split View: mutations (create/remove/removePane/rename/swap) and pane commands; native validates each.
  if (method == "split.create" || method == "split.remove" || method == "split.removePane" || method == "split.rename" || method == "split.swap" ||
      method == "split.focus" || method == "split.expand" || method == "split.beginResize" || method == "split.navigate" || method == "split.site" ||
      method == "split.add" || method == "split.preset" || method == "split.nudge" || method == "split.menu" || method == "split.beginMove") return true;
  return method == "tree.createFolder" || method == "tree.createTab" || method == "tree.rename" || method == "tree.setFolderIcon" ||
      method == "tree.move" || method == "tree.pin" || method == "tree.expand" || method == "tree.activate" ||
      method == "tree.place" || method == "tree.close" || method == "tree.archive" || method == "tree.restore" || method == "tree.reset" || method == "tree.removeFolder" || method == "tree.usePageTitle" ||
      method == "tree.moveToSpace" || method == "space.create" || method == "space.edit" || method == "space.delete" ||
      method == "profile.create" || method == "profile.rename" || method == "space.profile" || method == "space.export" ||
      method == "space.switch" || method == "space.move";
}
inline bool IsForbiddenSwitch(std::string_view name) {
  return name == "no-sandbox" || name == "disable-web-security" ||
         name == "disable-site-isolation-trials" || name == "disable-gpu-sandbox" ||
         name == "single-process" || name == "remote-debugging-port" ||
         name == "remote-debugging-pipe" || name == "ignore-certificate-errors";
}
inline bool IsAllowedBrowserSwitch(std::string_view name, bool probe) {
  if(name=="probe-palette")return probe;
  // Probes only: a display scale other than the machine's (capture at 150%, as on a laptop).
  if(name=="force-device-scale-factor")return probe;
  if(name=="probe-theme-preview")return probe;
  if(name=="probe-google-integrations")return probe;
  if(name=="probe-live-folders")return probe;  // GitHub Live Folders from owned fixtures (experiments/live_folders_probe.h).
  if(name=="probe-spotify-slot" || name=="probe-spotify-action")return probe;
  if(name=="integration-diagnostics")return !probe;
  // Asks the running Sol to describe its browsers (app/memory_report.h); opens nothing.
  if(name=="memory-report")return !probe;
  // sol-tray.exe's command bar (src/tray/sol_tray.cpp): open this address in Little Sol.
  if(name=="little-sol-url")return !probe;
  if (name == "probe-developer-mode") return probe;  // windows/developer_mode.h: developer mode in a probe run.
  return name == "profile-dir" || name == "workspace" || name == "trace-tab-switches" || name == "make-default-browser" || name == "auto-archive-test-clock" || (probe && (name == "probe-report" ||
      name == "probe-url" || name == "probe-navigation" || name == "probe-browsing" || name == "probe-lifecycle" || name == "probe-tabs" || name == "probe-window-transfer" || name == "probe-proxy-auth" ||
      name == "probe-native-tabs" || name == "probe-embedded-tabs" || name == "probe-workspace" || name == "probe-organization" || name == "probe-input" || name == "probe-chrome-toolbar" || name == "probe-downloads-dir" || name == "probe-screenshots-dir" || name == "probe-downloads" || name == "probe-fullscreen" || name == "probe-permissions" || name == "probe-site-settings" || name == "probe-history" || name == "probe-tab-actions" || name == "probe-audible" || name == "probe-video-frames" || name == "probe-web-audio" || name == "probe-tab-volume" || name == "probe-downloads-page" || name == "probe-extension-popup" || name == "probe-protocols" || name == "probe-close-motion" || name == "probe-sidebar-peek" || name == "probe-sidebar-perf" || name == "probe-pip" || name == "probe-split" || name == "probe-capture-mute" || name == "probe-theme" || name == "probe-spaces" || name == "probe-ua-brand" || name == "probe-boost" || name == "probe-reader" || name == "probe-easel" || name == "probe-watch" || name == "probe-easel-board" || name == "probe-menu" || name == "probe-screenshot-ask" || name == "probe-private" || name == "probe-little-window" || name == "probe-pin" || name == "probe-backdrop" || name == "probe-link-headers" || name == "probe-unload" || name == "probe-preload-ms" || name == "probe-preload-background" || name == "probe-interface-language" || name == "probe-import" || name == "load-extension"));
}
}  // namespace red
