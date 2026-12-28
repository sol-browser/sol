#include <windows.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <ios>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

#include "app/browser_client.h"
#include "app/preferences.h"
#include "app/profile_location.h"
#include "app/session.h"
#include "app/sol_app.h"
#include "app/state.h"
#include "app/theme.h"
#include "app/updates.h"
#include "app/web_profile_repair.h"
#include "app/windows_locale.h"
#include "downloads/screenshots.h"
#include "experiments/permissions_probe.h"
#include "experiments/tab_probe.h"
#include "experiments/toolbar_probe.h"
#include "extensions/profile_guard.h"
#include "extensions/shell_reset.h"
#include "history/history_service.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_sandbox_win.h"
#include "include/cef_task.h"
#include "include/cef_version.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_closure_task.h"
#include "navigation/external_launch.h"
#include "navigation/file_url.h"
#include "translation/page_translator.h"
#include "translation/translator_host.h"
#include "trust_policy.h"
#include "windows/browser_identity.h"
#include "windows/default_browser.h"
#include "windows/page_zoom.h"
#include "windows/window_icons.h"
#include "workspace/controller.h"

namespace {
namespace fs = std::filesystem;
using red::State;
using red::main_detail::CreateBrowserClient;
using red::main_detail::CreateSolApp;
using red::main_detail::InstallPageZoomWatch;
using red::main_detail::ReleaseSolAppContext;
}  // namespace

CEF_BOOTSTRAP_EXPORT int RunWinMain(HINSTANCE instance, LPWSTR, int, void* sandbox_info,
                                    cef_version_info_t*) {
  if (!sandbox_info) return 10;  // Fail closed. No non-sandbox entry point.
  auto command = CefCommandLine::CreateCommandLine();
  command->InitFromString(GetCommandLineW());
  CefCommandLine::SwitchMap switches;
  command->GetSwitches(switches);
  const bool probe = command->HasSwitch("probe-report");
  for (const auto& [name, value] : switches)
    if (red::IsForbiddenSwitch(name.ToString())) return 11;
  if (!command->HasSwitch("type")) {
    red::WaitForRelaunchingProcess();
    // Velopack's install/update/uninstall launches run their hook and exit here.
    if (!probe) red::RunUpdateHooks();
    for (const auto& [name, value] : switches)
      if (!red::IsAllowedBrowserSwitch(name.ToString(), probe)) return 11;
    if (command->HasSwitch("auto-archive-test-clock")) {
      const fs::path profile=command->GetSwitchValue("profile-dir").ToWString();
      if (command->GetSwitchValue("auto-archive-test-clock")!="manual-fixture" || !profile.is_absolute() || profile.filename()!=L"profile" ||
          !profile.parent_path().filename().wstring().starts_with(L"manual-input-") || profile.parent_path().parent_path().filename()!=L"artifacts") return 11;
    }
  }
  wchar_t executable[MAX_PATH];
  const auto length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
  if (!length || length == MAX_PATH) return 12;
  const auto directory = fs::path(executable).parent_path();
  if (!command->HasSwitch("type") && command->HasSwitch("make-default-browser")) {
    std::string error;
    return red::OpenDefaultBrowserSettings(nullptr, error) ? 0 : 20;
  }
  // The installed Sol (Velopack or Inno), not a development build.
  const bool installed = !command->HasSwitch("type") && _wcsicmp(executable, red::InstalledBrowserPath().c_str()) == 0;
  if (installed) SetCurrentProcessExplicitAppUserModelID(probe?L"SolBrowser.Probe":red::kBrowserAppId);
  // Start menu shortcut and Default Apps offer for this install (Velopack's
  // own shortcuts are off: they cannot pass --workspace).
  if (installed && !probe) red::EnsureRegistered();
  auto state = std::make_shared<State>();
  state->probe = probe;
  state->probe_navigation = command->HasSwitch("probe-navigation");
  state->probe_tabs = command->HasSwitch("probe-tabs");
  state->native_tabs_reference = command->HasSwitch("probe-native-tabs");
  state->embedded_tabs_probe = command->HasSwitch("probe-embedded-tabs");
  state->organization_probe = command->HasSwitch("probe-organization");
  state->input_probe = command->HasSwitch("probe-input");
  state->browsing_probe = command->HasSwitch("probe-browsing");
  state->downloads_probe = command->HasSwitch("probe-downloads");
  state->fullscreen_probe = command->HasSwitch("probe-fullscreen");
  state->site_probe = command->HasSwitch("probe-site-settings");
  state->tab_actions_probe = command->HasSwitch("probe-tab-actions");
  state->audible_probe = command->HasSwitch("probe-audible");
  state->video_frames_probe = command->HasSwitch("probe-video-frames");
  state->web_audio_probe = command->HasSwitch("probe-web-audio");
  state->tab_volume_probe = command->HasSwitch("probe-tab-volume");
  state->web_audio_selector = command->GetSwitchValue("probe-web-audio").ToString();
  // Embedded in a single-quoted script string.
  if (state->web_audio_selector.find_first_of("'\\\r\n") != std::string::npos) return 11;
  state->downloads_page_probe = command->HasSwitch("probe-downloads-page");
  state->extension_popup_probe = command->HasSwitch("probe-extension-popup");
  state->protocols_probe = command->GetSwitchValue("probe-protocols").ToString();
  state->close_motion_probe = command->HasSwitch("probe-close-motion");
  state->sidebar_peek_probe = command->HasSwitch("probe-sidebar-peek");
  if (state->sidebar_peek_probe) state->x_unread_fixture = 4;  // The X counter's answer in that probe.
  if (state->sidebar_peek_probe) state->reddit_unread_fixture = 2;  // Reddit's inbox count in that probe.
  state->google_integrations_probe = command->HasSwitch("probe-google-integrations");
  state->live_folders_probe = command->HasSwitch("probe-live-folders");
  state->sidebar_perf_probe = command->HasSwitch("probe-sidebar-perf");
  state->pip_probe = command->HasSwitch("probe-pip");
  state->split_probe = command->HasSwitch("probe-split");
  state->capture_mute_probe = command->HasSwitch("probe-capture-mute");
  state->palette_probe=command->HasSwitch("probe-palette");
  state->theme_preview_probe=command->HasSwitch("probe-theme-preview");
  state->theme_probe = command->HasSwitch("probe-theme")||state->palette_probe||state->theme_preview_probe;
  state->spaces_probe = command->HasSwitch("probe-spaces");
  state->boost_probe = command->HasSwitch("probe-boost");
  state->reader_probe = command->HasSwitch("probe-reader");
  state->easel_probe = command->HasSwitch("probe-easel");
  state->watch_probe = command->HasSwitch("probe-watch");
  state->easel_board_probe = command->GetSwitchValue("probe-easel-board").ToString();
  state->menu_probe = command->HasSwitch("probe-menu");
  state->private_probe = command->HasSwitch("probe-private");
  state->little_probe = command->HasSwitch("probe-little-window");
  state->little_external = command->GetSwitchValue("probe-little-window") == "external";
  state->little_click_probe = command->GetSwitchValue("probe-little-window") == "click";
  state->little_launcher_probe = command->GetSwitchValue("probe-little-window") == "launcher";
#if defined(RED_CEF_TRANSLUCENT)
  if (const auto value = command->GetSwitchValue("probe-backdrop").ToString(); red::ValidBackdrop(value)) state->backdrop_switch = value;
#endif
  state->pin_probe = command->HasSwitch("probe-pin");
  state->menu_page = command->GetSwitchValue("probe-menu") == "page";
  state->menu_translate = command->GetSwitchValue("probe-menu") == "translate" || command->GetSwitchValue("probe-menu") == "translate-now";
  state->menu_translate_now = command->GetSwitchValue("probe-menu") == "translate-now";
  state->menu_translate_offer = command->GetSwitchValue("probe-menu") == "translate-offer";
  state->menu_edges = command->GetSwitchValue("probe-menu") == "edges";
  state->menu_update_restart = command->GetSwitchValue("probe-menu") == "update-restart";
  state->menu_screenshot = command->GetSwitchValue("probe-menu") == "screenshot";
  state->menu_recent = command->GetSwitchValue("probe-menu") == "recent";
  state->menu_capture = command->GetSwitchValue("probe-menu") == "capture";
  state->menu_capture_tiles = command->GetSwitchValue("probe-menu") == "capture-tiles";
  state->menu_settings = command->GetSwitchValue("probe-menu") == "settings";
  // The capture experiment: screenshots ask where to save, and the probe answers the dialog (Client::OnFileDialog).
  state->screenshot_ask_probe = state->probe && command->HasSwitch("probe-screenshot-ask");
  state->menu_copy = command->GetSwitchValue("probe-menu") == "copy";
  state->menu_switcher = command->GetSwitchValue("probe-menu") == "switcher";
  state->menu_switcher_empty = command->GetSwitchValue("probe-menu") == "switcher-empty";
  state->menu_switcher_again = command->GetSwitchValue("probe-menu") == "switcher-again";
  state->menu_update = command->GetSwitchValue("probe-menu") == "update" || state->menu_update_restart;
  state->boost_store = command->GetSwitchValue("probe-boost") == "store";
  state->boost_pick = command->GetSwitchValue("probe-boost") == "pick";
  state->boost_dark = command->GetSwitchValue("probe-boost") == "dark";
  state->ua_brand_probe = command->GetSwitchValue("probe-ua-brand").ToString().substr(0, 32);
  state->passwords_probe = command->GetSwitchValue("probe-link-headers") == "passwords";
  state->link_headers_probe = state->passwords_probe || command->HasSwitch("probe-link-headers");
  state->import_probe = command->GetSwitchValue("probe-import").ToString().substr(0, 2048);
  state->devtools_regression = state->probe && command->GetSwitchValue("probe-link-headers") == "devtools";
  if (state->devtools_regression) state->link_headers_cycles = 1;
  state->platform_codecs_probe = state->probe &&
      (command->GetSwitchValue("probe-link-headers") == "codecs" ||
       command->GetSwitchValue("probe-link-headers") == "codecs-no-gpu");
  // Use the existing 30-second probe budget, with a separate codec load branch.
  if (state->platform_codecs_probe) state->link_headers_cycles = 1;
  // cycles: open Link Peek and close it once settled; quick: close it during entry.
  if (const auto mode = command->GetSwitchValue("probe-link-headers").ToString(); mode == "cycles" || mode == "quick") {
    state->link_headers_cycles = 5; state->link_headers_quick = mode == "quick";
  }
  state->link_headers_park = command->GetSwitchValue("probe-link-headers") == "park";
  state->link_headers_minimize = command->GetSwitchValue("probe-link-headers") == "minimize";
  state->link_headers_unload = command->GetSwitchValue("probe-link-headers") == "unload";
  state->link_headers_discard = command->GetSwitchValue("probe-link-headers") == "discard" ||
      command->GetSwitchValue("probe-link-headers") == "discard-reader";
  state->link_headers_preload_open = command->GetSwitchValue("probe-link-headers") == "preload-open" ||
      command->GetSwitchValue("probe-link-headers") == "preload-open-fast" ||
      command->GetSwitchValue("probe-link-headers") == "preload-favorite-search";
  state->link_headers_preload = command->GetSwitchValue("probe-link-headers") == "preload" || state->link_headers_preload_open;
  state->link_headers_preload_fast = command->GetSwitchValue("probe-link-headers") == "preload-open-fast";
  // preload-open-shown: the preloading page's window is shown off screen, as a
  // page that renders while preloaded (user report 2026-11-16).
  state->link_headers_preload_shown = command->GetSwitchValue("probe-link-headers") == "preload-open-shown";
  if (state->link_headers_preload_shown) state->link_headers_preload = state->link_headers_preload_open = true;
  state->link_headers_print = command->GetSwitchValue("probe-link-headers") == "print";
  state->link_headers_menu = command->GetSwitchValue("probe-link-headers") == "peekmenu";
  state->link_headers_tabmenu = command->GetSwitchValue("probe-link-headers") == "tabmenu";
  state->link_headers_inspect = command->GetSwitchValue("probe-link-headers") == "inspect";
  state->link_headers_zoom = command->GetSwitchValue("probe-link-headers") == "zoom";
  state->link_headers_transfer = command->GetSwitchValue("probe-link-headers") == "transfer";
  if (state->sidebar_perf_probe && !command->GetSwitchValue("probe-sidebar-perf").empty())
    state->sidebar_perf_tabs = std::clamp(std::atoi(command->GetSwitchValue("probe-sidebar-perf").ToString().c_str()), 0, 200);
  if (command->HasSwitch("probe-protocols") && !red::IsLocalFileUrl(state->protocols_probe)) return 11;
  state->history_probe = command->GetSwitchValue("probe-history").ToString();
  if (command->HasSwitch("probe-history") && state->history_probe != "record" && state->history_probe != "restart" && state->history_probe != "page") return 11;
  state->permissions_probe = command->GetSwitchValue("probe-permissions").ToString();
  if (command->HasSwitch("probe-permissions") && !red::IsPermissionsProbeType(state->permissions_probe)) return 11;
  state->lifecycle_probe = command->HasSwitch("probe-lifecycle");
  state->lifecycle_mode = command->GetSwitchValue("probe-lifecycle").ToString();
  if (state->lifecycle_probe && state->lifecycle_mode.empty()) state->lifecycle_mode = "full";
  if (state->lifecycle_probe && state->lifecycle_mode != "full" && state->lifecycle_mode != "restore" && state->lifecycle_mode != "hold" && state->lifecycle_mode != "manual") return 11;
  state->workspace_probe = command->HasSwitch("probe-workspace") || state->organization_probe || state->browsing_probe;
  // The installed Sol is always the workspace browser; Velopack starts it with no arguments.
  state->workspace_mode = installed || command->HasSwitch("workspace") || state->workspace_probe || state->lifecycle_probe || state->downloads_probe || state->fullscreen_probe || !state->permissions_probe.empty() || state->site_probe || !state->history_probe.empty() || state->tab_actions_probe || state->audible_probe || state->video_frames_probe || state->web_audio_probe || state->tab_volume_probe || state->downloads_page_probe || state->extension_popup_probe || !state->protocols_probe.empty() || state->close_motion_probe || state->sidebar_peek_probe || state->sidebar_perf_probe || state->pip_probe || state->split_probe || state->capture_mute_probe || state->theme_probe || state->spaces_probe || !state->ua_brand_probe.empty() || state->boost_probe || state->reader_probe || state->easel_probe || state->watch_probe || state->menu_probe || state->private_probe || state->little_probe || state->pin_probe || state->link_headers_probe || !state->import_probe.empty();
  state->probe_tabs = state->probe_tabs || state->native_tabs_reference || state->embedded_tabs_probe;
  auto url = command->HasSwitch("probe-url") ? command->GetSwitchValue("probe-url").ToString() : "https://example.com";
  state->initial_url = url;
  if (command->HasSwitch("probe-spotify-slot") && command->HasSwitch("profile-dir")) {
    const auto slot = command->GetSwitchValue("probe-spotify-slot").ToString();
    CefURLParts parts;
    if (CefParseURL(slot, parts) && CefString(&parts.scheme) == "http" &&
        CefString(&parts.host) == "127.0.0.1" && !CefString(&parts.port).empty() &&
        CefString(&parts.username).empty() && CefString(&parts.password).empty() &&
        CefString(&parts.query).empty() && CefString(&parts.fragment).empty()) {
      const auto path = CefString(&parts.path).ToString();
      if (path.size() == 45 && path.starts_with("/spotify-tab-") &&
          path.substr(13).find_first_not_of("0123456789abcdef") == std::string::npos) {
        state->spotify_probe_slot = slot;
        SetCurrentProcessExplicitAppUserModelID(L"SolBrowser.SpotifyProbe");
      }
    }
  }
  if (!command->HasSwitch("type")) state->external_urls = red::ExternalLaunchUrls(command);
  if (state->probe_tabs) state->tabs = std::make_shared<red::TabProbe>(state, url);
  if (state->probe && command->HasSwitch("probe-screenshots-dir")) {
    const fs::path folder(command->GetSwitchValue("probe-screenshots-dir").ToWString());
    if (!folder.is_absolute()) return 13;
    red::SetScreenshotsDirectoryForProbe(folder);
  }
  if (command->HasSwitch("probe-downloads-dir")) {
    state->downloads_directory = fs::path(command->GetSwitchValue("probe-downloads-dir").ToWString());
    if (!state->downloads_directory.is_absolute()) return 11;
  }
  if (command->HasSwitch("probe-chrome-toolbar")) {
    if (state->workspace_mode || state->probe_tabs) return 11;
    const auto type = command->GetSwitchValue("probe-chrome-toolbar").ToString();
    if (type != "normal" && type != "location" && type != "manual") return 11;
    std::weak_ptr<State> weak = state;
    state->toolbar_probe = std::make_shared<red::ToolbarProbe>(weak, type == "location" ? CEF_CTT_LOCATION : CEF_CTT_NORMAL, type == "manual",
        [weak]() -> CefRefPtr<CefClient> { auto current = weak.lock(); return current ? CreateBrowserClient(current, false) : nullptr; });
  }
  auto locale = command->HasSwitch("type") ? red::BrowserLocale{} : red::ReadWindowsBrowserLocale();
  CefRefPtr<CefApp> app = CreateSolApp(state, directory, url, std::move(locale.accept_languages));
  CefMainArgs args(instance);
  const int child_exit = CefExecuteProcess(args, app, sandbox_info);
  if (child_exit >= 0) return child_exit;
  if (command->HasSwitch("trace-tab-switches")) {
    const fs::path report(command->GetSwitchValue("trace-tab-switches").ToWString());
    if (!report.is_absolute() || report.root_name().wstring().size() != 2) return 13;
    state->tab_trace.open(report, std::ios::trunc);
    if (!state->tab_trace) return 13;
  }
  if (state->probe) {
    state->evidence_directory = fs::path(command->GetSwitchValue("probe-report").ToWString()).parent_path();
    state->evidence.open(fs::path(command->GetSwitchValue("probe-report").ToWString()), std::ios::trunc);
    if (!state->evidence) return 13;
  }
  auto version = CefDictionaryValue::Create();
  version->SetString("cef_version", CEF_VERSION);
  version->SetString("cef_commit", CEF_COMMIT_HASH);
  state->Record("startup", version);
  CefSettings settings;
  settings.no_sandbox = false;
  settings.windowless_rendering_enabled = true;  // Short-lived mailbox preview workers.
  CefString(&settings.locale) = locale.chromium;
  red::SetPageTranslationTarget(state->menu_translate_offer ? "en" : locale.chromium);
  wchar_t* local_data = nullptr;
  size_t env_length = 0;
  _wdupenv_s(&local_data, &env_length, L"LOCALAPPDATA");
  if (!local_data) return 14;
  const fs::path local(local_data);
  free(local_data);
  fs::path profile;
  if (command->HasSwitch("profile-dir")) profile = fs::path(command->GetSwitchValue("profile-dir").ToWString());
  else {
    // Red -> Sol: the profile moves once from RedBrowser to Sol.
    const auto location = red::ResolveProfile(local);
    if (location.move == red::ProfileMove::Busy) {
      MessageBoxW(nullptr, L"Sol needs to move your Red profile to its new folder, but Red is still using it.\n\n"
                  L"Close Red, then start Sol again.", L"Sol", MB_OK | MB_ICONINFORMATION);
      return 18;
    }
    profile = location.profile;
    if (location.move == red::ProfileMove::Moved) red::AdoptRedLinks();
  }
  if (!profile.is_absolute()) return 15;
  std::error_code profile_error;
  state->fresh_profile = !state->probe && state->evidence_directory.empty() && !fs::exists(profile / "Default", profile_error);
  profile_error.clear();
  fs::create_directories(profile, profile_error);
  if (profile_error) return 16;
  if (!fs::is_regular_file(directory / "ui" / "index.html", profile_error) || profile_error) return 17;
  state->profile = profile;
  red::ConfigureTranslator(profile, directory);
  if (state->probe) red::SetTranslatorProbe([weak = std::weak_ptr<State>(state)](const std::string& step, const std::string& detail) {
    if (const auto s = weak.lock()) { auto d = CefDictionaryValue::Create(); d->SetString("step", step); d->SetString("detail", detail); s->Record("translator_host", d); }
  });
  // Sol up to 0.1.2 could run websites in Shell; move such data to Default first.
  const auto web_repair = red::ShellProfileHasProtection(profile) || red::ShellResetPending(profile)
      ? red::WebProfileRepair::None : red::RepairWebProfile(profile);
  // The last theme, before any window or UI document exists (no light flash).
  if (auto cached = red::ReadThemeCache(profile / "BrowserData" / "theme-cache"); cached && state->workspace_mode) {
    state->theme = *cached;
    red::WorkspaceController::ApplyTheme(state);
  }
  state->content_blocker = !fs::exists(red::ContentBlockerOffMarker(profile), profile_error);
  profile_error.clear();
  CefString(&settings.root_cache_path) = profile.wstring();
  CefString(&settings.cache_path) = (profile / "Default").wstring();
  // Match the other persistent browsing profiles. Private windows use an
  // independent request context with no cache path.
  settings.persist_session_cookies = true;
  CefString(&settings.log_file) = (profile / "cef.log").wstring();
  settings.log_severity = LOGSEVERITY_WARNING;
  if (!CefInitialize(args, settings, app, sandbox_info)) return CefGetExitCode();
  if (web_repair != red::WebProfileRepair::None)
    LOG(WARNING) << "Web profile repair: " << (web_repair == red::WebProfileRepair::Moved ? "Shell became Default" : "failed");
  red::InstallWindowIcons();
  // A newer version downloads in the background; the sidebar then offers
  // "Restart to update", and otherwise it applies on the next start.
  if (!state->probe) red::StartUpdateCheck([weak = std::weak_ptr<State>(state)](const std::string& version) {
    LOG(WARNING) << "Update ready: " << version;
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
      if (const auto state = weak.lock(); state && state->session)
        for (const auto& window : state->session->Windows()) if (window->workspace) window->workspace->Refresh();
    }, weak));
  });
  InstallPageZoomWatch(state);
  CefRunMessageLoop();
  state->window = nullptr;
  state->shell_extension_watch = nullptr;
  state->extension_install_watch = nullptr;
  if (state->session) {
    for (const auto& window : state->session->Windows()) {
      if (window->workspace) window->workspace->Stop();
      window->ui_context = nullptr;
      window->web_context = nullptr;
      window->browser_profiles.clear();
      window->password_windows.clear();
      window->shell_extension_watch = nullptr; window->extension_install_watch = nullptr;
    }
    state->session->StopWorkspaces();
    state->session->protected_media.reset();
  } else if (state->workspace) state->workspace->Stop();
  if (state->history) state->history->Stop();
  state->Record("loop_ended");
  red::ForgetAllPageTranslations();
  red::ShutdownTranslator();
  state->Record("translator_closed");
  ReleaseSolAppContext(*app);
  state->ui_context = nullptr;
  CefShutdown();
  state->Record("shutdown");
  // The next process prepares Shell after it owns the CEF profile singleton.
  if (red::ShellResetScheduled()) {
    if (red::Relaunch()) return 0;
    LOG(ERROR) << "Could not relaunch Sol for Shell recovery";
  }
  // The first-run welcome turned the ad blocker off: the engine applies it at startup.
  if (red::RelaunchScheduled() && !red::Relaunch()) LOG(ERROR) << "Could not restart Sol after the welcome";
  return state->exit_code;
}
