#include "workspace/live_folders.h"

#include <algorithm>
#include "import/formats/json_lite.h"

namespace red {
namespace {
constexpr char kSearchBase[] = "https://github.com/search?type=pullrequests&q=";
// is:pr is:open archived:false <who> sort:updated-desc, URL-encoded.
constexpr char kReviewQuery[] = "is%3Apr+is%3Aopen+archived%3Afalse+review-requested%3A%40me+sort%3Aupdated-desc";
constexpr char kAuthoredQuery[] = "is%3Apr+is%3Aopen+archived%3Afalse+author%3A%40me+sort%3Aupdated-desc";

// GitHub owner and repository names: ASCII letters, digits, '-', '_' and '.'.
bool ValidName(const std::string& name, size_t max) {
  if (name.empty() || name.size() > max || name == "." || name == "..") return false;
  return std::all_of(name.begin(), name.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
  });
}
void AppendUtf8(std::string& out, unsigned code) {
  if (code < 0x80) out += static_cast<char>(code);
  else if (code < 0x800) { out += static_cast<char>(0xC0 | (code >> 6)); out += static_cast<char>(0x80 | (code & 0x3F)); }
  else if (code < 0x10000) {
    out += static_cast<char>(0xE0 | (code >> 12)); out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (code >> 18)); out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F)); out += static_cast<char>(0x80 | (code & 0x3F));
  }
}
}  // namespace

std::string LivePullUrl(const LivePull& pull) {
  return "https://github.com/" + pull.owner + "/" + pull.repo + "/pull/" + std::to_string(pull.number);
}
std::string GitHubReviewSearchUrl() { return std::string(kSearchBase) + kReviewQuery; }
std::string GitHubAuthoredSearchUrl() { return std::string(kSearchBase) + kAuthoredQuery; }

std::string GitHubChecksSearchUrl(std::string_view status) {
  if (status != "success" && status != "pending" && status != "failure") return {};
  return std::string(kSearchBase) + "is%3Apr+is%3Aopen+archived%3Afalse+involves%3A%40me+sort%3Aupdated-desc+status%3A" + std::string(status);
}

std::string PlainSearchTitle(std::string_view html, size_t max_bytes) {
  std::string text;
  for (size_t i = 0; i < html.size(); ++i) {
    const char c = html[i];
    if (c == '<') {  // Highlight markup (<em>); a stray '<' with no '>' is kept.
      const auto close = html.find('>', i);
      if (close != std::string_view::npos) { i = close; continue; }
    }
    if (c == '&') {
      const auto end = html.find(';', i);
      if (end != std::string_view::npos && end - i <= 10) {
        const auto name = html.substr(i + 1, end - i - 1);
        unsigned code = 0;
        if (name == "amp") code = '&'; else if (name == "lt") code = '<'; else if (name == "gt") code = '>';
        else if (name == "quot") code = '"'; else if (name == "apos") code = '\'';
        else if (name.size() > 1 && name[0] == '#') {
          const bool hex = name[1] == 'x' || name[1] == 'X';
          for (size_t k = hex ? 2 : 1; k < name.size(); ++k) {
            const char d = name[k];
            const int digit = d >= '0' && d <= '9' ? d - '0' : hex && d >= 'a' && d <= 'f' ? d - 'a' + 10 :
                              hex && d >= 'A' && d <= 'F' ? d - 'A' + 10 : -1;
            if (digit < 0 || code > 0x10FFFF) { code = 0; break; }
            code = code * (hex ? 16 : 10) + static_cast<unsigned>(digit);
          }
          if (code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) code = 0;
        }
        if (code >= 0x20) { AppendUtf8(text, code); i = end; continue; }
        if (code == '\t' || code == '\n' || code == '\r') { text += ' '; i = end; continue; }
      }
    }
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) text += ' ';
    else text += c;
  }
  std::string out;
  for (const char c : text) {
    if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
    out += c;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  if (out.size() > max_bytes) {
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;  // Not inside a code point.
    out.resize(cut);
    while (!out.empty() && out.back() == ' ') out.pop_back();
  }
  return out;
}

std::optional<GitHubPullSearch> ParseGitHubPullSearch(std::string_view json) {
  if (json.empty() || json.size() > kLiveMaxBody) return std::nullopt;
  const auto root = importer::ParseJson(json);
  if (!root || !root->IsObject()) return std::nullopt;
  const auto* payload = root->Get("payload");
  const auto* route = payload && payload->IsObject() ? payload->Get("blackbirdSearchRoute") : nullptr;
  if (!route || !route->IsObject()) return std::nullopt;
  const auto* logged_in = route->Get("logged_in");
  if (!logged_in || logged_in->type != importer::Json::Type::Bool) return std::nullopt;
  GitHubPullSearch result;
  result.logged_in = logged_in->boolean;
  const auto* results = route->Get("results");
  if (!results) return result.logged_in ? std::nullopt : std::optional(result);
  if (!results->IsArray()) return std::nullopt;
  for (const auto& item : results->items) {
    if (result.pulls.size() >= kLiveMaxRows) break;
    if (!item.IsObject() || item.Str("state") != "open" || item.Flag("merged")) continue;
    const auto* repo = item.Get("repo");
    const auto* repository = repo && repo->IsObject() ? repo->Get("repository") : nullptr;
    if (!repository || !repository->IsObject()) continue;
    LivePull pull;
    pull.owner = repository->Str("owner_login"); pull.repo = repository->Str("name");
    const auto number = item.Int("number", 0);
    if (!ValidName(pull.owner, 39) || !ValidName(pull.repo, 100) || number < 1 || number > 1'000'000'000) continue;
    pull.number = static_cast<int>(number);
    pull.title = PlainSearchTitle(item.Str("hl_title"));
    if (pull.title.empty()) pull.title = "#" + std::to_string(pull.number);
    pull.draft = item.Str("reviewable_state") == "draft";
    pull.author = PlainSearchTitle(item.Str("author_name"), 80);
    if (const auto* status = item.Get("status"); status && status->IsObject())
      pull.status = PlainSearchTitle(status->Str("name"), 64);
    const auto comments = item.Int("num_comments", -1);
    if (comments >= 0 && comments <= 1000000) pull.comments = static_cast<int>(comments);
    result.pulls.push_back(std::move(pull));
  }
  return result;
}

std::set<std::string> NextLiveNewKeys(const std::set<std::string>& shown_before, const std::set<std::string>& current,
                                      const std::set<std::string>& new_before, bool first_answer) {
  std::set<std::string> result;
  if (first_answer) return result;
  for (const auto& key : current)
    if (!shown_before.contains(key) || new_before.contains(key)) result.insert(key);
  return result;
}
}  // namespace red
