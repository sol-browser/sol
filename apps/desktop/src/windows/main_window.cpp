#include "windows/main_window.h"

#include <windows.h>
#include <algorithm>
#include <ios>
#include <optional>
#include <utility>
#include <vector>

#include "app/background_start.h"
#include "app/browser_client.h"
#include "app/browsing_profiles.h"
#include "app/content_blocker_settings.h"
#include "app/session.h"
#include "app/state.h"
#include "app/theme.h"
#include "downloads/download_manager.h"
#include "experiments/input_probe.h"
#include "experiments/shell_capture.h"
#include "experiments/tab_probe.h"
#include "experiments/toolbar_probe.h"
#include "extensions/extension_catalog.h"
#include "history/favicon_cache.h"
#include "import/browser_import.h"
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/cef_request_context_handler.h"
#include "include/cef_task.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_closure_task.h"
#include "integrations/protected_media_host.h"
#include "navigation/shortcuts.h"
#include "trust_policy.h"
#include "windows/branding.h"
#include "windows/command_bar.h"
#include "windows/devtools.h"
#include "windows/embedded_content.h"
#include "windows/extension_popup.h"
#include "windows/focus.h"
#include "windows/panel_popup.h"
#include "windows/sidebar_menu.h"
#include "windows/sidebar_peek.h"
#include "windows/top_bar_reveal.h"
#include "windows/welcome_window.h"
#include "windows/window_close.h"
#include "windows/window_corners.h"
#include "windows/window_placement.h"
#include "windows/workspace_layout.h"
#include "workspace/controller.h"

namespace red::main_detail {
namespace fs = std::filesystem;

void RestoreContentStack(const std::shared_ptr<State>& state) {
  if (!state->workspace_mode && !state->embedded_tabs_probe) return;
  if (state->embedded) state->embedded->QueueRaise();
}

// A workspace window's system backdrop (Settings, or a probe's override). Translucency is decided
// here, before the window exists; Mica and Acrylic then switch live (docs/acrylic.md).
void ChooseBackdrop(const std::shared_ptr<State>& state) {
#if defined(RED_CEF_TRANSLUCENT)
  state->backdrop = !state->backdrop_switch.empty() ? state->backdrop_switch :
      state->session && state->session->preferences ? state->session->preferences->Get().backdrop : "none";
  state->translucent = state->workspace_mode && state->backdrop != "none" && red::SystemBackdropSupported();
#endif
}

namespace {
class ContentBoundsDelegate final : public CefPanelDelegate {
 public:
  explicit ContentBoundsDelegate(std::weak_ptr<State> state) : state_(std::move(state)) {}
  void OnLayoutChanged(CefRefPtr<CefView>, const CefRect& bounds) override {
    if (auto state = state_.lock(); state && state->embedded) state->embedded->Resize(bounds);
  }
 private:
  std::weak_ptr<State> state_;
  IMPLEMENT_REFCOUNTING(ContentBoundsDelegate);
};

class WindowDelegate final : public CefWindowDelegate {
 public:
  WindowDelegate(std::shared_ptr<State> state, CefRefPtr<CefBrowserView> shell,
                 CefRefPtr<CefBrowserView> content) : state_(state), shell_(shell), content_(content) {
    // Ordinary workspace sessions remember the window; probes keep fixed sizes.
    if (state_->workspace_mode && !state_->probe && (!state_->secondary_window || state_->remember_placement)) {
      placement_file_ = state_->profile / "BrowserData" / "window.json";
      placement_ = red::LoadWindowPlacement(placement_file_);
      // Kept if the window closes before it is ever shown (a start from the notification area).
      last_maximized_ = placement_ && placement_->maximized;
    }
  }
  CefRect GetInitialBounds(CefRefPtr<CefWindow>) override {
    if (!state_->initial_window_bounds.IsEmpty()) return state_->initial_window_bounds;
    // Test runs only: RED_PROBE_DISPLAY=secondary opens the window on a
    // non-primary monitor, out of the way of whoever uses the main one.
    if (state_->probe) {
      wchar_t display[16] = {};
      if (GetEnvironmentVariableW(L"RED_PROBE_DISPLAY", display, 16) && std::wstring(display) == L"secondary") {
        std::vector<CefRefPtr<CefDisplay>> displays; CefDisplay::GetAllDisplays(displays);
        const auto primary = CefDisplay::GetPrimaryDisplay();
        for (const auto& candidate : displays) if (candidate->GetID() != primary->GetID()) {
          const auto area = candidate->GetWorkArea();
          return CefRect(area.x + 40, area.y + 40, std::min(1280, area.width - 80), std::min(860, area.height - 80));
        }
      }
    }
    const auto centered = [this] {
      if (!state_->workspace_mode || state_->probe) return CefRect();
      POINT cursor{};
      const auto display = GetCursorPos(&cursor) ? CefDisplay::GetDisplayNearestPoint(CefPoint(cursor.x, cursor.y), true) : CefDisplay::GetPrimaryDisplay();
      if (!display) return CefRect();
      last_normal_ = red::CenteredWindowBounds(display->GetWorkArea(), CefSize(1200, 820));
      return last_normal_;
    };
    if (!placement_) return centered();
    // Only if a connected display still shows a usable part of it.
    const auto display = CefDisplay::GetDisplayMatchingBounds(placement_->bounds, false);
    const auto area = display ? display->GetWorkArea() : CefRect();
    const int visible_w = std::min(placement_->bounds.x + placement_->bounds.width, area.x + area.width) - std::max(placement_->bounds.x, area.x);
    const int visible_h = std::min(placement_->bounds.y + placement_->bounds.height, area.y + area.height) - std::max(placement_->bounds.y, area.y);
    if (visible_w < 200 || visible_h < 120) { placement_.reset(); return centered(); }
    last_normal_ = placement_->bounds;
    return placement_->bounds;
  }
  cef_show_state_t GetInitialShowState(CefRefPtr<CefWindow>) override {
    return placement_ && placement_->maximized ? CEF_SHOW_STATE_MAXIMIZED : CEF_SHOW_STATE_NORMAL;
  }
  // The workspace draws its own window controls and drag areas (Arc-style).
  bool IsFrameless(CefRefPtr<CefWindow>) override { return state_->workspace_mode; }
#if defined(RED_CEF_TRANSLUCENT)
  // Acrylic: the window composites with alpha so the system backdrop shows behind the UI.
  bool IsTranslucent(CefRefPtr<CefWindow>) override { return state_->translucent; }
#endif
  // CEF resets view backgrounds to the native theme's (dark: #1F1F1F) on theme
  // changes, which would cover the system backdrop: keep the window's own.
  void OnThemeChanged(CefRefPtr<CefView> view) override {
    if (state_->translucent) view->SetBackgroundColor(red::WorkspaceController::WindowBackground(state_));
  }
  cef_runtime_style_t GetWindowRuntimeStyle() override {
    return state_->native_tabs_reference || state_->embedded_tabs_probe || state_->workspace_mode ? CEF_RUNTIME_STYLE_ALLOY : CEF_RUNTIME_STYLE_CHROME;
  }
  CefSize GetPreferredSize(CefRefPtr<CefView>) override {
    return state_->native_tabs_reference ? CefSize(1200, 160) : CefSize(1200, 820);
  }
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    state_->window = window;
    background_root_ = window->GetWindowHandle();
    window->SetTitle("Sol Browser — architecture probe");
    if (state_->workspace_mode) {
      state_->window_close = std::make_shared<red::WindowClose>(state_);
      state_->command_bar = std::make_shared<red::CommandBar>(state_);
      state_->panel_popup = std::make_shared<red::PanelPopup>(state_);
      state_->extension_popup = std::make_shared<red::ExtensionPopup>(state_);
      if (!state_->little_window) state_->sidebar_peek = std::make_shared<red::SidebarPeek>(state_);
      // Address bar placement is known before the first layout (no top bar flashing in).
      state_->sidebar_address = red::WorkspaceController::WantsSidebarAddress(state_);
      if (!state_->little_window) {
        state_->top_reveal_bar = std::make_shared<red::TopBarReveal>(state_);
        state_->top_reveal_bar->SetEnabled(state_->sidebar_address);
      }
      if (!state_->extensions) state_->extensions = std::make_shared<red::ExtensionCatalog>(state_->profile / "Default");
      state_->sidebar_menu = std::make_shared<red::SidebarMenu>(state_);
      window->SetTitle(state_->little_window ? "Little Sol" : "Sol");
      const auto icon = red::RedWindowIcon();
      window->SetWindowIcon(icon); window->SetWindowAppIcon(icon);
      // Start in the last theme (window, caption, page corners and covers) so
      // nothing flashes light before the workspace database has loaded.
      if (auto cached = red::ReadThemeCache(state_->profile / "BrowserData" / "theme-cache"); cached && state_->workspace_mode && !state_->secondary_window) state_->theme = *cached;
      red::WorkspaceController::ApplyTheme(state_);
      // Frameless windows keep Windows 11 rounded corners; ignored on Windows 10.
      red::ApplyWindowCorners(window);
      std::weak_ptr<State> weak = state_;
      state_->embedded = std::make_shared<red::EmbeddedContent>(weak, [weak](const std::string& id, bool history) -> CefRefPtr<CefClient> {
        auto state = weak.lock(); return state ? CreateBrowserClient(state, false, id, false, {-1, -1}, false, history) : nullptr;
      });
      window->SetToFillLayout(); window->AddChildView(shell_);
      // A first run from an OS link opens the requested page immediately.
      if (state_->fresh_profile && state_->external_urls.empty() && !state_->secondary_window &&
          !state_->private_window && !state_->standalone_window) red::ShowWelcome(state_);
      // A launcher shows once its command bar opens a page; a start from the notification area
      // shows only its Little Sol (FinishBackgroundStart).
      else if (state_->background_start != State::BackgroundStart::None) FinishBackgroundStart(state_, 200);
      else if (state_->watch_probe) {
        // Behind the user's windows and never active: this experiment runs while they work.
        SetWindowPos(window->GetWindowHandle(), HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
      }
      else if (!state_->little_launcher) {
        window->Show();
        // A private window opens over the window it was asked from (it starts its own
        // background work, e.g. the ad blocker, which must not leave it behind).
        if (state_->private_window) window->Activate();
      }
      red::RefreshShortcuts(state_);
      ResizeWorkspace(window);
      state_->workspace->AttachContent();
      // An existing profile's workspace often loads before this window exists;
      // its preload then found no floating sidebar, which was created on the
      // first edge hover instead (~250 ms of the first opening).
      if (state_->sidebar_peek && state_->workspace->ready()) state_->sidebar_peek->Preload();
      state_->Record("window_shown");
      // The Spotify controller owns shutdown and may wait for a full track.
      const bool proxy_auth_probe = state_->probe && CefCommandLine::GetGlobalCommandLine()->HasSwitch("probe-proxy-auth");
      // The full sidebar probe finishes both Library glides after the other checks.
      int sidebar_probe_timeout = 37000;
      if (state_->sidebar_peek_probe) {
        const auto mode = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-sidebar-peek").ToString();
        if (mode.empty() || mode == "child" || mode == "owned") sidebar_probe_timeout = 73000;
      }
      if (state_->probe && !state_->input_probe && state_->lifecycle_mode != "hold" && state_->spotify_probe_slot.empty()) CefPostDelayedTask(TID_UI, base::BindOnce(&WindowDelegate::FinishProbe, CefRefPtr<WindowDelegate>(this)), state_->reader_probe ? (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-reader") == "toggle" ? 50000 : 240000) : state_->sidebar_perf_probe ? 150000 : state_->easel_probe ? 75000 : state_->watch_probe ? 5000 : !state_->easel_board_probe.empty() ? (state_->easel_board_probe == "card" || state_->easel_board_probe == "live" ? 60000 : state_->easel_board_probe == "site" ? 100000 : 20000) : state_->video_frames_probe || state_->tab_volume_probe ? 60000 : state_->pip_probe && state_->initial_url.find("://music.youtube.com/") != std::string::npos ? 120000 : state_->sidebar_peek_probe ? sidebar_probe_timeout : proxy_auth_probe ? 37000 : state_->split_probe ? 105000 : state_->downloads_probe ? 60000 : state_->google_integrations_probe || state_->live_folders_probe || state_->organization_probe || state_->browsing_probe || state_->lifecycle_probe || state_->downloads_probe || state_->fullscreen_probe || state_->site_probe || !state_->history_probe.empty() || state_->tab_actions_probe || state_->audible_probe || state_->web_audio_probe || state_->downloads_page_probe || state_->extension_popup_probe || !state_->protocols_probe.empty() || state_->close_motion_probe || state_->sidebar_perf_probe || state_->pip_probe || state_->split_probe || state_->capture_mute_probe || state_->theme_probe || state_->spaces_probe || !state_->ua_brand_probe.empty() || state_->boost_probe || state_->menu_probe || state_->private_probe || state_->little_probe || state_->pin_probe || !state_->import_probe.empty() || state_->link_headers_tabmenu || state_->link_headers_inspect || state_->link_headers_transfer || state_->link_headers_cycles || (state_->link_headers_probe && state_->initial_url.ends_with("/set?peek-tab")) || state_->passwords_probe || state_->link_headers_discard || state_->link_headers_unload ? 30000 : 15000);
      if (state_->input_probe) red::ObserveNativeInput(state_);
      if (!state_->import_probe.empty()) CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
        if (auto s = weak.lock()) red::RunImportProbe(s);
      }, std::weak_ptr<State>(state_)), 4000);
      if (state_->workspace_probe) CefPostDelayedTask(TID_UI, base::BindOnce(&WindowDelegate::CapturePreview, CefRefPtr<WindowDelegate>(this)), state_->organization_probe ? 25000 : 11000);
      return;
    }
    CefBoxLayoutSettings settings;
    settings.horizontal = false;
    auto layout = window->SetToBoxLayout(settings);
    if (state_->embedded_tabs_probe) {
      std::weak_ptr<State> weak = state_;
      state_->embedded = std::make_shared<red::EmbeddedContent>(weak, [weak](const std::string&, bool) -> CefRefPtr<CefClient> {
        auto state = weak.lock();
        return state ? CreateBrowserClient(state, false) : nullptr;
      });
      content_panel_ = CefPanel::CreatePanel(new ContentBoundsDelegate(state_));
      window->AddChildView(content_panel_);
      layout->SetFlexForView(content_panel_, 1);
    }
    // The first associated profile initializes the Chrome widget's theme.
    // Attach Chrome content before Alloy shell, then order shell above content.
    if (content_) window->AddChildView(content_);
    window->AddChildViewAt(shell_, 0);
    if (content_) layout->SetFlexForView(content_, 1);
    window->Show();
    if (state_->embedded) {
      window->Layout();
      state_->embedded->Resize(content_panel_->GetBounds());
      if (!state_->embedded->Create(state_->initial_url)) state_->exit_code = 2;
    }
    if (content_) content_->RequestFocus();
    state_->Record("window_shown");
    if (state_->toolbar_probe) {
      const auto& url = state_->initial_url;
      state_->toolbar_probe->Start(window, content_, url + (url.find('?') == std::string::npos ? "?second" : "&second"));
      return;  // The experiment closes the window itself.
    }
    if (state_->probe) {
      CefPostDelayedTask(TID_UI, base::BindOnce(&WindowDelegate::FinishProbe, CefRefPtr<WindowDelegate>(this)), 15000);
    }
  }
  void FinishProbe() {
    if (!state_->window) return;
    state_->tab_volume_page = nullptr;  // No browser reference may outlive CefShutdown.
    // Interactive palette probes may wait for the external test driver to focus
    // their isolated window. Keep the normal foreground checks intact.
    if(state_->palette_probe&&!state_->palette_checks&&state_->theme_phase<5){
      ++state_->theme_phase;CefPostDelayedTask(TID_UI,base::BindOnce(&WindowDelegate::FinishProbe,CefRefPtr<WindowDelegate>(this)),15000);return;
    }
    // The watch experiment ends when its pages are read; the runner bounds the whole time.
    if (state_->watch_probe && !state_->watch_done) {
      CefPostDelayedTask(TID_UI, base::BindOnce(&WindowDelegate::FinishProbe, CefRefPtr<WindowDelegate>(this)), 1000); return;
    }
    const auto shell = shell_->GetBounds();
    const auto content = state_->workspace_mode ? WorkspaceBounds(state_->window) :
        content_ ? content_->GetBounds() : content_panel_ ? content_panel_->GetBounds() : CefRect();
    auto details = CefDictionaryValue::Create();
    details->SetInt("shell_height", shell.height);
    details->SetInt("content_height", content.height);
    details->SetInt("content_y", content.y);
    details->SetInt("shell_style", shell_->GetRuntimeStyle());
    details->SetInt("content_style", content_ ? content_->GetRuntimeStyle() :
        state_->content ? state_->content->GetHost()->GetRuntimeStyle() : CEF_RUNTIME_STYLE_DEFAULT);
    details->SetBool("native_reference_separate_shell", state_->native_tabs_reference);
    details->SetBool("embedded_child_windows", state_->embedded_tabs_probe);
    const bool input_area_ok = !state_->embedded ||
        (state_->embedded->ActiveOwnsInputArea() && state_->embedded->ActiveMatchesBounds());
    details->SetBool("native_input_area", input_area_ok);
    state_->layout_ok = state_->workspace_mode ? state_->embedded->AllContained() && state_->embedded->VisiblePagesMatchPresentation() && content.x == red::WorkspaceRailWidth(state_->window->GetClientAreaBoundsInScreen().width, state_->sidebar_visible, state_->sidebar_width, state_->VisibleLibrarySection(), state_->library_spaces) + red::kContentInset && content.y == state_->PageTop() && content.width > 0 :
        state_->embedded ? state_->embedded->AllContained() &&
        shell.height > 0 && content.height > 0 && content.y >= shell.y + shell.height :
        state_->native_tabs_reference ? shell.height > 0 && state_->content &&
        state_->content->GetHost()->GetRuntimeStyle() == CEF_RUNTIME_STYLE_CHROME :
        shell.height > 0 && content.height > 0 &&
        content.y >= shell.y + shell.height &&
        shell_->GetRuntimeStyle() == CEF_RUNTIME_STYLE_ALLOY &&
        content_->GetRuntimeStyle() == CEF_RUNTIME_STYLE_CHROME;
    state_->Record("layout", details);
    const bool corners_ok = !state_->workspace_mode || red::WindowCornersMatch(state_->window);
    auto corner_details = CefDictionaryValue::Create(); corner_details->SetBool("pass", corners_ok);
    corner_details->SetString("method", "system_dwm"); state_->Record("window_corners", corner_details);
    const bool pass = corners_ok && input_area_ok && state_->layout_ok && state_->shell_ready && state_->content_loaded &&
        state_->content_bridge_absent && state_->shell_sandbox && state_->content_sandbox && state_->ipc_rejections &&
        (!state_->tabs || state_->tabs->passed()) &&
        (!state_->workspace_probe || state_->workspace_checks) &&
        (!state_->organization_probe || state_->organization_checks) &&
        (!state_->browsing_probe || state_->browsing_checks) &&
        (!state_->lifecycle_probe || state_->lifecycle_checks) &&
        (!state_->downloads_probe || state_->downloads_checks) &&
        (!state_->fullscreen_probe || state_->fullscreen_checks) &&
        (state_->permissions_probe.empty() || state_->permissions_observed) &&
        (!state_->site_probe || state_->site_checks) &&
        (state_->history_probe.empty() || state_->history_checks) &&
        (!state_->tab_actions_probe || state_->tab_actions_checks) &&
        (!state_->audible_probe || state_->audible_checks) &&
        (!state_->video_frames_probe || state_->video_frames_done) &&
        (!state_->web_audio_probe || state_->web_audio_checks) &&
        (!state_->tab_volume_probe || state_->tab_volume_done) &&
        (!state_->downloads_page_probe || state_->downloads_page_checks) &&
        (!state_->extension_popup_probe || state_->extension_popup_done) &&
        (state_->protocols_probe.empty() || state_->protocols_done) &&
        (!state_->close_motion_probe || state_->close_motion_done) &&
        (!state_->sidebar_peek_probe || state_->sidebar_peek_done) &&
        (!state_->google_integrations_probe || state_->google_integrations_checks) &&
        (!state_->sidebar_perf_probe || state_->sidebar_perf_done) &&
        (!state_->pip_probe || state_->pip_done) &&
        (!state_->split_probe || state_->split_done) &&
        (!state_->capture_mute_probe || state_->capture_mute_done) &&
        (!state_->theme_probe || state_->theme_done) &&
        (!state_->theme_preview_probe || state_->theme_preview_checks) &&
        (!state_->palette_probe || state_->palette_checks) &&
        (!state_->spaces_probe || state_->spaces_done) &&
        (state_->ua_brand_probe.empty() || state_->ua_brand_done) &&
        (!state_->boost_probe || state_->boost_done) && (!state_->reader_probe || state_->reader_done) && (!state_->easel_probe || state_->easel_done) && (!state_->watch_probe || state_->watch_done) && (state_->easel_board_probe.empty() || state_->easel_board_done) && (!state_->menu_probe || state_->menu_done) &&
        (!state_->private_probe || state_->private_done) && (!state_->little_probe || state_->little_done) &&
        (!state_->pin_probe || state_->pin_done) &&
        (!state_->link_headers_probe || state_->link_headers_done) &&
        (state_->import_probe.empty() || state_->import_done) &&
        (!state_->probe_navigation || (state_->navigation_command && state_->content_loads >= 2));
    if (!pass) state_->exit_code = 2;
    auto result = CefDictionaryValue::Create();
    result->SetBool("pass", pass);
    result->SetBool("shell_ready", state_->shell_ready);
    result->SetBool("content_loaded", state_->content_loaded);
    result->SetBool("content_bridge_absent", state_->content_bridge_absent);
    result->SetBool("shell_sandbox", state_->shell_sandbox);
    result->SetBool("content_sandbox", state_->content_sandbox);
    result->SetBool("layout_ok", state_->layout_ok);
    result->SetBool("ipc_rejections", state_->ipc_rejections);
    result->SetBool("native_tabs_reference", state_->native_tabs_reference);
    result->SetBool("embedded_tabs_probe", state_->embedded_tabs_probe);
    if (state_->workspace_probe) result->SetBool("workspace", state_->workspace_checks);
    if (state_->organization_probe) result->SetBool("organization", state_->organization_checks);
    if (state_->tabs) {
      state_->tabs->Summarize();
      result->SetBool("tabs", state_->tabs->passed());
    }
    if (state_->probe_navigation) result->SetBool("react_form_navigation",
        state_->navigation_command && state_->content_loads >= 2);
    state_->Record("probe_result", result);
    state_->window->Close();
  }
  void CapturePreview() {
    if (shell_ && shell_->GetBrowser()) capture_ = red::CaptureShell(shell_->GetBrowser(), state_->evidence_directory / "shell.png");
  }
  bool CanClose(CefRefPtr<CefWindow>) override {
    if (state_->embedded) state_->embedded->ClearToolbarHint();
    if (state_->window_close) return state_->window_close->CanClose();
    bool ready = true;
    // Check each browser even if one isn't ready; never force-close renderers.
    std::vector<CefRefPtr<CefBrowser>> browsers;
    for (const auto& [id, browser] : state_->browsers) browsers.push_back(browser);
    for (const auto& browser : browsers)
      if (!browser->GetHost()->TryCloseBrowser()) ready = false;
    return ready;
  }
  CefSize GetMinimumSize(CefRefPtr<CefView>) override { return state_->little_window ? CefSize(390, 290) : CefSize(700, 420); }
  void OnWindowBoundsChanged(CefRefPtr<CefWindow> window, const CefRect&) override {
    if (state_->embedded) state_->embedded->ClearToolbarHint();
    // Minimized, the client area is empty: laying out would shrink the pages
    // (to 14x14), and restoring would make them repaint from scratch, showing
    // a gray flash (e.g. a playing video). Keep everything as it is.
    if (window->IsMinimized()) {
      // Background title/media updates may publish a sidebar width clamped to
      // the empty minimized client. Restore must republish real geometry even
      // when its dimensions match the last visible window exactly.
      client_geometry_.reset();
      return;
    }
    LARGE_INTEGER started{};
    const bool trace = state_->tab_trace.is_open();
    if (trace) QueryPerformanceCounter(&started);
    const auto previous = client_geometry_;
    const bool changed = UpdateClientGeometry(window);
    RememberPlacement(window);
    // Owned popups use screen coordinates; native child pages move with their
    // parent. Moving the root must not resize pages or publish a workspace.
    if (state_->command_bar && state_->command_bar->is_open()) state_->command_bar->Reposition();
    if (state_->panel_popup && state_->panel_popup->is_open()) state_->panel_popup->Reposition();
    LARGE_INTEGER notify_started{}, notify_ended{};
    const bool notify_page = state_->embedded && PageScreenBoundsChanged(window, changed);
    if (notify_page) {
      if (trace) QueryPerformanceCounter(&notify_started);
      state_->embedded->NotifyWindowMoved();
      if (trace) QueryPerformanceCounter(&notify_ended);
    }
    int layouts = 0;
    if (changed) {
      if (state_->workspace_mode) red::ApplyWindowCorners(window);
      // Chromium sets its maximize region after this notification; take it off
      // again once that message is handled (window_corners.h).
      if (state_->workspace_mode && state_->translucent)
        CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<CefWindow> w) { if (w->IsValid()) red::ApplyWindowCorners(w); }, window));
      if (state_->workspace_mode && state_->embedded) {
        const bool size_only = previous && client_geometry_ && previous->SamePresentation(*client_geometry_);
        state_->workspace->ResizeWindow(size_only);
        layouts = 1;
      }
      RestoreContentStack(state_);
    }
    TraceGeometry(started, notify_ended.QuadPart - notify_started.QuadPart, changed, notify_page, layouts);
  }
  void OnWindowActivationChanged(CefRefPtr<CefWindow>, bool active) override {
    if (!active && state_->embedded) state_->embedded->ClearToolbarHint();
    if (state_->probe) {
      auto details = CefDictionaryValue::Create(); details->SetBool("active", active);
      details->SetBool("private", state_->private_window); state_->Record("window_activation", details);
    }
    if (active && state_->session) state_->session->active_window = state_;
    // Live Folders ask GitHub again when the window comes to the front (reused for two minutes).
    if (active && state_->workspace) state_->workspace->RefreshLiveFolders(false);
    // Hiding the active native menu can briefly activate its owner. The pending
    // popup owns this handoff, so do not queue focus back to the page.
    if (active && state_->menu_popup && state_->menu_popup->handing_off_focus()) return;
    if (active && state_->workspace) CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
      const auto state = weak.lock();
      if (!state || !state->window || GetForegroundWindow() != state->window->GetWindowHandle() || state->workspace->WindowClosing()) return;
      CefRefPtr<CefBrowser> target;
      for (const auto& [id, browser] : state->browsers) {
        if (id != state->shell_id && red::BrowserIsForeground(browser) && red::BrowserOwnsKeyboard(state, browser)) {
          target = browser;
          if (id != state->peek_id) state->ui_editing = false;
          state->keyboard_target = id; break;
        }
      }
      if (!target) {
        const int id = state->ui_editing ? state->shell_id.load() : state->keyboard_target;
        const auto remembered = state->browsers.find(id);
        if (remembered != state->browsers.end()) target = remembered->second;
        else target = state->content;
      }
      // A protected tab's keyboard belongs to its helper, not the empty CEF mount below it.
      if (target && state->content && target->GetIdentifier() == state->content->GetIdentifier() &&
          state->workspace->ControlProtectedMedia("focus")) return;
      if (target) red::FocusBrowser(target); else red::FocusShell(state);
    }, std::weak_ptr<State>(state_)));
    RestoreContentStack(state_);
  }
  void OnWindowFullscreenTransition(CefRefPtr<CefWindow> window, bool) override {
    if (state_->embedded) state_->embedded->ClearToolbarHint();
    client_geometry_.reset();
    if (state_->workspace_mode) red::ApplyWindowCorners(window);
  }
  bool OnAccelerator(CefRefPtr<CefWindow>, int id) override {
    return red::ExecuteAccelerator(state_, id);
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow>) override {
    placement_closed_ = true;
    if (!placement_file_.empty() && !last_normal_.IsEmpty()) red::SaveWindowPlacement(placement_file_, {last_normal_, last_maximized_});
    state_->window = nullptr;
    shell_ = nullptr;
    content_ = nullptr;
    content_panel_ = nullptr;
    state_->embedded = nullptr;
    capture_ = nullptr;
    // A private window's own ad blocker page goes with it (its off-the-record context ends).
    if (state_->private_blocker) { state_->private_blocker->Stop(); state_->private_blocker = nullptr; }
    state_->Record("window_destroyed");
    red::ForgetWorkspaceBackgroundTheme(background_root_);
    if (state_->browsers.empty()) red::QuitIfLastWindow(state_);
  }
 private:
  // Screen x/y does not change child geometry. Include both CEF DIP geometry
  // and native pixels/DPI, so crossing monitors or restoring still relayouts.
  struct ClientGeometry {
    int width, height, physical_width, physical_height;
    UINT dpi;
    int64_t display;
    float scale;
    bool minimized, maximized, fullscreen;
    bool operator==(const ClientGeometry&) const = default;
    bool SamePresentation(const ClientGeometry& other) const {
      return dpi == other.dpi && display == other.display && scale == other.scale &&
          minimized == other.minimized && maximized == other.maximized && fullscreen == other.fullscreen;
    }
  };
  HWND background_root_ = nullptr;
  bool UpdateClientGeometry(CefRefPtr<CefWindow> window) {
    const auto client = window->GetClientAreaBoundsInScreen();
    const auto display = window->GetDisplay();
    RECT pixels{};
    const auto handle = window->GetWindowHandle();
    if (!GetClientRect(handle, &pixels) || !display) {
      client_geometry_.reset(); return true;
    }
    const ClientGeometry next{client.width, client.height, pixels.right - pixels.left,
        pixels.bottom - pixels.top, GetDpiForWindow(handle), display->GetID(),
        display->GetDeviceScaleFactor(), window->IsMinimized(), window->IsMaximized(), window->IsFullscreen()};
    const bool changed = !client_geometry_ || *client_geometry_ != next;
    client_geometry_ = next;
    return changed;
  }
  bool PageScreenBoundsChanged(CefRefPtr<CefWindow> window, bool client_changed) {
    RECT bounds{};
    if (!GetWindowRect(window->GetWindowHandle(), &bounds)) {
      page_screen_bounds_.reset();
      return true;
    }
    // CEF can report the same root bounds twice during each native move step.
    // Use physical screen pixels so even a one-pixel move at high DPI notifies Chrome.
    const bool changed = client_changed || !page_screen_bounds_ || !EqualRect(&bounds, &*page_screen_bounds_);
    page_screen_bounds_ = bounds;
    return changed;
  }
  void TraceGeometry(LARGE_INTEGER started, LONGLONG notify_ticks, bool changed, bool notify_page, int layouts) {
    if (!state_->tab_trace.is_open()) return;
    LARGE_INTEGER ended{}, frequency{};
    QueryPerformanceCounter(&ended); QueryPerformanceFrequency(&frequency);
    auto details = CefDictionaryValue::Create();
    details->SetBool("client_changed", changed);
    details->SetBool("page_move_notified", notify_page);
    details->SetInt("layout_passes", layouts);
    details->SetDouble("callback_ms", static_cast<double>(ended.QuadPart - started.QuadPart) * 1000.0 / frequency.QuadPart);
    details->SetDouble("notify_page_move_ms", static_cast<double>(notify_ticks) * 1000.0 / frequency.QuadPart);
    const auto& counters = state_->snapshot_counters;
    details->SetDouble("workspace_publishes", static_cast<double>(counters.publishes));
    details->SetDouble("layout_publishes", static_cast<double>(counters.layout_publishes));
    details->SetDouble("snapshot_microseconds", static_cast<double>(counters.snapshot_microseconds));
    details->SetDouble("shell_bytes", static_cast<double>(counters.shell_bytes));
    if (client_geometry_) {
      details->SetInt("client_width", client_geometry_->width);
      details->SetInt("client_height", client_geometry_->height);
      details->SetInt("dpi", client_geometry_->dpi);
      details->SetBool("maximized", client_geometry_->maximized);
      details->SetBool("fullscreen", client_geometry_->fullscreen);
    }
    state_->Record("window_geometry", details);
  }
  CefRect WorkspaceBounds(CefRefPtr<CefWindow> window) {
    const auto bounds = window->GetClientAreaBoundsInScreen();
    const auto area = red::WorkspaceContentArea(bounds.width, bounds.height, state_->sidebar_visible, state_->sidebar_width, state_->VisibleLibrarySection(), state_->library_spaces, state_->PageTop());
    return CefRect(area.x, area.y, area.width, area.height);
  }
  void ResizeWorkspace(CefRefPtr<CefWindow> window) { state_->embedded->Resize(WorkspaceBounds(window)); }
  // Normal (restored) bounds and maximized state; fullscreen and minimized
  // states are not remembered. Saved shortly after changes settle.
  void RememberPlacement(CefRefPtr<CefWindow> window) {
    // A hidden window (a start from the notification area) has no placement of its own yet.
    if (placement_file_.empty() || !window->IsVisible() || window->IsMinimized() || window->IsFullscreen()) return;
    const bool maximized = window->IsMaximized();
    const auto normal = maximized ? last_normal_ : window->GetBounds();
    if (maximized == last_maximized_ && normal == last_normal_) return;
    last_maximized_ = maximized;
    last_normal_ = normal;
    last_placement_change_ = GetTickCount64();
    if (save_pending_ || last_normal_.IsEmpty()) return;
    save_pending_ = true;
    SchedulePlacementSave(600);
  }
  void SchedulePlacementSave(int64_t delay) {
    CefPostDelayedTask(TID_UI, base::BindOnce(&WindowDelegate::SaveSettledPlacement,
        CefRefPtr<WindowDelegate>(this)), delay);
  }
  void SaveSettledPlacement() {
    if (placement_closed_) { save_pending_ = false; return; }
    const auto elapsed = GetTickCount64() - last_placement_change_;
    // One pending timer follows the last actual change, rather than writing
    // every 600ms during a long native move/resize loop.
    if (elapsed < 600) { SchedulePlacementSave(static_cast<int64_t>(600 - elapsed)); return; }
    save_pending_ = false;
    red::SaveWindowPlacement(placement_file_, {last_normal_, last_maximized_});
  }
  std::filesystem::path placement_file_;
  std::optional<red::WindowPlacement> placement_;
  std::optional<ClientGeometry> client_geometry_;
  std::optional<RECT> page_screen_bounds_;
  CefRect last_normal_;
  unsigned long long last_placement_change_ = 0;
  bool last_maximized_ = false, save_pending_ = false, placement_closed_ = false;
  std::shared_ptr<State> state_;
  CefRefPtr<CefBrowserView> shell_, content_;
  CefRefPtr<CefPanel> content_panel_;
  CefRefPtr<CefRegistration> capture_;
  IMPLEMENT_REFCOUNTING(WindowDelegate);
};
}  // namespace

// Live tab transfer: the same CefBrowser (DOM, scroll, form input, history,
// playing media) moves into another window instead of reloading there. Its
// child HWND is reparented while hidden, the page's client is retargeted so
// every callback serves the new window, and per-page window state follows it.
// Measured feasibility: docs/multi-window.md (window_transfer experiment).
bool TransferPage(const std::shared_ptr<State>& from, const std::shared_ptr<State>& to, const std::string& source_id,
                  const std::string& node_id, bool remove_entry) {
  if (from == to || !from->workspace || !from->embedded || !to->workspace || !to->embedded || !to->window ||
      to->workspace->WindowClosing() || !from->workspace->CanTransfer(source_id)) return false;
  // A page lives in its window's web profile: never between a private window and any other window.
  if (from->private_window || to->private_window || from->workspace->IsProtectedMedia(source_id)) return false;
  const auto browser = from->workspace->LiveBrowser(source_id);
  if (!browser || !HasPageClient(browser->GetIdentifier())) return false;
  const auto destination_profile = to->workspace->ProfileForNode(node_id);
  if (destination_profile && !destination_profile->context->IsSharingWith(browser->GetHost()->GetRequestContext())) return false;
  // Its Link Peek (open or parked) goes along; parked, it reopens over the
  // tab in the new window. One that cannot move now keeps the old reload path.
  std::optional<red::WorkspaceController::MovingPeek> peek;
  if (!from->workspace->ReleasePeekForTransfer(source_id, peek)) return false;
  if (peek && !HasPageClient(peek->browser->GetIdentifier())) { from->workspace->AdoptPeek(source_id, *peek); return false; }
  const int id = browser->GetIdentifier();
  red::ClosePageDevTools(from, id);  // A docked frontend belongs to the source window.
  if (!from->workspace->ReleaseForTransfer(source_id, remove_entry)) return false;
  // Hands one page's window-side state and child HWND to |to| (hidden).
  auto hand_over = [&](CefRefPtr<CefBrowser> page, const std::string& node) {
    const int page_id = page->GetIdentifier();
    from->embedded->OnClosed(page_id);
    if (from->tabs) from->tabs->OnClosed(page_id);
    auto move = [&](auto& from_map, auto& to_map) { if (auto at = from_map.find(page_id); at != from_map.end()) { to_map[page_id] = std::move(at->second); from_map.erase(at); } };
    move(from->audible_frames, to->audible_frames); move(from->media_access, to->media_access); move(from->pip_buttons, to->pip_buttons);
    move(from->browser_profiles, to->browser_profiles);
    if (from->auto_pip_pages.erase(page_id)) to->auto_pip_pages.insert(page_id);
    std::erase_if(from->popup_pending, [&](const auto& key) { return key.first == page_id; });
    from->browsers.erase(page_id);
    if (from->content && from->content->IsSame(page)) from->content = nullptr;
    const HWND handle = page->GetHost()->GetWindowHandle();
    ShowWindow(handle, SW_HIDE);
    // The source window switched to another tab a moment ago and blocked this page's input for that
    // transition (BlockPresentationInput); it has forgotten the page now, so nothing would undo it.
    EnableWindow(handle, TRUE);
    SetParent(handle, to->window->GetWindowHandle());
    RetargetPageClient(page_id, to, node);
    to->browsers[page_id] = page;
    to->embedded->OnCreated(page);
    if (to->tabs) to->tabs->OnCreated(page);
    page->GetHost()->NotifyScreenInfoChanged();
    page->GetHost()->WasResized();
  };
  hand_over(browser, node_id);
  if (peek) {
    hand_over(peek->browser, peek->id);
    // The preview returns to its link's place, now in the destination window.
    RECT a{}, b{};
    if (from->window && GetWindowRect(from->window->GetWindowHandle(), &a) && GetWindowRect(to->window->GetWindowHandle(), &b)) {
      peek->origin_x += b.left - a.left; peek->origin_y += b.top - a.top;
    }
    to->workspace->AdoptPeek(node_id, *peek);
  }
  if (!to->workspace->AdoptPage(browser, node_id)) {
    // The entry vanished meanwhile: nothing can show this page; close it.
    browser->GetHost()->CloseBrowser(false); return true;
  }
  from->workspace->Refresh(); to->workspace->Refresh();
  auto details = CefDictionaryValue::Create(); details->SetInt("browser_id", id); details->SetBool("removed", remove_entry);
  details->SetInt("peek_id", peek ? peek->browser->GetIdentifier() : -1);
  from->Record("tab_transferred_out", details); to->Record("tab_transferred_in", details);
  return true;
}

bool CreateWorkspaceWindow(const std::shared_ptr<State>& source, const fs::path& directory, const std::string& tab, bool private_window,
                           const std::string& link, bool little_window, bool launcher) {
  if (!source->session || !source->ui_context) return false;
  // A private page never moves into a normal window (its cookies and storage live in the private context).
  if ((source->private_window && (!tab.empty() || little_window)) || (little_window && !source->workspace)) return false;
  const auto seed = !tab.empty() && source->workspace ? source->workspace->DetachedSeed(tab) : std::optional<red::TreeNode>{};
  if (!tab.empty() && !seed) return false;
  auto state = std::make_shared<State>();
  state->session = source->session; state->secondary_window = true;
  // Probe evidence: each further window writes its own report next to the first one's
  // (window-<n>.jsonl), so its own events are visible too. Behavior stays non-probe.
  if (source->evidence.is_open() && !source->evidence_directory.empty()) {
    static int windows = 0;
    state->evidence_directory = source->evidence_directory;
    state->evidence.open(source->evidence_directory / ("window-" + std::to_string(++windows) + ".jsonl"), std::ios::trunc);
  }
  state->standalone_window = seed.has_value() || little_window;
  state->little_window = little_window;
  state->little_launcher = little_window && launcher && link.empty();
  state->workspace_data = source->session->workspace;
  if (seed) {
    GUID guid{}; wchar_t identifier[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, identifier, 40)) return false;
    state->workspace_data = std::make_shared<red::WorkspaceData>();
    state->workspace_data->path = source->profile / "BrowserData" / "windows" / (std::wstring(identifier) + L".sqlite3");
    state->session->AddWorkspace(state->workspace_data);
    state->initial_url = seed->url; state->initial_title = seed->title;
    state->initial_custom_title = seed->custom_title;
    state->sidebar_visible = false;
    const bool today = !seed->pinned && !seed->favorite;
    auto ready = [weak = std::weak_ptr<red::WorkspaceController>(source->workspace), id = seed->id] {
      if (auto workspace = weak.lock()) workspace->DetachedReady(id);
    };
    if (source->workspace->CanTransfer(seed->id)) {
      // The live page moves in when the window would load its entry; if it
      // cannot by then, the window loads it fresh and the source unloads (as before).
      state->adopt_page = [from = std::weak_ptr<State>(source), to = std::weak_ptr<State>(state), id = seed->id, today, ready](const std::string& node_id) {
        const auto source = from.lock(); const auto destination = to.lock();
        if (source && destination && TransferPage(source, destination, id, node_id, today)) return true;
        if (destination && today) destination->detached_ready = ready;
        return false;
      };
    } else if (today) state->detached_ready = ready;
  } else if (little_window) {
    state->sidebar_visible = false;
    state->initial_space = source->workspace->ActiveSpaceId();
    state->workspace_data = std::make_shared<red::WorkspaceData>();
    state->workspace_data->path = ":memory:";
    state->session->AddWorkspace(state->workspace_data);
    POINT cursor{};
    if (GetCursorPos(&cursor)) if (const auto display = CefDisplay::GetDisplayNearestPoint(CefPoint(cursor.x, cursor.y), true)) {
      const auto area = display->GetWorkArea();
      // 1230 x 930 DIP, at most 85% of the display's work area (a laptop screen keeps a margin).
      const auto width = std::min(1230, area.width * 85 / 100);
      const auto height = std::min(930, area.height * 85 / 100);
      state->initial_window_bounds = CefRect(area.x + (area.width - width) / 2, area.y + (area.height - height) / 2, width, height);
    }
  } else if (private_window) {
    // Local tabs only, kept in memory; an empty cache path makes CEF create an isolated
    // off-the-record context (Chrome's OffTheRecordProfileImpl), destroyed with this window.
    state->private_window = state->standalone_window = true;
    state->workspace_data = std::make_shared<red::WorkspaceData>();
    state->workspace_data->path = ":memory:";
    state->session->AddWorkspace(state->workspace_data);
    state->web_context = CefRequestContext::CreateContext(CefRequestContextSettings(), nullptr);
    if (!state->web_context) return false;
    // Its own uBlock Origin starts with defaults: give it the person's ad blocker settings.
    red::PreparePrivateBlocker(state);
  } else if (source->workspace) state->initial_space = source->workspace->Snapshot()->GetString("activeSpace").ToString();
  if (!tab.empty()) {
    POINT cursor{};
    if (GetCursorPos(&cursor)) {
      const auto display = CefDisplay::GetDisplayNearestPoint(CefPoint(cursor.x, cursor.y), true);
      if (display) {
        const auto point = CefDisplay::ConvertScreenPointFromPixels(CefPoint(cursor.x, cursor.y));
        const auto area = display->GetWorkArea();
        const auto previous = source->window ? source->window->GetBounds() : CefRect(0, 0, 1100, 780);
        const int width = std::min({1100, std::max(700, previous.width), area.width});
        const int height = std::min({780, std::max(420, previous.height), area.height});
        state->initial_window_bounds = CefRect(std::clamp(point.x - 180, area.x, area.x + area.width - width),
            std::clamp(point.y - 15, area.y, area.y + area.height - height), width, height);
      }
    }
  }
  state->workspace_mode = true; state->profile = source->profile;
  if (!state->private_window) { state->active_profile = source->active_profile; state->web_context = source->web_context; }
  state->ui_context = source->ui_context;
  state->theme = source->theme; state->sidebar_width = source->sidebar_width;
  state->backdrop_switch = source->backdrop_switch;
  state->downloads = source->downloads; state->history = source->history;
  state->favicons = source->favicons; state->extensions = source->extensions;
  if (seed) if (const auto profile=source->workspace->ProfileForNode(seed->id)) {
    state->active_profile=profile->id; state->web_context=profile->context;
    state->history=profile->history; state->downloads=profile->downloads;
    state->favicons=profile->favicons; state->extensions=profile->extensions;
  }
  if (state->private_window) {
    // Dark violet so a private window is never mistaken for a normal one.
    state->theme = red::Theme{278, 100, red::ThemeMode::Dark, 0};
    // Its own downloads list (not recorded), favicons kept in memory only. Extensions run here
    // only when allowed in private windows (Chrome's "Allow in Incognito"): the site popover
    // lists those from the default profile's catalog. History is only read, never written.
    state->downloads = std::make_shared<red::DownloadManager>(state, red::DownloadManager::DefaultDirectory());
    state->favicons = std::make_shared<red::FaviconCache>();
    if (const auto main = state->session->profiles ? state->session->profiles->Get(state, "default") : nullptr) state->extensions = main->extensions;
    else state->extensions = nullptr;
  }
  // With no window keeping the saved size and position (the first one closed, Sol stayed in the
  // notification area), an ordinary window takes them over.
  const auto windows = state->session->Windows();
  state->remember_placement = !state->standalone_window && !state->private_window &&
      std::none_of(windows.begin(), windows.end(), [](const auto& window) {
        return window->window && window->workspace_mode && (!window->secondary_window || window->remember_placement);
      });
  state->session->Register(state);
  state->workspace = std::make_shared<red::WorkspaceController>(state);
  // Opened once the window is ready, like a link from another app (no seed or startup tab first).
  if (!link.empty()) state->workspace->QueueExternalUrls({link});
  state->workspace->Start();
  if (state->little_launcher) state->workspace->StartLittleSolLauncher();
  ChooseBackdrop(state);
  CefBrowserSettings settings;
  const auto background = red::Themed({231, 222, 237}, state->theme, state->theme_dark, true);
  settings.background_color = CefColorSetARGB(255, background.r, background.g, background.b);
  // A system backdrop: a transparent shell (alpha 0 with a non-zero colour, engine patch 12).
  if (state->translucent) settings.background_color = CefColorSetARGB(0, background.r | 1, background.g, background.b);
  auto extra = CefDictionaryValue::Create(); extra->SetBool("trusted_ui", true);
  auto shell = CefBrowserView::CreateBrowserView(CreateBrowserClient(state, true), std::string(red::kUiUrl),
      settings, extra, state->ui_context, new StyleDelegate(CEF_RUNTIME_STYLE_ALLOY, state->translucent ? settings.background_color : 0));
  shell->SetBackgroundColor(settings.background_color);
  const auto window = CefWindow::CreateTopLevelWindow(new WindowDelegate(state, shell, nullptr));
  return window != nullptr;
}


CefRefPtr<CefWindowDelegate> CreateMainWindowDelegate(std::shared_ptr<State> state, CefRefPtr<CefBrowserView> shell,
                                                     CefRefPtr<CefBrowserView> content) {
  return new WindowDelegate(std::move(state), std::move(shell), std::move(content));
}
}  // namespace red::main_detail
