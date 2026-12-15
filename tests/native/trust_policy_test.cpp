#include "trust_policy.h"
#include "windows/workspace_layout.h"
#include <cstdio>

int main() {
  int failures = 0;
  auto check = [&](bool condition, const char* description) {
    if (!condition) { std::fprintf(stderr, "%s\n", description); ++failures; }
  };
  check(red::IsTrustedUi(7, 7, true, red::kUiUrl), "registered shell main frame");
  check(!red::IsTrustedUi(8, 7, true, red::kUiUrl), "content browser cannot impersonate shell");
  check(!red::IsTrustedUi(7, 7, false, red::kUiUrl), "shell subframes denied");
  check(!red::IsTrustedUi(0, 0, true, red::kUiUrl), "unregistered identity denied");
  for (auto url : {"https://example.com/", "sol://ui.evil/index.html", "sol://ui/index.html?x=1",
                   "sol://ui/index.html#x", "sol://ui/other.html", "sol://evil@ui/index.html",
                   "sol://ui:99/index.html", "about:blank"}) {
    check(!red::IsTrustedUi(7, 7, true, url), "only exact shell document authorized");
  }
  check(red::IsAllowedMethod("navigation.load"), "navigation allowed");
  const auto expanded = red::WorkspaceContentArea(1200, 820, true);
  const auto collapsed = red::WorkspaceContentArea(1200, 820, false);
  check(expanded.x == 264 && expanded.y == 31 && expanded.width == 928 && expanded.height == 781, "expanded native geometry");
  check(collapsed.x == 8 && collapsed.width == 1184 && collapsed.y == expanded.y && collapsed.height == expanded.height,
        "hidden sidebar gives page the full released width without vertical drift");
  const auto minimum = red::WorkspaceContentArea(1, 1, true);
  check(minimum.width == 1 && minimum.height == 1, "transient small bounds never produce invalid native sizes");
  check(red::WorkspaceContentArea(1200, 820, true, 336).x == 344, "resized sidebar moves the native page");
  const auto library = red::WorkspaceContentArea(1200, 820, true, 256, "archive");
  const auto board = red::WorkspaceContentArea(1600, 820, false, 256, "spaces");
  check(library.x == 464 && library.width == expanded.width && library.height == expanded.height,
        "Library shifts the page and keeps its sidebar size");
  check(board.x == 1128 && board.width == 1584 && red::VisibleContentWidth(board, 1600) == 464,
        "Spaces board shifts a full-width page, cut by the window edge");
  check(red::VisibleContentWidth(expanded, 1200) == expanded.width, "a docked page is fully visible");
  check(red::WorkspaceRailWidth(2560, true, 256, "spaces", 4) == red::LibraryBoardWidth(4) &&
        red::LibraryBoardWidth(4) == 1288 && red::WorkspaceRailWidth(1600, true, 256, "spaces", 9) == 1264 &&
        red::WorkspaceRailWidth(1600, true, 256, "spaces", 1) == 456,
        "the Spaces board fits its columns and keeps 320 DIP of the page");
  const auto little = red::WorkspaceContentArea(660, 490, false);
  check(little.x == 8 && little.y == expanded.y && little.width == 644 && little.height == 451,
        "Little Sol keeps the canvas inset below the shared title bar");
  // Sidebar address layout (Zen's single toolbar): no top bar, the page starts at the top inset.
  const auto zen = red::WorkspaceContentArea(1200, 820, true, 256, {}, 0, red::WorkspaceTop(true));
  check(red::WorkspaceTop(false) == red::kToolbarHeight && red::WorkspaceTop(true) == red::kContentInset &&
        zen.x == expanded.x && zen.width == expanded.width && zen.y == 8 && zen.height == expanded.height + 23,
        "the sidebar address layout gives the page the top bar's height");
  check(red::SidebarPeekTop(false, true) == red::kSidebarPeekInset && red::SidebarPeekTop(false) == red::kToolbarHeight,
        "the floating sidebar starts at the top inset without a top bar");
  check(red::SidebarWidth(480, 700) == 300 && red::SidebarWidth(0, 1200) == red::kSidebarMinWidth &&
        red::SidebarWidth(9999, 1200) == 480, "sidebar limits reserve page space at minimum window size");
  check(!red::IsAllowedMethod("eval"), "code execution denied");
  check(red::IsLocalFileUrl("file:///C:/Users/me/a%20b.pdf"), "local file URL");
  for (auto url : {"file://server/share/a.pdf", "file:///", "file:///C:/a\\b.pdf", "file:///C:/a\nb", "https://x/"})
    check(!red::IsLocalFileUrl(url), "UNC, empty, backslash, control and non-file URLs are not local files");
  for (auto scheme : {"mailto", "tg", "zoommtg", "ms-teams", "steam", "vscode"})
    check(red::IsExternalProtocolScheme(scheme), "app schemes go to Chrome's external protocol handler");
  for (auto scheme : {"http", "https", "file", "chrome", "chrome-extension", "javascript", "data", "blob", "sol", "devtools", "", "1abc", "a b", "a:b"})
    check(!red::IsExternalProtocolScheme(scheme), "browser schemes and malformed names are never external");
  check(!red::IsAllowedMethod("files.read"), "file access denied");
  check(!red::IsAllowedMethod("Navigation.load"), "methods case sensitive");
  check(red::IsForbiddenSwitch("no-sandbox"), "sandbox escape switch denied");
  check(red::IsForbiddenSwitch("remote-debugging-port"), "debug interface denied");
  check(!red::IsAllowedBrowserSwitch("disable-features", false), "unrecognized browser switches denied");
  check(!red::IsAllowedBrowserSwitch("red-translucent-child-windows", false), "page transparency is opted into by the host, not external arguments");
  check(!red::IsAllowedBrowserSwitch("load-extension", false), "extension loading limited to probe mode");
  check(red::IsAllowedBrowserSwitch("load-extension", true), "owned extension experiment allowed");
  check(red::IsAllowedBrowserSwitch("probe-palette",true)&&!red::IsAllowedBrowserSwitch("probe-palette",false),"palette experiment requires probe mode");
  check(red::IsAllowedBrowserSwitch("probe-screenshots-dir", true) && !red::IsAllowedBrowserSwitch("probe-screenshots-dir", false), "disposable Screenshots folder requires probe mode");
  check(red::IsAllowedBrowserSwitch("probe-preload-background", true) && !red::IsAllowedBrowserSwitch("probe-preload-background", false), "background preload test switch requires probe mode");
  check(red::IsAllowedBrowserSwitch("probe-interface-language", true) && !red::IsAllowedBrowserSwitch("probe-interface-language", false), "test interface language switch requires probe mode");
  check(red::IsAllowedBrowserSwitch("probe-theme-preview",true)&&!red::IsAllowedBrowserSwitch("probe-theme-preview",false),"theme preview experiment requires probe mode");
  check(red::IsAllowedBrowserSwitch("probe-little-window",true)&&!red::IsAllowedBrowserSwitch("probe-little-window",false),"Little Sol experiment requires probe mode");
  check(red::IsAllowedBrowserSwitch("probe-web-audio",true)&&!red::IsAllowedBrowserSwitch("probe-web-audio",false),"Web Audio experiment requires probe mode");
  check(red::IsAllowedBrowserSwitch("little-sol-url",false)&&!red::IsAllowedBrowserSwitch("little-sol-url",true),"sol-tray.exe's Little Sol address is for real runs only");
  check(!red::IsAllowedBrowserSwitch("probe-native-tabs", false), "native reference requires probe mode");
  check(!red::IsAllowedBrowserSwitch("probe-organization", false), "organization input automation requires probe mode");
  check(!red::IsAllowedBrowserSwitch("probe-lifecycle", false), "renderer crash automation requires explicit probe mode");
  check(red::IsExtensionPageUrl("chrome-extension://mnjggcdmjocbbbhaepdhchncahnbgone/help/index.html"), "extension page accepted");
  for (auto url : {"chrome-extension://mnjggcdmjocbbbhaepdhchncahnbgone", "chrome-extension://MNJGGCDMJOCBBBHAEPDHCHNCAHNBGONE/x",
                   "chrome-extension://mnjggcdmjocbbbhaepdhchncahnbgonz/x", "chrome-extension://a@mnjggcdmjocbbbhaepdhchncahnbgone/x",
                   "chrome-extension://mnjggcdmjocbbbhaepdhchncahnbgone:1/x", "chrome-extension://mnjggcdmjocbbbhaepdhchncahnbgone/\nx",
                   "https://mnjggcdmjocbbbhaepdhchncahnbgone/x", "chrome://extensions/"}) {
    check(!red::IsExtensionPageUrl(url), "malformed or non-extension URL rejected");
  }
  using red::ForeignPage;
  for(auto url:{"chrome://password-manager/","chrome://password-manager/passwords","chrome://password-manager/settings?referrer=1"})
    check(red::ClassifyForeignPage(url)==ForeignPage::Passwords,"native password UI routes to the dedicated manager");
  for(auto url:{"chrome://password-manager.evil/","chrome://password-manager@evil/","https://password-manager/","sol://password-manager/"})
    check(!red::IsPasswordManagerUrl(url),"password manager requires the exact internal host");

  check(red::ClassifyForeignPage("") == ForeignPage::Wait && red::ClassifyForeignPage("about:blank") == ForeignPage::Wait, "initial blank waits");
  check(red::ClassifyForeignPage("chrome://newtab/") == ForeignPage::NewTab, "empty tabs.create maps to new-tab composer");
  check(red::ClassifyForeignPage("chrome://new-tab-page/") == ForeignPage::NewTab, "observed Chromium 154 new tab page maps to composer");
  check(red::ClassifyForeignPage("https://darkreader.org/help/en/") == ForeignPage::Adopt, "extension-opened website adopted");
  check(red::ClassifyForeignPage("chrome-extension://ddkjiahejlhfcafbddmgiahcphecmpfh/dashboard.html") == ForeignPage::Adopt, "options page adopted");
  for (auto url : {"chrome://settings/", "file:///C:/Windows/win.ini", "javascript:alert(1)", "data:text/html,x", "devtools://devtools/x", "sol://ui/index.html"})
    check(red::ClassifyForeignPage(url) == ForeignPage::Reject, "unsupported foreign page rejected");
  check(red::AllowedInTrustedProfile(5, true) && red::AllowedInTrustedProfile(10, true), "component extensions allowed in shell profile");
  check(red::AllowedInTrustedProfile(6, false), "disabled default external extension tolerated");
  check(!red::AllowedInTrustedProfile("fkgkibajhfbepljeaefdnfnegdcjomkh", 5, true) &&
        red::AllowedInTrustedProfile("mhjfbmdgcfjbbpaeojofohoefgiehjai", 5, true), "built-in content blocker flagged in shell profile");
  check(!red::AllowedInTrustedProfile(8, true) && !red::AllowedInTrustedProfile(1, true) && !red::AllowedInTrustedProfile(4, true),
        "command-line, store or unpacked extensions denied in shell profile");
  check(red::IsTrackedExtensionInstallLocation(1) && red::IsTrackedExtensionInstallLocation(4),
        "store and chrome://extensions installs are tracked for new-tab suppression");
  check(!red::IsTrackedExtensionInstallLocation(8) && !red::IsTrackedExtensionInstallLocation(5) &&
        !red::IsTrackedExtensionInstallLocation(6), "startup and default extensions do not count as new installs");
  check(red::IsAllowedBrowserSwitch("probe-google-integrations",true)&&!red::IsAllowedBrowserSwitch("probe-google-integrations",false),"Google fixture is probe-only");
  check(red::IsAllowedBrowserSwitch("probe-spotify-slot",true)&&!red::IsAllowedBrowserSwitch("probe-spotify-slot",false),"Spotify fixture is probe-only");
  check(red::IsAllowedBrowserSwitch("probe-spotify-action",true)&&!red::IsAllowedBrowserSwitch("probe-spotify-action",false),"Spotify shortcut handoff is probe-only");
  check(red::IsAllowedBrowserSwitch("memory-report",false)&&!red::IsAllowedBrowserSwitch("memory-report",true),"memory report is a normal-mode request, not a probe input");
  check(!red::IsTrustedUi(9, 9, true, "sol://ui/command.html"), "retired command URL cannot call full shell IPC");
  // The separate DevTools window's strip: only its own exact document, main frame, registered browser.
  check(red::IsDevToolsWindowUi(12, 12, true, red::kDevToolsWindowUrl), "registered DevTools window strip");
  check(!red::IsDevToolsWindowUi(13, 12, true, red::kDevToolsWindowUrl), "another browser cannot use the strip's IPC");
  check(!red::IsDevToolsWindowUi(12, 12, false, red::kDevToolsWindowUrl), "strip subframes denied");
  check(!red::IsDevToolsWindowUi(0, 0, true, red::kDevToolsWindowUrl), "unregistered strip denied");
  check(red::IsUpdateUi(14, 14, true, red::kUpdateUrl), "registered update window");
  check(!red::IsUpdateUi(15, 14, true, red::kUpdateUrl), "another browser cannot use the update window's IPC");
  check(!red::IsUpdateUi(14, 14, false, red::kUpdateUrl), "update window subframes denied");
  check(!red::IsUpdateUi(14, 14, true, red::kSettingsUrl), "the update window's IPC is for its own page only");
  check(!red::IsUpdateUi(-1, -1, true, red::kUpdateUrl), "unregistered update window denied");
  check(!red::IsDevToolsWindowUi(12, 12, true, red::kUiUrl), "the shell document is not the strip");
  check(!red::IsTrustedUi(12, 12, true, red::kDevToolsWindowUrl), "the strip cannot call full shell IPC");
  for (const char* method : {"split.add", "split.removePane", "split.preset", "split.nudge", "split.menu", "split.beginResize", "split.beginMove", "split.swap"})
    check(red::IsTreeMethod(method), "Split View commands reach the trusted sidebar/shell route");
  check(!red::IsTreeMethod("split.layout") && !red::IsTreeMethod("split.preview") && !red::IsTreeMethod("split.anything"),
        "retired or unknown Split View methods are refused");
  for (const char* method : {"live.create", "live.refresh", "live.convert", "live.open"})
    check(red::IsTreeMethod(method), "Live Folder commands reach the workspace from both sidebars");
  check(!red::IsTreeMethod("live.anything"), "unknown Live Folder methods are refused");
  check(red::PasswordSearchForUrl("https://sol-browser.app/download?x=1#y") == "sol-browser.app", "page passwords search the site's host");
  check(red::PasswordSearchForUrl("https://www.example.com:8443/") == "example.com" && red::PasswordSearchForUrl("http://xn--e1afmkfd.xn--p1ai") == "xn--e1afmkfd.xn--p1ai",
        "www and port are dropped; punycode hosts stay");
  for (const char* url : {"chrome://settings", "file:///C:/x", "https://user@example.com/", "https://exa mple.com/", "https://example.com&q=x/",
                          "https:///path", "about:blank", "https://.example.com/", "https://[::1]/"})
    check(red::PasswordSearchForUrl(url).empty(), "only plain web hosts become a password search");
  return failures ? 1 : 0;
}
