// The system engine for protected tabs: Windows' WebView2 Runtime (Microsoft
// Edge's engine), hosted in Sol's browser process on the UI thread. It speaks
// the same events as the castLabs ECS helper (sol-browser/streaming-drm,
// app/main.cjs), so the rest of Sol does not know which engine plays a tab.
// docs/codecs.md, "WebView2 instead of the ECS helper".

#include "integrations/protected_media_webview2.h"
#include "integrations/protected_media_layout.h"

#include <windows.h>
#include <wrl.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include "WebView2EnvironmentOptions.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"

namespace red {
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using protected_media_detail::PlayerHost;
using protected_media_detail::Event;
using protected_media_detail::OnPlayer;
using protected_media_detail::Take;
using protected_media_detail::ShapeSurface;
using protected_media_detail::SpotifySignIn;
using protected_media_detail::WebHost;

namespace {
constexpr int kPollMs = 1000;  // Player clock and fallback for sibling z-order changes.
std::wstring Wide(const std::string& text) { return CefString(text).ToWString(); }
// "default" or a Sol profile UUID, as the helper accepts it.
bool ValidProfile(std::string_view profile) {
  if (profile == "default") return true;
  if (profile.size() != 36) return false;
  for (size_t i = 0; i < profile.size(); ++i) {
    const char c = profile[i];
    const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
    if (dash ? c != '-' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
  }
  return true;
}

bool Allowed(const ProtectedMediaService& service, const std::string& host) {
  return PlayerHost(service, host) || ProtectedMediaHostListed(host, service.sign_in_hosts);
}
bool Spotify(const ProtectedMediaService& service) { return std::string_view(service.id) == "spotify"; }
// What Sol learns of the address: the path on the player, only the origin on a sign-in page.
std::string PublicUrl(const ProtectedMediaService& service, const std::string& url, bool sign_in) {
  const auto host = WebHost(url);
  CefURLParts parts;
  if (host.empty() || !CefParseURL(url, parts)) return {};
  if (PlayerHost(service, host)) return ("https://" + host + CefString(&parts.path).ToString()).substr(0, 4096);
  if (sign_in || ProtectedMediaHostListed(host, service.sign_in_hosts)) return "https://" + host + "/";
  return {};
}

}  // namespace

bool WebView2RuntimeAvailable() {
  LPWSTR version = nullptr;
  const bool available = SUCCEEDED(GetAvailableCoreWebView2BrowserVersionString(nullptr, &version)) && version && *version;
  if (version) CoTaskMemFree(version);
  return available;
}

void ProtectedMediaHost::WebView2Deleter::operator()(WebView2* webview2) const { delete webview2; }

void ProtectedMediaHost::OpenWebView2(int id) {
  const auto tab = tabs_.find(id);
  if (tab == tabs_.end()) return;
  if (!ValidProfile(tab->second.profile)) { tab->second.failed = true; tab->second.loading = false; return; }
  if (!webview2_) webview2_.reset(new WebView2());
  auto& surface = webview2_->surfaces[id];
  if (surface.controller || surface.creating) return;
  tab->second.failed = false;
  tab->second.loading = true;
  surface.creating = true;
  if (webview2_->environment) CreateWebView2Controller(id);
  else StartWebView2Environment();
}

void ProtectedMediaHost::StartWebView2Environment() {
  if (!webview2_ || webview2_->environment || webview2_->creating_environment) return;
  webview2_->creating_environment = true;
  const auto folder = storage_ / L"WebView2";
  std::error_code error;
  std::filesystem::create_directories(folder, error);
  auto options = Make<CoreWebView2EnvironmentOptions>();
  // As in the helper: Chromium's occlusion tracking took this child of a Sol tab
  // for hidden once another window covered it, and with WebAuthn off sign-in
  // pages offer passwords instead of the Windows passkey dialog (these tabs have
  // no password manager).
  if (error || !options || FAILED(options->put_AdditionalBrowserArguments(
      L"--disable-features=CalculateNativeWinOcclusion --disable-blink-features=WebAuth"))) {
    WebView2BrowserExited();
    return;
  }
  const auto environment_created = [weak = weak_from_this(), epoch = webview2_epoch_](
      HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
    const auto self = weak.lock();
    if (!self || self->webview2_epoch_ != epoch || !self->webview2_ || !self->webview2_->creating_environment) return S_OK;
    self->webview2_->creating_environment = false;
    std::vector<int> waiting;
    for (const auto& [id, surface] : self->webview2_->surfaces) if (surface.creating && !surface.controller) waiting.push_back(id);
    if (FAILED(result) || !environment) {
      for (const int id : waiting) { self->webview2_->surfaces.erase(id); self->FailWebView2Tab(id); }
      return S_OK;
    }
    self->webview2_->environment = environment;
    for (const int id : waiting) self->CreateWebView2Controller(id);
    return S_OK;
  };
  const HRESULT started = CreateCoreWebView2EnvironmentWithOptions(nullptr, folder.c_str(), options.Get(),
      Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(environment_created).Get());
  if (FAILED(started)) environment_created(started, nullptr);
}

void ProtectedMediaHost::CreateWebView2Controller(int id) {
  const auto tab = tabs_.find(id);
  const auto surface = webview2_ ? webview2_->surfaces.find(id) : decltype(webview2_->surfaces.end()){};
  if (tab == tabs_.end() || !webview2_ || surface == webview2_->surfaces.end()) return;
  const auto fail = [&] { webview2_->surfaces.erase(surface); FailWebView2Tab(id); };
  ComPtr<ICoreWebView2Environment10> environment;
  ComPtr<ICoreWebView2ControllerOptions> options;
  if (FAILED(webview2_->environment.As(&environment)) || !environment ||
      FAILED(environment->CreateCoreWebView2ControllerOptions(&options)) || !options) {
    fail();
    return;
  }
  // One WebView2 profile per service and Sol profile, as the helper's partitions.
  const auto profile = Wide(std::string(tab->second.service->id) + "-" + tab->second.profile);
  auto& window = surface->second.window;
  if (FAILED(options->put_ProfileName(profile.c_str())) || FAILED(options->put_IsInPrivateModeEnabled(FALSE)) ||
      !window.Create(tab->second.parent, [weak = weak_from_this(), id] {
        if (const auto self = weak.lock()) self->SyncWebView2Window(id);
      })) {
    fail();
    return;
  }
  const HWND parent = window.Handle();
  const HRESULT started = environment->CreateCoreWebView2ControllerWithOptions(parent, options.Get(),
      Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
          [weak = weak_from_this(), id, parent, epoch = webview2_epoch_](
              HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
            const auto self = weak.lock();
            const auto surface = self && self->webview2_ ? self->webview2_->surfaces.find(id) : decltype(self->webview2_->surfaces.end()){};
            const auto tab = self ? self->tabs_.find(id) : decltype(self->tabs_.end()){};
            // Closed (or reopened in another mount) while the engine made it.
            if (!self || !self->webview2_ || surface == self->webview2_->surfaces.end() || tab == self->tabs_.end() ||
                self->webview2_epoch_ != epoch || surface->second.window.Handle() != parent || !surface->second.creating) {
              if (controller) controller->Close();
              return S_OK;
            }
            surface->second.creating = false;
            if (FAILED(result) || !controller) {
              self->webview2_->surfaces.erase(surface);
              self->FailWebView2Tab(id);
              return S_OK;
            }
            self->AttachWebView2(id, controller);
            return S_OK;
          }).Get());
  if (FAILED(started)) fail();
}

void ProtectedMediaHost::AttachWebView2(int id, ICoreWebView2Controller* controller) {
  auto& surface = webview2_->surfaces[id];
  auto& tab = tabs_[id];
  surface.controller = controller;
  tab.child = surface.window.Handle();
  tab.applied_diameter = -1;
  if (FAILED(controller->get_CoreWebView2(&surface.webview)) || !surface.webview ||
      FAILED(controller->put_IsVisible(FALSE)) || !ConfigureWebView2(id)) {
    CloseWebView2(id);
    FailWebView2Tab(id);
    return;
  }
  SyncWebView2Window(id);
  const auto& url = OnPlayer(*tab.service, tab.url) ? tab.url : tab.initial_url;
  if (!OnPlayer(*tab.service, url) || FAILED(surface.webview->Navigate(Wide(url).c_str()))) {
    CloseWebView2(id);
    FailWebView2Tab(id);
    return;
  }
  if (!webview2_->polling) {
    webview2_->polling = true;
    PollWebView2();
  }
}

// Never navigate a partially configured controller. Optional visual and media
// events can degrade independently of the required security policy.
bool ProtectedMediaHost::ConfigureWebView2(int id) {
  const auto& surface = webview2_->surfaces.at(id);
  const auto& controller = surface.controller;
  const auto& webview = surface.webview;
  ComPtr<ICoreWebView2Settings> settings;
  ComPtr<ICoreWebView2Settings3> keys;
  ComPtr<ICoreWebView2Settings4> autofill;
  ComPtr<ICoreWebView2_4> webview_4;
  ComPtr<ICoreWebView2_18> webview_18;
  if (FAILED(webview->get_Settings(&settings)) || !settings ||
      FAILED(settings->put_AreDevToolsEnabled(FALSE)) || FAILED(settings->put_IsStatusBarEnabled(FALSE)) ||
      FAILED(settings->put_AreHostObjectsAllowed(FALSE)) || FAILED(settings->put_IsWebMessageEnabled(FALSE)) ||
      FAILED(settings.As(&keys)) || FAILED(keys->put_AreBrowserAcceleratorKeysEnabled(FALSE)) ||
      FAILED(settings.As(&autofill)) || FAILED(autofill->put_IsPasswordAutosaveEnabled(FALSE)) ||
      FAILED(autofill->put_IsGeneralAutofillEnabled(FALSE)) ||
      FAILED(webview.As(&webview_4)) || FAILED(webview.As(&webview_18))) return false;

  const auto weak = weak_from_this();
  EventRegistrationToken token{};
  // Only the service's player and sign-in pages load here. Links and popups that
  // leave the service open as ordinary Sol tabs (Handle checks and rate-limits them).
  const auto leave = [](ProtectedMediaHost& self, int id, const std::string& url, BOOL user, BOOL redirected) {
    if (!protected_media_detail::OpenExternal(!!user, !!redirected, url.size())) return;
    const auto tab = self.tabs_.find(id);
    if (tab == self.tabs_.end()) return;
    // A provider URL can contain OAuth state. Keep it out of ordinary tabs and history.
    if (Spotify(*tab->second.service) && ((self.webview2_ && self.webview2_->surfaces.contains(id) &&
        self.webview2_->surfaces.at(id).spotify.Following()) ||
        SpotifySignIn::Provider(WebHost(url)) ||
        SpotifySignIn::Provider(WebHost(tab->second.url)))) return;
    auto event = Event(id, "external");
    event->SetString("url", url);
    self.Handle(event);
  };
  if (FAILED(webview->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
      [weak, id, leave](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
        const auto self = weak.lock();
        const auto tab = self ? self->tabs_.find(id) : decltype(self->tabs_.end()){};
        UINT64 navigation_id = 0;
        if (!self || !self->webview2_ || tab == self->tabs_.end() || !self->webview2_->surfaces.contains(id) ||
            FAILED(args->get_NavigationId(&navigation_id))) return args->put_Cancel(TRUE);
        LPWSTR uri = nullptr;
        args->get_Uri(&uri);
        const auto url = Take(uri);
        auto& current = self->webview2_->surfaces.at(id);
        const auto& service = *tab->second.service;
        const auto host = WebHost(url);
        BOOL user = FALSE, redirected = FALSE;
        const bool known = SUCCEEDED(args->get_IsUserInitiated(&user)) && SUCCEEDED(args->get_IsRedirected(&redirected));
        bool allowed = Allowed(service, host);
        if (Spotify(service)) {
          const auto source = WebHost(tab->second.url);
          if (allowed) {
            CefURLParts parts;
            const bool selected = known && user && !redirected && source == SpotifySignIn::accounts &&
                host == SpotifySignIn::accounts && CefParseURL(url, parts);
            current.spotify.OnServiceNavigation(navigation_id, CefString(&parts.path).ToString(),
                                                 selected, known && redirected, host, source);
          } else if (known) {
            allowed = current.spotify.Accept(host, navigation_id, !!redirected, source);
          }
        }
        if (!allowed) {
          if (SUCCEEDED(args->put_Cancel(TRUE)) && known) leave(*self, id, url, user, redirected);
          return S_OK;
        }
        if (!current.navigation.Start(navigation_id)) return S_OK;
        current.generation = ++self->webview2_generation_;
        current.sampling = false;
        current.context = 0;
        self->Handle(Event(id, "media"));  // No state: the new document has no player yet.
        auto loading = Event(id, "loading");
        loading->SetBool("active", true);
        self->Handle(loading);
        return S_OK;
      }).Get(), &token))) return false;
  if (FAILED(webview->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
      [weak, id, leave](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
        BOOL user = FALSE;
        if (FAILED(args->put_Handled(TRUE)) || FAILED(args->get_IsUserInitiated(&user)) || !user) return S_OK;
        LPWSTR uri = nullptr;
        args->get_Uri(&uri);
        const auto url = Take(uri);
        if (const auto self = weak.lock()) leave(*self, id, url, user, FALSE);
        return S_OK;
      }).Get(), &token))) return false;
  const auto navigated = [weak, id](ICoreWebView2*, IUnknown*) -> HRESULT {
    if (const auto self = weak.lock()) self->PublishWebView2Navigation(id);
    return S_OK;
  };
  webview->add_HistoryChanged(Callback<ICoreWebView2HistoryChangedEventHandler>(navigated).Get(), &token);
  webview->add_SourceChanged(Callback<ICoreWebView2SourceChangedEventHandler>(
      [weak, id](ICoreWebView2*, ICoreWebView2SourceChangedEventArgs*) -> HRESULT {
        if (const auto self = weak.lock()) self->PublishWebView2Navigation(id);
        return S_OK;
      }).Get(), &token);
  if (Spotify(*tabs_.at(id).service) &&
      FAILED(webview->add_ContentLoading(Callback<ICoreWebView2ContentLoadingEventHandler>(
        [weak, id](ICoreWebView2* view, ICoreWebView2ContentLoadingEventArgs* args) -> HRESULT {
          const auto self = weak.lock();
          if (!self || !self->webview2_ || !self->webview2_->surfaces.contains(id)) return S_OK;
          const auto tab = self->tabs_.find(id);
          if (tab == self->tabs_.end()) return S_OK;
          auto& surface = self->webview2_->surfaces.at(id);
          UINT64 navigation_id = 0;
          BOOL error = TRUE;
          if (!surface.spotify.Following() || FAILED(args->get_NavigationId(&navigation_id)) ||
              surface.navigation.pending != navigation_id || FAILED(args->get_IsErrorPage(&error)) || error) return S_OK;
          // End the flow when the return document starts loading. Its scripts
          // can initiate another navigation before NavigationCompleted.
          LPWSTR source = nullptr;
          if (SUCCEEDED(view->get_Source(&source)) && Allowed(*tab->second.service, WebHost(Take(source))))
            surface.spotify.CommittedServicePage();
          return S_OK;
        }).Get(), &token))) return false;
  if (FAILED(webview->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
      [weak, id](ICoreWebView2* view, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
        const auto self = weak.lock();
        const auto tab = self ? self->tabs_.find(id) : decltype(self->tabs_.end()){};
        if (!self || !self->webview2_ || tab == self->tabs_.end() || !self->webview2_->surfaces.contains(id)) return S_OK;
        BOOL success = FALSE;
        COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
        args->get_IsSuccess(&success);
        args->get_WebErrorStatus(&status);
        UINT64 navigation_id = 0;
        const bool canceled = status == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED;
        auto& surface = self->webview2_->surfaces.at(id);
        if (FAILED(args->get_NavigationId(&navigation_id)) ||
            !surface.navigation.Complete(navigation_id, !!success, canceled)) return S_OK;
        if (surface.spotify.Following()) {
          LPWSTR source = nullptr;
          if (SUCCEEDED(view->get_Source(&source)) && Allowed(*tab->second.service, WebHost(Take(source))))
            surface.spotify.CommittedServicePage();
        }
        auto loading = Event(id, "loading");
        loading->SetBool("active", false);
        self->Handle(loading);
        if (!success && !canceled) {
          self->Handle(Event(id, "failed"));
          return S_OK;
        }
        if (success) self->PublishWebView2Navigation(id);
        self->SampleWebView2(id, "", 0);
        return S_OK;
      }).Get(), &token))) return false;
  ComPtr<ICoreWebView2_2> webview_2;
  if (SUCCEEDED(webview.As(&webview_2)))
    webview_2->add_DOMContentLoaded(Callback<ICoreWebView2DOMContentLoadedEventHandler>(
        [weak, id](ICoreWebView2*, ICoreWebView2DOMContentLoadedEventArgs* args) -> HRESULT {
          const auto self = weak.lock();
          if (!self || !self->webview2_ || !self->webview2_->surfaces.contains(id)) return S_OK;
          UINT64 navigation_id = 0;
          if (FAILED(args->get_NavigationId(&navigation_id)) ||
              !self->webview2_->surfaces.at(id).navigation.Parsed(navigation_id)) return S_OK;
          self->SampleWebView2(id, "", 0);
          return S_OK;
        }).Get(), &token);
  // Pages may autoplay on the player; every other permission is refused (no prompts in protected tabs).
  if (FAILED(webview->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>(
      [weak, id](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
        const auto self = weak.lock();
        const auto tab = self ? self->tabs_.find(id) : decltype(self->tabs_.end()){};
        COREWEBVIEW2_PERMISSION_KIND kind = COREWEBVIEW2_PERMISSION_KIND_UNKNOWN_PERMISSION;
        LPWSTR uri = nullptr;
        args->get_PermissionKind(&kind);
        args->get_Uri(&uri);
        const auto url = Take(uri);
        const bool allow = self && tab != self->tabs_.end() && kind == COREWEBVIEW2_PERMISSION_KIND_AUTOPLAY &&
            OnPlayer(*tab->second.service, url);
        return args->put_State(allow ? COREWEBVIEW2_PERMISSION_STATE_ALLOW : COREWEBVIEW2_PERMISSION_STATE_DENY);
      }).Get(), &token))) return false;
  if (FAILED(webview_4->add_DownloadStarting(Callback<ICoreWebView2DownloadStartingEventHandler>(
      [](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT {
        return args->put_Cancel(TRUE);
      }).Get(), &token))) return false;
  if (FAILED(webview_18->add_LaunchingExternalUriScheme(Callback<ICoreWebView2LaunchingExternalUriSchemeEventHandler>(
      [](ICoreWebView2*, ICoreWebView2LaunchingExternalUriSchemeEventArgs* args) -> HRESULT {
        return args->put_Cancel(TRUE);  // "Open the Spotify app" and the like stay closed.
      }).Get(), &token))) return false;
  if (FAILED(webview->add_ContainsFullScreenElementChanged(
      Callback<ICoreWebView2ContainsFullScreenElementChangedEventHandler>(
          [weak, id](ICoreWebView2*, IUnknown*) -> HRESULT {
            CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<ProtectedMediaHost> host, int id) {
              if (const auto self = host.lock()) self->UpdateWebView2Fullscreen(id);
            }, weak, id));
            return S_OK;
          }).Get(), &token))) return false;
  if (FAILED(webview->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
      [weak, id, epoch = webview2_epoch_](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
        const auto self = weak.lock();
        if (!self || self->webview2_epoch_ != epoch) return S_OK;
        COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
        args->get_ProcessFailedKind(&kind);
        if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
          // Posted: the failing engine is still unwinding this call.
          CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<ProtectedMediaHost> weak, uint64_t epoch) {
            if (const auto self = weak.lock(); self && self->webview2_epoch_ == epoch) self->WebView2BrowserExited();
          }, weak, epoch));
        } else if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                   kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE) {
          self->Handle(Event(id, "failed"));
        }
        return S_OK;
      }).Get(), &token))) return false;
  ComPtr<ICoreWebView2_15> webview_15;
  if (SUCCEEDED(webview.As(&webview_15)))
    webview_15->add_FaviconChanged(Callback<ICoreWebView2FaviconChangedEventHandler>(
        [weak, id](ICoreWebView2* sender, IUnknown*) -> HRESULT {
          const auto self = weak.lock();
          ComPtr<ICoreWebView2_15> source;
          LPWSTR uri = nullptr;
          if (!self || FAILED(sender->QueryInterface(IID_PPV_ARGS(&source))) || FAILED(source->get_FaviconUri(&uri))) return S_OK;
          const auto url = Take(uri);
          CefURLParts parts;
          const auto host = WebHost(url);
          if (host.empty() || !CefParseURL(url, parts)) return S_OK;
          auto event = Event(id, "favicon");  // Origin and path only; Handle checks the service's icon host and folder.
          event->SetString("url", "https://" + host + CefString(&parts.path).ToString());
          self->Handle(event);
          return S_OK;
        }).Get(), &token);
  ComPtr<ICoreWebView2_8> webview_8;
  if (SUCCEEDED(webview.As(&webview_8))) {
    const auto audio = [weak, id](ICoreWebView2*, IUnknown*) -> HRESULT {
      if (const auto self = weak.lock()) {
        self->PublishWebView2Audio(id);
        self->SampleWebView2(id, "", 0);
      }
      return S_OK;
    };
    webview_8->add_IsDocumentPlayingAudioChanged(Callback<ICoreWebView2IsDocumentPlayingAudioChangedEventHandler>(audio).Get(), &token);
    webview_8->add_IsMutedChanged(Callback<ICoreWebView2IsMutedChangedEventHandler>(audio).Get(), &token);
  }
  // Sol's window-level shortcuts (SetShortcuts) go back to Sol; the page never sees them.
  if (FAILED(controller->add_AcceleratorKeyPressed(Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
      [weak, id](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
        const auto self = weak.lock();
        COREWEBVIEW2_KEY_EVENT_KIND kind{};
        UINT key = 0;
        if (!self || FAILED(args->get_KeyEventKind(&kind)) || FAILED(args->get_VirtualKey(&key)) ||
            (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && kind != COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN) ||
            GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) return S_OK;
        const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
        const auto match = std::find_if(self->shortcuts_.begin(), self->shortcuts_.end(), [&](const Key& binding) {
          return binding.key == static_cast<int>(key) && binding.ctrl == ctrl && binding.shift == shift && binding.alt == alt;
        });
        if (match == self->shortcuts_.end()) return S_OK;
        args->put_Handled(TRUE);
        COREWEBVIEW2_PHYSICAL_KEY_STATUS status{};
        args->get_PhysicalKeyStatus(&status);
        if (!status.WasKeyDown) {
          // AcceleratorKeyPressed is synchronous. Ctrl+W can close this very controller.
          CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<ProtectedMediaHost> weak, int id,
                                               uint64_t epoch, std::string action) {
            const auto host = weak.lock();
            if (!host || host->webview2_epoch_ != epoch || !host->webview2_ || !host->webview2_->surfaces.contains(id)) return;
            auto event = Event(id, "shortcut");
            event->SetString("action", action);
            host->Handle(event);
          }, weak, id, self->webview2_epoch_, match->action));
        }
        return S_OK;
      }).Get(), &token))) return false;
  return true;
}

void ProtectedMediaHost::UpdateWebView2Fullscreen(int id) {
  const auto tab = tabs_.find(id);
  if (tab == tabs_.end() || !webview2_ || !webview2_->surfaces.contains(id)) return;
  const auto& view = webview2_->surfaces.at(id).webview;
  BOOL fullscreen = FALSE;
  if (!view || FAILED(view->get_ContainsFullScreenElement(&fullscreen))) return;
  if (fullscreen) {
    LPWSTR source = nullptr;
    if (FAILED(view->get_Source(&source)) || !OnPlayer(*tab->second.service, Take(source))) {
      ControlWebView2(id, "exit-fullscreen", 0);
      return;
    }
  }
  if (const auto notify = tab->second.fullscreen) notify(!!fullscreen);
}

void ProtectedMediaHost::FailWebView2Tab(int id) {
  const auto tab = tabs_.find(id);
  if (tab == tabs_.end()) return;
  auto& state = tab->second;
  state.loading = false; state.failed = true; state.media = nullptr;
  state.committed = false; state.back = false; state.forward = false;
  state.audible = state.muted = false;
  state.child = nullptr;
  if (const auto fullscreen = state.fullscreen) fullscreen(false);
  if (const auto changed = state.changed) changed();
}

void ProtectedMediaHost::WebView2BrowserExited() {
  if (!webview2_) return;
  std::vector<int> ids;
  for (const auto& [id, surface] : webview2_->surfaces) ids.push_back(id);
  ResetWebView2();
  for (const int id : ids) FailWebView2Tab(id);
}

void ProtectedMediaHost::PublishWebView2Navigation(int id) {
  const auto tab = tabs_.find(id);
  if (tab == tabs_.end() || !webview2_ || !webview2_->surfaces.contains(id)) return;
  auto& surface = webview2_->surfaces.at(id);
  const auto& webview = surface.webview;
  LPWSTR source = nullptr;
  if (!webview || FAILED(webview->get_Source(&source))) return;
  const auto address = Take(source);
  const auto& service = *tab->second.service;
  const auto host = WebHost(address);
  const bool sign_in = surface.spotify.Following() && !Allowed(service, host);
  const auto url = PublicUrl(service, address, sign_in);
  if (url.empty()) return;
  BOOL back = FALSE, forward = FALSE;
  webview->get_CanGoBack(&back);
  webview->get_CanGoForward(&forward);
  auto event = Event(id, "navigation");
  event->SetString("url", url);
  event->SetBool("signIn", sign_in);
  event->SetBool("back", back);
  event->SetBool("forward", forward);
  Handle(event);
}

void ProtectedMediaHost::PublishWebView2Audio(int id) {
  if (!webview2_ || !webview2_->surfaces.contains(id)) return;
  auto& surface = webview2_->surfaces[id];
  ComPtr<ICoreWebView2_8> webview;
  BOOL audible = FALSE, muted = FALSE;
  if (!surface.webview || FAILED(surface.webview.As(&webview)) || FAILED(webview->get_IsDocumentPlayingAudio(&audible)) ||
      FAILED(webview->get_IsMuted(&muted))) return;
  if (surface.audible == !!audible && surface.muted == !!muted) return;
  surface.audible = audible;
  surface.muted = muted;
  auto event = Event(id, "audio");
  event->SetBool("audible", audible);
  event->SetBool("muted", muted);
  Handle(event);
}

bool ProtectedMediaHost::ControlWebView2(int id, const std::string& action, double value) {
  const auto tab = tabs_.find(id);
  if (tab == tabs_.end()) return false;
  const bool exists = webview2_ && webview2_->surfaces.contains(id);
  if (action == "close") { CloseWebView2(id); return true; }
  if (!exists || !webview2_->surfaces[id].webview) {
    if (action != "reload") return false;
    if (exists && webview2_->surfaces[id].creating) return true;
    if (!SystemEngineEnabled()) return false;
    OpenWebView2(id);
    return true;
  }
  auto& surface = webview2_->surfaces[id];
  const auto& webview = surface.webview;
  if (action == "focus") surface.controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
  else if (action == "exit-fullscreen") {
    return SUCCEEDED(webview->ExecuteScript(
        L"if (document.fullscreenElement) document.exitFullscreen().catch(() => {});", nullptr));
  } else if (action == "attach") {}
  else if (action == "back" || action == "forward") {
    BOOL can = FALSE;
    if (action == "back" && SUCCEEDED(webview->get_CanGoBack(&can)) && can) webview->GoBack();
    if (action == "forward" && SUCCEEDED(webview->get_CanGoForward(&can)) && can) webview->GoForward();
  } else if (action == "reload") {
    tab->second.failed = false;
    LPWSTR source = nullptr;
    const auto host = SUCCEEDED(webview->get_Source(&source)) ? WebHost(Take(source)) : std::string{};
    const bool reload = Allowed(*tab->second.service, host) ||
        (surface.spotify.Following() && !host.empty());
    const HRESULT result = reload
        ? webview->Reload() : webview->Navigate(Wide(tab->second.initial_url).c_str());
    if (FAILED(result)) {
      CloseWebView2(id);
      FailWebView2Tab(id);
      return false;
    }
  } else if (action == "stop") {
    webview->Stop();
    auto loading = Event(id, "loading");
    loading->SetBool("active", false);
    Handle(loading);
  } else if (action == "mute" || action == "set-muted") {
    ComPtr<ICoreWebView2_8> audio;
    if (SUCCEEDED(webview.As(&audio))) audio->put_IsMuted(action == "mute" ? !surface.muted : value == 1);
    PublishWebView2Audio(id);
    SampleWebView2(id, "", 0);
  } else if (action == "toggle" || action == "pause" || action == "previous" || action == "next" ||
             action == "shuffle" || action == "repeat") {
    SampleWebView2(id, action, 0);
  } else if (action == "seek") {
    if (!std::isfinite(value) || value < 0 || value > 1e7) return false;
    SampleWebView2(id, action, value);
  } else {
    return false;
  }
  return true;
}

void ProtectedMediaHost::CloseWebView2(int id) {
  if (!webview2_) return;
  const auto surface = webview2_->surfaces.find(id);
  if (surface == webview2_->surfaces.end()) return;
  if (surface->second.controller) surface->second.controller->Close();
  webview2_->surfaces.erase(surface);
}

void ProtectedMediaHost::ResetWebView2() {
  if (!webview2_) return;
  ++webview2_epoch_;
  auto closing = std::move(webview2_);
  for (auto& [id, surface] : closing->surfaces) if (surface.controller) surface.controller->Close();
}

HANDLE ProtectedMediaHost::ShutdownWebView2() {
  HANDLE process = nullptr;
  if (webview2_) {
    for (const auto& [id, surface] : webview2_->surfaces) {
      UINT32 pid = 0;
      if (!surface.webview || FAILED(surface.webview->get_BrowserProcessId(&pid)) || !pid) continue;
      process = OpenProcess(SYNCHRONIZE, FALSE, pid);
      if (process) break;
    }
  }
  // Once no control and no environment refers to it, the engine's processes end
  // and release the data folder.
  ResetWebView2();
  return process;
}

void ProtectedMediaHost::SyncWebView2Window(int id) {
  const auto tab = tabs_.find(id);
  if (tab == tabs_.end() || !webview2_ || !webview2_->surfaces.contains(id)) return;
  auto& surface = webview2_->surfaces.at(id);
  RECT bounds{};
  bool visible = false, moved = false;
  if (!surface.controller || !surface.window.Layout(bounds, visible, moved)) return;
  if (visible) {
    if (!EqualRect(&bounds, &surface.bounds) && SUCCEEDED(surface.controller->put_Bounds(bounds)))
      surface.bounds = bounds;
    if (moved) surface.controller->NotifyParentWindowPositionChanged();
    ShapeSurface(tab->second, bounds);
  }
  if (surface.visible != visible && SUCCEEDED(surface.controller->put_IsVisible(visible))) {
    surface.visible = visible;
    if (visible) {
      surface.last_sample = GetTickCount64();
      SampleWebView2(id, "", 0);
    }
  }
}

void ProtectedMediaHost::PollWebView2() {
  if (!webview2_) return;
  if (webview2_->surfaces.empty()) { webview2_->polling = false; return; }
  const auto now = GetTickCount64();
  std::vector<int> due;
  for (auto& [id, surface] : webview2_->surfaces) {
    const auto tab = tabs_.find(id);
    if (tab == tabs_.end() || !surface.controller) continue;
    SyncWebView2Window(id);
    const auto& media = tab->second.media;
    const auto interval = protected_media_detail::SampleInterval(
        surface.visible, surface.audible, !!media, media && media->GetBool("playing"));
    if (interval && now - surface.last_sample >= interval) {
      surface.last_sample = now;
      due.push_back(id);
    }
  }
  for (const int id : due) SampleWebView2(id, "", 0);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<ProtectedMediaHost> weak, uint64_t epoch) {
    if (const auto self = weak.lock(); self && self->webview2_epoch_ == epoch) self->PollWebView2();
  }, weak_from_this(), webview2_epoch_), kPollMs);
}
}  // namespace red
