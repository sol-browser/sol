#include "app/sol_app.h"

#include <windows.h>
#include <map>
#include <system_error>
#include <utility>
#include <vector>

#include "app/background_start.h"
#include "app/browser_client.h"
#include "app/browsing_profiles.h"
#include "app/chrome_session_restore.h"
#include "app/memory_report.h"
#include "app/release_notes.h"
#include "app/session.h"
#include "app/state.h"
#include "app/theme.h"
#include "app/ui_resources.h"
#include "app/widevine.h"
#include "downloads/download_manager.h"
#include "experiments/toolbar_probe.h"
#include "experiments/window_transfer.h"
#include "extensions/install_notice.h"
#include "extensions/profile_guard.h"
#include "history/favicon_cache.h"
#include "history/history_service.h"
#include "include/base/cef_callback.h"
#include "include/cef_browser.h"
#include "include/cef_command_line.h"
#include "include/cef_process_message.h"
#include "include/cef_request_context.h"
#include "include/cef_request_context_handler.h"
#include "include/cef_scheme.h"
#include "include/cef_task.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_message_router.h"
#include "navigation/external_launch.h"
#include "navigation/shortcuts.h"
#include "red_version.h"
#include "renderer/audible_detector.h"
#include "translation/page_translator.h"
#include "trust_policy.h"
#include "windows/background_host.h"
#include "windows/focus.h"
#include "windows/main_window.h"
#include "workspace/controller.h"

namespace red::main_detail {
namespace {
namespace fs = std::filesystem;

// This captures the renderer's actual Windows token, not merely a CEF setting.
CefRefPtr<CefDictionaryValue> TokenEvidence() {
  auto data = CefDictionaryValue::Create();
  data->SetInt("pid", static_cast<int>(GetCurrentProcessId()));
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    data->SetBool("token_query_ok", false);
    return data;
  }
  DWORD app_container = 0;
  DWORD length = 0;
  const bool app_ok = GetTokenInformation(token, TokenIsAppContainer, &app_container,
                                          sizeof(app_container), &length) != FALSE;
  GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &length);
  std::vector<unsigned char> buffer(length);
  bool integrity_ok = length > 0 && GetTokenInformation(token, TokenIntegrityLevel,
                                      buffer.data(), length, &length) != FALSE;
  DWORD integrity = 0xffffffff;
  if (integrity_ok) {
    auto label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer.data());
    auto sid = label->Label.Sid;
    integrity = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
  }
  data->SetBool("token_query_ok", app_ok && integrity_ok);
  data->SetBool("app_container", app_container != 0);
  data->SetBool("restricted", IsTokenRestricted(token) != FALSE);
  data->SetInt("integrity_rid", static_cast<int>(integrity));
  CloseHandle(token);
  return data;
}

class UiContextReady final : public CefRequestContextHandler {
 public:
  UiContextReady(std::shared_ptr<State> state, fs::path directory, std::string url)
      : state_(state), directory_(std::move(directory)), url_(std::move(url)) {}
  void OnRequestContextInitialized(CefRefPtr<CefRequestContext> ui_context) override {
    if (!red::GuardShellProfile(state_, ui_context)) return;
    ui_context->RegisterSchemeHandlerFactory("sol", "ui", CreateUiResources(state_, directory_ / "ui"));
    state_->ui_context = ui_context;  // History page tabs use this trusted profile.
    if (state_->session)
      state_->session->new_window = [directory = directory_](const std::shared_ptr<State>& from, const std::string& tab) { return CreateWorkspaceWindow(from, directory, tab); };
    if (state_->session)
      state_->session->new_private_window = [directory = directory_](const std::shared_ptr<State>& from) { return CreateWorkspaceWindow(from, directory, "", true); };
    if (state_->session)
      state_->session->new_window_with_link = [directory = directory_](const std::shared_ptr<State>& from, const std::string& url, bool private_window) {
        return CreateWorkspaceWindow(from, directory, "", private_window, url);
      };
    if (state_->session)
      state_->session->new_little_window = [directory = directory_](const std::shared_ptr<State>& from, const std::string& url) {
        return CreateWorkspaceWindow(from, directory, "", false, url, true);
      };
    if (state_->session)
      state_->session->new_little_sol_launcher = [directory = directory_](const std::shared_ptr<State>& from) {
        return CreateWorkspaceWindow(from, directory, "", false, "", true, true);
      };
    if (state_->session) state_->session->transfer_page = TransferPage;
    ChooseBackdrop(state_);
    CefBrowserSettings settings;
    // Until the shell document paints, its view shows this color (CEF's
    // default is white): the themed window background, as style.css :root.
    const auto background = red::Themed({231, 222, 237}, state_->theme, state_->theme_dark, true);
    settings.background_color = CefColorSetARGB(255, background.r, background.g, background.b);
    if (state_->translucent) settings.background_color = CefColorSetARGB(0, background.r | 1, background.g, background.b);
    auto extra = CefDictionaryValue::Create(); extra->SetBool("trusted_ui", true);
    auto shell = CefBrowserView::CreateBrowserView(CreateBrowserClient(state_, true), std::string(red::kUiUrl),
        settings, extra, ui_context, new StyleDelegate(CEF_RUNTIME_STYLE_ALLOY, state_->translucent ? settings.background_color : 0));
    shell->SetBackgroundColor(settings.background_color);
    if (state_->embedded_tabs_probe || state_->workspace_mode) {
      CefWindow::CreateTopLevelWindow(CreateMainWindowDelegate(state_, shell, nullptr));
      return;
    }
    if (state_->toolbar_probe) {
      CefWindow::CreateTopLevelWindow(CreateMainWindowDelegate(state_, shell, state_->toolbar_probe->CreateView(url_)));
      return;
    }
    if (state_->native_tabs_reference) {
      CefWindowInfo info;
      info.SetAsPopup(nullptr, "Sol native Chrome tabs reference");
      info.runtime_style = CEF_RUNTIME_STYLE_CHROME;
      CefBrowserHost::CreateBrowser(info, CreateBrowserClient(state_, false), url_, settings,
                                   nullptr, CefRequestContext::GetGlobalContext());
      CefWindow::CreateTopLevelWindow(CreateMainWindowDelegate(state_, shell, nullptr));
      return;
    }
    auto content = CefBrowserView::CreateBrowserView(CreateBrowserClient(state_, false), url_,
        settings, nullptr, CefRequestContext::GetGlobalContext(), new StyleDelegate(CEF_RUNTIME_STYLE_CHROME));
    CefWindow::CreateTopLevelWindow(CreateMainWindowDelegate(state_, shell, content));
  }
 private:
  std::shared_ptr<State> state_;
  fs::path directory_;
  std::string url_;
  IMPLEMENT_REFCOUNTING(UiContextReady);
};

class App final : public CefApp, public CefBrowserProcessHandler, public CefRenderProcessHandler {
 public:
  App(std::shared_ptr<State> state, fs::path directory, std::string url, std::string accept_languages)
      : state_(state), directory_(std::move(directory)), url_(std::move(url)),
        accept_languages_(std::move(accept_languages)) {}
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override { return this; }
  void OnRegisterCustomPreferences(cef_preferences_type_t type,
      CefRawPtr<CefPreferenceRegistrar> registrar) override {
    if (type != CEF_PREFERENCES_TYPE_REQUEST_CONTEXT || accept_languages_.empty()) return;
    // Chromium initializes an empty selected-language list from this default.
    // CefSettings.accept_language_list would override saved profile choices.
    auto value = CefValue::Create();
    value->SetString(accept_languages_);
    CefString error;
    if (!registrar->SetDefaultPreference("intl.accept_languages", value, error))
      LOG(WARNING) << "Could not set the default web languages: " << error.ToString();
  }
  // Our host passes its own client to every browser it creates. In the
  // workspace, anything arriving here was created by Chrome itself.
  CefRefPtr<CefClient> GetDefaultClient() override {
    if (state_->session) if (auto active = state_->session->active_window.lock(); active && active->window && active->workspace && !active->workspace->WindowClosing())
      return CreateBrowserClient(active, false, "", false, {-1, -1}, active->workspace_mode);
    return CreateBrowserClient(state_, false, "", false, {-1, -1}, state_->workspace_mode);
  }
  void OnBeforeCommandLineProcessing(const CefString& type, CefRefPtr<CefCommandLine> command) override {
    // Negative codec experiment: leave the GPU sandbox intact, disable video decode only.
    if (type.empty() && state_->probe && state_->platform_codecs_probe &&
        command->GetSwitchValue("probe-link-headers") == "codecs-no-gpu")
      command->AppendSwitch("disable-accelerated-video-decode");
#if defined(RED_CEF_PAGE_CONTAINER)
    // Native Chrome children choose their compositor opacity at creation.
    if (type.empty()) command->AppendSwitch("red-translucent-child-windows");
#endif
    // Websites and extensions live in <profile>\Default. Chrome otherwise starts
    // in Local State's "last used" profile, which can become Shell (the trusted
    // UI profile), and CEF's global context follows it: web tabs, Web Store
    // installs and extensions then landed in Shell (user report 2026-11-06).
    if (type.empty()) command->AppendSwitchWithValue("profile-directory", "Default");
    // Engine patch red_17 registers uBlock Origin in web profiles unless this is set.
    if (type.empty() && !state_->content_blocker) command->AppendSwitch("sol-disable-content-blocker");
    if (type.empty()) {
      // Pinned Chromium 154 uses OverlayScrollbar's mode parameter; Fluent is
      // already the Windows theme. Keep other caller-supplied feature overrides.
      const auto existing = command->GetSwitchValue("enable-features").ToString();
      if (existing.find("OverlayScrollbar") == std::string::npos)
        command->AppendSwitchWithValue("enable-features", existing.empty() ?
            "OverlayScrollbar:mode/overlay" : existing + ",OverlayScrollbar:mode/overlay");
      // No FedCM ("Sign in with Google" as a Chrome bubble). Its bubble is a window of its own,
      // owned by Sol's window; it re-showed itself, taking activation, whenever that window moved.
      // A title-bar drag then never ended and held the mouse for the whole desktop (user report,
      // 2026-11-13, a Little Sol on a shop's site; focus_watch.py: GUI_INMOVESIZE for minutes).
      // Without the API, Google's sign-in falls back to its in-page prompt, as in Firefox.
      auto disabled = command->GetSwitchValue("disable-features").ToString();
      if (disabled.find("FedCm") == std::string::npos) disabled += disabled.empty() ? "FedCm" : ",FedCm";
      // No "make Chromium your default PDF viewer" infobar: accepting it registers
      // Chromium, not Sol, in Windows Default Apps. Sol offers .pdf itself (default_browser.cpp).
      if (disabled.find("PdfInfoBar") == std::string::npos) disabled += ",PdfInfoBar";
      // Chrome's own commands must reach Sol's OnChromeCommand (password manager →
      // Sol's Passwords, DevTools, F1, Sol's trusted pages blocking page commands).
      // Chromium 158 enables UseActionsForBrowserCommands: its CommandActionUpdater
      // runs commands as ActionItems and skips BrowserCommandController::
      // HandleCommandWithDisposition, the only place CEF asks the client
      // (cef-patches.md #18, traced with cdb 2026-11-26). Off, the legacy
      // CommandUpdaterImpl path calls ChromeBrowserDelegate::HandleCommand again.
      if (disabled.find("UseActionsForBrowserCommands") == std::string::npos) disabled += ",UseActionsForBrowserCommands";
      // No camera-usage monitor: with it, the first camera enumeration by any site (WhatsApp,
      // Discord, Meet on load) connects a device-change observer to the video capture service
      // and keeps that utility process (~60-120 MB) running until Sol exits
      // (media_devices_manager.cc, RegisterVideoCaptureDevicesChangedObserver). Without it the
      // browser's own system monitor reports camera changes and the service quits 5 s after
      // its last use. Lost: knowing ahead that another app holds the camera (docs/memory.md).
      if (disabled.find("MediaFoundationCameraUsageMonitoring") == std::string::npos) disabled += ",MediaFoundationCameraUsageMonitoring";
      command->AppendSwitchWithValue("disable-features", disabled);
    }
    // Probe only: fake camera/microphone so tests never open real devices.
    if (type.empty() && state_->site_probe) command->AppendSwitch("use-fake-device-for-media-stream");
    // Probe only: audio tests never play through the speakers.
    if (type.empty() && !state_->easel_board_probe.empty()) command->AppendSwitch("mute-audio");
#if !CEF_API_ADDED(CEF_EXPERIMENTAL)
    // The renderer detector reads element state. Chromium's own audible state
    // (engine patch 04) measures output levels, which --mute-audio zeroes: the
    // probe mutes the tab instead (OnAudibleProbeLoad).
    if (type.empty() && state_->audible_probe) command->AppendSwitch("mute-audio");
#endif
    // Probe only: a probe window covered by another app (unattended runs) must
    // not count as hidden, which stops frames and requestAnimationFrame.
    if (type.empty() && state_->probe && !command->HasSwitch("probe-window-transfer") && !command->HasSwitch("probe-video-frames")) {
      const auto existing = command->GetSwitchValue("disable-features").ToString();
      command->AppendSwitchWithValue("disable-features", existing.empty() ? "CalculateNativeWinOcclusion" : existing + ",CalculateNativeWinOcclusion");
    }
  }
  void OnBeforeChildProcessLaunch(CefRefPtr<CefCommandLine> command) override {
    // Arbitrary browser CLI switches aren't automatically inherited by renderers.
    if (state_->probe) command->AppendSwitch("probe-report");
  }
  void OnRegisterCustomSchemes(CefRawPtr<CefSchemeRegistrar> registrar) override {
    // FETCH_ENABLED: the welcome reads its music with fetch(). UiResources serves
    // only Sol's own UI browsers, so websites still get nothing from sol://.
    registrar->AddCustomScheme("sol", CEF_SCHEME_OPTION_STANDARD | CEF_SCHEME_OPTION_SECURE |
        CEF_SCHEME_OPTION_CORS_ENABLED | CEF_SCHEME_OPTION_DISPLAY_ISOLATED | CEF_SCHEME_OPTION_FETCH_ENABLED);
  }
  void OnContextInitialized() override {
    CEF_REQUIRE_UI_THREAD();
    // A memory report request reaches a running Sol through OnAlreadyRunningAppRelaunch. When no
    // Sol was running, this launch became the first instance: there is nothing to report, so quit.
    // Posted: this runs before CefRunMessageLoop starts, and a quit requested then is lost (the
    // launch stayed as a windowless Sol with its own GPU and extension processes, 2026-12-05).
    if (CefCommandLine::GetGlobalCommandLine()->HasSwitch("memory-report")) {
      CefPostTask(TID_UI, base::BindOnce([] { CefQuitMessageLoop(); }));
      return;
    }
    // Probes run on fresh profiles and must not download in the background.
    if (!state_->probe) red::PrefetchPageTranslationModel(state_);
    // Websites must never run in the trusted Shell profile: the global context
    // has to be <profile>\Default (--profile-directory, OnBeforeCommandLineProcessing).
    {
      const fs::path web = CefRequestContext::GetGlobalContext()->GetCachePath().ToWString();
      std::error_code error;
      if (!fs::equivalent(web, state_->profile / "Default", error)) {
        LOG(ERROR) << "Web profile is not Default: " << web.u8string().size() << " chars";
        MessageBoxW(nullptr, L"Sol could not open its website profile safely and will close.", L"Sol", MB_OK | MB_ICONERROR);
        state_->exit_code = 18; CefQuitMessageLoop(); return;
      }
    }
    red::EnsureWidevine(state_);
    // Before any page exists: Chrome must not restore its own session into Sol
    // (app/chrome_session_restore.h). BrowsingProfiles::Stop sets it back on exit.
    if (state_->workspace_mode && !state_->private_window) {
      auto details = CefDictionaryValue::Create();
      details->SetBool("suppressed", red::SuppressChromeSessionRestore(CefRequestContext::GetGlobalContext()));
      state_->Record("chrome_session_restore", details);
    }
    if (state_->probe && CefCommandLine::GetGlobalCommandLine()->HasSwitch("probe-window-transfer")) {
      red::StartWindowTransfer(state_, url_);
      return;
    }
    if (state_->workspace_mode) {
      state_->workspace = std::make_shared<red::WorkspaceController>(state_);
      // After an update, the new version's release notes open once. Queued before OS launch
      // links, so a link the person clicked still ends up as the selected tab.
      if (!state_->probe && !state_->private_window && !state_->standalone_window)
        if (auto notes = red::ReleaseNotesAfterUpdate(state_->profile / "BrowserData", RED_APP_VERSION, state_->fresh_profile))
          state_->workspace->QueueExternalUrls({*notes});
      {
        // Links from other apps at launch: website links open in Little Sol once this window is ready.
        // That follows Settings > Links, so the session and its settings come first.
        state_->workspace->PrepareSession();
        // A new profile starts with every integration off; each one is turned on in Settings (the
        // user's choice, 2026-11-13). A missing entry means on, so existing profiles keep theirs.
        if (state_->fresh_profile && state_->session && state_->session->preferences && state_->session->preferences->error().empty()) {
          auto next = state_->session->preferences->Get();
          for (const auto& provider : red::kIntegrationSettings)
            if (provider.available && provider.listed) next.integrations.try_emplace(std::string(provider.id), false);
          state_->session->preferences->Save(std::move(next), [weak = std::weak_ptr<State>(state_)](const std::string& error) {
            if (const auto state = weak.lock(); state && !error.empty()) LOG(WARNING) << "Integrations default: " << error;
          });
        }
        auto urls = state_->external_urls;
        const bool route = state_->session && !state_->private_window && !state_->standalone_window;
        auto little = route ? TakeLittleSolLaunchUrls(*state_->session, urls) : std::vector<std::string>{};
        state_->workspace->QueueExternalUrls(urls, route);
        state_->workspace->QueueLittleSolLinks(little);
        // sol-tray.exe kept the icon and Ctrl+Alt+N while Sol was closed; this Sol takes them back.
        const HWND tray = state_->probe ? nullptr : ::FindWindowW(L"SolTrayHelper", nullptr);
        // sol-tray.exe's own command bar (Ctrl+Alt+N while Sol was closed): what was entered there.
        const auto command = CefCommandLine::GetGlobalCommandLine();
        const bool from_bar = !state_->probe && command->HasSwitch("little-sol-url");
        if (from_bar && !state_->private_window && !state_->standalone_window) {
          const std::string entered = command->GetSwitchValue("little-sol-url").ToString();
          if (red::HasWebScheme(entered) && entered.size() <= 8192) { little.push_back(entered); state_->workspace->QueueLittleSolLinks({entered}); }
        }
        if (urls.empty() && (tray || from_bar) && !little.empty() && !state_->private_window && !state_->standalone_window && !state_->fresh_profile)
          state_->background_start = State::BackgroundStart::Links;
        // From the notification area its bar stays up until the Little Sol shows (FinishBackgroundStart).
        if (tray && state_->background_start == State::BackgroundStart::None) red::CloseTrayHelper();
      }
      state_->workspace->Start();
      if (!state_->probe) StartBackground(state_);
      state_->extension_install_watch = red::WatchExtensionInstalls(state_, CefRequestContext::GetGlobalContext());
      state_->downloads = std::make_shared<red::DownloadManager>(state_,
          state_->downloads_directory.empty() ? red::DownloadManager::DefaultDirectory() : state_->downloads_directory);
      // Browsing history and finished downloads survive restarts. Earlier
      // sessions' downloads stay on the downloads page; the popover starts empty.
      state_->favicons = std::make_shared<red::FaviconCache>();
      state_->history = std::make_shared<red::HistoryService>(state_);
      state_->history->Start(state_->profile / "BrowserData" / "history.sqlite3",
          [weak = std::weak_ptr<State>(state_)](std::vector<red::DownloadRecord> records) {
            auto state = weak.lock(); if (!state || !state->probe) return;
            auto data = CefDictionaryValue::Create(); auto names = CefListValue::Create();
            for (const auto& record : records) names->SetString(names->GetSize(), record.name);
            data->SetList("names", names); state->Record("downloads_saved_at_start", data);
          });
      state_->history->LoadFavicons([weak = std::weak_ptr<State>(state_), favicons=state_->favicons](std::vector<std::pair<std::string, std::string>> icons) {
        auto state = weak.lock(); if (!state) return;
        for (const auto& [host, png] : icons) favicons->Seed(host, png);
        if (state->workspace) state->workspace->Refresh();
      });
      // Chrome's own download bubble ("Don't show when downloads finish") has
      // no place in this host; our popover replaces it. Public preference API.
      auto content = CefRequestContext::GetGlobalContext();
      auto off = CefValue::Create(); off->SetBool(false); CefString error;
      const bool bubble_off = content->HasPreference("download_bubble.partial_view_enabled") &&
          content->CanSetPreference("download_bubble.partial_view_enabled") &&
          content->SetPreference("download_bubble.partial_view_enabled", off, error);
      auto details = CefDictionaryValue::Create(); details->SetBool("disabled", bubble_off);
      if (!bubble_off) details->SetString("error", error.ToString().substr(0, 200));
      state_->Record("chrome_download_bubble", details);
    }
    if (state_->workspace_mode) {
      state_->session->profiles = std::make_shared<red::BrowsingProfiles>();
      state_->session->profiles->AdoptDefault(state_);
      red::SelectBrowsingProfile(state_, "default");
    }
    if (!red::PrepareShellProfile(state_->profile)) {
      LOG(ERROR) << "Could not prepare the protected Shell profile";
      MessageBoxW(nullptr, L"Sol could not prepare its interface profile. Close any other Sol windows and try again. "
                  L"See cef.log in Sol's user data folder for details.", L"Sol", MB_OK | MB_ICONERROR);
      state_->exit_code = 18;
      CefQuitMessageLoop();
      return;
    }
    // A separate regular profile also avoids sharing the theme service between
    // an off-the-record profile and its parent in the same Chrome window.
    CefRequestContextSettings ui_settings;
    CefString(&ui_settings.cache_path) = (state_->profile / "Shell").wstring();
    ui_context_ = CefRequestContext::CreateContext(ui_settings, new UiContextReady(state_, directory_, url_));
  }
  void ReleaseContext() { ui_context_ = nullptr; }
  bool OnAlreadyRunningAppRelaunch(CefRefPtr<CefCommandLine> command, const CefString&) override {
    if (state_->shell_profile_failed) return true;
    if (command->HasSwitch("probe-spotify-action")) {
      if (state_->spotify_probe_slot.empty() ||
          command->GetSwitchValue("probe-spotify-slot").ToString() != state_->spotify_probe_slot ||
          !state_->workspace || !state_->content || !red::BrowserIsForeground(state_->content)) return true;
      const auto frame = state_->content->GetMainFrame();
      if (!frame || frame->GetURL().ToString() != state_->spotify_probe_slot) return true;
      const auto action = command->GetSwitchValue("probe-spotify-action").ToString();
      if (action == "next" || action == "previous") {
        red::ExecuteShortcut(state_, action == "next" ? red::Shortcut::RecentTab : red::Shortcut::RecentTabBack);
      } else if (action == "close") {
        red::ExecuteShortcut(state_, red::Shortcut::CloseTab);
      }
      return true;
    }
    // `sol.exe --memory-report=<file>` while Sol runs: describe its browsers, open nothing.
    if (command->HasSwitch("memory-report")) {
      const fs::path report = command->GetSwitchValue("memory-report").ToWString();
      state_->Record(red::WriteMemoryReport(state_, report) ? "memory_report_written" : "memory_report_refused");
      return true;
    }
    // CEF's profile singleton forwards OS launches to our existing workspace.
    if (!state_->workspace_mode) return false;
    auto urls = red::ExternalLaunchUrls(command);
    // Started again without a link (Start menu, taskbar): show Sol, also from the background.
    // sol-tray.exe's command bar reached a Sol that was already starting.
    if (command->HasSwitch("little-sol-url") && state_->session && state_->session->new_little_window) {
      const std::string entered = command->GetSwitchValue("little-sol-url").ToString();
      if (red::HasWebScheme(entered) && entered.size() <= 8192) {
        if (const auto source = FindWindow(state_, CanSourceWindows)) state_->session->new_little_window(source, entered);
        else state_->workspace->QueueLittleSolLinks({entered});
        red::CloseTrayHelper();
      }
      state_->Record("external_launch_received"); return true;
    }
    if (urls.empty()) { OpenSol(state_); state_->Record("external_launch_received"); return true; }
    // Resolve OS launches using Settings > Links, including while Sol is in the background.
    if (state_->session) {
      auto little = TakeLittleSolLaunchUrls(*state_->session, urls);
      if (!little.empty()) {
        // A live window opens them once it is ready; with none (Sol in the background), right away.
        if (const auto source = FindWindow(state_, CanSourceWindows)) source->workspace->QueueLittleSolLinks(little);
        else for (const auto& url : little)
          if (!state_->session->new_little_window || !state_->session->new_little_window(state_, url)) urls.push_back(url);
        state_->Record("external_launch_little_sol");
      }
    }
    if (urls.empty()) return true;
    auto target = FindWindow(state_, TakesTabs);
    if (!target && state_->session && state_->session->new_window && state_->session->new_window(WindowSource(state_), ""))
      target = FindWindow(state_, TakesTabs);
    if (!target) target = state_;
    if (target->workspace && !target->workspace->WindowClosing()) {
      target->workspace->QueueExternalUrls(urls, true);
      BringForward(target);
      state_->Record("external_launch_received");
    }
    return true;
  }
  void OnWebKitInitialized() override {
    renderer_router_ = CefMessageRouterRendererSide::Create(CefMessageRouterConfig());
  }
  void OnBrowserCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> extra) override {
    trusted_[browser->GetIdentifier()] = extra && extra->GetBool("trusted_ui");
  }
  void OnBrowserDestroyed(CefRefPtr<CefBrowser> browser) override { trusted_.erase(browser->GetIdentifier()); }
  void OnContextCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      CefRefPtr<CefV8Context> context) override {
    if (trusted_[browser->GetIdentifier()] && frame->IsMain() &&
        (frame->GetURL().ToString() == red::kUiUrl ||
         frame->GetURL().ToString() == red::kPanelUrl || frame->GetURL().ToString() == red::kPeekUrl || frame->GetURL().ToString() == red::kSettingsUrl || frame->GetURL().ToString() == red::kWelcomeUrl || frame->GetURL().ToString() == red::kBoostUrl || frame->GetURL().ToString() == red::kUpdateUrl || frame->GetURL().ToString() == red::kCaptureUrl || frame->GetURL().ToString() == red::kDevToolsWindowUrl ||
         red::IsInternalPageUrl(frame->GetURL().ToString())))
      renderer_router_->OnContextCreated(browser, frame, context);
    // Website frames only (the function checks http/https); never trusted UI.
    // With Red's engine patch 04 Chromium reports the real audible state
    // (OnAudibleStateChange), so the renderer heuristic is not installed.
#if !CEF_API_ADDED(CEF_EXPERIMENTAL)
    if (!trusted_[browser->GetIdentifier()]) red::InstallAudibleDetector(frame, context);
#endif
    if (state_->probe && frame->IsMain()) {
      auto message = CefProcessMessage::Create("red.probe.token");
      message->GetArgumentList()->SetDictionary(0, TokenEvidence());
      frame->SendProcessMessage(PID_BROWSER, message);
    }
  }
  void OnContextReleased(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      CefRefPtr<CefV8Context> context) override {
    renderer_router_->OnContextReleased(browser, frame, context);
    red::ReleaseAudibleDetector(frame);
  }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      CefProcessId source, CefRefPtr<CefProcessMessage> message) override {
    return renderer_router_->OnProcessMessageReceived(browser, frame, source, message);
  }
 private:
  std::shared_ptr<State> state_;
  fs::path directory_;
  std::string url_;
  std::string accept_languages_;
  std::map<int, bool> trusted_;
  CefRefPtr<CefMessageRouterRendererSide> renderer_router_;
  CefRefPtr<CefRequestContext> ui_context_;
  IMPLEMENT_REFCOUNTING(App);
};

}  // namespace

CefRefPtr<CefApp> CreateSolApp(std::shared_ptr<State> state, std::filesystem::path directory, std::string url,
                             std::string accept_languages) {
  return new App(std::move(state), std::move(directory), std::move(url), std::move(accept_languages));
}

void ReleaseSolAppContext(CefApp& app) {
  static_cast<App&>(app).ReleaseContext();
}
}  // namespace red::main_detail
