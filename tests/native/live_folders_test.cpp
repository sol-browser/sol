#include "workspace/live_folders.h"
#include <cstdio>
#include <string>

// Live Folders' CEF-free model (workspace/live_folders.h, docs/live-folders.md).
namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
}
std::string Result(const std::string& owner, const std::string& name, int number, const std::string& title,
                   const std::string& state = "open", bool merged = false, const std::string& reviewable = "ready") {
  return "{\"number\":" + std::to_string(number) + ",\"hl_title\":\"" + title + "\",\"state\":\"" + state +
         "\",\"merged\":" + (merged ? "true" : "false") + ",\"reviewable_state\":\"" + reviewable +
         "\",\"repo\":{\"repository\":{\"owner_login\":\"" + owner + "\",\"name\":\"" + name + "\"}}}";
}
std::string Page(bool logged_in, const std::string& results) {
  return "{\"meta\":{\"title\":\"Pull request search results\"},\"payload\":{\"blackbirdSearchRoute\":{\"type\":\"pullrequests\","
         "\"logged_in\":" + std::string(logged_in ? "true" : "false") + ",\"results\":[" + results + "]}}}";
}
}  // namespace

int main() {
  using red::ParseGitHubPullSearch;
  {
    const auto page = ParseGitHubPullSearch(Page(true,
        Result("sol-browser", "sol", 12, "Fix <em>sidebar</em> &amp; peek") + "," +
        Result("sol-browser", "cef", 7, "Draft work", "open", false, "draft") + "," +
        Result("a", "b", 3, "Merged", "open", true) + "," +
        Result("a", "b", 4, "Closed", "closed") + "," +
        Result("bad owner", "b", 5, "Space in owner") + "," +
        Result("a", "..", 6, "Dot repo") + "," +
        Result("a", "b", 0, "No number")));
    Check(page && page->logged_in, "a signed-in page parses");
    Check(page && page->pulls.size() == 2, "only open, unmerged pulls with valid names are kept");
    if (page && page->pulls.size() == 2) {
      Check(page->pulls[0].title == "Fix sidebar & peek", "highlight markup and entities become plain text");
      Check(!page->pulls[0].draft && page->pulls[1].draft, "reviewable_state draft marks a draft");
      Check(red::LivePullUrl(page->pulls[0]) == "https://github.com/sol-browser/sol/pull/12", "the row's URL");
    }
  }
  {
    const auto page = ParseGitHubPullSearch(
        "{\"payload\":{\"blackbirdSearchRoute\":{\"results\":[],\"logged_in\":false,\"sign_in_path\":\"/login\"}}}");
    Check(page && !page->logged_in && page->pulls.empty(), "signed out is an answer, not a failure");
  }
  Check(!ParseGitHubPullSearch("<!DOCTYPE html><html>"), "an HTML page is a failure");
  Check(!ParseGitHubPullSearch("{\"payload\":{}}"), "a missing route is a failure");
  Check(!ParseGitHubPullSearch("{\"payload\":{\"blackbirdSearchRoute\":{\"results\":[]}}}"), "a missing signed-in flag is a failure");
  Check(!ParseGitHubPullSearch("{\"payload\":{\"blackbirdSearchRoute\":{\"logged_in\":true}}}"), "signed in without results is a failure");
  Check(!ParseGitHubPullSearch(std::string(red::kLiveMaxBody + 1, ' ')), "an oversized body is refused");
  {
    std::string many;
    for (int i = 1; i <= 40; ++i) many += (i > 1 ? "," : "") + Result("o", "r", i, "PR");
    const auto page = ParseGitHubPullSearch(Page(true, many));
    Check(page && page->pulls.size() == red::kLiveMaxRows, "at most 25 rows per list");
  }
  Check(red::PlainSearchTitle("a&#39;b &#x263A; &bogus; c<d") == "a'b \xE2\x98\xBA &bogus; c<d", "numeric entities; unknown ones and a lone '<' stay");
  Check(red::PlainSearchTitle("  one\t\ttwo \n three  ") == "one two three", "whitespace collapses");
  Check(red::PlainSearchTitle("&#0;x&#xD800;y") == "&#0;x&#xD800;y", "control and surrogate references are not decoded");
  Check(red::PlainSearchTitle("\xC3\xA9\xC3\xA9\xC3\xA9", 3) == "\xC3\xA9", "the cut keeps whole code points");
  Check(red::GitHubReviewSearchUrl().starts_with("https://github.com/search?type=pullrequests&q=") &&
        red::GitHubReviewSearchUrl().find("review-requested%3A%40me") != std::string::npos, "review search URL");
  Check(red::GitHubChecksSearchUrl("failure").ends_with("status%3Afailure") &&
        red::GitHubChecksSearchUrl("pending").find("involves%3A%40me") != std::string::npos &&
        red::GitHubChecksSearchUrl("success+repo:other").empty(), "bounded check search URL");
  Check(red::GitHubAuthoredSearchUrl().find("author%3A%40me") != std::string::npos, "authored search URL");
  Check(red::IsLiveFolderIcon(red::kLiveGitHubIcon) && !red::IsLiveFolderIcon("star") && !red::IsLiveFolderIcon(""), "reserved glyph");
  {
    using red::NextLiveNewKeys;
    Check(NextLiveNewKeys({}, {"a", "b"}, {}, true).empty(), "the first answer marks nothing new");
    Check(NextLiveNewKeys({"a"}, {"a", "b"}, {}, false) == std::set<std::string>{"b"}, "a row that was not shown is new");
    Check(NextLiveNewKeys({"a", "b"}, {"a", "b"}, {"b"}, false) == std::set<std::string>{"b"}, "new stays new until opened");
    Check(NextLiveNewKeys({"a", "b"}, {"a"}, {"b"}, false).empty(), "a row that left is no longer new");
  }
  if (failures == 0) std::printf("live_folders: all checks passed\n");
  return failures == 0 ? 0 : 1;
}
