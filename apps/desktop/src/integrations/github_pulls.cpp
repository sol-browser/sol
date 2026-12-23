#include "integrations/github_pulls.h"

#include "app/browsing_profiles.h"
#include "app/state.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"

namespace red {
namespace {
// Steps: 0 review requests, 1 the user's own pull requests.
class SearchClient final : public CefURLRequestClient {
 public:
  SearchClient(std::weak_ptr<GitHubPulls> owner, int generation, int step)
      : owner_(std::move(owner)), generation_(generation), step_(step) {}
  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    const auto response = request->GetResponse();
    const int status = request->GetRequestStatus() == UR_SUCCESS && response ? response->GetStatus() : 0;
    // The answer must come from the search page itself: a redirect (sign-in, SSO) is not followed.
    const bool redirected = response && !response->GetURL().ToString().starts_with("https://github.com/search?");
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<GitHubPulls> weak, int generation, int step, int code,
                                          std::string data, bool complete, bool moved) {
      if (const auto owner = weak.lock()) owner->OnReply(generation, step, code, std::move(data), complete, moved);
    }, owner_, generation_, step_, status, body_, !overflow_, redirected));
  }
  void OnDownloadData(CefRefPtr<CefURLRequest>, const void* data, size_t length) override {
    if (overflow_ || body_.size() + length > kLiveMaxBody) { overflow_ = true; body_.clear(); return; }
    body_.append(static_cast<const char*>(data), length);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override { return false; }
 private:
  std::weak_ptr<GitHubPulls> owner_;
  const int generation_, step_;
  std::string body_;
  bool overflow_ = false;
  IMPLEMENT_REFCOUNTING(SearchClient);
};
}  // namespace

void GitHubPulls::Get(bool force, Callback done) {
  if (stopped_) return;
  if (done) waiting_.push_back(std::move(done));
  if (running_) return;
  // A signed-out answer is never reused, so signing in shows the rows at once.
  if (!force && last_ && last_->status != Status::SignedOut && std::chrono::steady_clock::now() - last_at_ < kReuse) {
    auto callbacks = std::move(waiting_); waiting_.clear();
    for (auto& callback : callbacks) callback(*last_);
    return;
  }
  Start();
}
void GitHubPulls::Stop() {
  stopped_ = true; running_ = false; ++generation_; waiting_.clear();
  if (request_) { request_->Cancel(); request_ = nullptr; }
}
void GitHubPulls::Start() {
  running_ = true; pending_ = {};
  const int generation = ++generation_;
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<GitHubPulls> weak, int g) {
    if (const auto self = weak.lock(); self && self->running_ && g == self->generation_) {
      if (self->request_) { self->request_->Cancel(); self->request_ = nullptr; }
      self->OnReply(g, -1, 0, {}, false, false);  // Timed out.
    }
  }, weak_from_this(), generation), static_cast<int64_t>(std::chrono::milliseconds(kTimeout).count()));
  Ask(0);
}
namespace {
constexpr const char* kSearchStages[] = {"review", "mine", "success", "pending", "failure"};
}
void GitHubPulls::Ask(int step) {
  const auto state = state_.lock();
  if (!state || !profile_ || !profile_->context) { OnReply(generation_, step, 0, {}, true, false); return; }
  if (state->probe) {
    // Probes never reach github.com: the probe supplies each list's answer (or none, a failure).
    const auto fixture = state->live_github_fixture.find(kSearchStages[step]);
    const bool known = fixture != state->live_github_fixture.end();
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<GitHubPulls> weak, int g, int s, bool ok, std::string body) {
      if (const auto self = weak.lock()) self->OnReply(g, s, ok ? 200 : 0, std::move(body), true, false);
    }, weak_from_this(), generation_, step, known, known ? fixture->second : std::string()));
    return;
  }
  auto request = CefRequest::Create();
  request->SetURL(step == 0 ? GitHubReviewSearchUrl() : step == 1 ? GitHubAuthoredSearchUrl() :
      GitHubChecksSearchUrl(kSearchStages[step]));
  request->SetMethod("GET");
  CefRequest::HeaderMap headers;
  headers.emplace("Accept", "application/json");
  request->SetHeaderMap(headers);
  // A github.com page asking github.com: the profile's cookies, SameSite ones included.
  request->SetFirstPartyForCookies("https://github.com/");
  request->SetReferrer("https://github.com/", REFERRER_POLICY_DEFAULT);
  request->SetFlags(UR_FLAG_ALLOW_STORED_CREDENTIALS | UR_FLAG_SKIP_CACHE | UR_FLAG_DISABLE_CACHE | UR_FLAG_STOP_ON_REDIRECT);
  request_ = CefURLRequest::Create(request, new SearchClient(weak_from_this(), generation_, step), profile_->context);
  if (!request_) OnReply(generation_, step, 0, {}, true, false);
}
void GitHubPulls::OnReply(int generation, int step, int status, std::string body, bool complete, bool redirected) {
  if (generation != generation_ || !running_ || stopped_) return;
  request_ = nullptr;
  pending_.http_status = status;
  const auto page = status == 200 && complete && !redirected && step >= 0 ? ParseGitHubPullSearch(body) : std::nullopt;
  if (status == 401 || redirected) {
    pending_.status = Status::SignedOut; pending_.review.clear(); pending_.mine.clear();
    Finish(std::move(pending_)); return;
  }
  // Optional check summaries may be rate limited. A timeout or error during
  // enrichment must not discard the two lists or claim missing checks passed.
  if (!page) { Finish(std::move(pending_)); return; }
  if (!page->logged_in) { pending_.status = Status::SignedOut; pending_.review.clear(); pending_.mine.clear(); Finish(std::move(pending_)); return; }
  if (step < 2) {
    (step == 0 ? pending_.review : pending_.mine) = page->pulls;
    if (step == 0) { Ask(1); return; }
    pending_.status = Status::Ready;
    if (pending_.review.empty() && pending_.mine.empty()) { Finish(std::move(pending_)); return; }
  } else {
    std::set<std::string> matched;
    for (const auto& pull : page->pulls) matched.insert(LivePullUrl(pull));
    for (auto* group : {&pending_.review, &pending_.mine})
      for (auto& pull : *group) if (matched.contains(LivePullUrl(pull))) pull.checks = kSearchStages[step];
  }
  if (step < 4) Ask(step + 1);
  else Finish(std::move(pending_));
}
void GitHubPulls::Finish(Answer answer) {
  ++generation_;  // Ends the timeout task for this fetch.
  running_ = false;
  answer.at = std::chrono::system_clock::now();
  // A failure keeps the rows of the last good answer (the folder shows them with an alert).
  if (answer.status == Status::Failed && last_ && last_->status == Status::Ready) {
    answer.review = last_->review; answer.mine = last_->mine;
  }
  last_ = answer; last_at_ = std::chrono::steady_clock::now();
  auto callbacks = std::move(waiting_); waiting_.clear();
  for (auto& callback : callbacks) callback(*last_);
}
}  // namespace red
