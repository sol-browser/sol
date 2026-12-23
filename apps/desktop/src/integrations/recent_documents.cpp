#include "integrations/recent_documents.h"
#include "integrations/profile_cache.h"
#include "integrations/gmail_feed.h"
#include "integrations/providers.h"
#include "include/cef_parser.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include <set>
#include <cmath>
#include <cctype>

namespace red {
namespace {
using Dict = CefRefPtr<CefDictionaryValue>;
using List = CefRefPtr<CefListValue>;
using Clock = std::chrono::steady_clock;
constexpr size_t kBodyLimit = 4 * 1024 * 1024;
constexpr auto kFresh = std::chrono::seconds(60);

bool ValidId(const std::string& id) {
  if (id.size() != 32 && id.size() != 36) return false;
  for (size_t i = 0; i < id.size(); ++i) {
    if (id.size() == 36 && (i == 8 || i == 13 || i == 18 || i == 23)) {
      if (id[i] != '-') return false;
    } else if (!std::isxdigit(static_cast<unsigned char>(id[i]))) return false;
  }
  return true;
}

std::string Workspace(Dict root) {
  const auto records = root->GetDictionary("recordMap");
  const auto spaces = records ? records->GetDictionary("space") : nullptr;
  if (!spaces) return {};
  const auto views = records->GetDictionary("space_view");
  CefDictionaryValue::KeyList keys;
  if (views && views->GetKeys(keys)) for (const auto& key : keys) {
    auto view = views->GetDictionary(key);
    if (view) view = view->GetDictionary("value");
    if (view && view->HasKey("role") && view->HasKey("value")) view = view->GetDictionary("value");
    if (!view) continue;
    const auto id = view->GetString("space_id").ToString();
    if (ValidId(id) && spaces->HasKey(id)) return id;
  }
  keys.clear();
  if (spaces->GetKeys(keys)) for (const auto& key : keys) if (ValidId(key.ToString())) return key.ToString();
  return {};
}

List Documents(Dict root, const RecentProvider& provider) {
  const bool figma = provider.id == "figma";
  const auto data = figma ? root->GetDictionary("meta") : root;
  const auto files = data ? data->GetList(figma ? "recent_files" : "pages") : nullptr;
  if (!files || files->GetSize() > 10000) return nullptr;
  struct Row { std::string url, name; double time; };
  std::vector<Row> rows;
  for (size_t i = 0; i < files->GetSize(); ++i) {
    const auto file = files->GetDictionary(i);
    if (!file) continue;
    auto id = file->GetString(figma ? "key" : "id").ToString();
    double time = 0;
    if (figma) {
      if (id.empty() || id.size() > 128 || id.find_first_not_of(
          "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos) continue;
      auto stamp = file->GetString("touched_at").ToString();
      if (stamp.empty()) stamp = file->GetString("updated_at").ToString();
      if (stamp.size() > 20 && stamp[19] == '.' && stamp.back() == 'Z') stamp = stamp.substr(0,19) + "Z";
      time = static_cast<double>(gmail_feed_detail::IsoUtc(stamp).value_or(0));
    } else {
      if (!ValidId(id)) continue;
      std::erase(id, '-');
      time = file->GetType("visitedAt") == VTYPE_INT ? file->GetInt("visitedAt") : file->GetDouble("visitedAt");
    }
    auto url = (figma ? "https://www.figma.com/file/" : "https://" + provider.host + "/") + id;
    if (!RecentIntegrationPage(provider, url)) continue;
    auto name = file->GetString("name").ToString();
    if (name.size() > 400) {
      size_t end = 400;
      while (end && (name[end] & 0xc0) == 0x80) --end;
      name.resize(end);
    }
    rows.push_back({std::move(url), std::move(name), time > 0 && time <= 8.64e15 ? std::floor(time) : 0});
  }
  if (rows.empty() && files->GetSize()) return nullptr;
  std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.time > b.time; });
  auto list = CefListValue::Create();
  std::set<std::string> seen;
  for (const auto& row : rows) {
    if (!seen.insert(row.url).second) continue;
    auto item = CefDictionaryValue::Create();
    item->SetString("title", row.name);
    item->SetString("url", row.url);
    if (row.time) item->SetDouble("visitedAt", row.time);
    list->SetDictionary(list->GetSize(), item);
    if (list->GetSize() == 8) break;
  }
  return list;
}

class Client final : public CefURLRequestClient {
 public:
  using Done = std::function<void(int, Dict)>;
  explicit Client(Done done) : done_(std::move(done)) {}
  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    const auto response = request->GetResponse();
    const int status = response ? response->GetStatus() : 0;
    Dict root;
    if (!overflow_ && status == 200 && request->GetRequestStatus() == UR_SUCCESS) {
      const auto value = CefParseJSON(body_, JSON_PARSER_RFC);
      if (value && value->GetType() == VTYPE_DICTIONARY) root = value->GetDictionary();
    }
    CefPostTask(TID_UI, base::BindOnce([](Done done, int code, Dict data) {
      done(code, data);
    }, std::move(done_), status, root));
  }
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t count) override {
    if (count > kBodyLimit - body_.size()) { overflow_ = true; request->Cancel(); return; }
    body_.append(static_cast<const char*>(data), count);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override { return false; }
 private:
  Done done_;
  std::string body_;
  bool overflow_ = false;
  IMPLEMENT_REFCOUNTING(Client);
};
}  // namespace

RecentDocuments::RecentDocuments(std::string host, std::shared_ptr<IntegrationCache> cache)
    : host_(std::move(host)), cache_(cache) {
  if (cache) rows_ = cache->Files(host_);
  // A restored list is displayable immediately, but always due for validation.
  updated_ = Clock::now() - kFresh;
}
RecentDocuments::~RecentDocuments() {
  if (request_) request_->Cancel();
}

void RecentDocuments::Read(CefRefPtr<CefRequestContext> context, bool force, Reply done) {
  if (!force && !request_ && rows_ && Clock::now() - updated_ < kFresh) { done("account", rows_->Copy()); return; }
  if (!force && !request_ && !rows_ && !last_status_.empty() && Clock::now() - updated_ < std::chrono::seconds(10)) {
    done(last_status_, CefListValue::Create()); return;
  }
  if (pending_.size() >= 32) { done("unavailable", CefListValue::Create()); return; }
  pending_.push_back(std::move(done));
  if (!request_) Request(context, {});
}

void RecentDocuments::Request(CefRefPtr<CefRequestContext> context, const std::string& space) {
  const std::string origin = "https://" + host_;
  const auto provider = RecentIntegration(origin);
  if (!context || !provider || provider->host != host_ || (provider->id != "figma" && provider->id != "notion")) {
    Complete("unavailable"); return;
  }
  auto request = CefRequest::Create();
  request->SetFlags(UR_FLAG_ALLOW_STORED_CREDENTIALS | UR_FLAG_SKIP_CACHE | UR_FLAG_DISABLE_CACHE | UR_FLAG_STOP_ON_REDIRECT);
  request->SetHeaderByName("Accept", "application/json", true);
  if (provider->id == "figma") {
    request->SetURL("https://www.figma.com/api/recent_files");
    request->SetMethod("GET");
  } else {
    request->SetURL(origin + (space.empty() ? "/api/v3/loadUserContent" : "/api/v3/getRecentPageVisits"));
    request->SetMethod("POST");
    request->SetHeaderByName("Content-Type", "application/json", true);
    const std::string body = space.empty() ? "{}" : "{\"spaceId\":\"" + space + "\"}";
    auto element = CefPostDataElement::Create();
    element->SetToBytes(body.size(), body.data());
    auto post = CefPostData::Create();
    post->AddElement(element);
    request->SetPostData(post);
  }
  if (fixture_origin_.empty()) {
    request->SetFirstPartyForCookies(provider->id == "figma" ? "https://www.figma.com/" : origin + "/");
  } else {
    const auto url = request->GetURL().ToString();
    request->SetURL(fixture_origin_ + url.substr(url.find('/', 8)));
    request->SetFlags(UR_FLAG_SKIP_CACHE | UR_FLAG_STOP_ON_REDIRECT);
  }
  const int generation = ++generation_;
  auto client = new Client([weak = weak_from_this(), generation, context, policy = *provider, space](int code, Dict data) {
    const auto self = weak.lock();
    if (!self || generation != self->generation_) return;
    self->request_ = nullptr;
    if (code == 401 || code == 403 || (code >= 300 && code < 400)) { self->Complete("signedOut"); return; }
    if (!data) { self->Complete("unavailable"); return; }
    if (policy.id == "notion" && space.empty()) {
      const auto id = Workspace(data);
      if (id.empty()) self->Complete("unavailable");
      else self->Request(context, id);
      return;
    }
    const auto rows = Documents(data, policy);
    self->Complete(rows ? "account" : "unavailable", rows);
  });
  request_ = CefURLRequest::Create(request, client, context);
  if (!request_) { Complete("unavailable"); return; }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<RecentDocuments> weak, int expected) {
    const auto self = weak.lock();
    if (self && expected == self->generation_ && self->request_) {
      self->request_->Cancel();
      self->Complete("unavailable");
    }
  }, weak_from_this(), generation), 10000);
}

void RecentDocuments::Complete(const std::string& status, List rows) {
  ++generation_;
  request_ = nullptr;
  // Keep the last good snapshot on transient failure, never across sign-out.
  if (status != "unavailable" || !rows_) rows_ = rows;
  if (status == "account" || status == "signedOut") {
    if (const auto cache = cache_.lock()) cache->StoreFiles(host_, rows_);
  }
  last_status_ = status;
  updated_ = Clock::now();
  auto pending = std::move(pending_);
  pending_.clear();
  const auto snapshot = rows_;
  for (auto& done : pending) done(snapshot ? "account" : status, snapshot ? snapshot->Copy() : CefListValue::Create());
}
}  // namespace red
