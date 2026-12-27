#include "storage/tree_store.h"
#include "web_url.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <set>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <sqlite3.h>
#include "integrations/providers.h"
#include "trust_policy.h"
#include "workspace/tab_order.h"
#include "windows/workspace_layout.h"

namespace red {
namespace {
constexpr int kApplicationId = 0x52454442;
using StoreClock = std::chrono::steady_clock;
class StoreTimer {
 public:
  explicit StoreTimer(double* target) : target_(target) {
    if (target_) started_ = StoreClock::now();
  }
  ~StoreTimer() { Stop(); }
  void Stop() {
    if (!target_) return;
    *target_ = std::chrono::duration<double, std::milli>(StoreClock::now() - started_).count();
    target_ = nullptr;
  }
 private:
  double* target_;
  StoreClock::time_point started_;
};
TreeResult Error(int code, const char* message) { TreeResult r; r.code = code; r.error = message; return r; }
class Statement {
 public:
  Statement(sqlite3* db, const char* sql) { sqlite3_prepare_v2(db, sql, -1, &value, nullptr); }
  ~Statement() { sqlite3_finalize(value); }
  void Finish() { sqlite3_finalize(value); value = nullptr; }
  sqlite3_stmt* value = nullptr;
  void Text(int i, const std::string& text) { sqlite3_bind_text(value, i, text.data(), static_cast<int>(text.size()), SQLITE_TRANSIENT); }
};
std::string Text(sqlite3_stmt* statement, int column) {
  const auto* value = sqlite3_column_text(statement, column);
  return value ? std::string(reinterpret_cast<const char*>(value), sqlite3_column_bytes(statement, column)) : "";
}
bool SafeText(const std::string& value, size_t maximum, bool allow_empty = false) {
  return (allow_empty || value.find_first_not_of(" \t\r\n") != std::string::npos) && value.size() <= maximum &&
      std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
bool ValidSpaceName(const std::string& name) {
  return name.empty() || SafeText(name, 40);
}
bool SafeUrl(const std::string& url) {
  // Websites, extension pages, local files and exactly our own internal pages.
  return SafeText(url, 4096) && (HasWebScheme(url) || IsExtensionPageUrl(url) ||
                                 IsInternalPageUrl(url) || IsLocalFileUrl(url));
}
void SetDestination(TreeNode& node, const TreeCommand& command) {
  if (node.url != command.url) node.page_title.clear();
  if (!XNotificationSite(command.url)) node.x_badge_hidden = false;
  node.url = command.url;
  if (command.page_title) node.page_title = *command.page_title;
}
std::string NewId() {
  std::array<unsigned char, 16> bytes{};
  if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return "";
  bytes[6] = (bytes[6] & 15) | 64; bytes[8] = (bytes[8] & 63) | 128;
  constexpr char hex[] = "0123456789abcdef";
  std::string result;
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) result += '-';
    result += hex[bytes[i] >> 4]; result += hex[bytes[i] & 15];
  }
  return result;
}
TreeNode* Find(TreeSnapshot& tree, const std::string& id) {
  auto it = std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const auto& n) { return n.id == id; });
  return it == tree.nodes.end() ? nullptr : &*it;
}
const TreeNode* FindConst(const TreeSnapshot& tree, const std::string& id) {
  auto it = std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const auto& n) { return n.id == id; });
  return it == tree.nodes.end() ? nullptr : &*it;
}
Space* FindSpace(TreeSnapshot& tree, const std::string& id) {
  auto it = std::find_if(tree.spaces.begin(), tree.spaces.end(), [&](const auto& s) { return s.id == id; });
  return it == tree.spaces.end() ? nullptr : &*it;
}
// The space an entry belongs to: its top-level ancestor's; empty for Favorites.
std::string SpaceOf(const TreeSnapshot& tree, const TreeNode& node) {
  const TreeNode* current = &node;
  for (int depth = 0; current && !current->parent.empty() && depth < 64; ++depth) current = FindConst(tree, current->parent);
  return current && !current->favorite ? current->space : "";
}
// The page to show when entering |space|: the one last shown there, else its
// first Pinned/Today page, else none (an empty space). With |live|, only a page
// in it qualifies, so entering a space never loads a saved page by itself.
std::string SpaceLanding(const TreeSnapshot& tree, const Space& space, const std::optional<std::vector<std::string>>& live = std::nullopt) {
  const auto allowed = [&](const std::string& id) { return !live || std::find(live->begin(), live->end(), id) != live->end(); };
  if (const auto* last = FindConst(tree, space.active_id); last && !last->folder && !last->archived && allowed(last->id)) {
    const auto owner = SpaceOf(tree, *last);
    if (owner == space.id || owner.empty()) return last->id;
  }
  for (const auto& id : OrderedTabsForSpace(tree, space.id)) if (!FindConst(tree, id)->favorite && allowed(id)) return id;
  return "";
}
bool ValidSpaceTheme(const Space& s) {
  return s.theme_hue >= 0 && s.theme_hue <= 359 && s.theme_intensity >= 0 && s.theme_intensity <= 160 &&
         s.theme_mode >= 0 && s.theme_mode <= 2 && s.theme_noise >= 0 && s.theme_noise <= 100 &&
         (!s.theme_palette || ValidPalette(*s.theme_palette));
}
bool ValidIcon(const std::string& icon) {
  if(!SafeText(icon,128,true)||icon.find(' ')!=std::string::npos)return false;
  if(icon.empty())return true;
  if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,icon.data(),static_cast<int>(icon.size()),nullptr,0))return false;
  return std::count_if(icon.begin(),icon.end(),[](unsigned char c){return (c&0xc0)!=0x80;})<=16;
}
bool Valid(const TreeSnapshot& tree) {
  if (tree.nodes.size() > 10000 || tree.revision < 0 || tree.sidebar_width < kSidebarMinWidth || tree.sidebar_width > kSidebarMaxWidth) return false;
  if (tree.spaces.empty() || tree.spaces.size() > kMaxSpaces) return false;
  std::set<std::string> space_ids; std::set<int> space_positions;
  std::set<std::string> profiles;
  for (const auto& profile : tree.profiles)
    if (!ValidBrowsingProfileId(profile.id) || !SafeText(profile.name, 40) || !profiles.insert(profile.id).second) return false;
  if (!profiles.contains("default") || profiles.size() > 24) return false;
  for (const auto& s : tree.spaces)
    if (s.id.size() != 36 || !ValidSpaceName(s.name) || !ValidIcon(s.icon) || !ValidSpaceTheme(s) ||
        !profiles.contains(s.profile) || !space_ids.insert(s.id).second || !space_positions.insert(s.position).second) return false;
  if (*space_positions.rbegin() != static_cast<int>(tree.spaces.size()) - 1 || !space_ids.contains(tree.active_space)) return false;
  std::map<std::string, const TreeNode*> nodes;
  std::map<std::string, std::set<int>> positions;
  std::map<std::string,int> favorites;
  for (const auto& n : tree.nodes) {
    if (n.id.size() != 36 || !SafeText(n.title, 240) || !SafeText(n.page_title, 240, true) || n.position < 0 || n.last_active_at < 0 || n.closed_at < 0 ||
        (!n.folder && !SafeUrl(n.url)) || (n.folder && !n.url.empty()) ||
        !ValidFolderIcon(n.icon) || (!n.folder && !n.icon.empty()) ||
        (n.folder && (!n.pinned || n.favorite || n.archived)) ||
        (!n.parent.empty() && (!n.pinned || n.favorite || n.archived)) ||
        (n.favorite && (!n.pinned || n.folder || n.archived)) ||
        (n.archived && (n.pinned || n.favorite || n.folder || !n.parent.empty())) ||
        !profiles.contains(n.profile) || !nodes.emplace(n.id, &n).second || !positions[n.parent].insert(n.position).second) return false;
    if (n.parent.empty() && !n.favorite ? !space_ids.contains(n.space) : !n.space.empty()) return false;
    if (n.favorite) {
      ++favorites[n.profile];
      if (favorites[n.profile] > 12) return false;
    }
  }
  for (const auto& [parent, slots] : positions) {
    if (!slots.empty() && *slots.rbegin() != static_cast<int>(slots.size()) - 1) return false;
    if (!parent.empty() && (!nodes.contains(parent) || !nodes.at(parent)->folder)) return false;
  }
  for (const auto& n : tree.nodes) {
    std::set<std::string> ancestors;
    const TreeNode* current = &n;
    while (current) {
      if (!ancestors.insert(current->id).second || ancestors.size() > 64) return false;
      current = current->parent.empty() ? nullptr : nodes.at(current->parent);
    }
  }
  // Each page belongs to at most one live or archived group; members share the
  // anchor's profile and (unless a Favorite) its space; the anchor is no Favorite.
  std::set<std::string> split_members;
  auto valid_group = [&](const SplitGroup& split, bool archived) {
    const int count = static_cast<int>(split.pages.size());
    if (count < 2 || count > kMaxSplitPanes || !split.Contains(split.anchor) || !SafeText(split.title,240,true) ||
        !ValidSplitLayout(split.layout,count) || (split.linked && !LinkableSplitGrid(split.layout))) return false;
    const auto anchor = nodes.find(split.anchor);
    if (anchor == nodes.end() || (!archived && anchor->second->favorite)) return false;
    for (const auto& id : split.pages) {
      const auto page = nodes.find(id);
      if (page == nodes.end() || page->second->folder || !split_members.insert(id).second) return false;
      if (archived ? !page->second->archived || page->second->space != anchor->second->space :
          page->second->archived || BrowsingProfileId(tree,id) != BrowsingProfileId(tree,split.anchor) ||
          (!page->second->favorite && SpaceOf(tree,*page->second) != SpaceOf(tree,*anchor->second))) return false;
    }
    return true;
  };
  for (const auto& split : tree.splits) if (!valid_group(split,false)) return false;
  for (const auto& split : tree.archived_splits) if (!valid_group(split,true)) return false;
  if (tree.active_id.empty()) return true;
  if (!nodes.contains(tree.active_id) || nodes.at(tree.active_id)->folder || nodes.at(tree.active_id)->archived) return false;
  // The page on screen belongs to the space on screen (or is a Favorite).
  const auto owner = SpaceOf(tree, *nodes.at(tree.active_id));
  return (owner.empty() || owner == tree.active_space) && BrowsingProfileId(tree,tree.active_id) == BrowsingProfileId(tree);
}
void Normalize(TreeSnapshot& tree, const std::string& parent) {
  std::vector<TreeNode*> siblings;
  for (auto& node : tree.nodes) if (node.parent == parent) siblings.push_back(&node);
  std::sort(siblings.begin(), siblings.end(), [](auto a, auto b) { return a->position < b->position; });
  for (size_t i = 0; i < siblings.size(); ++i) siblings[i]->position = static_cast<int>(i);
}
bool MoveNode(TreeSnapshot& tree, TreeNode& node, const std::string& parent_id, int position) {
  if (node.id == parent_id) return false;
  auto* parent = Find(tree, parent_id);
  if (!parent_id.empty() && (!parent || !parent->folder)) return false;
  for (auto* ancestor = parent; ancestor; ancestor = Find(tree, ancestor->parent))
    if (ancestor->id == node.id) return false;
  const auto old_parent = node.parent;
  node.parent = "__moving__"; Normalize(tree, old_parent);
  const auto count = static_cast<int>(std::count_if(tree.nodes.begin(), tree.nodes.end(), [&](const auto& n) { return n.parent == parent_id; }));
  const int target = position == -1 ? count : position;
  if (target < 0 || target > count) return false;
  for (auto& other : tree.nodes) if (other.parent == parent_id && other.position >= target) ++other.position;
  node.parent = parent_id; node.position = target;
  if (parent) { node.pinned = true; node.favorite = false; }
  return true;
}
// Where a Today page taken out of a split lands: directly below |row| when that
// is a Today row too; at the top of Today (where new tabs open) when the group is
// pinned or in a folder. Pinned pages and Favorites keep their own place.
// split-model.ts (splitLanding) mirrors this for the sidebar's landing row.
bool PlaceBelow(TreeSnapshot& tree, const std::string& id, const std::string& row) {
  auto* page = Find(tree, id); const auto* anchor = FindConst(tree, row);
  if (!page || !anchor || page->archived || page->pinned || page->favorite || !page->parent.empty() || anchor->favorite) return true;
  if (anchor->pinned || !anchor->parent.empty()) return SpaceOf(tree, *anchor) != page->space || MoveNode(tree, *page, "", 0);
  if (page->space != anchor->space) return true;
  const int below = (anchor->position > page->position ? anchor->position - 1 : anchor->position) + 1;
  return MoveNode(tree, *page, "", below);
}
// Takes |id| out of a live group of three or more; false when the group must
// dissolve instead (two pages, or no other member can carry its sidebar row).
// |place|: the page stays open in the sidebar, so a Today page lands directly
// below the group, and a departing anchor hands its row to the next member.
bool DropSplitMember(TreeSnapshot& tree, SplitGroup& group, const std::string& id, bool place) {
  const int slot = group.Slot(id);
  if (slot < 0) return true;
  if (group.pages.size() <= 2) return false;
  const auto layout = RemoveSplitPane(group.layout, slot);
  if (!layout) return false;
  group.pages.erase(group.pages.begin() + slot); group.layout = *layout;
  group.linked = group.linked && LinkableSplitGrid(group.layout);
  if (id == group.anchor) {
    const auto next = std::find_if(group.pages.begin(), group.pages.end(), [&](const auto& page) {
      const auto* node = FindConst(tree, page); return node && !node->favorite && !node->archived; });
    if (next == group.pages.end()) return false;
    auto* old_anchor = Find(tree, id); auto* new_anchor = Find(tree, *next);
    // The group keeps its row: the next member takes the old anchor's place.
    if (place && old_anchor && new_anchor && !old_anchor->archived && old_anchor->pinned == new_anchor->pinned) {
      std::swap(old_anchor->parent, new_anchor->parent); std::swap(old_anchor->position, new_anchor->position);
      std::swap(old_anchor->space, new_anchor->space);
    }
    group.anchor = *next;
  }
  if (place && !PlaceBelow(tree, id, group.anchor)) return false;
  if (tree.active_id == id) tree.active_id = group.pages[std::min<size_t>(slot, group.pages.size() - 1)];
  return true;
}
// Taking one page out of a two-page group dissolves it the same way: the page
// that stays takes the group's row and the one taken out lands directly below.
bool RemoveFromPair(TreeSnapshot& tree, std::vector<SplitGroup>::iterator group, const std::string& id) {
  const auto other = group->pages[group->Slot(id) == 0 ? 1 : 0];
  auto* leaving = Find(tree, id); auto* staying = Find(tree, other);
  if (id == group->anchor && leaving && staying && !staying->favorite && !leaving->archived && leaving->pinned == staying->pinned) {
    std::swap(leaving->parent, staying->parent); std::swap(leaving->position, staying->position); std::swap(leaving->space, staying->space);
  }
  tree.splits.erase(group);
  if (!PlaceBelow(tree, id, other)) return false;
  if (tree.active_id == id) tree.active_id = other;
  return true;
}
}  // namespace

std::vector<std::string> FolderNodeIds(const TreeSnapshot& tree, const std::string& id) {
  const auto* root = FindConst(tree,id);
  if (!root || !root->folder || root->archived) return {};
  std::map<std::string,std::vector<std::string>> children;
  for (const auto& node : tree.nodes) children[node.parent].push_back(node.id);
  std::set<std::string> seen{id}; std::vector<std::string> pending{id};
  for (size_t i=0;i<pending.size();++i) for (const auto& child:children[pending[i]])
    if (seen.insert(child).second) pending.push_back(child);
  return {seen.begin(),seen.end()};
}

bool ValidNodeFields(const TreeNode& n) {
  return n.id.size() == 36 && SafeText(n.title, 240) && SafeText(n.page_title, 240, true) && n.position >= 0 &&
         (n.folder ? n.url.empty() : SafeUrl(n.url)) && ValidBrowsingProfileId(n.profile) &&
         ValidFolderIcon(n.icon) && (n.folder || n.icon.empty());
}
bool ValidSpaceFields(const Space& s) {
  return s.id.size() == 36 && ValidSpaceName(s.name) && ValidIcon(s.icon) && ValidSpaceTheme(s) && ValidBrowsingProfileId(s.profile);
}
bool ValidProfileName(const std::string& name) { return SafeText(name, 40); }

std::optional<SpaceMovePosition> ResolveSpacePlacement(const TreeSnapshot& tree, const TreeCommand& command) {
  const auto* source = FindConst(tree, command.id);
  if (!command.placement || !source || source->favorite || source->archived ||
      std::none_of(tree.spaces.begin(), tree.spaces.end(), [&](const auto& space) { return space.id == command.space; }))
    return std::nullopt;
  const auto& drop = *command.placement;
  if (source->folder && !drop.pinned) return std::nullopt;
  const bool inside = drop.mode == SpaceDropMode::Inside;
  if (drop.target.empty()) {
    if (!inside) return std::nullopt;
    return SpaceMovePosition{"", -1};
  }
  const auto* target = FindConst(tree, drop.target);
  if (!target || target == source || target->favorite || target->archived || SpaceOf(tree, *target) != command.space ||
      target->pinned != drop.pinned || (inside && !target->folder)) return std::nullopt;
  const auto& parent = inside ? target->id : target->parent;
  int parent_depth = 0;
  for (auto ancestor = FindConst(tree, parent); ancestor; ancestor = FindConst(tree, ancestor->parent)) {
    if (ancestor == source) return std::nullopt;
    ++parent_depth;
  }
  if (parent_depth >= 64) return std::nullopt;
  if (source->folder && parent_depth) {
    std::map<std::string, std::vector<std::string>> children;
    for (const auto& entry : tree.nodes) if (!entry.parent.empty()) children[entry.parent].push_back(entry.id);
    std::vector<std::pair<std::string, int>> pending{{source->id, parent_depth + 1}};
    // A valid parent can still push a deeply nested descendant past the limit.
    for (size_t i = 0; i < pending.size(); ++i) {
      const auto depth = pending[i].second;
      if (depth > 64) return std::nullopt;
      const auto found = children.find(pending[i].first);
      if (found != children.end()) for (const auto& child : found->second) pending.emplace_back(child, depth + 1);
    }
  }
  const int slot = inside ? -1 : target->position - (source->parent == parent && source->position < target->position)
      + (drop.mode == SpaceDropMode::After);
  return SpaceMovePosition{parent, slot};
}

const Space* TreeSnapshot::ActiveSpace() const {
  auto it = std::find_if(spaces.begin(), spaces.end(), [&](const auto& s) { return s.id == active_space; });
  return it == spaces.end() ? nullptr : &*it;
}
std::string BrowsingProfileId(const TreeSnapshot& tree, const std::string& id) {
  const auto* node = id.empty() ? nullptr : FindConst(tree, id);
  if (node) {
    for (int depth = 0; !node->parent.empty() && depth < 64; ++depth) {
      node = FindConst(tree, node->parent);
      if (!node) return "default";
    }
    if (node->favorite) return node->profile;
  }
  const auto space = std::find_if(tree.spaces.begin(), tree.spaces.end(), [&](const auto& s) { return s.id == (node ? node->space : tree.active_space); });
  return space == tree.spaces.end() ? "default" : space->profile;
}
TreeStore::~TreeStore() { if (db_) sqlite3_close(db_); }
bool TreeStore::ValidateSnapshot(const TreeSnapshot& snapshot) { return Valid(snapshot); }
bool CanSelectInSpace(const TreeSnapshot& tree, const TreeNode& node, const Space& space) {
  return !node.folder && !node.archived &&
      (node.favorite ? node.profile == space.profile : SpaceOf(tree, node) == space.id);
}
bool TreeStore::Exec(const char* sql) { return sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) == SQLITE_OK; }
namespace {
int RootEnd(const TreeSnapshot& tree) {
  int end = 0;
  for (const auto& node : tree.nodes) if (node.parent.empty()) end = std::max(end, node.position + 1);
  return end;
}
void AddGuides(TreeSnapshot& tree, const Space& space, bool uk) {
  auto folder = [&](const char* name, bool expanded, std::initializer_list<std::pair<const char*,const char*>> guides) {
    TreeNode root;
    root.id = NewId(); root.title = name; root.folder = root.pinned = true;
    root.expanded = expanded; root.space = space.id; root.profile = space.profile;
    root.position = RootEnd(tree);
    int position = 0;
    for (const auto& [slug, title] : guides) {
      const auto url = std::string("https://sol-browser.app/help/#") + slug;
      if (std::any_of(tree.nodes.begin(), tree.nodes.end(), [&](const auto& n) {
            return n.pinned && n.url == url && SpaceOf(tree, n) == space.id;
          })) continue;
      if (!position) tree.nodes.push_back(root);
      TreeNode page;
      page.id = NewId(); page.parent = root.id; page.pinned = page.custom_title = true;
      page.title = title; page.url = url; page.profile = space.profile; page.position = position++;
      tree.nodes.push_back(std::move(page));
    }
  };
  folder(uk ? "Знайомство із Sol" : "Getting started", true, {
    {"first-five-minutes", uk ? "Перші п’ять хвилин" : "Your first five minutes"},
    {"save-tabs", uk ? "Закріплені й обрані вкладки" : "Pinned tabs and Favorites"},
    {"spaces", uk ? "Як працюють простори" : "Create and switch Spaces"}});
  folder(uk ? "Можливості Sol" : "Explore Sol", false, {
    {"command-bar", uk ? "Панель команд" : "Command Bar"},
    {"split-view", uk ? "Розділений перегляд" : "Split View"},
    {"link-peek", uk ? "Перегляд посилань" : "Link Peek"}});
}
}  // namespace
TreeResult TreeStore::Open(const std::filesystem::path& path, std::string starter_locale, bool fresh) {
  if (db_) return Error(500, "Store already open");
  const auto encoded = path.u8string();
  if (sqlite3_open_v2(reinterpret_cast<const char*>(encoded.c_str()), &db_,
      SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
    return Error(500, "Cannot open workspace database");
  sqlite3_busy_timeout(db_, 1500);
  if (!Exec("PRAGMA foreign_keys=ON; PRAGMA trusted_schema=OFF; PRAGMA synchronous=EXTRA;"))
    return Error(500, "Cannot configure workspace database");
  Statement version(db_, "PRAGMA user_version"), app(db_, "PRAGMA application_id");
  if (!version.value || !app.value || sqlite3_step(version.value) != SQLITE_ROW || sqlite3_step(app.value) != SQLITE_ROW)
    return Error(500, "Cannot inspect workspace schema");
  const int schema = sqlite3_column_int(version.value, 0), application = sqlite3_column_int(app.value, 0);
  version.Finish(); app.Finish();
  if (schema > 17 ||(application != 0 && application != kApplicationId)) return Error(500, "Unsupported workspace schema");
  if (schema == 0) {
    Statement tables(db_, "SELECT count(*) FROM sqlite_schema WHERE name NOT LIKE 'sqlite_%'");
    if (!tables.value || sqlite3_step(tables.value) != SQLITE_ROW || sqlite3_column_int(tables.value, 0) != 0)
      return Error(500, "Refusing to adopt an unrelated database");
    tables.Finish();
    if (!Exec("BEGIN IMMEDIATE; CREATE TABLE nodes(id TEXT PRIMARY KEY, parent_id TEXT REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,"
        " kind INTEGER NOT NULL CHECK(kind IN(0,1)),title TEXT NOT NULL,url TEXT NOT NULL,position INTEGER NOT NULL CHECK(position>=0),"
        " pinned INTEGER NOT NULL CHECK(pinned IN(0,1)),expanded INTEGER NOT NULL CHECK(expanded IN(0,1)));"
        "CREATE TABLE state(singleton INTEGER PRIMARY KEY CHECK(singleton=1),revision INTEGER NOT NULL,active_id TEXT REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED);"
        "INSERT INTO state VALUES(1,0,NULL); PRAGMA application_id=1380271170; PRAGMA user_version=1; COMMIT;")) {
      Exec("ROLLBACK"); return Error(500, "Workspace migration failed");
    }
  } else if (application != kApplicationId) return Error(500, "Workspace identity mismatch");
  if (schema < 2 && !Exec("BEGIN IMMEDIATE; ALTER TABLE nodes ADD COLUMN favorite INTEGER NOT NULL DEFAULT 0 CHECK(favorite IN(0,1));"
      "ALTER TABLE nodes ADD COLUMN archived INTEGER NOT NULL DEFAULT 0 CHECK(archived IN(0,1));"
      "UPDATE nodes SET pinned=1 WHERE kind=1 OR parent_id IS NOT NULL; PRAGMA user_version=2; COMMIT;")) {
    Exec("ROLLBACK"); return Error(500, "Sidebar migration failed");
  }
  // v2 had no distinction between automatic and user names. Preserve existing
  // pinned names; new tabs (including future pins) follow their page by default.
  if (schema < 3 && !Exec("BEGIN IMMEDIATE; ALTER TABLE nodes ADD COLUMN page_title TEXT NOT NULL DEFAULT '';"
      "ALTER TABLE nodes ADD COLUMN custom_title INTEGER NOT NULL DEFAULT 0 CHECK(custom_title IN(0,1));"
      "UPDATE nodes SET custom_title=1 WHERE kind=0 AND pinned=1;"
      "ALTER TABLE state ADD COLUMN sidebar_width INTEGER NOT NULL DEFAULT 256 CHECK(sidebar_width BETWEEN 200 AND 480);"
      "PRAGMA user_version=3; COMMIT;")) {
    Exec("ROLLBACK"); return Error(500, "Page metadata migration failed");
  }
  // v4: when a tab was archived, so the Archive lists newest first. Entries
  // archived earlier keep 0 (unknown) and sort after dated ones.
  if (schema < 4 && !Exec("BEGIN IMMEDIATE; ALTER TABLE nodes ADD COLUMN archived_at INTEGER NOT NULL DEFAULT 0 CHECK(archived_at>=0);"
      "PRAGMA user_version=4; COMMIT;")) {
    Exec("ROLLBACK"); return Error(500, "Archive time migration failed");
  }
  // v5: the shell theme (hue, chroma percent, light/dark/system, grain).
  if (schema < 5 && !Exec("BEGIN IMMEDIATE;"
      "ALTER TABLE state ADD COLUMN theme_hue INTEGER NOT NULL DEFAULT 307 CHECK(theme_hue BETWEEN 0 AND 359);"
      "ALTER TABLE state ADD COLUMN theme_intensity INTEGER NOT NULL DEFAULT 100 CHECK(theme_intensity BETWEEN 0 AND 160);"
      "ALTER TABLE state ADD COLUMN theme_mode INTEGER NOT NULL DEFAULT 0 CHECK(theme_mode IN(0,1,2));"
      "ALTER TABLE state ADD COLUMN theme_noise INTEGER NOT NULL DEFAULT 0 CHECK(theme_noise BETWEEN 0 AND 100);"
      "PRAGMA user_version=5; COMMIT;")) {
    Exec("ROLLBACK"); return Error(500, "Theme migration failed");
  }
  // v6: Spaces. Everything so far becomes the first space ("Personal", with
  // the v5 theme); Favorites stay shared by every space.
  if (schema < 6) {
    const auto id = NewId();
    if (id.empty()) return Error(500, "Cannot generate space identity");
    bool ok = Exec("BEGIN IMMEDIATE;"
        "CREATE TABLE spaces(id TEXT PRIMARY KEY CHECK(length(id)=36),name TEXT NOT NULL,icon TEXT NOT NULL DEFAULT '',"
        " position INTEGER NOT NULL CHECK(position>=0),active_id TEXT,"
        " theme_hue INTEGER NOT NULL DEFAULT 307 CHECK(theme_hue BETWEEN 0 AND 359),"
        " theme_intensity INTEGER NOT NULL DEFAULT 100 CHECK(theme_intensity BETWEEN 0 AND 160),"
        " theme_mode INTEGER NOT NULL DEFAULT 0 CHECK(theme_mode IN(0,1,2)),"
        " theme_noise INTEGER NOT NULL DEFAULT 0 CHECK(theme_noise BETWEEN 0 AND 100));"
        "ALTER TABLE nodes ADD COLUMN space_id TEXT NOT NULL DEFAULT '';"
        "ALTER TABLE state ADD COLUMN active_space TEXT NOT NULL DEFAULT '';");
    auto run = [&](const char* sql) {
      Statement statement(db_, sql);
      if (!statement.value) return false;
      statement.Text(1, id);
      return sqlite3_step(statement.value) == SQLITE_DONE;
    };
    ok = ok && run("INSERT INTO spaces SELECT ?,'Personal','',0,active_id,theme_hue,theme_intensity,theme_mode,theme_noise FROM state WHERE singleton=1") &&
         run("UPDATE nodes SET space_id=? WHERE parent_id IS NULL AND favorite=0") &&
         run("UPDATE state SET active_space=? WHERE singleton=1") && Exec("PRAGMA user_version=6; COMMIT;");
    if (!ok) { Exec("ROLLBACK"); return Error(500, "Spaces migration failed"); }
  }
  if (schema < 7 && !Exec("BEGIN IMMEDIATE; CREATE TABLE splits("
      "anchor TEXT PRIMARY KEY REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,"
      "other TEXT NOT NULL UNIQUE REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,"
      "title TEXT NOT NULL DEFAULT '',ratio INTEGER NOT NULL CHECK(ratio BETWEEN 1000 AND 9000),"
      "vertical INTEGER NOT NULL CHECK(vertical IN(0,1)),reversed INTEGER NOT NULL CHECK(reversed IN(0,1)));"
      "PRAGMA user_version=7; COMMIT;")) {
    Exec("ROLLBACK"); return Error(500,"Split View migration failed");
  }
  if (schema < 8 && !Exec("BEGIN IMMEDIATE; ALTER TABLE nodes ADD COLUMN last_active_at INTEGER NOT NULL DEFAULT 0 CHECK(last_active_at>=0);"
      "UPDATE nodes SET last_active_at=CAST(strftime('%s','now') AS INTEGER)*1000;"
      "CREATE TABLE archived_splits(anchor TEXT PRIMARY KEY REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,"
      "other TEXT NOT NULL UNIQUE REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,title TEXT NOT NULL,"
      "ratio INTEGER NOT NULL CHECK(ratio BETWEEN 1000 AND 9000),vertical INTEGER NOT NULL CHECK(vertical IN(0,1)),reversed INTEGER NOT NULL CHECK(reversed IN(0,1)));"
      "PRAGMA user_version=8; COMMIT;")) { Exec("ROLLBACK"); return Error(500,"Activity migration failed"); }
  // Empty means legacy rendering. Only an explicit edit creates a v1 palette.
  if (schema < 9 && !Exec("BEGIN IMMEDIATE; ALTER TABLE spaces ADD COLUMN theme_palette TEXT NOT NULL DEFAULT '' CHECK(length(theme_palette)<=64);"
      "PRAGMA user_version=9; COMMIT;")) { Exec("ROLLBACK"); return Error(500,"Palette migration failed"); }
  // v10: Red became Sol; its own pages moved from red:// to sol://.
  if (schema < 10 && !Exec("BEGIN IMMEDIATE; UPDATE nodes SET url='sol://'||substr(url,7) WHERE url LIKE 'red://%';"
      "PRAGMA user_version=10; COMMIT;")) { Exec("ROLLBACK"); return Error(500,"Sol address migration failed"); }
  // Old pins could cache a title from an unrelated page. Their saved labels
  // remain usable until the title of the saved destination is observed again.
  if (schema < 11 && !Exec("BEGIN IMMEDIATE; UPDATE nodes SET page_title='' WHERE kind=0 AND pinned=1 AND page_title<>'';"
      "PRAGMA user_version=11; COMMIT;")) { Exec("ROLLBACK"); return Error(500,"Saved page title migration failed"); }
  if (schema < 12 && !Exec("BEGIN IMMEDIATE; CREATE TABLE browsing_profiles(id TEXT PRIMARY KEY,name TEXT NOT NULL);"
      "INSERT INTO browsing_profiles VALUES('default','Default');"
      "ALTER TABLE spaces ADD COLUMN profile_id TEXT NOT NULL DEFAULT 'default';"
      "ALTER TABLE nodes ADD COLUMN profile_id TEXT NOT NULL DEFAULT 'default';"
      "PRAGMA user_version=12; COMMIT;")) { Exec("ROLLBACK"); return Error(500,"Browsing profile migration failed"); }
  if (schema < 13 && !Exec("BEGIN IMMEDIATE; ALTER TABLE nodes ADD COLUMN x_badge_hidden INTEGER NOT NULL DEFAULT 0 CHECK(x_badge_hidden IN(0,1));"
      "PRAGMA user_version=13; COMMIT;")) { Exec("ROLLBACK"); return Error(500,"X badge preference migration failed"); }
  // v14: the sidebar may be narrower (150 DIP). SQLite cannot change a column
  // CHECK in place, so the one-row state table is rebuilt with every value
  // copied, inside one transaction (foreign keys are deferred until COMMIT).
  static_assert(kSidebarMinWidth == 150 && kSidebarMaxWidth == 480, "schema v14 stores the sidebar width range");
  if (schema < 14 && !Exec("BEGIN IMMEDIATE;"
      "CREATE TABLE state_v14(singleton INTEGER PRIMARY KEY CHECK(singleton=1),revision INTEGER NOT NULL,"
      "active_id TEXT REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,"
      "sidebar_width INTEGER NOT NULL DEFAULT 256 CHECK(sidebar_width BETWEEN 150 AND 480),"
      "theme_hue INTEGER NOT NULL DEFAULT 307 CHECK(theme_hue BETWEEN 0 AND 359),"
      "theme_intensity INTEGER NOT NULL DEFAULT 100 CHECK(theme_intensity BETWEEN 0 AND 160),"
      "theme_mode INTEGER NOT NULL DEFAULT 0 CHECK(theme_mode IN(0,1,2)),"
      "theme_noise INTEGER NOT NULL DEFAULT 0 CHECK(theme_noise BETWEEN 0 AND 100),"
      "active_space TEXT NOT NULL DEFAULT '');"
      "INSERT INTO state_v14(singleton,revision,active_id,sidebar_width,theme_hue,theme_intensity,theme_mode,theme_noise,active_space)"
      " SELECT singleton,revision,active_id,sidebar_width,theme_hue,theme_intensity,theme_mode,theme_noise,active_space FROM state;"
      "DROP TABLE state; ALTER TABLE state_v14 RENAME TO state;"
      "PRAGMA user_version=14; COMMIT;")) { Exec("ROLLBACK"); return Error(500,"Sidebar width migration failed"); }
  // v15: when a page was last closed, so Ctrl+Tab can leave out tabs closed since their last use.
  if (schema < 15 && !Exec("BEGIN IMMEDIATE; ALTER TABLE nodes ADD COLUMN closed_at INTEGER NOT NULL DEFAULT 0 CHECK(closed_at>=0);"
      "PRAGMA user_version=15; COMMIT;")) { Exec("ROLLBACK"); return Error(500,"Closed time migration failed"); }
  // v16: Split View holds 2-4 pages and a layout tree (workspace/split_layout.h).
  // Two-page groups convert exactly: the schema-15 ratio is the leading pane and
  // reversed puts the second page first. Older builds reject schema 16.
#define RED_SPLIT_V15_LAYOUT "(CASE vertical WHEN 1 THEN 'v(' ELSE 'h(' END)||ratio||(CASE reversed WHEN 1 THEN '*1,' ELSE '*0,' END)" \
    "||(10000-ratio)||(CASE reversed WHEN 1 THEN '*0)' ELSE '*1)' END)"
  if (schema < 16 && !Exec("BEGIN IMMEDIATE;"
      "CREATE TABLE split_groups(anchor TEXT PRIMARY KEY REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,"
      "title TEXT NOT NULL DEFAULT '',layout TEXT NOT NULL CHECK(length(layout) BETWEEN 1 AND 128),"
      "linked INTEGER NOT NULL DEFAULT 0 CHECK(linked IN(0,1)),archived INTEGER NOT NULL CHECK(archived IN(0,1)));"
      "CREATE TABLE split_members(page TEXT PRIMARY KEY REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,"
      "anchor TEXT NOT NULL REFERENCES split_groups(anchor) ON DELETE CASCADE DEFERRABLE INITIALLY DEFERRED,"
      "slot INTEGER NOT NULL CHECK(slot BETWEEN 0 AND 3),UNIQUE(anchor,slot));"
      "INSERT INTO split_groups SELECT anchor,title," RED_SPLIT_V15_LAYOUT ",0,0 FROM splits;"
      "INSERT INTO split_groups SELECT anchor,title," RED_SPLIT_V15_LAYOUT ",0,1 FROM archived_splits;"
      "INSERT INTO split_members SELECT anchor,anchor,0 FROM splits UNION ALL SELECT other,anchor,1 FROM splits;"
      "INSERT INTO split_members SELECT anchor,anchor,0 FROM archived_splits UNION ALL SELECT other,anchor,1 FROM archived_splits;"
      "DROP TABLE splits; DROP TABLE archived_splits;"
      "PRAGMA user_version=16; COMMIT;")) { Exec("ROLLBACK"); return Error(500,"Split View layout migration failed"); }
#undef RED_SPLIT_V15_LAYOUT
  // v17: a folder's glyph (TreeNode::icon). Older builds reject schema 17.
  if (schema < 17 && !Exec("BEGIN IMMEDIATE; ALTER TABLE nodes ADD COLUMN icon TEXT NOT NULL DEFAULT '' CHECK(length(icon)<=32);"
      "PRAGMA user_version=17; COMMIT;")) { Exec("ROLLBACK"); return Error(500,"Folder icon migration failed"); }
  // A tab kept loaded (TreeNode::keep_loaded). Still schema 17: older builds name their columns
  // and leave this one alone, so going back to 0.18.0 keeps working.
  Statement kept(db_, "SELECT 1 FROM pragma_table_info('nodes') WHERE name='keep_loaded'");
  const int kept_row = kept.value ? sqlite3_step(kept.value) : SQLITE_ERROR;
  kept.Finish();
  if (kept_row != SQLITE_ROW && (kept_row != SQLITE_DONE ||
      !Exec("ALTER TABLE nodes ADD COLUMN keep_loaded INTEGER NOT NULL DEFAULT 0 CHECK(keep_loaded IN(0,1))")))
    return Error(500, "Kept tab column unavailable");
  if (!Exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;")) return Error(500, "Cannot configure workspace journal");
  Statement check(db_, "PRAGMA quick_check(1)");
  if (!check.value || sqlite3_step(check.value) != SQLITE_ROW || Text(check.value, 0) != "ok")
    return Error(500, "Workspace integrity check failed");
  check.Finish();
  starter_locale_ = std::move(starter_locale);
  // Local only. A profile created without a Space may wait across restarts.
  if (!starter_locale_.empty() && !Exec("CREATE TABLE IF NOT EXISTS pending_guides("
      "profile TEXT PRIMARY KEY REFERENCES browsing_profiles(id) ON DELETE CASCADE DEFERRABLE INITIALLY DEFERRED)"))
    return Error(500, "Cannot prepare profile guides");
  if (fresh && !starter_locale_.empty() && schema == 0) {
    if (!Exec("BEGIN IMMEDIATE")) return Error(503, "Workspace database busy");
    auto result = Load();
    if (!result) { Exec("ROLLBACK"); return result; }
    const auto before = result.snapshot;
    AddGuides(result.snapshot, *before.ActiveSpace(), starter_locale_ == "uk");
    if (!Valid(result.snapshot)) { Exec("ROLLBACK"); return Error(500, "Invalid starter guides"); }
    return Save(std::move(result), before);
  }
  return Read();
}
TreeResult TreeStore::Load(TreeApplyTiming* timing) {
  StoreTimer read(timing ? &timing->read_ms : nullptr);
  TreeResult result;
  result.snapshot.profiles.clear();
  Statement profiles(db_, "SELECT id,name FROM browsing_profiles ORDER BY id");
  if (!profiles.value) return Error(500, "Browsing profiles unavailable");
  while (sqlite3_step(profiles.value) == SQLITE_ROW) result.snapshot.profiles.push_back({Text(profiles.value,0),Text(profiles.value,1)});
  Statement state(db_, "SELECT revision,active_id,sidebar_width,active_space FROM state WHERE singleton=1");
  if (!state.value || sqlite3_step(state.value) != SQLITE_ROW) return Error(500, "Workspace state unavailable");
  result.snapshot.revision = sqlite3_column_int64(state.value, 0);
  result.snapshot.active_id = Text(state.value, 1);
  result.snapshot.sidebar_width = sqlite3_column_int(state.value, 2);
  result.snapshot.active_space = Text(state.value, 3);
  Statement spaces(db_, "SELECT id,name,icon,position,coalesce(active_id,''),theme_hue,theme_intensity,theme_mode,theme_noise,theme_palette,profile_id FROM spaces ORDER BY position");
  if (!spaces.value) return Error(500, "Workspace spaces unavailable");
  while (sqlite3_step(spaces.value) == SQLITE_ROW) {
    Space space;
    space.id = Text(spaces.value, 0); space.name = Text(spaces.value, 1); space.icon = Text(spaces.value, 2);
    space.position = sqlite3_column_int(spaces.value, 3); space.active_id = Text(spaces.value, 4);
    space.theme_hue = sqlite3_column_int(spaces.value, 5); space.theme_intensity = sqlite3_column_int(spaces.value, 6);
    space.theme_mode = sqlite3_column_int(spaces.value, 7); space.theme_noise = sqlite3_column_int(spaces.value, 8);
    if (!DecodePalette(Text(spaces.value,9),space.theme_palette)) return Error(500,"Invalid saved palette");
    space.profile = Text(spaces.value,10);
    result.snapshot.spaces.push_back(std::move(space));
  }
  Statement nodes(db_, "SELECT id,coalesce(parent_id,''),kind,title,url,position,pinned,expanded,favorite,archived,page_title,custom_title,archived_at,space_id,last_active_at,profile_id,x_badge_hidden,closed_at,icon,keep_loaded FROM nodes ORDER BY coalesce(parent_id,''),position");
  if (!nodes.value) return Error(500, "Workspace nodes unavailable");
  int code;
  while ((code = sqlite3_step(nodes.value)) == SQLITE_ROW) {
    TreeNode node;
    node.id = Text(nodes.value, 0); node.parent = Text(nodes.value, 1); node.folder = sqlite3_column_int(nodes.value, 2) == 1;
    node.title = Text(nodes.value, 3); node.url = Text(nodes.value, 4); node.position = sqlite3_column_int(nodes.value, 5);
    node.pinned = sqlite3_column_int(nodes.value, 6) != 0; node.expanded = sqlite3_column_int(nodes.value, 7) != 0;
    node.favorite = sqlite3_column_int(nodes.value, 8) != 0; node.archived = sqlite3_column_int(nodes.value, 9) != 0;
    node.page_title = Text(nodes.value, 10); node.custom_title = sqlite3_column_int(nodes.value, 11) != 0;
    node.profile = Text(nodes.value, 15);
    node.archived_at = sqlite3_column_int64(nodes.value, 12);
    node.space = Text(nodes.value, 13);
    node.last_active_at = sqlite3_column_int64(nodes.value,14);
    node.x_badge_hidden = sqlite3_column_int(nodes.value, 16) != 0;
    node.closed_at = sqlite3_column_int64(nodes.value, 17);
    node.icon = Text(nodes.value, 18);
    node.keep_loaded = sqlite3_column_int(nodes.value, 19) != 0;
    result.snapshot.nodes.push_back(std::move(node));
  }
  if (code != SQLITE_DONE) return Error(500,"Invalid workspace tree");
  struct StoredSplit { SplitGroup group; std::string layout; bool archived = false; };
  std::map<std::string,StoredSplit> stored;
  Statement splits(db_,"SELECT anchor,title,layout,linked,archived FROM split_groups ORDER BY anchor");
  if (!splits.value) return Error(500,"Split views unavailable");
  while ((code = sqlite3_step(splits.value)) == SQLITE_ROW) {
    StoredSplit split; split.group.anchor = Text(splits.value,0); split.group.title = Text(splits.value,1);
    split.layout = Text(splits.value,2); split.group.linked = sqlite3_column_int(splits.value,3) != 0;
    split.archived = sqlite3_column_int(splits.value,4) != 0; stored[split.group.anchor] = std::move(split);
  }
  if (code != SQLITE_DONE) return Error(500,"Invalid split views");
  Statement members(db_,"SELECT page,anchor,slot FROM split_members ORDER BY anchor,slot");
  if (!members.value) return Error(500,"Split view members unavailable");
  while ((code = sqlite3_step(members.value)) == SQLITE_ROW) {
    const auto group = stored.find(Text(members.value,1));
    if (group == stored.end() || sqlite3_column_int(members.value,2) != static_cast<int>(group->second.group.pages.size()))
      return Error(500,"Invalid split view members");
    group->second.group.pages.push_back(Text(members.value,0));
  }
  if (code != SQLITE_DONE) return Error(500,"Invalid split view members");
  for (auto& [anchor,split] : stored) {
    const auto layout = ParseSplitLayout(split.layout,static_cast<int>(split.group.pages.size()));
    if (!layout) return Error(500,"Invalid split view layout");
    split.group.layout = *layout;
    (split.archived ? result.snapshot.archived_splits : result.snapshot.splits).push_back(std::move(split.group));
  }
  read.Stop();
  StoreTimer validation(timing ? &timing->load_validation_ms : nullptr);
  if (!Valid(result.snapshot)) return Error(500, "Invalid workspace tree");
  return result;
}
TreeResult TreeStore::Read() {
  if (!db_ || !Exec("BEGIN")) return Error(500, "Cannot read workspace");
  auto result = Load();
  if (!result || !Exec("COMMIT")) { Exec("ROLLBACK"); if (result) return Error(500, "Workspace read failed"); }
  return result;
}
TreeResult TreeStore::Apply(const TreeCommand& command, const TreeSnapshot* window, TreeApplyTiming* timing,
                            bool presented_selection) {
  StoreTimer begin(timing ? &timing->begin_ms : nullptr);
  if (!db_ || !Exec("BEGIN IMMEDIATE")) return Error(503, "Workspace database busy");
  begin.Stop();
  auto rollback = [&](int code, const char* message) { Exec("ROLLBACK"); return Error(code, message); };
  auto result = Load(timing);
  if (!result) return rollback(result.code, result.error.c_str());
  StoreTimer change(timing ? &timing->change_ms : nullptr);
  auto& tree = result.snapshot;
  const bool revision_changed = command.expected_revision != tree.revision;
  if (revision_changed) {
    if (!presented_selection || !window || command.action != TreeAction::Activate)
      return rollback(409, "Workspace changed; refresh and retry");
    const auto* shown_space = window->ActiveSpace();
    const auto* current_space = FindSpace(tree, window->active_space);
    const auto* target = FindConst(tree, command.id);
    if (!shown_space || !current_space || shown_space->profile != current_space->profile || !target ||
        (!command.space.empty() && command.space != current_space->id) || !CanSelectInSpace(tree, *target, *current_space))
      return rollback(409, "Workspace changed; refresh and retry");
  }
  const auto before = tree;
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  if (command.action == TreeAction::AutoArchive) {
    std::vector<std::string> ids{command.id};
    const auto group=std::find_if(tree.splits.begin(),tree.splits.end(),[&](const auto& s) { return s.Contains(command.id); });
    if (group!=tree.splits.end()) ids=group->pages;
    for (const auto& id:ids) {
      const auto* item=FindConst(tree,id);
      if (!item || item->folder || item->pinned || item->favorite || item->archived || !item->parent.empty() ||
          item->last_active_at<=0 || item->last_active_at>command.not_after) return rollback(409,"Tab is no longer idle Today");
    }
    if (group!=tree.splits.end()) { tree.archived_splits.push_back(*group); tree.splits.erase(group); }
    for (const auto& id:ids) {
      auto* item=Find(tree,id); item->archived=true; item->archived_at=now;
      if (tree.active_id==id) tree.active_id.clear();
      for (auto& space:tree.spaces) if (space.active_id==id) space.active_id.clear();
    }
    change.Stop();
    StoreTimer validation(timing ? &timing->validation_ms : nullptr);
    if (!Valid(tree)) return rollback(400,"Invalid automatic archive");
    validation.Stop();
    return Save(std::move(result), before, timing);
  }
  // The persistent tree is shared; selections belong to the command's window.
  // Validate the projection against current nodes before applying a mutation.
  if (window && FindSpace(tree, window->active_space)) {
    tree.active_space = window->active_space;
    tree.active_id = window->active_id;
    if (const auto* active = FindConst(tree, tree.active_id); !active || active->folder || active->archived ||
        (!SpaceOf(tree, *active).empty() && SpaceOf(tree, *active) != tree.active_space)) tree.active_id.clear();
    if (!revision_changed) for (auto& space : tree.spaces) for (const auto& saved : window->spaces)
      if (space.id == saved.id) space.active_id = saved.active_id;
  }
  auto node = Find(tree, command.id);
  // Where the entry lived before this command (MoveNode resets nesting).
  const std::string node_space = node ? SpaceOf(tree, *node) : "";
  const bool space_command = command.action == TreeAction::CreateSpace || command.action == TreeAction::EditSpace ||
      command.action == TreeAction::DeleteSpace || command.action == TreeAction::SwitchSpace || command.action == TreeAction::MoveSpace;
  const bool split_command = command.action >= TreeAction::CreateSplit && command.action <= TreeAction::SwapSplit;
  if (command.action == TreeAction::AddWelcomeFavorites) {
    const auto profile = BrowsingProfileId(tree);
    std::set<std::string> ids, urls;
    int count = 0;
    for (const auto& n : tree.nodes) if (n.favorite && n.profile == profile) {
      ++count; urls.insert(n.url);
    }
    for (const auto& id : command.welcome_favorites) {
      const auto site = std::find_if(std::begin(kWelcomeSites), std::end(kWelcomeSites),
          [&](const auto& entry) { return id == entry.id; });
      if (site == std::end(kWelcomeSites) || !ids.insert(id).second) return rollback(400, "Invalid welcome site");
      if (!urls.insert(site->url).second) continue;
      if (++count > 12) return rollback(409, "Too many Favorites");
      TreeNode n;
      n.id = NewId(); n.url = site->url; n.title = site->name; n.profile = profile;
      n.favorite = n.pinned = true; n.position = RootEnd(tree);
      tree.nodes.push_back(std::move(n));
    }
  } else if (command.action == TreeAction::CreateProfile) {
    if (tree.profiles.size() >= 24 || !SafeText(command.title,40)) return rollback(400,"Invalid profile name or profile limit reached");
    std::set<std::string> selected;
    for (const auto& space : command.spaces)
      if (!FindSpace(tree,space) || !selected.insert(space).second) return rollback(400,"Invalid profile Spaces");
    const auto id = NewId();
    if (id.empty()) return rollback(500,"Cannot generate profile identity");
    tree.profiles.push_back({id,command.title}); result.created_id = id;
    for (auto& space : tree.spaces) if (selected.contains(space.id)) {
      space.profile=id; space.active_id.clear();
      if (tree.active_space==space.id) tree.active_id.clear();
    }
  } else if (command.action == TreeAction::RenameProfile) {
    const auto profile = std::find_if(tree.profiles.begin(),tree.profiles.end(),[&](const auto& p) { return p.id == command.id; });
    if (profile == tree.profiles.end() || !SafeText(command.title,40)) return rollback(400,"Invalid profile");
    profile->name = command.title;
  } else if (command.action == TreeAction::DeleteProfile) {
    // Its Spaces and Favorites move to |command.profile|. Favorites beyond that
    // profile's 12 become Pinned tabs of its first Space (any first Space when it
    // has none), and leave their split views.
    const auto known = [&](const std::string& id) { return std::any_of(tree.profiles.begin(),tree.profiles.end(),[&](const auto& p) { return p.id == id; }); };
    if (command.id == "default" || command.id == command.profile || !known(command.id) || !known(command.profile))
      return rollback(400,"Choose another profile for this profile's Spaces");
    std::set<std::string> moved;
    // As SetSpaceProfile: a reassigned Space opens without a remembered page.
    for (auto& space : tree.spaces) if (space.profile == command.id) {
      space.profile = command.profile; space.active_id.clear();
      if (tree.active_space == space.id) tree.active_id.clear();
    }
    int favorites = static_cast<int>(std::count_if(tree.nodes.begin(),tree.nodes.end(),[&](const auto& n) { return n.favorite && n.profile == command.profile; }));
    std::vector<TreeNode*> leaving;
    for (auto& n : tree.nodes) if (n.profile == command.id) leaving.push_back(&n);
    std::sort(leaving.begin(),leaving.end(),[](auto a, auto b) { return a->position < b->position; });
    const auto destination = std::find_if(tree.spaces.begin(),tree.spaces.end(),[&](const auto& s) { return s.profile == command.profile; });
    const auto& overflow_space = destination != tree.spaces.end() ? destination->id : tree.spaces.front().id;
    std::set<std::string> demoted;
    for (auto* n : leaving) {
      n->profile = command.profile; moved.insert(n->id);
      if (!n->favorite) continue;
      if (favorites < 12) { ++favorites; continue; }
      n->favorite = false; n->space = overflow_space; demoted.insert(n->id);
    }
    std::erase_if(tree.splits,[&](const auto& split) {
      return std::any_of(split.pages.begin(),split.pages.end(),[&](const auto& page) { return demoted.contains(page); }); });
    for (auto& space : tree.spaces) if (moved.contains(space.active_id)) space.active_id.clear();
    if (moved.contains(tree.active_id)) tree.active_id.clear();
    std::erase_if(tree.profiles,[&](const auto& p) { return p.id == command.id; });
    Normalize(tree,"");
  } else if (command.action == TreeAction::SetSpaceProfile) {
    auto* space = FindSpace(tree,command.id);
    if (!space || std::none_of(tree.profiles.begin(),tree.profiles.end(),[&](const auto& p) { return p.id == command.profile; })) return rollback(400,"Unknown profile or space");
    space->profile = command.profile; space->active_id.clear();
    if (tree.active_space == space->id) tree.active_id.clear();
  } else if (command.action == TreeAction::ExportSpace) {
    const auto* source=FindSpace(tree,command.id); const auto* destination=FindSpace(tree,command.space);
    if (!source || !destination || source==destination || tree.spaces.size()<2) return rollback(400,"Choose another Space for this folder");
    TreeNode folder; folder.id=NewId(); folder.folder=folder.pinned=true; folder.expanded=true;
    folder.title = source->name;
    if (folder.title.empty())
      folder.title = SafeText(command.title, 40) ? command.title : "Space " + std::to_string(source->position + 1);
    folder.space=destination->id; folder.profile=destination->profile;
    if (folder.id.empty()) return rollback(500,"Cannot create exported folder");
    folder.position=static_cast<int>(std::count_if(tree.nodes.begin(),tree.nodes.end(),[](const auto& n){return n.parent.empty();}));
    const auto roots=tree.nodes;
    int position=0;
    for (const auto& root : roots) if (root.space==command.id && root.parent.empty() && !root.favorite) {
      auto* entry=Find(tree,root.id);
      if (entry->archived) { entry->space=command.space; continue; }
      entry->parent=folder.id; entry->space.clear(); entry->pinned=true; entry->position=position++;
    }
    if (tree.active_space==command.id) { tree.active_space=command.space; tree.active_id.clear(); }
    std::erase_if(tree.spaces,[&](const auto& space){return space.id==command.id;});
    std::sort(tree.spaces.begin(),tree.spaces.end(),[](const auto& a,const auto& b){return a.position<b.position;});
    for (size_t i=0;i<tree.spaces.size();++i) tree.spaces[i].position=static_cast<int>(i);
    result.created_id=folder.id; tree.nodes.push_back(std::move(folder)); Normalize(tree,"");
  } else if (split_command) {
    auto group = std::find_if(tree.splits.begin(),tree.splits.end(),[&](const auto& split) { return split.anchor == command.id; });
    if (command.action == TreeAction::CreateSplit) {
      const auto* other = FindConst(tree,command.parent);
      if (!node || !other || node->folder || other->folder || node->archived || other->archived || node->favorite || node->id == other->id ||
          BrowsingProfileId(tree,node->id) != BrowsingProfileId(tree,other->id) ||
          (!other->favorite && SpaceOf(tree,*node) != SpaceOf(tree,*other))) return rollback(400,"Choose two distinct tabs in this space");
      for (const auto& split : tree.splits) if (split.Contains(node->id) || split.Contains(other->id))
        return rollback(409,"Separate an existing split before combining these tabs");
      tree.splits.push_back(SplitGroup::Pair(node->id,other->id,command.value,command.reversed)); tree.active_id = node->id;
    } else {
      if (group == tree.splits.end()) return rollback(404,"Split view is unavailable");
      const int panes = static_cast<int>(group->pages.size());
      if (command.action == TreeAction::RemoveSplit) tree.splits.erase(group);
      else if (command.action == TreeAction::RenameSplit) {
        if (!SafeText(command.title,240,true)) return rollback(400,"Invalid split title"); group->title = command.title;
      } else if (command.action == TreeAction::LayoutSplit) {
        const auto layout = ParseSplitLayout(command.layout,panes);
        if (!layout || (command.value && !LinkableSplitGrid(*layout))) return rollback(400,"Invalid split layout");
        group->layout = *layout; group->linked = command.value;
      } else if (command.action == TreeAction::AddSplitPane) {
        const auto* page = FindConst(tree,command.parent);
        if (panes >= kMaxSplitPanes) return rollback(409,"A split view holds at most four tabs");
        if (!page || page->folder || page->archived || BrowsingProfileId(tree,page->id) != BrowsingProfileId(tree,group->anchor) ||
            (!page->favorite && SpaceOf(tree,*page) != SpaceOf(tree,*node))) return rollback(400,"Choose a tab in this space");
        for (const auto& split : tree.splits) if (split.Contains(page->id)) return rollback(409,"This tab is already in a split view");
        const auto layout = ParseSplitLayout(command.layout,panes+1);
        if (!layout) return rollback(400,"Invalid split layout");
        group->pages.push_back(page->id); group->layout = *layout; group->linked = false; tree.active_id = page->id;
      } else if (command.action == TreeAction::RemoveSplitPane) {
        if (group->Slot(command.parent) < 0) return rollback(404,"This tab is not in the split view");
        if (panes == 2) { if (!RemoveFromPair(tree,group,command.parent)) return rollback(400,"Cannot place the tab"); }
        else if (!DropSplitMember(tree,*group,command.parent,true)) tree.splits.erase(group);
      } else {
        const int a = command.parent.empty() ? 0 : group->Slot(command.parent);
        const int b = command.parent.empty() ? 1 : group->Slot(command.split_pane);
        if ((command.parent.empty() != command.split_pane.empty()) || (command.parent.empty() && panes != 2) || a < 0 || b < 0 || a == b)
          return rollback(400,"Choose two panes of this split view");
        group->layout = SwapSplitSlots(group->layout,a,b);
      }
    }
  } else if (space_command) {
    auto* space = FindSpace(tree, command.id);
    if (command.action != TreeAction::CreateSpace && !space) return rollback(404, "Unknown space");
    switch (command.action) {
      case TreeAction::CreateSpace: {
        if (tree.spaces.size() >= kMaxSpaces) return rollback(409, "Too many spaces");
        if (!ValidSpaceName(command.title) || !ValidIcon(command.icon)) return rollback(400, "Invalid space name or icon");
        const auto* current = tree.ActiveSpace();
        Space created;
        created.id = NewId(); if (created.id.empty()) return rollback(500, "Cannot generate space identity");
        created.name = command.title; created.icon = command.icon;
        created.profile = command.profile.empty() ? BrowsingProfileId(tree) : command.profile;
        created.position = static_cast<int>(tree.spaces.size());
        // A new space gets its own color (golden angle from the current one).
        created.theme_hue = current ? (current->theme_hue + 137) % 360 : 307;
        created.theme_mode = current ? current->theme_mode : 0; created.theme_noise = current ? current->theme_noise : 0;
        result.created_id = created.id;
        tree.spaces.push_back(created);
        tree.active_space = created.id; tree.active_id.clear();
        break;
      }
      case TreeAction::EditSpace:
        if (!ValidSpaceName(command.title) || !ValidIcon(command.icon)) return rollback(400, "Invalid space name or icon");
        space->name = command.title; space->icon = command.icon; break;
      case TreeAction::SwitchSpace:
        tree.active_space = space->id; tree.active_id = SpaceLanding(tree, *space, command.live_nodes); break;
      case TreeAction::MoveSpace: {
        const int count = static_cast<int>(tree.spaces.size());
        if (command.position < 0 || command.position >= count) return rollback(400, "Invalid space position");
        std::sort(tree.spaces.begin(), tree.spaces.end(), [](const auto& a, const auto& b) { return a.position < b.position; });
        auto moving = std::find_if(tree.spaces.begin(), tree.spaces.end(), [&](const auto& s) { return s.id == command.id; });
        Space copy = *moving; tree.spaces.erase(moving);
        tree.spaces.insert(tree.spaces.begin() + command.position, copy);
        for (int i = 0; i < count; ++i) tree.spaces[i].position = i;
        break;
      }
      case TreeAction::DeleteSpace: {
        // Deletes the space with everything in it (Arc). Its open pages close.
        if (tree.spaces.size() < 2) return rollback(409, "The last space cannot be deleted");
        const auto gone = space->id;
        std::set<std::string> removed;
        for (const auto& n : tree.nodes) if (SpaceOf(tree, n) == gone) removed.insert(n.id);
        std::erase_if(tree.nodes, [&](const auto& n) { return removed.contains(n.id); });
        Normalize(tree, "");
        std::sort(tree.spaces.begin(), tree.spaces.end(), [](const auto& a, const auto& b) { return a.position < b.position; });
        const auto index = std::find_if(tree.spaces.begin(), tree.spaces.end(), [&](const auto& s) { return s.id == gone; }) - tree.spaces.begin();
        tree.spaces.erase(tree.spaces.begin() + index);
        for (size_t i = 0; i < tree.spaces.size(); ++i) tree.spaces[i].position = static_cast<int>(i);
        if (tree.active_space == gone) {
          const auto& next = tree.spaces[std::min<size_t>(index > 0 ? index - 1 : 0, tree.spaces.size() - 1)];
          tree.active_space = next.id; tree.active_id = SpaceLanding(tree, next, command.live_nodes);
        } else if (removed.contains(tree.active_id)) {
          tree.active_id.clear();
        }
        break;
      }
      default: break;
    }
  } else if (command.action == TreeAction::CreateFolder || command.action == TreeAction::CreateTab) {
    if (!SafeText(command.title, 240) || (command.action == TreeAction::CreateTab && !SafeUrl(command.url)))
      return rollback(400, "Invalid title or URL");
    const auto* parent = Find(tree, command.parent);
    if (!command.parent.empty() && (!parent || !parent->folder)) return rollback(400, "Parent must be a folder in this profile");
    TreeNode created;
    // Only native callers can supply an identity (adopting a transient Peek).
    // UI CreateTab has a closed field set and cannot pass command.id.
    created.id = command.id.empty() ? NewId() : command.id;
    if (created.id.size()!=36 || FindConst(tree,created.id)) return rollback(400,"Invalid or duplicate node identity");
    created.parent = command.parent; created.folder = command.action == TreeAction::CreateFolder;
    if (command.parent.empty()) created.space = tree.active_space;
    const auto* destination = command.space.empty() ? nullptr : FindSpace(tree, command.space);
    if (!command.space.empty()) {
      if (!destination || created.folder || !created.parent.empty() || !command.split_with.empty())
        return rollback(400, "Invalid new tab destination");
      created.space = destination->id;
    }
    created.pinned = created.folder || !command.parent.empty();
    created.title = command.title; created.url = created.folder ? "" : command.url; created.last_active_at=now;
    // Native callers only (UI CreateFolder has a closed field set): a Live Folder starts with its glyph.
    if (!command.icon.empty() && (!created.folder || !ValidFolderIcon(command.icon))) return rollback(400, "Invalid folder icon");
    if (created.folder) created.icon = command.icon;
    created.profile = destination ? destination->profile : BrowsingProfileId(tree);
    const auto* after = command.after.empty() ? nullptr : FindConst(tree, command.after);
    if (!created.folder && command.parent.empty() && after && after->parent.empty() && !after->folder && !after->pinned &&
        !after->favorite && !after->archived && after->space == created.space) {
      // A link's tab opens right below the Today tab it came from (Chrome). Root siblings share one
      // position space with Pinned/Favorites; shifting those after it keeps every relative order.
      const int at = after->position + 1;
      for (auto& other : tree.nodes) if (other.parent.empty() && other.position >= at) ++other.position;
      created.position = at;
    } else if (!created.folder && command.parent.empty()) {
      // New Today tabs open first (Arc). Root siblings share one position
      // space with Pinned/Favorites; shifting all keeps their relative order.
      for (auto& other : tree.nodes) if (other.parent.empty()) ++other.position;
      created.position = 0;
    } else {
      created.position = static_cast<int>(std::count_if(tree.nodes.begin(), tree.nodes.end(), [&](const auto& n) { return n.parent == command.parent; }));
    }
    result.created_id = created.id;
    if (!created.folder && command.value) {
      if (destination) tree.active_space = destination->id;
      tree.active_id = created.id;
    }
    tree.nodes.push_back(std::move(created));
    if (!command.split_with.empty()) {
      const auto* source=FindConst(tree,command.split_with);
      if (command.action!=TreeAction::CreateTab || !command.parent.empty() || !source || source->folder || source->archived ||
          source->id==result.created_id || (!source->favorite && SpaceOf(tree,*source)!=tree.active_space)) return rollback(400,"Preview source cannot enter this split");
      if (source->pinned) {
        if (!SafeUrl(command.split_source_url) || !SafeText(command.split_source_title,240)) return rollback(400,"Invalid copied source page");
        TreeNode copy; copy.id=NewId(); copy.space=tree.active_space; copy.url=command.split_source_url; copy.title=command.split_source_title;
        copy.custom_title=source->custom_title; copy.last_active_at=now; copy.expanded=true; copy.position=0;
        for (auto& sibling:tree.nodes) if (sibling.parent.empty()) ++sibling.position;
        tree.splits.push_back(SplitGroup::Pair(copy.id,result.created_id)); tree.nodes.push_back(std::move(copy));
      } else {
        for (const auto& split:tree.splits) if (split.Contains(source->id)) return rollback(409,"Source is already in a split");
        tree.splits.push_back(SplitGroup::Pair(source->id,result.created_id));
      }
    }
  } else {
    if (!node) return rollback(404, "Unknown node in this profile");
    switch (command.action) {
      case TreeAction::Rename:
        if (!SafeText(command.title, 240)) return rollback(400, "Invalid title");
        node->title = command.title; node->custom_title = !node->folder; break;
      case TreeAction::AutomaticTitle:
        if (node->folder) return rollback(400, "Only pages have automatic titles");
        node->custom_title = false; break;
      case TreeAction::SetXBadgeHidden:
        if (node->folder || node->archived || !node->pinned || !XNotificationSite(node->url))
          return rollback(400, "Notification badges require an X pin");
        if (window && ((node->favorite && node->profile != BrowsingProfileId(tree)) ||
            (!node->favorite && node_space != tree.active_space))) return rollback(404, "Pin is outside this sidebar");
        node->x_badge_hidden = command.value; break;
      case TreeAction::SetKeepLoaded:
        if (node->folder || node->archived) return rollback(400, "Only open tabs can be kept loaded");
        if (window && ((node->favorite && node->profile != BrowsingProfileId(tree)) ||
            (!node->favorite && node_space != tree.active_space))) return rollback(404, "Tab is outside this sidebar");
        node->keep_loaded = command.value; break;
      case TreeAction::SetFolderIcon:
        if (!node->folder || node->archived) return rollback(400, "Only folders have icons");
        if (!ValidFolderIcon(command.icon)) return rollback(400, "Invalid folder icon");
        if (window && node_space != tree.active_space) return rollback(404, "Folder is outside this sidebar");
        node->icon = command.icon; break;
      case TreeAction::Pin: {
        const bool was_pinned = node->pinned;
        if (node->archived || (node->folder && !command.value)) return rollback(400, "Folders belong to Pinned");
        if (!command.value && !MoveNode(tree, *node, "", -1)) return rollback(400, "Cannot unpin tab");
        node->pinned = command.value; node->favorite = false;
        if (command.value != was_pinned && !node->folder && !command.url.empty()) {
          if (!SafeUrl(command.url)) return rollback(400, "Invalid pinned URL");
          SetDestination(*node, command);
        }
        break;
      }
      case TreeAction::Expand:
        if (!node->folder) return rollback(400, "Only folders can expand");
        node->expanded = command.value; break;
      case TreeAction::Activate:
        if (node->folder || node->archived) return rollback(400, "Entry is not an available page");
        if (node->favorite && !command.space.empty()) {
          const auto* space = FindSpace(tree, command.space);
          if (!space || space->profile != node->profile) return rollback(400, "Favorite belongs to another profile");
          tree.active_space = space->id;
        }
        if (node->favorite && node->profile != BrowsingProfileId(tree)) return rollback(400,"Favorite belongs to another profile");
        // Showing a page of another space (e.g. from history) enters that space.
        if (!node_space.empty()) tree.active_space = node_space;
        tree.active_id = node->id; node->last_active_at=now; break;
      case TreeAction::MoveToSpace: {
        if (!FindSpace(tree, command.space)) return rollback(404, "Unknown space");
        if (command.placement) {
          const auto destination = ResolveSpacePlacement(tree, command);
          const bool was_pinned = node->pinned;
          if (!destination || !MoveNode(tree, *node, destination->parent, destination->position))
            return rollback(400, "Invalid destination for this entry");
          if (command.placement->mode == SpaceDropMode::Inside && !destination->parent.empty())
            Find(tree, destination->parent)->expanded = true;
          node->pinned = command.placement->pinned;
          if (was_pinned != node->pinned && !command.url.empty()) {
            if (!SafeUrl(command.url)) return rollback(400, "Invalid pinned URL");
            SetDestination(*node, command);
          }
        } else {
          if (!node->parent.empty() || node->favorite || node->archived)
            return rollback(400, "Only top-level Pinned or Today entries move between spaces");
          if (command.space == node->space) break;
        }
        node->space = command.space;
        break;
      }
      case TreeAction::SetUrl:
        // A pinned page's saved address changes only on purpose (its menu's
        // "Edit Pinned Page", section "home"), never through navigation.
        if (node->folder || node->archived || !SafeUrl(command.url) || ((node->pinned || node->favorite) && command.section != "home"))
          return rollback(400, "Cannot replace a persistent home URL through navigation");
        if (command.section == "home" && !node->pinned && !node->favorite)
          return rollback(409, "Page is no longer pinned");
        if (command.section == "home" && !command.title.empty()) {
          if (!SafeText(command.title, 240)) return rollback(400, "Invalid title");
          node->title = command.title;
          node->custom_title = true;
        }
        SetDestination(*node, command); break;
      case TreeAction::Place:
      case TreeAction::Move: {
        const auto owner_profile = BrowsingProfileId(before,node->id);
        if (node->archived) return rollback(400, "Restore archived tabs before moving");
        if (command.action == TreeAction::Place && command.section == "favorites" &&
            std::any_of(tree.splits.begin(),tree.splits.end(),[&](const auto& split) { return split.anchor == node->id; }))
          return rollback(400,"Split views belong to Pinned or Today");
        const bool was_pinned = node->pinned;
        if (command.action == TreeAction::Place) {
          if (command.section != "pinned" && command.section != "today" && command.section != "favorites") return rollback(400, "Unknown sidebar section");
          if ((command.section != "pinned" && (node->folder || !command.parent.empty()))) return rollback(400, "Folders belong to Pinned");
        }
        if (!MoveNode(tree, *node, command.parent, command.position)) return rollback(400, "Invalid folder placement, cycle or sibling position");
        if (command.action == TreeAction::Place) {
          node->pinned = command.section != "today"; node->favorite = command.section == "favorites";
          if (node->favorite) node->profile = owner_profile;
        }
        if (was_pinned != node->pinned && !command.url.empty()) {
          if (!SafeUrl(command.url)) return rollback(400, "Invalid pinned URL");
          SetDestination(*node, command);
        }
        break;
      }
      case TreeAction::Unload:
      case TreeAction::Archive:
        if (node->folder || node->archived) return rollback(400, "Entry is not an available page");
        if (command.action == TreeAction::Archive) {
          if (!node->pinned && !command.url.empty()) {
            if (!SafeUrl(command.url)) return rollback(400, "Invalid final page URL");
            SetDestination(*node, command);
          }
          if (!MoveNode(tree, *node, "", -1)) return rollback(400, "Cannot archive tab");
          node->pinned = false; node->favorite = false; node->archived = true;
          node->archived_at = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }
        node->closed_at = now;
        if (tree.active_id == node->id) tree.active_id = command.next_active;
        break;
      case TreeAction::Restore:
        if (!node->archived) return rollback(400, "Tab is not archived");
        if (const auto saved=std::find_if(tree.archived_splits.begin(),tree.archived_splits.end(),[&](const auto& s) { return s.Contains(node->id); }); saved!=tree.archived_splits.end()) {
          const auto split=*saved;
          for (const auto& member:split.pages) {
            auto* page=Find(tree,member); page->archived=false; page->archived_at=0; page->space=tree.active_space; page->last_active_at=now;
          }
          tree.splits.push_back(split); tree.archived_splits.erase(saved);
        }
        // Restored into the space on screen.
        node->archived = false; node->archived_at = 0; node->space = tree.active_space; node->last_active_at=now; tree.active_id = node->id; break;
      case TreeAction::RemoveFolder: {
        const auto ids=FolderNodeIds(tree,command.id);
        if (ids.empty() || ids!=command.confirmed_nodes) return rollback(409,"Folder contents changed; review removal again");
        const std::set<std::string> scope(ids.begin(),ids.end());
        const auto parent=node->parent;
        for (const auto& split:tree.splits)
          if (std::all_of(split.pages.begin(),split.pages.end(),[&](const auto& id) { return scope.contains(id); })) tree.archived_splits.push_back(split);
        for (auto& item:tree.nodes) if (scope.contains(item.id) && !item.folder) {
          if (!MoveNode(tree,item,"",-1)) return rollback(400,"Cannot archive folder tab");
          item.pinned=false; item.favorite=false; item.archived=true; item.archived_at=now; item.space=node_space;
        }
        if (scope.contains(tree.active_id)) tree.active_id.clear();
        for (auto& space:tree.spaces) if (scope.contains(space.active_id)) space.active_id.clear();
        std::erase_if(tree.nodes,[&](const auto& item) { return item.folder && scope.contains(item.id); });
        Normalize(tree,parent); Normalize(tree,""); break;
      }
      case TreeAction::RemoveLeaf: {
        if (std::any_of(tree.nodes.begin(), tree.nodes.end(), [&](const auto& n) { return n.parent == node->id; }))
          return rollback(409, "Move children before removing a folder");
        auto parent = node->parent;
        if (tree.active_id == node->id) tree.active_id.clear();
        std::erase_if(tree.nodes, [&](const auto& n) { return n.id == command.id; }); Normalize(tree, parent); break;
      }
      default: return rollback(400, "Unsupported tree operation");
    }
  }
  // Only top-level Pinned/Today/archived entries carry a space. An entry that
  // became top-level keeps the space it was in; a new one joins the active space.
  for (auto& n : tree.nodes) {
    if (!n.parent.empty() || n.favorite) n.space.clear();
    else if (n.space.empty()) n.space = n.id == command.id && !node_space.empty() ? node_space : tree.active_space;
  }
  // Remember the page last shown in each space.
  if (command.action == TreeAction::MoveToSpace || command.action == TreeAction::Move || command.action == TreeAction::Place) {
    for (const auto& split : tree.splits) for (const auto& member : split.pages) {
      const auto* old_anchor = FindConst(before,split.anchor);
      const auto* anchor = FindConst(tree,split.anchor); auto* other = Find(tree,member);
      if (member == split.anchor || !old_anchor || !anchor || !other || anchor->favorite || other->favorite || anchor->archived || other->archived) continue;
      const auto destination = SpaceOf(tree,*anchor);
      if (destination == SpaceOf(before,*old_anchor) || destination == SpaceOf(tree,*other)) continue;
      if (!MoveNode(tree,*other,"",-1)) return rollback(400,"Cannot move split member to the destination space");
      other->space = destination;
    }
    if (const auto* active = FindConst(tree,tree.active_id); active && !active->favorite && SpaceOf(tree,*active) != tree.active_space) {
      tree.active_id.clear();
      if (command.action == TreeAction::MoveToSpace) {
        const auto* fallback = FindConst(tree, command.next_active);
        if (fallback && !fallback->folder && !fallback->archived &&
            (fallback->favorite ? BrowsingProfileId(tree, fallback->id) == BrowsingProfileId(tree)
                                : SpaceOf(tree, *fallback) == tree.active_space)) tree.active_id = fallback->id;
      }
    }
  }
  // A member that closed, left the space/profile or was archived alone leaves
  // its group; a group with fewer than two pages dissolves.
  for (auto group = tree.splits.begin(); group != tree.splits.end();) {
    const auto* anchor = FindConst(tree,group->anchor);
    bool keep = anchor && !anchor->archived && !anchor->favorite;
    std::vector<std::string> leaving;
    for (const auto& id : group->pages) {
      const auto* page = FindConst(tree,id);
      if (!page || page->archived || page->folder || (command.action == TreeAction::Unload && id == command.id) ||
          (anchor && (BrowsingProfileId(tree,id) != BrowsingProfileId(tree,group->anchor) ||
                      (!page->favorite && SpaceOf(tree,*page) != SpaceOf(tree,*anchor))))) leaving.push_back(id);
    }
    for (const auto& id : leaving) if (keep) keep = DropSplitMember(tree,*group,id,command.action == TreeAction::Unload);
    group = keep ? std::next(group) : tree.splits.erase(group);
  }
  std::erase_if(tree.archived_splits,[&](const auto& split) {
    return std::any_of(split.pages.begin(),split.pages.end(),[&](const auto& id) { const auto* page = FindConst(tree,id); return !page || !page->archived; });
  });
  if (auto* space = FindSpace(tree, tree.active_space); space && !tree.active_id.empty()) space->active_id = tree.active_id;
  if (!starter_locale_.empty() && (command.action == TreeAction::CreateProfile ||
      command.action == TreeAction::CreateSpace || command.action == TreeAction::SetSpaceProfile)) {
    if (command.action == TreeAction::CreateProfile) {
      Statement mark(db_, "INSERT INTO pending_guides VALUES(?)");
      if (!mark.value) return rollback(500, "Cannot prepare guides");
      mark.Text(1, result.created_id);
      if (sqlite3_step(mark.value) != SQLITE_DONE) return rollback(500, "Cannot schedule guides");
    }
    Statement consume(db_, "DELETE FROM pending_guides WHERE profile=?");
    if (!consume.value) return rollback(500, "Cannot prepare guides");
    for (const auto& space : tree.spaces) {
      consume.Text(1, space.profile);
      if (sqlite3_step(consume.value) != SQLITE_DONE) return rollback(500, "Cannot assign guides");
      if (sqlite3_changes(db_)) AddGuides(tree, space, starter_locale_ == "uk");
      sqlite3_reset(consume.value);
    }
  }
  change.Stop();
  StoreTimer validation(timing ? &timing->validation_ms : nullptr);
  if (!Valid(tree)) return rollback(400, "Tree limits or invariants violated (10000 nodes, 64 levels)");
  validation.Stop();
  // Selection updates recovery metadata, while the structural revision is
  // shared by windows and used to validate tree edits.
  return Save(std::move(result), before, timing, command.action != TreeAction::Activate);
}
TreeResult TreeStore::Save(TreeResult result, const TreeSnapshot& before, TreeApplyTiming* timing, bool advance_revision) {
  StoreTimer write_timer(timing ? &timing->write_ms : nullptr);
  auto& tree = result.snapshot;
  auto rollback = [&](int code, const char* message) { Exec("ROLLBACK"); return Error(code, message); };
  if (tree.profiles != before.profiles) {
    Statement put(db_,"INSERT INTO browsing_profiles(id,name) VALUES(?,?) ON CONFLICT(id) DO UPDATE SET name=excluded.name");
    if (!put.value) return rollback(500,"Cannot prepare profile update");
    for (const auto& profile : tree.profiles) {
      put.Text(1,profile.id); put.Text(2,profile.name);
      if (sqlite3_step(put.value) != SQLITE_DONE) return rollback(500,"Cannot save profile");
      sqlite3_reset(put.value);
    }
  }
  if (tree.splits != before.splits || tree.archived_splits != before.archived_splits) {
    if (!Exec("DELETE FROM split_members; DELETE FROM split_groups;")) return rollback(500,"Cannot update split views");
    Statement group(db_,"INSERT INTO split_groups(anchor,title,layout,linked,archived) VALUES(?,?,?,?,?)");
    Statement member(db_,"INSERT INTO split_members(page,anchor,slot) VALUES(?,?,?)");
    if (!group.value || !member.value) return rollback(500,"Cannot prepare split views");
    for (const bool archived : {false,true}) for (const auto& split : archived ? tree.archived_splits : tree.splits) {
      group.Text(1,split.anchor); group.Text(2,split.title); group.Text(3,FormatSplitLayout(split.layout));
      sqlite3_bind_int(group.value,4,split.linked); sqlite3_bind_int(group.value,5,archived);
      if (sqlite3_step(group.value) != SQLITE_DONE) return rollback(500,"Cannot save split view"); sqlite3_reset(group.value);
      for (size_t slot = 0; slot < split.pages.size(); ++slot) {
        member.Text(1,split.pages[slot]); member.Text(2,split.anchor); sqlite3_bind_int(member.value,3,static_cast<int>(slot));
        if (sqlite3_step(member.value) != SQLITE_DONE) return rollback(500,"Cannot save split view member"); sqlite3_reset(member.value);
      }
    }
  }
  Statement write(db_, "INSERT INTO nodes(id,parent_id,kind,title,url,position,pinned,expanded,favorite,archived,page_title,custom_title,archived_at,space_id,last_active_at,profile_id,x_badge_hidden,closed_at,icon,keep_loaded) VALUES(?,NULLIF(?,''),?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
      "ON CONFLICT(id) DO UPDATE SET parent_id=excluded.parent_id,title=excluded.title,url=excluded.url,position=excluded.position,pinned=excluded.pinned,expanded=excluded.expanded,favorite=excluded.favorite,archived=excluded.archived,page_title=excluded.page_title,custom_title=excluded.custom_title,archived_at=excluded.archived_at,space_id=excluded.space_id,last_active_at=excluded.last_active_at,profile_id=excluded.profile_id,x_badge_hidden=excluded.x_badge_hidden,closed_at=excluded.closed_at,icon=excluded.icon,keep_loaded=excluded.keep_loaded");
  Statement erase(db_, "DELETE FROM nodes WHERE id=?");
  if (!write.value || !erase.value) return rollback(500, "Cannot prepare workspace update");
  // Selection and other metadata edits usually retain the node order. Use
  // that order directly, and index structural changes by ID without copying IDs.
  const bool same_order = before.nodes.size() == tree.nodes.size() &&
      std::equal(before.nodes.begin(), before.nodes.end(), tree.nodes.begin(),
                 [](const auto& old, const auto& now) { return old.id == now.id; });
  std::unordered_map<std::string_view, const TreeNode*> previous_nodes;
  if (!same_order) {
    std::unordered_set<std::string_view> current_ids;
    current_ids.reserve(tree.nodes.size());
    for (const auto& node : tree.nodes) current_ids.emplace(node.id);
    previous_nodes.reserve(before.nodes.size());
    for (const auto& old : before.nodes) {
      previous_nodes.emplace(old.id, &old);
      if (!current_ids.contains(old.id)) { erase.Text(1, old.id); if (sqlite3_step(erase.value) != SQLITE_DONE) return rollback(500, "Workspace delete failed"); sqlite3_reset(erase.value); }
    }
  }
  for (size_t i = 0; i < tree.nodes.size(); ++i) {
    const auto& n = tree.nodes[i];
    const TreeNode* previous = same_order ? &before.nodes[i] : nullptr;
    if (!same_order) if (const auto old = previous_nodes.find(n.id); old != previous_nodes.end()) previous = old->second;
    if (previous && *previous == n) continue;
    write.Text(1, n.id); write.Text(2, n.parent); sqlite3_bind_int(write.value, 3, n.folder);
    write.Text(4, n.title); write.Text(5, n.url); sqlite3_bind_int(write.value, 6, n.position);
    sqlite3_bind_int(write.value, 7, n.pinned); sqlite3_bind_int(write.value, 8, n.expanded);
    sqlite3_bind_int(write.value, 9, n.favorite); sqlite3_bind_int(write.value, 10, n.archived);
    write.Text(11, n.page_title); sqlite3_bind_int(write.value, 12, n.custom_title); write.Text(16,n.profile);
    sqlite3_bind_int64(write.value, 13, n.archived_at); write.Text(14, n.space);
    sqlite3_bind_int64(write.value,15,n.last_active_at);
    sqlite3_bind_int(write.value, 17, n.x_badge_hidden);
    sqlite3_bind_int64(write.value, 18, n.closed_at);
    write.Text(19, n.icon);
    sqlite3_bind_int(write.value, 20, n.keep_loaded);
    if (sqlite3_step(write.value) != SQLITE_DONE) return rollback(500, "Workspace write failed");
    sqlite3_reset(write.value);
  }
  if (tree.spaces != before.spaces) {
    Statement drop(db_, "DELETE FROM spaces WHERE id=?");
    Statement put(db_, "INSERT INTO spaces(id,name,icon,position,active_id,theme_hue,theme_intensity,theme_mode,theme_noise,theme_palette,profile_id) VALUES(?,?,?,?,NULLIF(?,''),?,?,?,?,?,?) "
        "ON CONFLICT(id) DO UPDATE SET name=excluded.name,icon=excluded.icon,position=excluded.position,active_id=excluded.active_id,"
        "theme_hue=excluded.theme_hue,theme_intensity=excluded.theme_intensity,theme_mode=excluded.theme_mode,theme_noise=excluded.theme_noise,theme_palette=excluded.theme_palette,profile_id=excluded.profile_id");
    if (!drop.value || !put.value) return rollback(500, "Cannot prepare spaces update");
    for (const auto& old : before.spaces) {
      if (std::any_of(tree.spaces.begin(), tree.spaces.end(), [&](const auto& s) { return s.id == old.id; })) continue;
      drop.Text(1, old.id); if (sqlite3_step(drop.value) != SQLITE_DONE) return rollback(500, "Space delete failed"); sqlite3_reset(drop.value);
    }
    for (const auto& s : tree.spaces) {
      put.Text(1, s.id); put.Text(2, s.name); put.Text(3, s.icon); sqlite3_bind_int(put.value, 4, s.position); put.Text(5, s.active_id);
      sqlite3_bind_int(put.value, 6, s.theme_hue); sqlite3_bind_int(put.value, 7, s.theme_intensity);
      sqlite3_bind_int(put.value, 8, s.theme_mode); sqlite3_bind_int(put.value, 9, s.theme_noise);
      put.Text(10,EncodePalette(s.theme_palette)); put.Text(11,s.profile);
      if (sqlite3_step(put.value) != SQLITE_DONE) return rollback(500, "Space write failed");
      sqlite3_reset(put.value);
    }
  }
  // Deleted profiles (DeleteProfile, or a deletion received by Sync): Valid()
  // already proved that no Space or entry still names them.
  if (tree.profiles != before.profiles) {
    Statement drop(db_, "DELETE FROM browsing_profiles WHERE id=?");
    if (!drop.value) return rollback(500, "Cannot prepare profile removal");
    for (const auto& old : before.profiles) {
      if (old.id == "default" || std::any_of(tree.profiles.begin(), tree.profiles.end(), [&](const auto& p) { return p.id == old.id; })) continue;
      drop.Text(1, old.id); if (sqlite3_step(drop.value) != SQLITE_DONE) return rollback(500, "Profile delete failed"); sqlite3_reset(drop.value);
    }
  }
  Statement state(db_, "UPDATE state SET revision=revision+?,active_id=NULLIF(?,''),active_space=? WHERE singleton=1");
  if (!state.value) return rollback(500, "Cannot prepare workspace state");
  sqlite3_bind_int(state.value, 1, advance_revision ? 1 : 0);
  state.Text(2, tree.active_id); state.Text(3, tree.active_space);
  if (sqlite3_step(state.value) != SQLITE_DONE) return rollback(500, "Workspace commit failed");
  write_timer.Stop();
  StoreTimer commit(timing ? &timing->commit_ms : nullptr);
  if (!Exec("COMMIT")) return rollback(500, "Workspace commit failed");
  commit.Stop();
  if (advance_revision) ++tree.revision;
  return result;
}
TreeResult TreeStore::Import(const TreeSnapshot& incoming, const std::filesystem::path& backup, bool first_run) {
  if (!db_ || !Valid(incoming)) return Error(400, "Invalid imported tree; nothing imported");
  auto preview = Read(); if (!preview) return preview;
  for (const auto& s : incoming.spaces) if (FindSpace(preview.snapshot, s.id)) return Error(409, "These tabs and bookmarks were already imported. Nothing added twice.");
  if (preview.snapshot.spaces.size() + incoming.spaces.size() > kMaxSpaces || preview.snapshot.nodes.size() + incoming.nodes.size() > 10000)
    return Error(409, "Import exceeds Sol's limits (24 Spaces / 10,000 entries)");
  // SQLite's backup API includes committed WAL pages. Never copy a live DB file.
  std::error_code ec; std::filesystem::create_directories(backup.parent_path(), ec);
  if (ec || std::filesystem::exists(backup, ec)) return Error(500, "Cannot create pre-import backup");
  sqlite3* copy = nullptr; const auto path = backup.u8string();
  if (sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()), &copy, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
    sqlite3_close(copy); return Error(500, "Cannot open pre-import backup");
  }
  auto job = sqlite3_backup_init(copy, "main", db_, "main");
  const bool copied = job && sqlite3_backup_step(job, -1) == SQLITE_DONE;
  const int finish = job ? sqlite3_backup_finish(job) : SQLITE_ERROR; sqlite3_close(copy);
  if (!copied || finish != SQLITE_OK) return Error(500, "Pre-import backup failed; nothing imported");
  if (!Exec("BEGIN IMMEDIATE")) return Error(503, "Workspace database busy");
  auto rollback = [&](int code, const char* message) { Exec("ROLLBACK"); return Error(code, message); };
  auto result = Load(); if (!result) return rollback(result.code, result.error.c_str());
  const auto before = result.snapshot; auto& tree = result.snapshot;
  for (const auto& s : incoming.spaces) if (FindSpace(tree, s.id)) return rollback(409, "These tabs and bookmarks were already imported. Nothing added twice.");
  if (tree.spaces.size() + incoming.spaces.size() > kMaxSpaces) return rollback(409, "Not enough room for the imported Spaces (maximum 24)");
  if (tree.nodes.size() + incoming.nodes.size() > 10000) return rollback(409, "Import would exceed 10,000 entries");
  std::set<std::string> profile_ids;
  for (const auto& profile : tree.profiles) profile_ids.insert(profile.id);
  for (const auto& profile : incoming.profiles) if (profile_ids.insert(profile.id).second) tree.profiles.push_back(profile);
  if (tree.profiles.size() > 24) return rollback(409, "Not enough room for the imported profiles (maximum 24)");
  for (auto s : incoming.spaces) { s.position = static_cast<int>(tree.spaces.size()); tree.spaces.push_back(s); }
  int root_position = static_cast<int>(std::count_if(tree.nodes.begin(), tree.nodes.end(), [](const auto& n) { return n.parent.empty(); }));
  std::map<std::string,int> favorites;
  for (const auto& n : tree.nodes) if (n.favorite) ++favorites[n.profile];
  for (auto n : incoming.nodes) {
    if (Find(tree, n.id)) return rollback(409, "This profile contains entries that are already imported");
    if (n.favorite) {
      ++favorites[n.profile];
      if (favorites[n.profile] > 12) {
        const auto space = std::find_if(incoming.spaces.begin(), incoming.spaces.end(), [&](const auto& s) { return s.profile == n.profile; });
        if (space == incoming.spaces.end()) return rollback(409, "Not enough room for the imported Favorites");
        n.favorite = false;
        n.space = space->id;
      }
    }
    if (n.parent.empty()) n.position = root_position++;
    tree.nodes.push_back(std::move(n));
  }
  tree.splits.insert(tree.splits.end(), incoming.splits.begin(), incoming.splits.end());
  tree.archived_splits.insert(tree.archived_splits.end(), incoming.archived_splits.begin(), incoming.archived_splits.end());
  if (first_run && !incoming.spaces.empty()) {
    const auto imported = static_cast<std::ptrdiff_t>(tree.spaces.size() - incoming.spaces.size());
    std::rotate(tree.spaces.begin(), tree.spaces.begin() + imported, tree.spaces.end());
    for (size_t i = 0; i < tree.spaces.size(); ++i) tree.spaces[i].position = static_cast<int>(i);
    tree.active_space = tree.spaces.front().id;
    tree.active_id.clear();  // Nothing loads until it is selected, as on any start.
  }
  if (!Valid(tree)) return rollback(400, "Imported hierarchy is invalid; nothing imported");
  return Save(std::move(result), before);
}
TreeResult TreeStore::ApplySynced(const TreeSnapshot& next, std::int64_t expected_revision) {
  if (!db_ || !Valid(next)) return Error(400, "Invalid synced workspace; nothing changed");
  if (!Exec("BEGIN IMMEDIATE")) return Error(503, "Workspace database busy");
  auto result = Load();
  if (!result) { Exec("ROLLBACK"); return result; }
  if (result.snapshot.revision != expected_revision) { Exec("ROLLBACK"); return Error(409, "Workspace changed; sync again"); }
  const auto before = std::move(result.snapshot);
  result.snapshot = next;
  auto& tree = result.snapshot;
  tree.revision = before.revision;
  tree.sidebar_width = before.sidebar_width;
  // A selection may have committed since Sync prepared this tree without changing its revision.
  const auto keep_selection = [&](std::string& id, const Space& space) {
    const auto* node = FindConst(tree, id);
    if (!node || !CanSelectInSpace(tree, *node, space)) id.clear();
  };
  for (auto& space : tree.spaces) {
    const auto old = std::find_if(before.spaces.begin(), before.spaces.end(), [&](const auto& s) { return s.id == space.id; });
    if (old != before.spaces.end()) space.active_id = old->active_id;
    keep_selection(space.active_id, space);
    if (space.id == before.active_space) {
      tree.active_space = space.id;
      tree.active_id = before.active_id;
      keep_selection(tree.active_id, space);
    }
  }
  std::unordered_map<std::string_view, std::int64_t> activity;
  activity.reserve(before.nodes.size());
  for (const auto& node : before.nodes) activity.emplace(node.id, node.last_active_at);
  for (auto& node : tree.nodes)
    if (const auto old = activity.find(node.id); old != activity.end()) node.last_active_at = old->second;
  return Save(std::move(result), before);
}
TreeResult TreeStore::TouchTabs(const std::map<std::string,int64_t>& activity) {
  if (!db_ || activity.size()>10000 || std::any_of(activity.begin(),activity.end(),[](const auto& item) { return item.second<=0; }) ||
      !Exec("BEGIN IMMEDIATE")) return Error(500,"Cannot save tab activity");
  Statement put(db_,"UPDATE nodes SET last_active_at=? WHERE id=? AND archived=0");
  if (!put.value) { Exec("ROLLBACK"); return Error(500,"Cannot prepare tab activity"); }
  for (const auto& [id,at]:activity) {
    sqlite3_bind_int64(put.value,1,at); put.Text(2,id);
    if (sqlite3_step(put.value)!=SQLITE_DONE) { Exec("ROLLBACK"); return Error(500,"Cannot update tab activity"); }
    sqlite3_reset(put.value);
  }
  if (!Exec("COMMIT")) { Exec("ROLLBACK"); return Error(500,"Cannot commit tab activity"); }
  return Read();
}
TreeResult TreeStore::SetPageTitle(const std::string& id, const std::string& url, const std::string& title) {
  if (!db_ || id.size() != 36 || !SafeUrl(url) || !SafeText(title, 240, true)) return Error(400, "Invalid page title");
  Statement update(db_, "UPDATE nodes SET page_title=? WHERE id=? AND url=? AND kind=0");
  if (!update.value) return Error(500, "Cannot prepare page title");
  update.Text(1, title); update.Text(2, id); update.Text(3, url);
  if (sqlite3_step(update.value) != SQLITE_DONE) return Error(500, "Cannot save page title");
  return Read();
}
TreeResult TreeStore::SetSidebarWidth(int width) {
  if (!db_ || width < kSidebarMinWidth || width > kSidebarMaxWidth) return Error(400, "Invalid sidebar width");
  Statement update(db_, "UPDATE state SET sidebar_width=? WHERE singleton=1");
  if (!update.value) return Error(500, "Cannot prepare sidebar preference");
  sqlite3_bind_int(update.value, 1, width);
  if (sqlite3_step(update.value) != SQLITE_DONE) return Error(500, "Cannot save sidebar width");
  return Read();
}
TreeResult TreeStore::SetTheme(int hue, int intensity, int mode, int noise, const std::string& space, const std::optional<ThemePalette>& palette) {
  if (!db_ || hue < 0 || hue > 359 || intensity < 0 || intensity > 160 || mode < 0 || mode > 2 || noise < 0 || noise > 100 || (palette && !ValidPalette(*palette)))
    return Error(400, "Invalid theme");
  Statement update(db_, "UPDATE spaces SET theme_hue=?,theme_intensity=?,theme_mode=?,theme_noise=?,theme_palette=? WHERE id=CASE WHEN ?='' THEN (SELECT active_space FROM state WHERE singleton=1) ELSE ? END");
  if (!update.value) return Error(500, "Cannot prepare theme");
  sqlite3_bind_int(update.value, 1, hue); sqlite3_bind_int(update.value, 2, intensity);
  sqlite3_bind_int(update.value, 3, mode); sqlite3_bind_int(update.value, 4, noise);
  update.Text(5,EncodePalette(palette));update.Text(6, space); update.Text(7, space);
  if (sqlite3_step(update.value) != SQLITE_DONE) return Error(500, "Cannot save theme");
  if (sqlite3_changes(db_) != 1) return Error(404,"Space no longer exists");
  return Read();
}
}  // namespace red
