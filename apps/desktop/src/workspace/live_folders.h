#pragma once
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace red {
// Live Folders (docs/live-folders.md): a Pinned folder whose rows come from a source.
// A folder is live when its glyph (TreeNode::icon) is a reserved "live-" name, so the
// marker travels with the tree (other windows, sync, Space export, archive, undo) and an
// older build shows a plain folder. Only native code sets or clears these names.
inline constexpr std::string_view kLiveGitHubIcon = "live-github";
inline bool IsLiveFolderIcon(std::string_view icon) { return icon.starts_with("live-"); }

// One open pull request from GitHub's search (CEF-free; workspace/live_folders.cpp).
struct LivePull {
  std::string owner, repo, title;  // title: plain text, at most 300 bytes
  int number = 0;
  bool draft = false;
  std::string author, status, checks;
  int comments = -1;
  bool operator==(const LivePull&) const = default;
};
// "https://github.com/<owner>/<repo>/pull/<number>": the row's key and its tab's URL.
std::string LivePullUrl(const LivePull& pull);

// GitHub's own search page answers with the JSON its React app uses when asked for
// application/json (the signed-in session's cookies select the account). Undocumented:
// anything unexpected is a failed refresh, never a guess.
struct GitHubPullSearch {
  bool logged_in = false;
  std::vector<LivePull> pulls;  // Open, unmerged, valid names; GitHub's order; at most kLiveMaxRows.
};
inline constexpr size_t kLiveMaxRows = 25;
inline constexpr size_t kLiveMaxBody = 256 * 1024;
std::optional<GitHubPullSearch> ParseGitHubPullSearch(std::string_view json);
// The two searches: review requests, then the user's own pull requests.
std::string GitHubReviewSearchUrl();
std::string GitHubAuthoredSearchUrl();
std::string GitHubChecksSearchUrl(std::string_view status);

// "Ab<em>c</em> &amp; d" -> "Abc & d": tags removed, common entities decoded, whitespace
// collapsed, cut at |max_bytes| on a UTF-8 boundary.
std::string PlainSearchTitle(std::string_view html, size_t max_bytes = 300);

// Which rows are new to the user: none on the first answer (or the first after being
// signed out); afterwards the keys that were not shown before. A key stays new until its
// row is opened or leaves the lists.
std::set<std::string> NextLiveNewKeys(const std::set<std::string>& shown_before, const std::set<std::string>& current,
                                      const std::set<std::string>& new_before, bool first_answer);
}  // namespace red
