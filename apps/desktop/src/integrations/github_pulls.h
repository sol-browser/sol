#pragma once
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "include/cef_urlrequest.h"
#include "workspace/live_folders.h"

namespace red {
struct State;
struct BrowsingProfile;

// UI thread. A GitHub Live Folder's two lists for one browsing profile, read from
// github.com's own search with that profile's cookies (docs/live-folders.md). Requests run
// in the browser process, only to github.com, as a github.com page would make them; nothing
// is written to disk. Only user-visible events ask (no timer): a fetch in progress is
// joined, and an answer is reused for two minutes unless forced or signed out.
class GitHubPulls : public std::enable_shared_from_this<GitHubPulls> {
 public:
  enum class Status { Ready, SignedOut, Failed };
  struct Answer {
    Status status = Status::Failed;
    std::vector<LivePull> review, mine;
    std::chrono::system_clock::time_point at;
    int http_status = 0;
  };
  using Callback = std::function<void(const Answer&)>;
  static constexpr std::chrono::seconds kReuse{120}, kTimeout{30};

  GitHubPulls(std::weak_ptr<State> state, std::shared_ptr<BrowsingProfile> profile)
      : state_(std::move(state)), profile_(std::move(profile)) {}
  void Get(bool force, Callback done);
  const std::optional<Answer>& last() const { return last_; }
  void Stop();
  void OnReply(int generation, int step, int status, std::string body, bool complete, bool redirected);
 private:
  void Start();
  void Ask(int step);
  void Finish(Answer answer);
  std::weak_ptr<State> state_;
  std::shared_ptr<BrowsingProfile> profile_;
  std::optional<Answer> last_;
  std::chrono::steady_clock::time_point last_at_;
  std::vector<Callback> waiting_;
  Answer pending_;
  CefRefPtr<CefURLRequest> request_;
  int generation_ = 0;
  bool running_ = false, stopped_ = false;
};
}  // namespace red
