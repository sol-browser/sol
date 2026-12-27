#include "site/site_volume.h"
#include <algorithm>
#include "app/preferences.h"
#include "app/session.h"
#include "include/cef_parser.h"
namespace red {
bool SiteVolumeAvailable() {
#ifdef RED_CEF_TAB_VOLUME
  return true;
#else
  return false;
#endif
}
std::string SiteVolumeOrigin(const std::string& url) {
  CefURLParts parts;
  if (url.empty() || !CefParseURL(url, parts)) return "";
  const auto scheme = CefString(&parts.scheme).ToString(), host = CefString(&parts.host).ToString();
  if ((scheme != "https" && scheme != "http") || host.empty()) return "";
  const auto port = CefString(&parts.port).ToString();
  return scheme + "://" + host + (port.empty() ? "" : ":" + port) + "/";
}
int SiteVolumePercent(const std::map<std::string, int>& sites, const std::string& origin) {
  const auto found = origin.empty() ? sites.end() : sites.find(origin);
  return found == sites.end() ? kSiteVolumeDefault : std::clamp(found->second, kSiteVolumeMin, kSiteVolumeMax);
}
namespace {
void SetVolume(CefRefPtr<CefBrowser> browser, int percent) {
#ifdef RED_CEF_TAB_VOLUME
  const double volume = percent / 100.0;
  // Only on a change: each call reaches the audio service.
  if (browser->GetHost()->GetAudioVolume() != volume) browser->GetHost()->SetAudioVolume(volume);
#else
  (void)browser; (void)percent;
#endif
}
}  // namespace
void ApplySiteVolume(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> browser, const std::string& url) {
  if (!SiteVolumeAvailable() || !browser || !state->session || !state->session->preferences) return;
  SetVolume(browser, SiteVolumePercent(state->session->preferences->Get().volume_sites, SiteVolumeOrigin(url)));
}
void ApplyVolumeToOrigin(const std::shared_ptr<State>& state, const std::string& origin, int percent) {
  if (!SiteVolumeAvailable() || origin.empty()) return;
  percent = std::clamp(percent, kSiteVolumeMin, kSiteVolumeMax);
  for (const auto& [id, browser] : state->browsers)
    if (browser && SiteVolumeOrigin(browser->GetMainFrame()->GetURL().ToString()) == origin) SetVolume(browser, percent);
}
void SaveSiteVolume(const std::shared_ptr<State>& state, const std::string& origin, int percent,
                    std::function<void(int, const std::string&)> done) {
  const auto preferences = state->session ? state->session->preferences : nullptr;
  if (!SiteVolumeAvailable() || origin.empty() || !preferences) { done(409, "Site volume is unavailable"); return; }
  percent = std::clamp(percent, kSiteVolumeMin, kSiteVolumeMax);
  ApplyVolumeToOrigin(state, origin, percent);
  auto next = preferences->Get();
  if (percent == kSiteVolumeDefault) next.volume_sites.erase(origin);
  else if (next.volume_sites.size() >= kSiteVolumeSitesMax && !next.volume_sites.contains(origin)) { done(409, "Too many sites with their own volume"); return; }
  else next.volume_sites[origin] = percent;
  preferences->Save(std::move(next), [done = std::move(done)](const std::string& failure) { done(failure.empty() ? 0 : 500, failure); });
}
}  // namespace red
