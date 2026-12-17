#pragma once
#include "history/favicon_request.h"
#include "history/favicon_key.h"
#include <charconv>
#include <atomic>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
namespace red {
// Live documents select their own icon. A site fallback serves saved entries
// and history. Both share immutable PNGs with the trusted UI's IO requests.
class FaviconCache {
 public:
  struct Update { bool changed = false; bool seeded = false; };
  // A site icon that changed when its page closed: the caller saves |png| for |key|.
  struct Promoted { std::string key, png; };

  bool Seed(const std::string& host, const std::string& png) {
    std::lock_guard lock(mutex_);
    auto& site = sites_[host];
    if (site.fallback) return false;
    site.fallback = Intern(site, host, png);
    return true;
  }
  void StartDocument(int browser, const std::string& host) {
    std::lock_guard lock(mutex_);
    auto& page = pages_[browser];
    page.request.NewDocument();
    const auto site = sites_.find(host);
    page.icon = site == sites_.end() ? nullptr : site->second.fallback;
    page.key.clear();
  }
  std::optional<uint64_t> Begin(int browser, const std::string& url) {
    std::lock_guard lock(mutex_);
    return pages_[browser].request.Begin(url);
  }
  Update Complete(int browser, uint64_t token, const std::string& host, const std::string& png) {
    std::lock_guard lock(mutex_);
    const auto found = pages_.find(browser);
    if (found == pages_.end() || !found->second.request.Complete(token) || png.empty()) return {};
    auto& site = sites_[host];
    const auto icon = Intern(site, host, png);
    const Update result{found->second.icon != icon, !site.fallback};
    found->second.icon = icon;
    found->second.key = host;
    if (result.seeded) site.fallback = icon;
    return result;
  }
  // |entry|: the sidebar entry whose page closed while showing its own address. It keeps that
  // page's icon for this session, so a closed tab shows what it showed (several apps on one
  // origin, a site's per-page icons), not the first icon the site's key got.
  // The last icon the page loaded also becomes its site's icon: sites change their icon (X's
  // notification dot), and an unloaded tab must not go back to an older one. Returns that
  // icon when the site icon changed, for the caller to save.
  std::optional<Promoted> ForgetPage(int browser, const std::string& entry = {}, const std::string& address = {}) {
    std::lock_guard lock(mutex_);
    const auto found = pages_.find(browser);
    if (found == pages_.end()) return std::nullopt;
    const auto page = std::move(found->second);
    pages_.erase(found);
    if (!entry.empty() && page.icon) entries_[entry] = {address, page.icon};
    if (page.key.empty() || !page.icon) return std::nullopt;
    auto& site = sites_[page.key];
    if (site.fallback == page.icon) return std::nullopt;
    site.fallback = page.icon;
    return Promoted{page.key, page.icon->png};
  }
  void ForgetEntry(const std::string& entry) {
    std::lock_guard lock(mutex_);
    entries_.erase(entry);
  }
  // Only while the entry still has the address its page closed at.
  std::optional<std::string> EntryUrl(const std::string& entry, const std::string& address) const {
    std::lock_guard lock(mutex_);
    const auto found = entries_.find(entry);
    return found == entries_.end() || found->second.first != address ? std::nullopt : IconUrl(found->second.second);
  }
  std::optional<std::string> PageUrl(int browser) const {
    std::lock_guard lock(mutex_);
    const auto found = pages_.find(browser);
    return found == pages_.end() ? std::nullopt : IconUrl(found->second.icon);
  }
  std::optional<std::string> Url(const std::string& host) const {
    std::lock_guard lock(mutex_);
    const auto site = sites_.find(host);
    return site == sites_.end() ? std::nullopt : IconUrl(site->second.fallback);
  }
  // The site icon saved entries show for |host| (cloud sync sends it along).
  std::optional<std::string> FallbackPng(const std::string& host) const {
    std::lock_guard lock(mutex_);
    const auto site = sites_.find(host);
    return site == sites_.end() || !site->second.fallback ? std::nullopt : std::optional(site->second.fallback->png);
  }
  std::optional<std::string> PngForPath(std::string_view path) const {
    constexpr std::string_view prefix = "/favicon/";
    if (!path.starts_with(prefix)) return std::nullopt;
    path.remove_prefix(prefix.size());
    const auto slash = path.find('/');
    if (slash == std::string_view::npos) return std::nullopt;
    return Png(std::string(path.substr(0, slash)), path.substr(slash + 1));
  }

 private:
  std::optional<std::string> Png(const std::string& host, std::string_view key) const {
    if (key.size() < 2 || key.front() != 'v' || key[1] == '0') return std::nullopt;
    uint64_t version = 0;
    const auto end = key.data() + key.size();
    const auto parsed = std::from_chars(key.data() + 1, end, version);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
    std::lock_guard lock(mutex_);
    const auto site = sites_.find(host);
    if (site == sites_.end()) return std::nullopt;
    const auto entry = site->second.icons.find(version);
    const auto icon = entry == site->second.icons.end() ? nullptr : entry->second.lock();
    return icon ? std::optional(icon->png) : std::nullopt;
  }
  struct Icon { std::string png, url; };
  using IconPtr = std::shared_ptr<const Icon>;
  struct Site {
    IconPtr fallback;
    std::map<uint64_t, std::weak_ptr<const Icon>> icons;
  };
  // |key|: the site key of an icon the current document loaded itself; empty while it shows
  // its site's icon.
  struct Page { FaviconRequest request; IconPtr icon; std::string key; };
  static std::optional<std::string> IconUrl(const IconPtr& icon) {
    return icon ? std::optional(icon->url) : std::nullopt;
  }
  static IconPtr Intern(Site& site, const std::string& host, const std::string& png) {
    for (auto it = site.icons.begin(); it != site.icons.end();) {
      if (auto existing = it->second.lock()) {
        if (existing->png == png) return existing;
        ++it;
      } else {
        it = site.icons.erase(it);
      }
    }
    const auto version = ++next_version_;
    auto icon = std::make_shared<const Icon>(Icon{png, "sol://ui/favicon/" + host + "/v" + std::to_string(version)});
    site.icons.emplace(version, icon);
    return icon;
  }
  mutable std::mutex mutex_;
  inline static std::atomic<uint64_t> next_version_{0};
  std::map<std::string, Site> sites_;
  std::map<int, Page> pages_;
  std::map<std::string, std::pair<std::string, IconPtr>> entries_;  // Closed pages' address and icon by sidebar entry.
};
}  // namespace red
