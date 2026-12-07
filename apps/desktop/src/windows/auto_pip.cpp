#include "windows/auto_pip.h"
#include "windows/embedded_content.h"
#include "app/preferences.h"
#include "app/session.h"
#include "site/site_settings.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"

namespace red {
namespace {
// When the page is left (still shown: parked outside the window, see
// EmbeddedContent::HidePage), its playing video is chosen: one with sound first, then the
// largest. YouTube's preview players never qualify (even with sound); a muted video qualifies
// only as the page's main player (at least half the viewport wide), so a muted stream (Twitch)
// pops out while feed previews do not. It enters PiP at once, before the page is hidden:
// Chromium pauses a hidden page's muted video, and Twitch tears its stream down on that pause.
// The element is remembered under a registry symbol so only this PiP is closed on return (a
// PiP the user opened stays). The promise settles when PiP is open or nothing qualified.
std::string EnterScript() {
  return std::string("(()=>{const key=Symbol.for('red.autoPip'),cancel=Symbol.for('red.autoPipCancel');delete window[cancel];"
                     "const box=v=>v.getBoundingClientRect(),area=v=>{const r=box(v);return r.width*r.height;},"
                     "sound=v=>!v.muted&&v.volume>0,wide=v=>box(v).width>=innerWidth/2;const preview=v=>!!v.closest('") +
         kVideoPreviewSelector + "');"
         "const v=[...document.querySelectorAll('video')].filter(v=>!v.paused&&!v.ended&&"
         "v.readyState>=2&&v.videoWidth>0&&!v.disablePictureInPicture&&!preview(v)&&(sound(v)||wide(v)))"
         ".sort((a,b)=>(sound(b)-sound(a))||area(b)-area(a))[0];"
         "if(!v||document.pictureInPictureElement||!document.pictureInPictureEnabled)return;"
         "return v.requestPictureInPicture().then(()=>{"
         // Shown again while PiP was opening: close it instead.
         "if(window[cancel]){delete window[cancel];document.exitPictureInPicture().catch(()=>{});return;}"
         "window[key]=v;if(v.paused)v.play().catch(()=>{});console.info('RED_AUTO_PIP:entered');return 'red-auto-pip-entered';})"
         ".catch(()=>{});})()";
}
constexpr char kExit[] =
    "(()=>{const key=Symbol.for('red.autoPip');const v=window[key];delete window[key];"
    "if(v&&document.pictureInPictureElement===v)document.exitPictureInPicture().catch(()=>{});"
    "else window[Symbol.for('red.autoPipCancel')]=true;})()";

constexpr char kToggle[] =
    "(()=>{if(document.pictureInPictureElement){document.exitPictureInPicture().catch(()=>{});return;}"
    "if(!document.pictureInPictureEnabled)return;"
    "const area=v=>{const r=v.getBoundingClientRect();return r.width*r.height;};"
    "const v=[...document.querySelectorAll('video')].filter(v=>v.readyState>=1&&v.videoWidth>0&&!v.disablePictureInPicture)"
    ".sort((a,b)=>(a.paused-b.paused)||area(b)-area(a))[0];"
    "if(v)v.requestPictureInPicture().catch(()=>{});})()";

void Evaluate(CefRefPtr<CefBrowser> page, const char* script, bool gesture = true) {
  auto params = CefDictionaryValue::Create();
  params->SetString("expression", script); params->SetBool("userGesture", gesture);
  page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", params);
}
}  // namespace
// Off by default; a site's own switch (site controls) overrides the default.
bool AutoPipEnabled(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  if (!state->session || !state->session->preferences || !SitePipIntegrationEnabled(state, page)) return false;
  const auto& prefs = state->session->preferences->Get();
  const auto site = prefs.auto_pip_sites.find(SiteOrigin(page));
  return site != prefs.auto_pip_sites.end() ? site->second : prefs.auto_pip;
}
bool SitePipIntegrationEnabled(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  const auto frame = page && page->IsValid() ? page->GetMainFrame() : nullptr;
  const auto provider = frame ? IntegrationForUrl(frame->GetURL().ToString()) : std::string{};
  return provider != "googleMeet" || BrowserIntegrationEnabled(state, provider);
}
void RefreshPipIntegrations(const std::shared_ptr<State>& state) {
  for (const auto& [id, page] : state->browsers) {
    if (!state->pip_buttons.contains(id) && !state->browser_profiles.contains(id)) continue;
    if (state->internal_pages.contains(id) || !page->IsValid()) continue;
    if (!SitePipIntegrationEnabled(state, page) && state->auto_pip_pages.erase(id)) Evaluate(page, kExit);
    InstallVideoPipButton(state, page);
  }
}

void TogglePictureInPicture(CefRefPtr<CefBrowser> page) { if (page && page->IsValid()) Evaluate(page, kToggle); }

void OnPageShown(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> shown) {
  // Back on a page whose PiP Sol opened, or is still opening (kExit then cancels it).
  if (shown && (state->auto_pip_pages.erase(shown->GetIdentifier()) |
                (state->embedded && state->embedded->HasPipHold(shown->GetIdentifier())))) Evaluate(shown, kExit);
}
bool BeginAutoPip(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> left) {
  if (!left || !left->IsValid() || !state->embedded || state->internal_pages.contains(left->GetIdentifier()) ||
      !AutoPipEnabled(state, left)) return false;
  // Not gated on Chromium's audible state: a muted stream (the user's own mute) still pops
  // out when it is the page's main player; the page script decides.
  const int id = left->GetIdentifier();
  state->embedded->HoldForPip(id);
  state->Record("auto_pip_requested");
  // Opening the PiP window takes a few frames; a page that does not answer is hidden anyway.
  state->embedded->EvaluateThen(left, EnterScript(), true, 800, [weak = std::weak_ptr<State>(state), id](std::string_view reply) {
    const auto s = weak.lock();
    if (!s || !s->embedded) return;
    // Only a PiP Sol opened is closed on return (and keeps the page from memory-pressure unloading).
    if (reply.find("red-auto-pip-entered") != std::string_view::npos) s->auto_pip_pages.insert(id);
    s->embedded->ReleasePipHold(id);
  });
  return true;
}
}  // namespace red
