#pragma once
#include <cstdint>
#include <optional>
#include <filesystem>
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include "app/theme_palette.h"
#include "workspace/split_layout.h"

struct sqlite3;
namespace red {
inline bool ValidBrowsingProfileId(const std::string& id) {
  if (id == "default") return true;
  if (id.size() != 36) return false;
  for (size_t i = 0; i < id.size(); ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) { if (id[i] != '-') return false; }
    else if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) return false;
  }
  return true;
}
struct TreeNode {
  std::string id, parent, title, url;
  bool folder = false, pinned = false, expanded = true, favorite = false, archived = false;
  int position = 0;
  std::string page_title;  // Website title of url, if observed.
  bool custom_title = false;
  // Milliseconds since the Unix epoch when archived; 0 when not archived or
  // archived before schema v4 (unknown).
  int64_t archived_at = 0;
  int64_t last_active_at = 0;
  // When the page was last closed (unloaded or archived), ms since the epoch; 0 = never, or before schema v15.
  // Ctrl+Tab leaves out a tab closed after its last use (closed_at > last_active_at).
  int64_t closed_at = 0;
  // Space of a top-level Pinned/Today/archived entry (schema v6). Empty for
  // Favorites (shared by Spaces of one profile) and nested entries (their root's space).
  std::string space;
  std::string profile = "default";  // Owner of Favorites, which have no Space.
  bool x_badge_hidden = false;
  bool keep_loaded = false;  // The tab menu's "Keep loaded": never unloaded or archived on its own.
  // Folders only (schema v17): a glyph from the UI's folder icon catalog, by
  // name (ValidFolderIcon); empty = a plain folder. Pages keep it empty.
  std::string icon;
  bool operator==(const TreeNode&) const = default;
};
// "" or a catalog name: lowercase ASCII words joined by '-', at most 32 bytes.
// Native checks the shape only; the UI draws names it knows (folder-icons.ts).
inline bool ValidFolderIcon(const std::string& icon) {
  if (icon.empty()) return true;
  if (icon.size() > 32 || icon.front() == '-' || icon.back() == '-' || !(icon.front() >= 'a' && icon.front() <= 'z')) return false;
  for (size_t i = 0; i < icon.size(); ++i) {
    const char c = icon[i];
    if (c == '-' ? icon[i - 1] == '-' : !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
  }
  return true;
}
// An Arc-style Space: its own Pinned, Today and theme; Favorites are shared.
struct Space {
  std::string id, name, icon;  // icon: one emoji/letter, or empty (first letter of the name)
  int position = 0;
  std::string active_id;  // Last page shown in this space, when it still exists.
  int theme_hue = 307, theme_intensity = 100, theme_mode = 0, theme_noise = 0;
  std::optional<ThemePalette> theme_palette;
  std::string profile = "default";
  bool operator==(const Space&) const = default;
};
struct BrowsingProfileInfo {
  std::string id, name;
  bool operator==(const BrowsingProfileInfo&) const = default;
};
constexpr int kMaxSpaces = 24;
// Split View: 2-4 pages shown together. The anchor is the group's sidebar row;
// other non-Favorite members are hidden there and keep their own placement.
struct SplitGroup {
  std::string anchor, title;
  std::vector<std::string> pages;  // Slot order (2-4 entries), including the anchor.
  SplitNode layout;                // Slicing tree; its panes are slots of |pages|.
  bool linked = false;             // 2x2: the inner dividers move together.
  bool Contains(const std::string& id) const { return std::find(pages.begin(), pages.end(), id) != pages.end(); }
  int Slot(const std::string& id) const {
    const auto found = std::find(pages.begin(), pages.end(), id);
    return found == pages.end() ? -1 : static_cast<int>(found - pages.begin());
  }
  // A two-page group as schema 15 stored it: |ratio| is the leading pane.
  static SplitGroup Pair(std::string anchor, std::string other, bool vertical = false, bool reversed = false, int ratio = 5000) {
    SplitGroup group; group.anchor = anchor; group.pages = {std::move(anchor), std::move(other)};
    group.layout = TwoPaneSplitLayout(vertical, ratio, reversed); return group;
  }
  bool operator==(const SplitGroup&) const = default;
};
struct TreeSnapshot {
  std::int64_t revision = 0;
  std::string active_id;
  std::vector<TreeNode> nodes;
  int sidebar_width = 256;
  std::vector<Space> spaces;  // At least one, ordered by position.
  std::string active_space;
  std::vector<SplitGroup> splits;
  std::vector<SplitGroup> archived_splits;
  std::vector<BrowsingProfileInfo> profiles{{"default", "Default"}};
  const Space* ActiveSpace() const;
};
std::string BrowsingProfileId(const TreeSnapshot& tree, const std::string& node = "");
bool CanSelectInSpace(const TreeSnapshot& tree, const TreeNode& node, const Space& space);
// Per-entry field checks of ValidateSnapshot, for entries built outside the
// store (cloud sync). Structure (parents, positions, limits) is not checked.
bool ValidNodeFields(const TreeNode& node);
bool ValidSpaceFields(const Space& space);
bool ValidProfileName(const std::string& name);
// Sorted root + descendant IDs; empty for an unknown/non-folder root.
std::vector<std::string> FolderNodeIds(const TreeSnapshot& tree, const std::string& id);

enum class TreeAction { CreateFolder, CreateTab, Rename, AutomaticTitle, Move, Place, Pin, Expand, Activate, RemoveLeaf, RemoveFolder, SetUrl, Unload, Archive, Restore,
  CreateSpace, EditSpace, DeleteSpace, SwitchSpace, MoveSpace, MoveToSpace,
  CreateSplit, RemoveSplit, RenameSplit, LayoutSplit, AddSplitPane, RemoveSplitPane, SwapSplit, AutoArchive, CreateProfile, RenameProfile, SetSpaceProfile, ExportSpace, SetXBadgeHidden, SetKeepLoaded, SetFolderIcon,
  AddWelcomeFavorites, DeleteProfile };  // DeleteProfile: |id| goes; its Spaces and Favorites move to |profile|.
enum class SpaceDropMode { Before, After, Inside };
struct SpacePlacement {
  std::string target;
  SpaceDropMode mode;
  bool pinned;
};
struct WelcomeSite { const char* id; const char* name; const char* url; };
inline constexpr WelcomeSite kWelcomeSites[] = {
  {"gmail", "Gmail", "https://mail.google.com/"},
  {"youtube", "YouTube", "https://www.youtube.com/"},
  {"drive", "Drive", "https://drive.google.com/"},
  {"calendar", "Calendar", "https://calendar.google.com/"},
  {"chatgpt", "ChatGPT", "https://chatgpt.com/"},
  {"github", "GitHub", "https://github.com/"},
  {"notion", "Notion", "https://www.notion.so/"},
  {"reddit", "Reddit", "https://www.reddit.com/"},
  {"spotify", "Spotify", "https://open.spotify.com/"}
};
struct TreeCommand {
  TreeAction action;
  std::int64_t expected_revision = 0;
  std::string id, parent, title, url, section, next_active;
  std::optional<std::string> page_title;  // Native metadata for the new URL.
  std::string space, icon;  // Space commands; MoveToSpace target; native Activate of a Favorite in its profile. icon: also SetFolderIcon.
  std::string profile;
  std::vector<std::string> welcome_favorites;
  std::vector<std::string> spaces;  // Atomic initial assignment on CreateProfile.
  std::string after;  // CreateTab: a Today tab to open directly below (a link's opener); else first.
  std::string split_with;  // Native Peek adoption: atomically create Today + pair with this existing page.
  std::string split_source_url,split_source_title;  // Pinned/Favorite source is duplicated into Today.
  std::vector<std::string> confirmed_nodes;  // Native captured folder scope, checked again at commit.
  // SwitchSpace/DeleteSpace: when set, the space opens only on one of these (loaded pages), else empty.
  std::optional<std::vector<std::string>> live_nodes;
  int position = -1;  // Append; otherwise index after removing the moved node.
  bool value = false;
  bool reversed = false;  // New split placement, independent of orientation.
  // LayoutSplit/AddSplitPane: the complete canonical layout after the change (validated here).
  std::string layout;
  // SwapSplit: the second page (|parent| is the first); both empty swaps a two-page group.
  std::string split_pane;
  int64_t not_after = 0;  // Native auto-archive eligibility cutoff.
  std::optional<SpacePlacement> placement;  // MoveToSpace relative to a row, or append to a section.
};
struct SpaceMovePosition { std::string parent; int position; };
// Check before unloading live pages and resolve again against the tree in SQLite.
std::optional<SpaceMovePosition> ResolveSpacePlacement(const TreeSnapshot& tree, const TreeCommand& command);
struct TreeResult {
  int code = 0;
  std::string error, created_id;
  TreeSnapshot snapshot;
  explicit operator bool() const { return code == 0; }
};
// Collected only for an opt-in tab switch trace.
struct TreeApplyTiming {
  double begin_ms = 0, read_ms = 0, load_validation_ms = 0;
  double change_ms = 0, validation_ms = 0, write_ms = 0, commit_ms = 0;
};
// Single owning thread. No CEF, renderer, JSON or live-browser dependency.
class TreeStore {
 public:
  TreeStore() = default;
  ~TreeStore();
  TreeStore(const TreeStore&) = delete;
  TreeStore& operator=(const TreeStore&) = delete;
  TreeResult Open(const std::filesystem::path& path, std::string starter_locale = {}, bool fresh = false);
  TreeResult Read();
  // A selection already shown by the UI may survive an unrelated structural edit.
  TreeResult Apply(const TreeCommand& command, const TreeSnapshot* window = nullptr,
                   TreeApplyTiming* timing = nullptr, bool presented_selection = false);
  // |first_run|: the imported Spaces come first and Sol opens on them; its starter Space goes last.
  TreeResult Import(const TreeSnapshot& incoming, const std::filesystem::path& backup, bool first_run = false);
  // Replaces the tree with |next| (built by cloud sync from a snapshot at
  // |expected_revision|) in one transaction; 409 if the tree changed meanwhile.
  // Sidebar width is kept.
  TreeResult ApplySynced(const TreeSnapshot& next, std::int64_t expected_revision);
  static bool ValidateSnapshot(const TreeSnapshot& snapshot);
  // Metadata/preferences do not invalidate unrelated optimistic tree mutations.
  TreeResult SetPageTitle(const std::string& id, const std::string& url, const std::string& title);
  TreeResult SetSidebarWidth(int width);
  TreeResult TouchTabs(const std::map<std::string,int64_t>& activity);
  // The active space's theme.
  TreeResult SetTheme(int hue, int intensity, int mode, int noise, const std::string& space = "",
                      const std::optional<ThemePalette>& palette = std::nullopt);
 private:
  TreeResult Load(TreeApplyTiming* timing = nullptr);
  TreeResult Save(TreeResult result, const TreeSnapshot& before, TreeApplyTiming* timing = nullptr,
                  bool advance_revision = true);
  bool Exec(const char* sql);
  std::string starter_locale_;
  sqlite3* db_ = nullptr;
};
}  // namespace red
