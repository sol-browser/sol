// Isolated-world player controls. The host owns navigation, permissions and windows.
#include "integrations/protected_media_webview2.h"

namespace red {
using Microsoft::WRL::Callback;
using protected_media_detail::Event;
using protected_media_detail::OnPlayer;
using protected_media_detail::Take;

namespace {
// The helper's media() (sol-browser/streaming-drm, app/main.cjs), unchanged: it
// runs in an isolated world of the tab's top document, which the page's own
// scripts cannot reach, and returns the player's state after an optional action.
constexpr char kMediaScript[] = R"JS(function media(origins, tag, controls, seek, nativePlaying, action, value) {
  if (!origins.includes(location.origin)) return null;
  const session = navigator.mediaSession;
  const metadata = session?.metadata;
  const candidates = Array.from(document.querySelectorAll(tag)).filter(item =>
    (item.currentSrc || item.srcObject) && !item.ended &&
    (!item.paused || (Number.isFinite(item.duration) && item.duration > 0)));
  const element = candidates.find(item => !item.paused) ?? candidates[0];
  const control = id => id && document.querySelector('[data-testid="' + id + '"]');
  const button = control(controls?.toggle);
  const enabled = target => target instanceof HTMLButtonElement && !target.disabled && target.getAttribute('aria-disabled') !== 'true';
  const previous = control(controls?.previous);
  const next = control(controls?.next);
  // Spotify's Smart Shuffle control can omit the test ID. It occupies the
  // button immediately before Previous in that same transport.
  const shuffleSlot = previous?.previousElementSibling;
  const shuffle = control(controls?.shuffle) ??
    (shuffleSlot?.matches('button') ? shuffleSlot : shuffleSlot?.querySelector('button'));
  const repeat = control(controls?.repeat);
  const progress = control(controls?.progress);
  const slider = progress?.querySelector('input[type="range"]');
  const sliderMax = Number(slider?.max);
  const canScrub = slider && !slider.disabled && slider.getAttribute('aria-disabled') !== 'true' &&
    Number.isFinite(sliderMax) && sliderMax > 0;
  const seconds = id => {
    const label = control(id)?.textContent?.trim();
    return /^\d+(?::\d{2}){1,2}$/.test(label ?? '')
      ? label.split(':').reduce((time, part) => time * 60 + Number(part), 0) : 0;
  };
  const playback = element ? !element.paused : session?.playbackState === 'playing' ||
    (session?.playbackState !== 'paused' && nativePlaying);
  const duration = sliderMax > 0 ? sliderMax / 1000 :
    element && Number.isFinite(element.duration) ? element.duration : seconds(controls?.duration);
  if (!element && (!button || button.disabled || (!playback && !metadata && !duration))) return null;
  const canSeek = seek && Boolean(progress ? canScrub : element?.seekable.length && duration > 0);
  const repeatState = () => {
    if (!enabled(repeat)) return undefined;
    const checked = repeat.getAttribute('aria-checked');
    return checked === 'mixed' ? 'one' : checked === 'true' ? 'all' : checked === 'false' ? 'off' : undefined;
  };
  const shuffleState = () => {
    if (!enabled(shuffle)) return undefined;
    const checked = shuffle.getAttribute('aria-checked') ?? shuffle.getAttribute('aria-pressed');
    return checked === null ? shuffle.classList.contains('encore-internal-color-text-bright-accent') : checked === 'true';
  };
  const state = () => ({
    title: String(metadata?.title?.trim() || control(controls?.title)?.textContent?.trim() || '').slice(0, 240),
    artist: String(metadata?.artist ?? '').slice(0, 240),
    playing: element ? !element.paused : playback,
    time: element?.currentTime ?? seconds(controls?.position), duration,
    seek: canSeek, previous: enabled(previous), next: enabled(next), shuffle: shuffleState(), repeat: repeatState()
  });
  const target = { previous, next, shuffle, repeat }[action];
  if (enabled(target)) {
    target.click();
    return state();
  }
  if (action === 'seek' && canSeek) {
    if (canScrub) {
      // Bypass React's value tracker and deliver the same input its accessible
      // range uses. Spotify commits the seek and enforces its own restrictions.
      const setValue = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set;
      setValue.call(slider, String(Math.min(sliderMax, Math.round(value * 1000))));
      slider.dispatchEvent(new Event('input', { bubbles: true }));
    } else {
      element.currentTime = Math.min(value, duration);
    }
    return state();
  }
  if (!element) {
    if (action === 'toggle' || (action === 'pause' && playback)) button.click();
    return state();
  }
  if (action === 'toggle') {
    if (element.paused) return element.play().then(state);
    element.pause();
  } else if (action === 'pause') {
    element.pause();
  }
  return state();
})JS";

CefRefPtr<CefDictionaryValue> ParseObject(LPCWSTR json) {
  if (!json) return nullptr;
  const auto value = CefParseJSON(CefString(json), JSON_PARSER_RFC);
  return value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
}
std::wstring Json(CefRefPtr<CefDictionaryValue> dictionary) {
  auto value = CefValue::Create();
  value->SetDictionary(dictionary);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToWString();
}
std::string Json(CefRefPtr<CefListValue> list) {
  auto value = CefValue::Create();
  value->SetList(list);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

void Split(std::string_view list, const std::function<void(std::string_view)>& each) {
  while (!list.empty()) {
    const auto space = list.find(' ');
    if (space) each(list.substr(0, space));
    if (space == std::string_view::npos) break;
    list.remove_prefix(space + 1);
  }
}
// The arguments of media(): the player origins, its media tag, Spotify's transport test IDs,
// whether seeking works, whether the engine hears it playing, and the action.
CefRefPtr<CefListValue> MediaArguments(const ProtectedMediaService& service, bool playing,
                                       const std::string& action, double value) {
  auto origins = CefListValue::Create();
  const auto add = [&](std::string_view host) { origins->SetString(origins->GetSize(), "https://" + std::string(host)); };
  add(service.player_host);
  Split(service.other_hosts, add);
  auto controls = CefDictionaryValue::Create();
  Split(service.controls, [&](std::string_view pair) {
    if (const auto equals = pair.find('='); equals != std::string_view::npos)
      controls->SetString(std::string(pair.substr(0, equals)), std::string(pair.substr(equals + 1)));
  });
  auto arguments = CefListValue::Create();
  arguments->SetList(0, origins);
  arguments->SetString(1, service.media);
  arguments->SetDictionary(2, controls);
  arguments->SetBool(3, service.seek);
  arguments->SetBool(4, playing);
  arguments->SetString(5, action);
  arguments->SetDouble(6, value);
  return arguments;
}
}  // namespace

// The player state comes from media() in an isolated world made through the
// engine's DevTools protocol (WebView2 has no other API for one), as the
// helper's executeJavaScriptInIsolatedWorld. A new document needs a new world.
void ProtectedMediaHost::SampleWebView2(int id, const std::string& action, double value) {
  const auto tab = tabs_.find(id);
  if (tab == tabs_.end() || !webview2_ || !webview2_->surfaces.contains(id)) return;
  auto& surface = webview2_->surfaces[id];
  if (!surface.webview || !surface.navigation.ready || (action.empty() && surface.sampling)) return;
  LPWSTR source = nullptr;
  if (FAILED(surface.webview->get_Source(&source)) || !OnPlayer(*tab->second.service, Take(source))) return;
  if (action.empty()) surface.sampling = true;
  const int generation = surface.generation;
  if (surface.context && surface.context_generation == generation) {
    EvaluateWebView2Media(id, generation, surface.context, action, value);
    return;
  }
  const auto weak = weak_from_this();
  const HRESULT started = surface.webview->CallDevToolsProtocolMethod(L"Page.getFrameTree", L"{}",
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
          [weak, id, generation, action, value](HRESULT result, LPCWSTR json) -> HRESULT {
            const auto self = weak.lock();
            if (!self || !self->webview2_ || !self->webview2_->surfaces.contains(id)) return S_OK;
            auto& surface = self->webview2_->surfaces[id];
            if (surface.generation != generation || !surface.webview) return S_OK;
            const auto tree = SUCCEEDED(result) ? ParseObject(json) : nullptr;
            const auto root = tree ? tree->GetDictionary("frameTree") : nullptr;
            const auto frame = root ? root->GetDictionary("frame") : nullptr;
            const auto frame_id = frame ? frame->GetString("id").ToString() : std::string();
            if (frame_id.empty()) { self->FinishWebView2Sample(id, generation, action, false); return S_OK; }
            auto params = CefDictionaryValue::Create();
            params->SetString("frameId", frame_id);
            params->SetString("worldName", "sol-protected-media");
            const HRESULT created = surface.webview->CallDevToolsProtocolMethod(L"Page.createIsolatedWorld", Json(params).c_str(),
                Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
                    [weak, id, generation, action, value](HRESULT result, LPCWSTR json) -> HRESULT {
                      const auto self = weak.lock();
                      if (!self || !self->webview2_ || !self->webview2_->surfaces.contains(id)) return S_OK;
                      auto& surface = self->webview2_->surfaces[id];
                      if (surface.generation != generation) return S_OK;
                      const auto world = SUCCEEDED(result) ? ParseObject(json) : nullptr;
                      const int context = world && world->GetType("executionContextId") == VTYPE_INT ? world->GetInt("executionContextId") : 0;
                      if (context <= 0) { self->FinishWebView2Sample(id, generation, action, false); return S_OK; }
                      surface.context = context;
                      surface.context_generation = generation;
                      self->EvaluateWebView2Media(id, generation, context, action, value);
                      return S_OK;
                    }).Get());
            if (FAILED(created)) self->FinishWebView2Sample(id, generation, action, false);
            return S_OK;
          }).Get());
  if (FAILED(started)) FinishWebView2Sample(id, generation, action, false);
}

void ProtectedMediaHost::EvaluateWebView2Media(int id, int generation, int context, const std::string& action, double value) {
  const auto tab = tabs_.find(id);
  if (tab == tabs_.end() || !webview2_ || !webview2_->surfaces.contains(id)) return;
  auto& surface = webview2_->surfaces[id];
  const std::string code = std::string("(") + kMediaScript + ")(..." +
      Json(MediaArguments(*tab->second.service, surface.audible, action, value)) + ")";
  auto params = CefDictionaryValue::Create();
  params->SetString("expression", code);
  params->SetInt("contextId", context);
  params->SetBool("awaitPromise", true);
  params->SetBool("returnByValue", true);
  // As the helper: play, previous and next count as the person's own gesture.
  params->SetBool("userGesture", action == "toggle" || action == "previous" || action == "next");
  const auto weak = weak_from_this();
  const HRESULT started = surface.webview->CallDevToolsProtocolMethod(L"Runtime.evaluate", Json(params).c_str(),
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
          [weak, id, generation, action](HRESULT result, LPCWSTR json) -> HRESULT {
            const auto self = weak.lock();
            const auto tab = self ? self->tabs_.find(id) : decltype(self->tabs_.end()){};
            if (!self || !self->webview2_ || tab == self->tabs_.end() || !self->webview2_->surfaces.contains(id)) return S_OK;
            auto& surface = self->webview2_->surfaces[id];
            if (surface.generation != generation) return S_OK;
            const auto answer = SUCCEEDED(result) ? ParseObject(json) : nullptr;
            const auto evaluated = answer ? answer->GetDictionary("result") : nullptr;
            if (!evaluated || answer->HasKey("exceptionDetails")) {
              surface.context = 0;  // The world may be gone with its document; the next sample makes another.
              self->FinishWebView2Sample(id, generation, action, false);
              return S_OK;
            }
            LPWSTR source = nullptr;
            const bool on_player = surface.webview && SUCCEEDED(surface.webview->get_Source(&source)) &&
                OnPlayer(*tab->second.service, Take(source));
            if (on_player) {
              auto event = Event(id, "media");
              if (evaluated->GetType("value") == VTYPE_DICTIONARY) {
                auto state = evaluated->GetDictionary("value")->Copy(false);
                state->SetBool("muted", surface.muted);
                event->SetDictionary("state", state);
              }
              self->Handle(event);
            }
            self->FinishWebView2Sample(id, generation, action, true);
            return S_OK;
          }).Get());
  if (FAILED(started)) FinishWebView2Sample(id, generation, action, false);
}

void ProtectedMediaHost::FinishWebView2Sample(int id, int generation, const std::string& action, bool ok) {
  if (!webview2_ || !webview2_->surfaces.contains(id)) return;
  auto& surface = webview2_->surfaces[id];
  if (action.empty() && surface.generation == generation) surface.sampling = false;
  // A failed action may have changed the page anyway; Sol reads the state again.
  if (!ok && !action.empty()) Handle(Event(id, "refresh"));
}
}  // namespace red
