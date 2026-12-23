#pragma once
#include "include/cef_urlrequest.h"
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace red {
// Owned by one browsing profile, keyed by exact service origin. UI thread only.
// Figma starts on hover. Notion starts on explicit account selection. No timers run between hover requests.
class IntegrationCache;
class RecentDocuments : public std::enable_shared_from_this<RecentDocuments> {
 public:
  using Reply = std::function<void(const std::string&, CefRefPtr<CefListValue>)>;
  explicit RecentDocuments(std::string host, std::shared_ptr<IntegrationCache> cache = {});
  ~RecentDocuments();
  CefRefPtr<CefListValue> Cached() const { return rows_ ? rows_->Copy() : nullptr; }
  void Read(CefRefPtr<CefRequestContext> context, bool force, Reply done);
 private:
  void Request(CefRefPtr<CefRequestContext> context, const std::string& space);
  void Complete(const std::string& status, CefRefPtr<CefListValue> rows = nullptr);
  friend void ProbeRecentDocuments(const std::shared_ptr<struct State>&);
  std::string fixture_origin_;
  std::string host_;
  std::weak_ptr<IntegrationCache> cache_;
  std::vector<Reply> pending_;
  CefRefPtr<CefURLRequest> request_;
  CefRefPtr<CefListValue> rows_;
  std::chrono::steady_clock::time_point updated_;
  std::string last_status_;
  int generation_ = 0;
};
}  // namespace red
