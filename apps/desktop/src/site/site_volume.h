#pragma once
#include <functional>
#include <map>
#include <string>
#include "app/state.h"
namespace red {
// Per-site tab volume (engine patch red_22, CefBrowserHost::SetAudioVolume).
// Saved in Preferences as a percent per origin, 0 to 200; 100 is never stored.
// A page gets its site's volume when it commits a navigation (Client::OnAddressChange),
// and every page of a site in this window when the site's volume changes.
constexpr int kSiteVolumeMin = 0, kSiteVolumeMax = 200, kSiteVolumeDefault = 100;
constexpr size_t kSiteVolumeSitesMax = 500;
// Whether this build's engine can set a tab's volume.
bool SiteVolumeAvailable();
// The http(s) origin of |url| as Sol keys sites ("https://host[:port]/"), else empty.
std::string SiteVolumeOrigin(const std::string& url);
int SiteVolumePercent(const std::map<std::string, int>& sites, const std::string& origin);
// Applies the saved volume of |url|'s site to |browser| (100 for other pages).
void ApplySiteVolume(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> browser, const std::string& url);
// Sets |percent| on every page of |origin| in this window (not saved).
void ApplyVolumeToOrigin(const std::shared_ptr<State>& state, const std::string& origin, int percent);
// ApplyVolumeToOrigin, then saves it for the site (site controls and the tab menu). |done| gets
// 0, or an HTTP-like code and the reason.
void SaveSiteVolume(const std::shared_ptr<State>& state, const std::string& origin, int percent,
                    std::function<void(int, const std::string&)> done);
}  // namespace red
