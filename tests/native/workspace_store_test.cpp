#include "storage/tree_store.h"
#include "storage/profile_deletion.h"
#include "workspace/tab_order.h"
#include <fstream>
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <climits>
#include <cstdlib>
#include <vector>
#include <chrono>
#include <sqlite3.h>

namespace {
int failures = 0;
void Check(bool test, const char* name) { if (!test) { ++failures; std::fprintf(stderr, "FAIL: %s\n", name); } }
red::TreeNode Find(const red::TreeSnapshot& snapshot, const std::string& id) {
  for (const auto& n : snapshot.nodes) if (n.id == id) return n;
  return {};
}
}
int wmain(int argc, wchar_t** argv) {
  if (argc == 3 && std::wstring(argv[1]) == L"--crash-write") {
    sqlite3* db = nullptr;
    sqlite3_open16(argv[2], &db);
    if (sqlite3_exec(db, "BEGIN IMMEDIATE; UPDATE nodes SET title='uncommitted'; UPDATE state SET revision=999;", nullptr, nullptr, nullptr) != SQLITE_OK) return 88;
    ExitProcess(77); // Deliberate interrupted writer: no destructors/rollback.
  }
  {
    red::TreeStore store;
    const auto initial = store.Open(":memory:");
    const auto home = initial.snapshot.active_space;
    auto apply = [&](red::TreeCommand command) {
      command.expected_revision = store.Read().snapshot.revision;
      return store.Apply(command);
    };
    auto folder = [&](std::string title, std::string parent = {}) {
      red::TreeCommand command{red::TreeAction::CreateFolder};
      command.title = std::move(title); command.parent = std::move(parent);
      return apply(command).created_id;
    };
    const auto source = folder("Outer folder");
    const auto child = folder("Nested folder", source);
    red::TreeCommand command{red::TreeAction::CreateTab};
    command.parent = child; command.title = "Saved page"; command.url = "https://example.com/";
    const auto tab = apply(command).created_id;
    command = {red::TreeAction::CreateSpace}; command.title = "Another Space";
    const auto destination = apply(command).created_id;
    command = {red::TreeAction::SwitchSpace}; command.id = destination; apply(command);
    const auto target = folder("Destination folder");
    const auto formerFirst = folder("Existing child", target);
    command = {red::TreeAction::MoveToSpace}; command.id = source; command.space = destination;
    command.placement = red::SpacePlacement{formerFirst, red::SpaceDropMode::Before, true};
    const auto moved = apply(command);
    Check(moved && Find(moved.snapshot, source).parent == target && Find(moved.snapshot, source).position == 0 &&
          Find(moved.snapshot, formerFirst).position == 1 && Find(moved.snapshot, child).parent == source &&
          Find(moved.snapshot, tab).parent == child, "place a folder before a row in another Space with its whole subtree");
    command.id = target; command.placement = red::SpacePlacement{child, red::SpaceDropMode::Inside, true};
    Check(apply(command).code == 400 && store.Read().snapshot.revision == moved.snapshot.revision,
          "a drop into a descendant does not change the tree");
    command.id = tab; command.space = home;
    Check(apply(command).code == 400, "a target from the wrong Space is rejected");
    command.placement = red::SpacePlacement{"", red::SpaceDropMode::Inside, false};
    const auto out = apply(command);
    Check(out && Find(out.snapshot, tab).parent.empty() && Find(out.snapshot, tab).space == home &&
          !Find(out.snapshot, tab).pinned, "move a nested tab to Today in another Space");
    command.id = source;
    Check(apply(command).code == 400 && store.Read().snapshot.revision == out.snapshot.revision,
          "moving a folder to Today is rejected atomically");
  }
  const auto path = std::filesystem::temp_directory_path() / (L"red-tree-" + std::to_wstring(GetCurrentProcessId()) + L".sqlite3");
  const auto welcome_path = path.wstring() + L"-welcome";
  std::string pending;
  {
    red::TreeStore store;
    auto result = store.Open(welcome_path, "en", true);
    Check(result && result.snapshot.nodes.size() == 8 && result.snapshot.active_id.empty(), "two starter folders and six sleeping pins");
    const auto guide = std::find_if(result.snapshot.nodes.begin(), result.snapshot.nodes.end(),
        [](const auto& n) { return n.url == "https://sol-browser.app/help/#save-tabs"; });
    if (guide != result.snapshot.nodes.end()) {
      red::TreeCommand remove{red::TreeAction::RemoveLeaf};
      remove.id = guide->id; remove.expected_revision = result.snapshot.revision;
      result = store.Apply(remove);
    }
    Check(result && result.snapshot.nodes.size() == 7, "guide is removable");
    red::TreeCommand create{red::TreeAction::CreateProfile};
    create.title = "Office"; create.expected_revision = result.snapshot.revision;
    result = store.Apply(create); pending = result.created_id;
    Check(result && !pending.empty() && result.snapshot.nodes.size() == 7, "no Space yet");
  }
  {
    red::TreeStore store;
    auto result = store.Open(welcome_path, "uk", true);
    Check(result && result.snapshot.nodes.size() == 7, "deleted guide stays gone even on repeated fresh flag");
    red::TreeCommand space{red::TreeAction::CreateSpace};
    space.title = "Office"; space.profile = pending; space.expected_revision = result.snapshot.revision;
    result = store.Apply(space);
    Check(result && result.snapshot.nodes.size() == 15 && std::any_of(result.snapshot.nodes.begin(), result.snapshot.nodes.end(),
        [&](const auto& n) { return n.profile == pending && n.space == result.created_id && n.title == "Знайомство із Sol"; }),
        "first Space receives localized guides after restart");
    space.expected_revision = result.snapshot.revision; result = store.Apply(space);
    Check(result && result.snapshot.nodes.size() == 15, "later Spaces stay empty");
    red::TreeCommand add{red::TreeAction::AddWelcomeFavorites};
    add.expected_revision = result.snapshot.revision;
    add.welcome_favorites = {"gmail", "https://example.org/"};
    Check(store.Apply(add).code == 400 && store.Read().snapshot.nodes.size() == 15, "unknown site rolls back batch");
    add.welcome_favorites = {"gmail", "gmail"};
    Check(store.Apply(add).code == 400, "reject repeated site id");
    add.welcome_favorites = {"gmail", "github"};
    result = store.Apply(add);
    Check(result && result.snapshot.nodes.size() == 17 &&
        std::count_if(result.snapshot.nodes.begin(), result.snapshot.nodes.end(),
            [&](const auto& n) { return n.favorite && n.profile == pending && n.space.empty(); }) == 2, "save selected Favorites to current profile");
    add.expected_revision = result.snapshot.revision;
    result = store.Apply(add);
    Check(result && result.snapshot.nodes.size() == 17, "existing Favorites stay unique");
    auto almost_full = result.snapshot;
    for (int i = 0; i < 9; ++i) {
      red::TreeNode site;
      site.id = "11111111-1111-4111-8111-11111111111" + std::to_string(i);
      site.profile = pending; site.pinned = site.favorite = true;
      site.title = "Imported"; site.url = "https://example.org/" + std::to_string(i);
      site.position = 6 + i;
      almost_full.nodes.push_back(site);
    }
    result = store.ApplySynced(almost_full, result.snapshot.revision);
    Check(result && result.snapshot.nodes.size() == 26, "eleven existing Favorites");
    add.expected_revision = result.snapshot.revision;
    add.welcome_favorites = {"youtube", "drive"};
    Check(store.Apply(add).code == 409 && store.Read().snapshot.nodes.size() == 26, "reject overflowing batch atomically");
    add.welcome_favorites = {"gmail", "drive"};
    result = store.Apply(add);
    Check(result && result.snapshot.nodes.size() == 27, "duplicate does not consume final slot");
    red::TreeCommand assign{red::TreeAction::CreateProfile};
    assign.title = "Assigned"; assign.expected_revision = result.snapshot.revision;
    assign.spaces = {result.snapshot.active_space};
    result = store.Apply(assign);
    Check(result && result.snapshot.nodes.size() == 35, "immediate Space assignment seeds guides");
  }
  {
    red::TreeStore store;
    const auto result = store.Open(welcome_path, "en");
    Check(result && result.snapshot.nodes.size() == 35, "profile guides and chosen sites persist");
  }
  std::filesystem::remove(welcome_path);
  const auto foreign_path = path.wstring() + L"-foreign";
  {
    sqlite3* db = nullptr; sqlite3_open16(foreign_path.c_str(), &db);
    sqlite3_exec(db, "CREATE TABLE foreign_data(value); INSERT INTO foreign_data VALUES('preserved');", nullptr, nullptr, nullptr);
    { red::TreeStore store; Check(!store.Open(foreign_path), "refuse unrelated SQLite file"); }
    sqlite3_stmt* query = nullptr; sqlite3_prepare_v2(db, "SELECT value FROM foreign_data", -1, &query, nullptr);
    Check(sqlite3_step(query) == SQLITE_ROW && std::string(reinterpret_cast<const char*>(sqlite3_column_text(query, 0))) == "preserved", "unrelated database remains intact");
    sqlite3_finalize(query);
    sqlite3_exec(db, "PRAGMA user_version=99", nullptr, nullptr, nullptr);
    { red::TreeStore store; Check(!store.Open(foreign_path), "refuse future schema version"); }
    sqlite3_close(db);
    std::error_code error; std::filesystem::remove(foreign_path, error);
  }
  {
    // v13 stored the sidebar width with CHECK(200..480); v14 rebuilds the
    // state row so 150 fits, keeping every saved value.
    const auto v13_path = path.wstring() + L"-v13";
    { red::TreeStore store; Check(static_cast<bool>(store.Open(v13_path)) && store.SetSidebarWidth(336), "create current schema for the v13 fixture"); }
    sqlite3* db = nullptr; sqlite3_open16(v13_path.c_str(), &db);
    Check(sqlite3_exec(db, "PRAGMA journal_mode=DELETE; BEGIN;"
        "CREATE TABLE state_old(singleton INTEGER PRIMARY KEY CHECK(singleton=1),revision INTEGER NOT NULL,active_id TEXT REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,"
        " sidebar_width INTEGER NOT NULL DEFAULT 256 CHECK(sidebar_width BETWEEN 200 AND 480), theme_hue INTEGER NOT NULL DEFAULT 307 CHECK(theme_hue BETWEEN 0 AND 359),"
        " theme_intensity INTEGER NOT NULL DEFAULT 100 CHECK(theme_intensity BETWEEN 0 AND 160), theme_mode INTEGER NOT NULL DEFAULT 0 CHECK(theme_mode IN(0,1,2)),"
        " theme_noise INTEGER NOT NULL DEFAULT 0 CHECK(theme_noise BETWEEN 0 AND 100), active_space TEXT NOT NULL DEFAULT '');"
        "INSERT INTO state_old SELECT * FROM state; DROP TABLE state; ALTER TABLE state_old RENAME TO state;"
        "DROP TABLE split_members; DROP TABLE split_groups;"
        "CREATE TABLE splits(anchor TEXT PRIMARY KEY,other TEXT NOT NULL UNIQUE,title TEXT NOT NULL DEFAULT '',ratio INTEGER NOT NULL,vertical INTEGER NOT NULL,reversed INTEGER NOT NULL);"
        "CREATE TABLE archived_splits(anchor TEXT PRIMARY KEY,other TEXT NOT NULL UNIQUE,title TEXT NOT NULL,ratio INTEGER NOT NULL,vertical INTEGER NOT NULL,reversed INTEGER NOT NULL);"
        "ALTER TABLE nodes DROP COLUMN closed_at; ALTER TABLE nodes DROP COLUMN icon; PRAGMA user_version=13; COMMIT;",
        nullptr, nullptr, nullptr) == SQLITE_OK, "downgrade fixture to the v13 state table");
    Check(sqlite3_exec(db, "UPDATE state SET sidebar_width=150", nullptr, nullptr, nullptr) != SQLITE_OK, "v13 fixture rejects 150");
    sqlite3_close(db);
    {
      red::TreeStore store; const auto r = store.Open(v13_path);
      Check(r && r.snapshot.sidebar_width == 336 && r.snapshot.ActiveSpace(), "v14 migration keeps the saved width and active space");
      Check(store.SetSidebarWidth(150) && store.Read().snapshot.sidebar_width == 150 && store.SetSidebarWidth(149).code == 400,
            "v14 stores the narrower minimum and still rejects less");
    }
    sqlite3_open16(v13_path.c_str(), &db);
    sqlite3_stmt* version = nullptr; sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &version, nullptr);
    Check(sqlite3_step(version) == SQLITE_ROW && sqlite3_column_int(version, 0) == 17, "migrated to the current schema (17)");
    sqlite3_finalize(version); sqlite3_close(db);
    std::error_code error;
    for (const auto* suffix : {L"", L"-wal", L"-shm"}) std::filesystem::remove(v13_path + suffix, error);
  }
  std::string folder, nested, tab, other;
  {
    const auto legacy_path = path.wstring() + L"-v1";
    sqlite3* db = nullptr; sqlite3_open16(legacy_path.c_str(), &db);
    const char* legacy = "CREATE TABLE nodes(id TEXT PRIMARY KEY,parent_id TEXT,kind INTEGER,title TEXT,url TEXT,position INTEGER,pinned INTEGER,expanded INTEGER);"
        "CREATE TABLE state(singleton INTEGER PRIMARY KEY,revision INTEGER,active_id TEXT);"
        "INSERT INTO nodes VALUES('11111111-1111-4111-8111-111111111111',NULL,1,'Legacy folder','',0,0,0);"
        "INSERT INTO nodes VALUES('22222222-2222-4222-8222-222222222222','11111111-1111-4111-8111-111111111111',0,'Legacy page','https://example.com/legacy',0,0,1);"
        "INSERT INTO nodes VALUES('33333333-3333-4333-8333-333333333333',NULL,0,'History','red://ui/history.html',1,0,0);"
        "INSERT INTO state VALUES(1,7,'22222222-2222-4222-8222-222222222222'); PRAGMA application_id=1380271170; PRAGMA user_version=1;";
    Check(sqlite3_exec(db, legacy, nullptr, nullptr, nullptr) == SQLITE_OK, "create original v1 fixture"); sqlite3_close(db);
    {
      red::TreeStore store; const auto r = store.Open(legacy_path);
      Check(static_cast<bool>(r) && r.snapshot.revision == 7 && r.snapshot.nodes.size() == 3 &&
          Find(r.snapshot, r.snapshot.active_id).url == "https://example.com/legacy" && Find(r.snapshot, r.snapshot.active_id).pinned &&
          !Find(r.snapshot, "11111111-1111-4111-8111-111111111111").expanded &&
          Find(r.snapshot, r.snapshot.active_id).custom_title && r.snapshot.sidebar_width == 256,
          "v1 migration preserves identities, revision, URLs, nesting, saved pinned names and default width");
      Check(Find(r.snapshot, "33333333-3333-4333-8333-333333333333").url == "sol://ui/history.html", "Red's own pages move to sol://");
    }
    sqlite3_open16(legacy_path.c_str(), &db);
    Check(sqlite3_exec(db, "UPDATE nodes SET page_title='Away title' WHERE pinned=1 AND kind=0;"
        "UPDATE nodes SET page_title='History title' WHERE pinned=0 AND kind=0;"
        "DROP TABLE browsing_profiles; ALTER TABLE nodes DROP COLUMN profile_id; ALTER TABLE spaces DROP COLUMN profile_id;"
        "DROP TABLE split_members; DROP TABLE split_groups;"
        "CREATE TABLE splits(anchor TEXT PRIMARY KEY,other TEXT NOT NULL UNIQUE,title TEXT NOT NULL DEFAULT '',ratio INTEGER NOT NULL,vertical INTEGER NOT NULL,reversed INTEGER NOT NULL);"
        "CREATE TABLE archived_splits(anchor TEXT PRIMARY KEY,other TEXT NOT NULL UNIQUE,title TEXT NOT NULL,ratio INTEGER NOT NULL,vertical INTEGER NOT NULL,reversed INTEGER NOT NULL);"
        "ALTER TABLE nodes DROP COLUMN x_badge_hidden; ALTER TABLE nodes DROP COLUMN closed_at; ALTER TABLE nodes DROP COLUMN icon; ALTER TABLE nodes DROP COLUMN keep_loaded; PRAGMA user_version=10;",
        nullptr, nullptr, nullptr) == SQLITE_OK, "seed legacy titles before v11 migration");
    sqlite3_close(db);
    {
      red::TreeStore store; const auto r = store.Open(legacy_path);
      const auto pin = Find(r.snapshot, r.snapshot.active_id);
      Check(r && pin.page_title.empty() && pin.custom_title && pin.title == "Legacy page" &&
          Find(r.snapshot, "33333333-3333-4333-8333-333333333333").page_title == "History title",
          "migration discards unverified pin metadata and preserves saved labels and Today titles");
    }
    for (const auto& suffix : {L"", L"-wal", L"-shm"}) { std::error_code error; std::filesystem::remove(legacy_path + suffix, error); }
  }
  {
    // The welcome's import: Sol opens on what was brought; its starter Space goes last.
    const auto move_path = path.wstring() + L"-first-run";
    red::TreeSnapshot brought;
    const auto space = [&](const char* id, const char* name, int position) {
      red::Space s; s.id = id; s.name = name; s.position = position; brought.spaces.push_back(s);
    };
    space("aaaaaaaa-1111-4111-8111-111111111111", "Work", 0); space("aaaaaaaa-2222-4222-8222-222222222222", "Home", 1);
    brought.active_space = brought.spaces[0].id;
    red::TreeNode page; page.id = "aaaaaaaa-3333-4333-8333-333333333333"; page.title = "Page"; page.url = "https://example.test/";
    page.space = brought.spaces[0].id; brought.nodes.push_back(page);
    red::TreeStore store;
    const auto opened = store.Open(move_path);
    const auto starter = opened.snapshot.spaces.front().id;
    const auto moved = store.Import(brought, move_path + L"-backup", true);
    Check(moved && moved.snapshot.spaces.size() == 3 && moved.snapshot.active_space == brought.spaces[0].id && moved.snapshot.active_id.empty() &&
        moved.snapshot.spaces[0].name == "Work" && moved.snapshot.spaces[1].name == "Home" && moved.snapshot.spaces[2].id == starter &&
        moved.snapshot.spaces[2].position == 2, "a first import opens on the imported Spaces and keeps the starter Space last");
    brought.spaces[0].id = "bbbbbbbb-1111-4111-8111-111111111111"; brought.spaces.pop_back();
    brought.active_space = brought.nodes[0].space = brought.spaces[0].id; brought.nodes[0].id = "bbbbbbbb-3333-4333-8333-333333333333";
    const auto later = store.Import(brought, move_path + L"-backup2");
    Check(later && later.snapshot.active_space == moved.snapshot.active_space && later.snapshot.spaces.back().id == brought.spaces[0].id,
        "a later import from Settings adds its Spaces and stays where the person is");
  }
  {
    const auto badge_path = path.wstring() + L"-x-badge";
    std::string id;
    {
      red::TreeStore store;
      const auto opened = store.Open(badge_path);
      red::TreeCommand create{red::TreeAction::CreateTab}; create.title = "X"; create.url = "https://x.com/home";
      create.expected_revision = opened.snapshot.revision;
      const auto created = store.Apply(create); id = created.created_id;
      red::TreeCommand hide{red::TreeAction::SetXBadgeHidden}; hide.id = id; hide.value = true;
      hide.expected_revision = created.snapshot.revision;
      Check(store.Apply(hide).code == 400, "X badge setting requires a pin");
      red::TreeCommand place{red::TreeAction::Place}; place.id = id; place.section = "favorites";
      place.expected_revision = created.snapshot.revision;
      const auto placed = store.Apply(place);
      hide.expected_revision = placed.snapshot.revision;
      const auto hidden = store.Apply(hide);
      Check(placed && !Find(placed.snapshot, id).x_badge_hidden && hidden && Find(hidden.snapshot, id).x_badge_hidden,
          "X badge is visible by default and can be hidden per pin");
      red::TreeCommand keep{red::TreeAction::SetKeepLoaded}; keep.id = id; keep.value = true;
      keep.expected_revision = hidden.snapshot.revision;
      const auto kept = store.Apply(keep);
      Check(kept && !Find(hidden.snapshot, id).keep_loaded && Find(kept.snapshot, id).keep_loaded, "A tab can be kept loaded");
    }
    {
      red::TreeStore store;
      const auto reopened = store.Open(badge_path);
      Check(reopened && Find(reopened.snapshot, id).x_badge_hidden, "Hidden X badge survives reopening the workspace");
      Check(reopened && Find(reopened.snapshot, id).keep_loaded, "A kept tab stays kept after reopening the workspace");
      red::TreeCommand edit{red::TreeAction::SetUrl}; edit.id = id; edit.section = "home";
      edit.url = "https://example.test/"; edit.expected_revision = reopened.snapshot.revision;
      edit.title = "Invalid\ntitle";
      const auto rejected = store.Apply(edit);
      const auto unchanged = store.Read();
      Check(!rejected && Find(unchanged.snapshot, id).url == "https://x.com/home" && Find(unchanged.snapshot, id).title == "X",
          "Invalid pinned title leaves the saved URL and title unchanged");
      edit.title = "Edited pin";
      const auto edited = store.Apply(edit);
      Check(edited && !Find(edited.snapshot, id).x_badge_hidden, "An unrelated saved URL clears the X badge preference");
      Check(edited && Find(edited.snapshot, id).url == edit.url && Find(edited.snapshot, id).title == edit.title &&
          Find(edited.snapshot, id).custom_title, "Pinned title and URL are saved together");
    }
    for (const auto* suffix : {L"", L"-wal", L"-shm"}) { std::error_code error; std::filesystem::remove(badge_path + suffix, error); }
  }
  {
    // Folder glyphs (schema v17): folders only, catalog-shaped names, kept across reopening.
    const auto icon_path = path.wstring() + L"-folder-icon";
    std::string glyph_folder, glyph_tab;
    {
      red::TreeStore store;
      Check(static_cast<bool>(store.Open(icon_path)), "folder icon store opens");
      auto apply = [&](red::TreeCommand c) { c.expected_revision = store.Read().snapshot.revision; return store.Apply(c); };
      red::TreeCommand make{red::TreeAction::CreateFolder}; make.title = "Work";
      glyph_folder = apply(make).created_id;
      red::TreeCommand page{red::TreeAction::CreateTab}; page.title = "Page"; page.url = "https://example.com/";
      glyph_tab = apply(page).created_id;
      Check(Find(store.Read().snapshot, glyph_folder).icon.empty(), "a new folder has no glyph");
      red::TreeCommand set{red::TreeAction::SetFolderIcon}; set.id = glyph_folder; set.icon = "gamepad-2";
      const auto saved = apply(set);
      Check(saved && Find(saved.snapshot, glyph_folder).icon == "gamepad-2", "a folder takes a glyph");
      for (const auto* bad : {"Gamepad", "game--pad", "-pad", "pad-", "2pad", "pad_2", "a-very-long-folder-icon-name-x-yz1"}) {
        set.icon = bad;
        Check(apply(set).code == 400, (std::string("invalid glyph name is refused: ") + bad).c_str());
      }
      Check(Find(store.Read().snapshot, glyph_folder).icon == "gamepad-2", "a refused name keeps the saved glyph");
      red::TreeCommand on_tab{red::TreeAction::SetFolderIcon}; on_tab.id = glyph_tab; on_tab.icon = "star";
      Check(apply(on_tab).code == 400 && Find(store.Read().snapshot, glyph_tab).icon.empty(), "pages have no folder glyph");
      auto with_page_glyph = store.Read().snapshot;
      for (auto& n : with_page_glyph.nodes) if (n.id == glyph_tab) n.icon = "star";
      Check(!red::TreeStore::ValidateSnapshot(with_page_glyph), "a snapshot with a glyph on a page is invalid");
      Check(red::ValidFolderIcon("") && red::ValidFolderIcon("book-open") && !red::ValidFolderIcon("book open"), "glyph name shape");
    }
    {
      red::TreeStore store; const auto reopened = store.Open(icon_path);
      Check(reopened && Find(reopened.snapshot, glyph_folder).icon == "gamepad-2", "the glyph survives reopening the workspace");
      red::TreeCommand clear{red::TreeAction::SetFolderIcon}; clear.id = glyph_folder; clear.expected_revision = reopened.snapshot.revision;
      const auto cleared = store.Apply(clear);
      Check(cleared && Find(cleared.snapshot, glyph_folder).icon.empty(), "an empty name removes the glyph");
    }
    for (const auto* suffix : {L"", L"-wal", L"-shm"}) { std::error_code error; std::filesystem::remove(icon_path + suffix, error); }
  }
  red::TreeSnapshot expected;
  {
    red::TreeStore store;
    auto opened = store.Open(path);
    Check(static_cast<bool>(opened), "fresh schema migration");
    if (!opened) { std::fprintf(stderr, "%s\n", opened.error.c_str()); return 1; }
    auto apply = [&](red::TreeCommand c) { c.expected_revision = store.Read().snapshot.revision; return store.Apply(c); };
    red::TreeCommand c{red::TreeAction::CreateFolder}; c.title = "Работа";
    auto r = apply(c); Check(static_cast<bool>(r), "create Unicode root folder"); folder = r.created_id;
    c.parent = folder; c.title = "Nested"; r = apply(c); nested = r.created_id;
    c = {red::TreeAction::CreateTab}; c.parent = nested; c.title = "Saved tab"; c.url = "https://example.com/";
    r = apply(c); tab = r.created_id; Check(!tab.empty(), "stable generated tab identity");
    c.parent = ""; c.title = "Other"; r = apply(c); other = r.created_id;
    c = {red::TreeAction::Pin}; c.id = tab; c.value = true; Check(static_cast<bool>(apply(c)), "pin nested tab");
    c = {red::TreeAction::Expand}; c.id = folder; c.value = false; Check(static_cast<bool>(apply(c)), "collapse preserves descendants");
    const auto before_selection = store.Read().snapshot;
    c = {red::TreeAction::Activate}; c.id = tab;
    const auto selected = apply(c);
    Check(selected && selected.snapshot.revision == before_selection.revision &&
          selected.snapshot.active_id == tab && selected.snapshot.ActiveSpace()->active_id == tab &&
          Find(selected.snapshot, tab).last_active_at > 0,
          "selection saves the active tab and activity without invalidating tree edits");
    const auto saved_selection = store.Read();
    Check(saved_selection && saved_selection.snapshot.active_id == tab &&
          saved_selection.snapshot.revision == before_selection.revision,
          "selection remains saved at the same structural revision");
    red::TreeCommand rename{red::TreeAction::Rename}; rename.id = folder; rename.title = "Рабочие вкладки";
    const auto renamed = apply(rename);
    c.id = other; c.expected_revision = before_selection.revision;
    Check(store.Apply(c, &before_selection).code == 409, "ordinary selection still requires the current revision");
    const auto deferred = store.Apply(c, &before_selection, nullptr, true);
    Check(renamed && deferred && deferred.snapshot.revision == renamed.snapshot.revision &&
          deferred.snapshot.active_id == other && Find(deferred.snapshot, folder).title == rename.title,
          "a presented selection persists across an unrelated tree edit");
    const auto metadata_revision = store.Read().snapshot.revision;
    const std::string home = "https://example.com/";
    auto metadata = store.SetPageTitle(tab, home, "Website title");
    Check(metadata && Find(metadata.snapshot, tab).page_title == "Website title" &&
          !Find(metadata.snapshot, tab).custom_title && metadata.snapshot.revision == metadata_revision,
          "site title persists independently of manual name and tree revision");
    metadata = store.SetPageTitle(tab, home + "away", "Away title");
    Check(metadata && Find(metadata.snapshot, tab).page_title == "Website title" &&
          metadata.snapshot.revision == metadata_revision, "another address cannot replace a saved title");
    metadata = store.SetSidebarWidth(336);
    Check(metadata && metadata.snapshot.sidebar_width == 336 && metadata.snapshot.revision == metadata_revision,
          "saved sidebar preference does not conflict with tree edits");
    Check(store.SetSidebarWidth(150) && store.SetSidebarWidth(336) && store.SetSidebarWidth(149).code == 400 && store.SetSidebarWidth(481).code == 400 &&
          store.SetPageTitle(tab, home, std::string("bad\0title", 9)).code == 400, "invalid preferences and metadata rejected");
    const auto fresh = store.Read().snapshot;
    Check(fresh.spaces.size() == 1 && fresh.spaces[0].name == "Personal" && fresh.ActiveSpace() &&
          fresh.ActiveSpace()->theme_hue == 307 && fresh.ActiveSpace()->theme_intensity == 100 &&
          fresh.ActiveSpace()->theme_mode == 0 && fresh.ActiveSpace()->theme_noise == 0, "a fresh workspace has one default space");
    metadata = store.SetTheme(145, 120, 2, 35);
    Check(metadata && metadata.snapshot.ActiveSpace()->theme_hue == 145 && metadata.snapshot.ActiveSpace()->theme_intensity == 120 &&
          metadata.snapshot.ActiveSpace()->theme_mode == 2 && metadata.snapshot.ActiveSpace()->theme_noise == 35 &&
          metadata.snapshot.revision == metadata_revision, "space theme persists without touching the tree revision");
    Check(store.SetTheme(360, 100, 0, 0).code == 400 && store.SetTheme(0, 161, 0, 0).code == 400 &&
          store.SetTheme(0, 100, 3, 0).code == 400 && store.SetTheme(0, 100, 0, 101).code == 400, "invalid themes rejected");
    Check(!metadata.snapshot.ActiveSpace()->theme_palette,"legacy theme has no palette after migration");
    red::ThemePalette palette;palette.count=3;palette.harmony=2;palette.fill=78;
    const auto own=fresh.active_space;
    const auto family="\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7\xe2\x80\x8d\xf0\x9f\x91\xa6";
    red::TreeCommand icon_edit{red::TreeAction::EditSpace};icon_edit.id=own;icon_edit.title="Family";icon_edit.icon=family;
    Check(apply(icon_edit)&&store.Read().snapshot.ActiveSpace()->icon==family,"complete family emoji persists beyond the old16-byte limit");
    {red::TreeStore reopened;Check(reopened.Open(path)&&reopened.Read().snapshot.ActiveSpace()->icon==family,"family emoji survives a fresh connection");}
    for(const auto& bad:std::vector<std::string>{std::string(17,'x'),std::string(1,static_cast<char>(0xff)),"a b"}){icon_edit.icon=bad;Check(apply(icon_edit).code==400,"invalid/oversized space icons rejected");}
    const auto palette_revision=store.Read().snapshot.revision;metadata=store.SetTheme(145,42,2,35,own,palette);
    Check(metadata&&metadata.snapshot.ActiveSpace()->theme_palette==palette&&metadata.snapshot.revision==palette_revision,"palette persists without tree revision changes");
    c={red::TreeAction::Rename};c.id=tab;c.title="My name";
    Check(apply(c)&&store.Read().snapshot.ActiveSpace()->theme_palette==palette,"tree updates retain palette metadata");
    auto orbit=palette;orbit.version=2;orbit.circles={red::ThemeCircle{32,850,27},red::ThemeCircle{154,600,38},red::ThemeCircle{274,950,37}};
    orbit.rotation=237;
    metadata=store.SetTheme(32,42,1,31,own,orbit);
    Check(metadata&&store.Read().snapshot.ActiveSpace()->theme_palette==orbit,"independent circle palette round trips SQLite");
    Check(apply(c)&&store.Read().snapshot.ActiveSpace()->theme_palette==orbit,"tree writes retain independent circles");
    {red::TreeStore reopened;Check(reopened.Open(path)&&reopened.Read().snapshot.ActiveSpace()->theme_palette==orbit,"palette rotation survives a fresh SQLite connection");}
    palette.radius=951;Check(store.SetTheme(145,42,2,35,own,palette).code==400,"out of range palette rejected");
    Check(store.SetTheme(145,42,2,35,"00000000-0000-0000-0000-000000000000").code==404,"missing space cannot receive a palette");
    metadata=store.SetTheme(145,120,2,35,own);
    Check(metadata&&!metadata.snapshot.ActiveSpace()->theme_palette,"legacy reset clears the palette");
    c = {red::TreeAction::Rename}; c.id = tab; c.title = "My name";
    Check(apply(c) && Find(store.Read().snapshot, tab).custom_title, "explicit rename opts out of automatic naming");
    metadata = store.SetPageTitle(tab, home, "Changed website title");
    Check(metadata && Find(metadata.snapshot, tab).title == "My name" && Find(metadata.snapshot, tab).custom_title,
          "dynamic page title cannot overwrite the manual name");
    c = {red::TreeAction::AutomaticTitle}; c.id = tab;
    Check(apply(c) && !Find(store.Read().snapshot, tab).custom_title, "automatic website naming can be restored");
    const auto before = store.Read().snapshot;
    c = {red::TreeAction::Move}; c.id = folder; c.parent = nested;
    Check(apply(c).code == 400, "reject ancestry cycle");
    c.parent = folder; Check(apply(c).code == 400, "reject self parent");
    c.id = other; c.parent = tab; Check(apply(c).code == 400, "reject tab as parent");
    c.parent = "other-profile-id"; Check(apply(c).code == 400, "reject unknown/cross-profile parent");
    c.parent = folder; c.position = 99; Check(apply(c).code == 400, "reject invalid sibling index");
    c = {red::TreeAction::Activate}; c.id = folder; Check(apply(c).code == 400, "folder activation cannot create browser");
    c = {red::TreeAction::RemoveLeaf}; c.id = folder; Check(apply(c).code == 409, "nonempty folder deletion cannot cascade");
    c = {red::TreeAction::Rename}; c.id = tab; c.title = "stale"; c.expected_revision = before.revision - 1;
    Check(store.Apply(c).code == 409, "reject stale mutation");
    c.title = std::string("bad\0title", 9); Check(apply(c).code == 400, "reject embedded NUL");
    // Local files (file:///) are valid tabs; network file URLs are not.
    for (auto url : {"chrome://settings/", "file://server/share/win.ini", "chrome-extension://not-an-id/page.html",
                     "sol://ui/index.html", "sol://ui/history.html?x", "sol://ui/panel.html"}) {
      c = {red::TreeAction::CreateTab}; c.title = "Rejected"; c.url = url;
      Check(apply(c).code == 400, "reject internal, network file and malformed extension URLs");
    }
    const auto unchanged = store.Read().snapshot;
    Check(unchanged.nodes == before.nodes && unchanged.revision == before.revision, "all rejected commands leave database unchanged");
    c = {red::TreeAction::Move}; c.id = other; c.parent = nested; c.position = 0;
    r = apply(c); Check(static_cast<bool>(r) && Find(r.snapshot, other).position == 0 && Find(r.snapshot, tab).position == 1,
                          "atomic move and sibling reordering");
    sqlite3* injection = nullptr;
    sqlite3_open16(path.c_str(), &injection);
    sqlite3_exec(injection, "CREATE TRIGGER fail_write BEFORE UPDATE ON nodes BEGIN SELECT RAISE(ABORT,'injected failure'); END", nullptr, nullptr, nullptr);
    Check(store.SetPageTitle(tab, home, "unsaved").code == 500 && Find(store.Read().snapshot, tab).page_title == "Changed website title",
          "metadata write failure surfaces and retains committed title");
    const auto rollback_before = store.Read().snapshot;
    c = {red::TreeAction::Move}; c.id = tab; c.parent = "";
    Check(apply(c).code == 500, "surface failed database write");
    r = store.Read(); Check(r.snapshot.nodes == rollback_before.nodes && r.snapshot.revision == rollback_before.revision,
                            "failed transaction rolls back node order and revision");
    sqlite3_exec(injection, "DROP TRIGGER fail_write", nullptr, nullptr, nullptr); sqlite3_close(injection);
    c = {red::TreeAction::Place}; c.id = other; c.parent = ""; c.section = "today";
    r = apply(c); Check(static_cast<bool>(r) && !Find(r.snapshot, other).pinned && Find(r.snapshot, other).parent.empty(), "drop from folder into Today unpins and reparents atomically");
    Check(static_cast<bool>(store.SetPageTitle(other, home, "Old destination")), "save old Today title");
    red::TreeCommand change{red::TreeAction::SetUrl}; change.id = other; change.url = home + "new";
    r = apply(change);
    Check(r && Find(r.snapshot, other).page_title.empty(), "changing the destination discards its old title");
    c.section = "favorites"; c.url = "https://example.com/current";
    c.page_title = "New destination";
    Check(static_cast<bool>(store.SetPageTitle(other, change.url, "Pending Today title")), "save title before changing destination again");
    r = apply(c); Check(r && Find(r.snapshot, other).favorite && Find(r.snapshot, other).url == c.url &&
          Find(r.snapshot, other).page_title == "New destination", "favorite captures live URL and title atomically on promotion");
    r = store.SetPageTitle(other, change.url, "Late title from previous destination");
    Check(r && Find(r.snapshot, other).page_title == "New destination", "a delayed title write cannot change the new destination's title");
    c = {red::TreeAction::SetUrl}; c.id = other; c.url = "https://example.com/changed";
    Check(apply(c).code == 400, "navigation cannot overwrite persistent home URL");
    c = {red::TreeAction::Unload}; c.id = other;
    r = apply(c); Check(static_cast<bool>(r) && !Find(r.snapshot, other).archived && Find(r.snapshot, other).favorite, "unloading keeps favorite identity and home");
    Check(Find(r.snapshot, other).closed_at > 1700000000000LL && Find(r.snapshot, other).closed_at >= Find(r.snapshot, other).last_active_at,
          "closing records when (Ctrl+Tab leaves the tab out until it is used again)");
    Check(Find(store.Read().snapshot, other).closed_at == Find(r.snapshot, other).closed_at, "the closing time is saved");
    {
      const auto closed = Find(r.snapshot, other).closed_at;
      Sleep(5);
      c = {red::TreeAction::Activate}; c.id = other; r = apply(c);
      Check(static_cast<bool>(r) && Find(r.snapshot, other).last_active_at > closed, "using the tab again puts it after its closing");
      c = {red::TreeAction::Unload}; c.id = other; r = apply(c);
    }
    const auto before_archive = store.Read().snapshot;
    c = {red::TreeAction::Archive}; c.id = other;
    r = apply(c); Check(static_cast<bool>(r) && Find(r.snapshot, other).archived && !Find(r.snapshot, other).favorite, "explicit removal goes to recoverable archive");
    Check(Find(r.snapshot, other).archived_at > 1700000000000LL, "archiving records when it happened (epoch ms)");
    c = {red::TreeAction::Activate}; c.id = other; Check(apply(c).code == 400, "archived entry cannot activate without restore");
    c.expected_revision = before_archive.revision;
    Check(store.Apply(c, &before_archive, nullptr, true).code == 409,
          "a deferred selection does not reopen a newly archived entry");
    c = {red::TreeAction::Restore}; c.id = other;
    r = apply(c); Check(static_cast<bool>(r) && r.snapshot.active_id == other && !Find(r.snapshot, other).archived && !Find(r.snapshot, other).pinned, "restore retains identity and returns to Today");
    Check(Find(r.snapshot, other).archived_at == 0, "restore clears the archive time");
    c = {red::TreeAction::Place}; c.id = folder; c.section = "today";
    Check(apply(c).code == 400, "folder cannot become a Today tab");
    c = {red::TreeAction::CreateTab}; c.title = "Extension"; c.url = "chrome-extension://mnjggcdmjocbbbhaepdhchncahnbgone/help/index.html";
    r = apply(c); Check(static_cast<bool>(r) && Find(r.snapshot, r.created_id).url == c.url, "extension-opened page persists as a Today tab");
    c = {red::TreeAction::CreateTab}; c.title = "History"; c.url = "sol://ui/history.html";
    r = apply(c); Check(static_cast<bool>(r) && Find(r.snapshot, r.created_id).url == c.url, "exact history page address persists as a tab");
    {
      int roots = 0; bool first = false;
      for (const auto& n : r.snapshot.nodes) if (n.parent.empty()) { ++roots; if (n.id == r.created_id) first = n.position == 0; }
      std::vector<int> positions;
      for (const auto& n : r.snapshot.nodes) if (n.parent.empty()) positions.push_back(n.position);
      std::sort(positions.begin(), positions.end());
      bool dense = true; for (int i = 0; i < roots; ++i) dense = dense && positions[i] == i;
      Check(first && dense, "new Today tab opens first; root order stays dense");
    }
    {
      // A link's tab opens right below its opener; the next link from it goes below that one.
      const auto opener = r.created_id;
      c = {red::TreeAction::CreateTab}; c.title = "Link one"; c.url = "https://example.com/1"; c.after = opener;
      r = apply(c); const auto one = r.created_id;
      c = {red::TreeAction::CreateTab}; c.title = "Link two"; c.url = "https://example.com/2"; c.after = one;
      r = apply(c); const auto two = r.created_id;
      const int at = Find(r.snapshot, opener).position;
      Check(static_cast<bool>(r) && Find(r.snapshot, one).position == at + 1 && Find(r.snapshot, two).position == at + 2,
            "link tabs open below their opener in click order");
      std::vector<int> positions;
      for (const auto& n : r.snapshot.nodes) if (n.parent.empty()) positions.push_back(n.position);
      std::sort(positions.begin(), positions.end());
      bool dense = true; for (size_t i = 0; i < positions.size(); ++i) dense = dense && positions[i] == static_cast<int>(i);
      Check(dense, "root order stays dense after a link tab");
      c = {red::TreeAction::CreateTab}; c.title = "From pinned"; c.url = "https://example.com/3"; c.after = folder;
      r = apply(c); Check(static_cast<bool>(r) && Find(r.snapshot, r.created_id).position == 0, "an opener outside Today leaves the tab first");
    }
    c = {red::TreeAction::Activate}; c.id = tab; Check(static_cast<bool>(apply(c)), "restore active selection for restart");
    for (int i = 0; i < 13; ++i) {
      c = {red::TreeAction::CreateTab}; c.title = "Favorite cap"; c.url = "https://example.com/";
      r = apply(c); const auto id = r.created_id;
      c = {red::TreeAction::Place}; c.id = id; c.section = "favorites";
      r = apply(c); Check(i < 12 ? static_cast<bool>(r) : r.code == 400, "twelve-favorite limit is enforced natively");
    }
    expected = store.Read().snapshot;
  }
  {
    red::TreeStore store;
    const auto r = store.Open(path);
    Check(static_cast<bool>(r) && r.snapshot.nodes == expected.nodes && r.snapshot.active_id == tab && r.snapshot.revision == expected.revision &&
          r.snapshot.sidebar_width == 336 && r.snapshot.ActiveSpace() && r.snapshot.ActiveSpace()->theme_hue == 145 &&
          r.snapshot.ActiveSpace()->theme_noise == 35,
          "restart restores exact tree, page metadata, width, theme and active ID");
    Check(Find(r.snapshot, tab).pinned && !Find(r.snapshot, folder).expanded, "saved flags restored");
  }
  {
    // Spaces: own Pinned/Today, shared Favorites, remembered page, move, delete.
    const auto spaces_path = path.wstring() + L"-spaces";
    {
    red::TreeStore store; auto opened = store.Open(spaces_path);
    Check(static_cast<bool>(opened), "open spaces fixture");
    auto apply = [&](red::TreeCommand c) { c.expected_revision = store.Read().snapshot.revision; return store.Apply(c); };
    const auto home = store.Read().snapshot.active_space;
    red::TreeCommand c{red::TreeAction::CreateTab}; c.title = "Home page"; c.url = "https://example.com/home"; c.value = true;
    const auto home_tab = apply(c).created_id;
    c = {red::TreeAction::CreateTab}; c.title = "Shared"; c.url = "https://example.com/fav";
    const auto favorite = apply(c).created_id;
    c = {red::TreeAction::Place}; c.id = favorite; c.section = "favorites"; apply(c);
    c = {red::TreeAction::CreateSpace}; c.title = "Work"; c.icon = "💼";
    auto r = apply(c); const auto work = r.created_id;
    Check(r && r.snapshot.active_space == work && r.snapshot.active_id.empty() && r.snapshot.spaces.size() == 2 &&
          r.snapshot.ActiveSpace()->icon == "💼" && r.snapshot.ActiveSpace()->theme_hue != r.snapshot.spaces[0].theme_hue,
          "a new space opens empty with its own color");
    c = {red::TreeAction::CreateTab}; c.title = "Work page"; c.url = "https://example.com/work"; c.value = true;
    r = apply(c); const auto work_tab = r.created_id;
    Check(r && Find(r.snapshot, work_tab).space == work && Find(r.snapshot, home_tab).space == home &&
          Find(r.snapshot, favorite).space.empty(), "new tabs join the active space; Favorites belong to none");
    c = {red::TreeAction::SwitchSpace}; c.id = home; r = apply(c);
    Check(r && r.snapshot.active_space == home && r.snapshot.active_id == home_tab, "switching returns to the page last shown there");
    c = {red::TreeAction::SwitchSpace}; c.id = work; c.live_nodes.emplace(); r = apply(c);
    Check(r && r.snapshot.active_space == work && r.snapshot.active_id.empty(), "with nothing loaded a space opens on the empty tab");
    c = {red::TreeAction::SwitchSpace}; c.id = home; c.live_nodes = std::vector<std::string>{home_tab}; r = apply(c);
    Check(r && r.snapshot.active_id == home_tab, "a loaded page is still where the space opens");
    c = {red::TreeAction::SwitchSpace}; c.id = work; c.live_nodes = std::vector<std::string>{}; r = apply(c);
    Check(r && r.snapshot.active_id.empty(), "the remembered page is kept for later but not loaded");
    c = {red::TreeAction::SwitchSpace}; c.id = home; r = apply(c);
    c = {red::TreeAction::Activate}; c.id = favorite; r = apply(c);
    Check(r && r.snapshot.active_space == home, "a Favorite opens in the current space");
    c = {red::TreeAction::Activate}; c.id = work_tab; r = apply(c);
    Check(r && r.snapshot.active_space == work, "showing another space's page enters that space");
    c = {red::TreeAction::MoveToSpace}; c.id = home_tab; c.space = work; r = apply(c);
    Check(r && Find(r.snapshot, home_tab).space == work, "a tab moves to another space");
    c = {red::TreeAction::MoveToSpace}; c.id = favorite; c.space = home;
    Check(apply(c).code == 400, "Favorites do not move between spaces");
    c = {red::TreeAction::EditSpace}; c.id = work; c.title = "Job"; c.icon = "J"; r = apply(c);
    Check(r && r.snapshot.ActiveSpace()->name == "Job", "rename a space");
    c = {red::TreeAction::EditSpace}; c.id = work; c.title = "  "; c.icon = "";
    Check(apply(c).code == 400, "reject a nonempty, whitespace-only Space name");
    c.title.clear(); c.icon = "J"; r = apply(c);
    Check(r && r.snapshot.ActiveSpace()->name.empty() && r.snapshot.ActiveSpace()->icon == "J" &&
          Find(r.snapshot, work_tab).space == work, "clearing a name retains the Space identity, icon and tabs");
    {
      red::TreeStore reopened;
      const auto persisted = reopened.Open(spaces_path);
      Check(persisted && persisted.snapshot.active_space == work && persisted.snapshot.ActiveSpace()->name.empty(),
            "an empty Space name survives a new connection");
    }
    c = {red::TreeAction::MoveSpace}; c.id = work; c.position = 0; r = apply(c);
    Check(r && r.snapshot.spaces[0].id == work && r.snapshot.spaces[0].position == 0, "reorder spaces");
    c = {red::TreeAction::DeleteSpace}; c.id = work; r = apply(c);
    Check(r && r.snapshot.spaces.size() == 1 && r.snapshot.active_space == home && Find(r.snapshot, work_tab).id.empty() &&
          Find(r.snapshot, home_tab).id.empty() && !Find(r.snapshot, favorite).id.empty(),
          "deleting a space removes its entries, keeps Favorites and lands in a remaining space");
    c = {red::TreeAction::DeleteSpace}; c.id = home;
    Check(apply(c).code == 409, "the last space stays");
    c = {red::TreeAction::CreateSpace}; r = apply(c);
    const auto unnamed = r.created_id;
    Check(r && r.snapshot.active_space == unnamed && r.snapshot.ActiveSpace()->name.empty(), "create a Space without a name");
    c = {red::TreeAction::ExportSpace}; c.id = unnamed; c.space = home; r = apply(c);
    const auto exported = Find(r.snapshot, r.created_id);
    Check(r && exported.folder && exported.title == "Space 2" && exported.space == home,
          "exporting an unnamed Space creates a numbered folder");
    }
    for (const auto& suffix : {L"", L"-wal", L"-shm"}) { std::error_code error; std::filesystem::remove(spaces_path + suffix, error); }
  }
  // Native Peek promotion adopts a live browser identity once, without remapping it.
  const auto peek_path=path.wstring()+L"-peek";
  {
    red::TreeStore store; auto result=store.Open(peek_path);
    red::TreeCommand command{red::TreeAction::CreateTab}; command.expected_revision=result.snapshot.revision;
    command.id="f22dc282-4817-4b71-bc6d-98857c97ca55"; command.url="https://example.com/peek"; command.title="Live preview"; command.value=true;
    result=store.Apply(command);
    Check(result && result.created_id==command.id && result.snapshot.active_id==command.id && !Find(result.snapshot,command.id).pinned,
      "Peek promotion creates one Today entry with the existing live identity");
    command.expected_revision=result.snapshot.revision;
    const auto before=store.Read().snapshot;
    Check(store.Apply(command).code==400 && store.Read().snapshot.nodes==before.nodes && store.Read().snapshot.revision==before.revision,
      "duplicate Peek adoption is rejected atomically");
    command={red::TreeAction::CreateTab}; command.expected_revision=before.revision; command.title="Second preview";
    command.id="d53dd772-9cb1-4f08-8b63-ecfb526cb953"; command.url="https://example.com/second"; command.value=true;
    command.split_with=before.active_id;
    result=store.Apply(command);
    Check(result && result.snapshot.splits.size()==1 && result.snapshot.splits[0].anchor==before.active_id &&
      result.snapshot.splits[0].pages==std::vector<std::string>{before.active_id,command.id} && result.snapshot.active_id==command.id,"Peek adoption and split creation commit together");
    const auto split_before=store.Read().snapshot;
    command.expected_revision=split_before.revision; command.id="2270beb4-82bf-4f32-8d05-dd9300cbf006";
    Check(store.Apply(command).code==409 && store.Read().snapshot.nodes==split_before.nodes && store.Read().snapshot.revision==split_before.revision,
      "raced source split rejects Peek creation without leaving an orphan Today entry");
    command={red::TreeAction::CreateTab}; command.expected_revision=split_before.revision; command.title="Pinned original"; command.url="https://example.com/home";
    result=store.Apply(command); const auto persistent=result.created_id;
    command={red::TreeAction::Pin}; command.expected_revision=result.snapshot.revision; command.id=persistent; command.value=true; result=store.Apply(command);
    command={red::TreeAction::CreateTab}; command.expected_revision=result.snapshot.revision; command.id="27716aca-a501-4afb-b896-79398529a452";
    command.url="https://example.com/peek-copy"; command.title="Peek copy"; command.value=true; command.split_with=persistent;
    command.split_source_url="https://example.com/current"; command.split_source_title="Pinned current"; result=store.Apply(command);
    Check(result && Find(result.snapshot,persistent).pinned && Find(result.snapshot,persistent).url=="https://example.com/home" &&
      result.snapshot.splits.back().anchor!=persistent && !Find(result.snapshot,result.snapshot.splits.back().anchor).pinned &&
      Find(result.snapshot,result.snapshot.splits.back().anchor).url=="https://example.com/current" && result.snapshot.splits.back().pages.back()==command.id,
      "Pinned Peek split creates two Today members and keeps the original home unchanged");
  }
  for (const auto& suffix:{L"",L"-wal",L"-shm"}) { std::error_code error; std::filesystem::remove(peek_path+suffix,error); }
  // Split membership is separate from tab identity and original placement.
  const auto split_path = path.wstring() + L"-splits";
  std::string split_first, split_second;
  red::SplitGroup split_saved;
  {
    red::TreeStore store; Check(static_cast<bool>(store.Open(split_path)), "split database opens");
    auto apply = [&](red::TreeCommand c) { c.expected_revision = store.Read().snapshot.revision; return store.Apply(c); };
    red::TreeCommand c{red::TreeAction::CreateTab}; c.title = "First"; c.url = "https://example.com/a";
    auto r = apply(c); split_first = r.created_id;
    c.title = "Second"; c.url = "https://example.com/b"; r = apply(c); split_second = r.created_id;
    c = {red::TreeAction::Pin}; c.id = split_first; c.value = true; Check(static_cast<bool>(apply(c)), "split anchor can be pinned");
    const auto original = store.Read().snapshot.nodes;
    c = {red::TreeAction::CreateSplit}; c.id = split_first; c.parent = split_first;
    Check(apply(c).code == 400 && store.Read().snapshot.splits.empty(), "self split rejected without partial write");
    c.parent = split_second; c.reversed = true; r = apply(c);
    Check(r && r.snapshot.splits.size() == 1 && r.snapshot.nodes == original && red::FormatSplitLayout(r.snapshot.splits[0].layout) == "h(5000*1,5000*0)",
          "split references original pages without moving or renaming them");
    Check(apply(c).code == 409, "duplicate split membership rejected");
    c = {red::TreeAction::LayoutSplit}; c.id = split_first;
    const auto before = store.Read().snapshot;
    for (const char* bad : {"h(9999*0,1*1)", "h(5000*0,5000*1,0*2)", "v(5000*0,5000*0)", "h(5000*0, 5000*1)"}) {
      c.layout = bad;
      Check(apply(c).code == 400 && store.Read().snapshot.revision == before.revision && store.Read().snapshot.splits == before.splits,
            "invalid split layout rolls back atomically");
    }
    c.layout = "v(2500*1,7500*0)"; c.value = true;
    Check(apply(c).code == 400, "only a 2x2 grid can link its dividers");
    c.value = false; r = apply(c);
    Check(r && red::FormatSplitLayout(r.snapshot.splits[0].layout) == "v(2500*1,7500*0)", "split shares and direction save together");
    c = {red::TreeAction::SwapSplit}; c.id = split_first; r = apply(c);
    Check(r && red::FormatSplitLayout(r.snapshot.splits[0].layout) == "v(2500*0,7500*1)", "swap exchanges the pages between the two places");
    c = {red::TreeAction::Rename}; c.id = split_first; c.title = "First renamed"; apply(c);
    c.id = split_second; c.title = "Second renamed"; r = apply(c);
    Check(r && Find(r.snapshot,split_first).title == "First renamed" && Find(r.snapshot,split_second).title == "Second renamed",
          "split pages have independent real tab titles");
    if (r && r.snapshot.splits.size() == 1) split_saved = r.snapshot.splits[0];
    else Check(false,"split remains available for reopen check");
  }
  {
    red::TreeStore store; auto r = store.Open(split_path);
    Check(r && r.snapshot.splits.size() == 1 && r.snapshot.splits[0] == split_saved, "split membership and layout survive reopen");
    auto apply = [&](red::TreeCommand c) { c.expected_revision = store.Read().snapshot.revision; return store.Apply(c); };
    red::TreeCommand move{red::TreeAction::CreateFolder}; move.title = "Split container";
    r = apply(move); const auto container = r.created_id;
    move = {red::TreeAction::Place}; move.id = split_first; move.parent = container; move.section = "pinned";
    r = apply(move);
    Check(r && r.snapshot.splits.size() == 1 && Find(r.snapshot,split_first).parent == container,
          "nesting a split moves its anchor without separating pages");
    const auto before_favorite = store.Read().snapshot;
    move.parent.clear(); move.section = "favorites";
    Check(apply(move).code == 400 && store.Read().snapshot.revision == before_favorite.revision &&
          store.Read().snapshot.splits == before_favorite.splits,"Favorites conversion rejects atomically without splitting pages");
    move = {red::TreeAction::CreateSpace}; move.title = "Split destination";
    r = apply(move); const auto destination = r.created_id;
    move = {red::TreeAction::MoveToSpace}; move.id = container; move.space = destination; r = apply(move);
    Check(r && r.snapshot.splits.size() == 1 && Find(r.snapshot,split_first).parent == container &&
          Find(r.snapshot,split_second).parent.empty() && Find(r.snapshot,split_second).space == destination,
          "moving a containing folder across spaces carries its split partner atomically");
    red::TreeCommand c{red::TreeAction::RemoveSplit}; c.id = split_first; r = apply(c);
    Check(r && r.snapshot.splits.empty() && Find(r.snapshot,split_first).title == "First renamed" &&
          Find(r.snapshot,split_second).title == "Second renamed" && !Find(r.snapshot,split_second).archived,
          "unsplit keeps both pages and independent names");
    c = {red::TreeAction::CreateSplit}; c.id = split_first; c.parent = split_second; apply(c);
    c = {red::TreeAction::Unload}; c.id = split_first; c.next_active = split_second; r = apply(c);
    Check(r && r.snapshot.splits.empty() && Find(r.snapshot,split_first).pinned && !Find(r.snapshot,split_second).archived,
          "confirmed pin unload dissolves group but preserves both entries");
    c = {red::TreeAction::CreateSplit}; c.id = split_first; c.parent = split_second; apply(c);
    c = {red::TreeAction::Archive}; c.id = split_second; c.next_active = split_first; r = apply(c);
    Check(r && r.snapshot.splits.empty() && Find(r.snapshot,split_second).archived && !Find(r.snapshot,split_first).archived,
          "archiving one pane preserves its partner and removes invalid group");
  }
  for (const auto& suffix : {L"",L"-wal",L"-shm"}) { std::error_code error; std::filesystem::remove(split_path + suffix,error); }
  // Up to four panes: add, refuse a fifth, linked grid, swap, anchor hand-over and closing one pane.
  const auto four_path = path.wstring() + L"-split-four";
  {
    red::SplitGroup saved;
    std::vector<std::string> t;
    {
      red::TreeStore store; Check(static_cast<bool>(store.Open(four_path)), "four-pane database opens");
      auto apply = [&](red::TreeCommand c) { c.expected_revision = store.Read().snapshot.revision; return store.Apply(c); };
      for (int i = 0; i < 5; ++i) {
        red::TreeCommand c{red::TreeAction::CreateTab}; c.title = "Pane " + std::to_string(i); c.url = "https://example.com/" + std::to_string(i);
        t.push_back(apply(c).created_id);
      }
      red::TreeCommand c{red::TreeAction::CreateSplit}; c.id = t[0]; c.parent = t[1]; auto r = apply(c);
      auto layout = r.snapshot.splits[0].layout;
      c = {red::TreeAction::AddSplitPane}; c.id = t[0]; c.parent = t[2]; c.layout = "h(5000*0,5000*1)";
      const auto before_add = store.Read().snapshot;
      Check(apply(c).code == 400 && store.Read().snapshot.splits == before_add.splits, "added pane needs a layout that places it");
      c.layout = red::FormatSplitLayout(*red::InsertSplitPane(layout, 1, red::SplitEdge::Bottom, 2)); r = apply(c);
      Check(r && r.snapshot.splits[0].pages == std::vector<std::string>{t[0], t[1], t[2]} && r.snapshot.active_id == t[2] &&
            red::FormatSplitLayout(r.snapshot.splits[0].layout) == "h(5000*0,5000*v(5000*1,5000*2))", "a third pane joins with its layout");
      Check(apply(c).code == 409, "a page cannot join twice");
      layout = r.snapshot.splits[0].layout;
      c.parent = t[3]; c.layout = red::FormatSplitLayout(*red::InsertSplitPane(layout, 0, red::SplitEdge::Bottom, 3)); r = apply(c);
      Check(r && r.snapshot.splits[0].pages.size() == 4, "a fourth pane joins");
      c.parent = t[4]; c.layout = "h(2000*0,2000*1,2000*2,2000*3,2000*4)";
      Check(apply(c).code == 409 && store.Read().snapshot.splits[0].pages.size() == 4, "a fifth pane is refused");
      c = {red::TreeAction::LayoutSplit}; c.id = t[0]; c.layout = red::FormatSplitLayout(*red::SplitPreset("columns", 4)); c.value = true;
      Check(apply(c).code == 400, "columns cannot be linked");
      c.layout = red::FormatSplitLayout(*red::SplitPreset("grid", 4)); r = apply(c);
      Check(r && r.snapshot.splits[0].linked, "grid preset links its dividers");
      c = {red::TreeAction::SwapSplit}; c.id = t[0]; c.parent = t[0]; c.split_pane = t[3]; r = apply(c);
      Check(r && red::FormatSplitLayout(r.snapshot.splits[0].layout) == "v(5000*h(5000*3,5000*1),5000*h(5000*2,5000*0))", "swap two of four panes");
      c.split_pane = t[4];
      Check(apply(c).code == 400, "swap needs two members");
      c = {red::TreeAction::RenameSplit}; c.id = t[0]; c.title = "Research"; r = apply(c);
      saved = r.snapshot.splits[0];
    }
    red::TreeStore store; auto r = store.Open(four_path);
    Check(r && r.snapshot.splits.size() == 1 && r.snapshot.splits[0] == saved, "four panes, layout, link and title survive reopen");
    auto apply = [&](red::TreeCommand c) { c.expected_revision = store.Read().snapshot.revision; return store.Apply(c); };
    const int anchor_position = Find(r.snapshot, t[0]).position;
    red::TreeCommand c{red::TreeAction::RemoveSplitPane}; c.id = t[0]; c.parent = t[0]; r = apply(c);
    Check(r && r.snapshot.splits.size() == 1 && r.snapshot.splits[0].anchor == t[1] && r.snapshot.splits[0].pages.size() == 3 &&
          !r.snapshot.splits[0].linked, "removing the anchor hands the group to the next member");
    Check(r && Find(r.snapshot, t[1]).position == anchor_position - 1 && Find(r.snapshot, t[0]).position == anchor_position &&
          !Find(r.snapshot, t[0]).archived, "the group keeps its row and the removed tab sits directly below it");
    {
      // Taking a page out of a pair: the other keeps the row, the page lands below it.
      red::TreeCommand pair{red::TreeAction::CreateSplit}; pair.id = t[4]; pair.parent = t[0]; r = apply(pair);
      const int row = Find(r.snapshot, t[4]).position;
      pair = {red::TreeAction::Activate}; pair.id = t[4]; apply(pair);
      pair = {red::TreeAction::RemoveSplitPane}; pair.id = t[4]; pair.parent = t[4]; r = apply(pair);
      Check(r && std::none_of(r.snapshot.splits.begin(), r.snapshot.splits.end(), [&](const auto& g) { return g.Contains(t[0]); }) &&
            std::abs(Find(r.snapshot, t[0]).position - row) <= 1 && Find(r.snapshot, t[4]).position == Find(r.snapshot, t[0]).position + 1 &&
            r.snapshot.active_id == t[0],
            "a page taken out of a pair lands below the page that stays, which keeps the row and the focus");
    }
    {
      // A pinned group: a Today page taken out opens Today at its top, not below the pin.
      red::TreeCommand pin{red::TreeAction::CreateSplit}; pin.id = t[4]; pin.parent = t[0]; r = apply(pin);
      pin = {red::TreeAction::Pin}; pin.id = t[4]; pin.value = true; r = apply(pin);
      pin = {red::TreeAction::RemoveSplitPane}; pin.id = t[4]; pin.parent = t[0]; r = apply(pin);
      int top = INT_MAX;
      for (const auto& n : r.snapshot.nodes) if (!n.pinned && !n.favorite && !n.archived && n.parent.empty() && !n.folder) top = std::min(top, n.position);
      Check(r && !Find(r.snapshot, t[0]).pinned && Find(r.snapshot, t[0]).position == top && Find(r.snapshot, t[4]).pinned,
            "a Today page taken out of a pinned group lands at the top of Today");
      pin = {red::TreeAction::Pin}; pin.id = t[4]; pin.value = false; apply(pin);
    }
    c = {red::TreeAction::Unload}; c.id = t[2]; c.next_active = t[1]; r = apply(c);
    Check(r && r.snapshot.splits.size() == 1 && r.snapshot.splits[0].pages == std::vector<std::string>{t[1], t[3]},
          "closing one of three panes keeps the other two together");
    c.id = t[3]; r = apply(c);
    Check(r && r.snapshot.splits.empty(), "closing one of two panes dissolves the group");
  }
  for (const auto& suffix : {L"",L"-wal",L"-shm"}) { std::error_code error; std::filesystem::remove(four_path + suffix,error); }
  // Schema 15 -> 16: live and archived two-page groups convert exactly.
  const auto legacy_path = path.wstring() + L"-split-v15";
  {
    std::vector<std::string> t;
    {
      red::TreeStore store; Check(static_cast<bool>(store.Open(legacy_path)), "legacy split database opens");
      for (int i = 0; i < 4; ++i) {
        red::TreeCommand c{red::TreeAction::CreateTab}; c.expected_revision = store.Read().snapshot.revision;
        c.title = "Legacy " + std::to_string(i); c.url = "https://example.com/legacy" + std::to_string(i);
        t.push_back(store.Apply(c).created_id);
      }
    }
    sqlite3* db = nullptr; sqlite3_open16(legacy_path.c_str(), &db);
    const std::string downgrade = "BEGIN; DROP TABLE split_members; DROP TABLE split_groups;"
      "CREATE TABLE splits(anchor TEXT PRIMARY KEY REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,"
      "other TEXT NOT NULL UNIQUE REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,title TEXT NOT NULL DEFAULT '',"
      "ratio INTEGER NOT NULL CHECK(ratio BETWEEN 1000 AND 9000),vertical INTEGER NOT NULL,reversed INTEGER NOT NULL);"
      "CREATE TABLE archived_splits(anchor TEXT PRIMARY KEY REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,"
      "other TEXT NOT NULL UNIQUE REFERENCES nodes(id) DEFERRABLE INITIALLY DEFERRED,title TEXT NOT NULL,"
      "ratio INTEGER NOT NULL,vertical INTEGER NOT NULL,reversed INTEGER NOT NULL);"
      "INSERT INTO splits VALUES('" + t[0] + "','" + t[1] + "','Pair',6200,0,1);"
      "UPDATE nodes SET archived=1,archived_at=1 WHERE id IN('" + t[2] + "','" + t[3] + "');"
      "INSERT INTO archived_splits VALUES('" + t[2] + "','" + t[3] + "','',3000,1,0);"
      "ALTER TABLE nodes DROP COLUMN icon; PRAGMA user_version=15; COMMIT;";
    Check(sqlite3_exec(db, downgrade.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK, "schema 15 split fixture");
    sqlite3_close(db);
    red::TreeStore store; auto r = store.Open(legacy_path);
    Check(r && r.snapshot.splits.size() == 1 && r.snapshot.splits[0].anchor == t[0] &&
          r.snapshot.splits[0].pages == std::vector<std::string>{t[0], t[1]} && r.snapshot.splits[0].title == "Pair" &&
          red::FormatSplitLayout(r.snapshot.splits[0].layout) == "h(6200*1,3800*0)", "schema 15 split keeps pages, title, ratio and order");
    Check(r && r.snapshot.archived_splits.size() == 1 && r.snapshot.archived_splits[0].pages == std::vector<std::string>{t[2], t[3]} &&
          red::FormatSplitLayout(r.snapshot.archived_splits[0].layout) == "v(3000*0,7000*1)", "schema 15 archived split converts");
    sqlite3_open16(legacy_path.c_str(), &db); sqlite3_stmt* query = nullptr;
    sqlite3_prepare_v2(db, "SELECT (SELECT user_version FROM pragma_user_version),(SELECT count(*) FROM sqlite_schema WHERE name IN('splits','archived_splits'))", -1, &query, nullptr);
    Check(sqlite3_step(query) == SQLITE_ROW && sqlite3_column_int(query, 0) == 17 && sqlite3_column_int(query, 1) == 0, "schema 16 replaces the two-pane tables");
    sqlite3_finalize(query); sqlite3_close(db);
  }
  for (const auto& suffix : {L"",L"-wal",L"-shm"}) { std::error_code error; std::filesystem::remove(legacy_path + suffix,error); }
  const auto archive_path=path.wstring()+L"-auto-archive";
  std::string archive_first,archive_second; red::SplitGroup archived_layout;
  const auto archive_now=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  {
    red::TreeStore store; Check(static_cast<bool>(store.Open(archive_path)),"auto-archive store opens");
    auto apply=[&](red::TreeCommand command) { command.expected_revision=store.Read().snapshot.revision; return store.Apply(command); };
    red::TreeCommand command{red::TreeAction::CreateTab}; command.title="Archive first"; command.url="https://example.com/first";
    archive_first=apply(command).created_id; command.title="Archive second"; command.url="https://example.com/second"; archive_second=apply(command).created_id;
    command={red::TreeAction::CreateSplit}; command.id=archive_first; command.parent=archive_second; command.reversed=true; apply(command);
    command={red::TreeAction::LayoutSplit}; command.id=archive_first; command.layout="v(3500*1,6500*0)";
    auto result=apply(command); if (result && !result.snapshot.splits.empty()) archived_layout=result.snapshot.splits[0];
    const auto revision=result.snapshot.revision;
    result=store.TouchTabs({{archive_first,archive_now-13LL*3600000},{archive_second,archive_now-13LL*3600000}});
    Check(result && result.snapshot.revision==revision,"activity persistence leaves structural revision unchanged");
    command={red::TreeAction::AutoArchive}; command.id=archive_first; command.not_after=archive_now-12LL*3600000;
    result=apply(command);
    Check(result && result.snapshot.splits.empty() && result.snapshot.archived_splits.size()==1 &&
      Find(result.snapshot,archive_first).archived && Find(result.snapshot,archive_second).archived,"idle Today group archives atomically with layout metadata");
  }
  {
    red::TreeStore store; auto result=store.Open(archive_path);
    Check(result && result.snapshot.archived_splits.size()==1 && result.snapshot.archived_splits[0]==archived_layout,"archived split survives restart");
    auto apply=[&](red::TreeCommand command) { command.expected_revision=store.Read().snapshot.revision; return store.Apply(command); };
    red::TreeCommand command{red::TreeAction::Restore}; command.id=archive_second; result=apply(command);
    Check(result && result.snapshot.archived_splits.empty() && result.snapshot.splits.size()==1 &&
      result.snapshot.splits[0]==archived_layout && !Find(result.snapshot,archive_first).archived &&
      Find(result.snapshot,archive_second).last_active_at>archive_now-3600000,"restoring either member restores the whole group and renews its time");
    const auto revision=result.snapshot.revision;
    command={red::TreeAction::AutoArchive}; command.id=archive_first; command.not_after=archive_now-12LL*3600000;
    Check(apply(command).code==409 && store.Read().snapshot.revision==revision,"recent restored tabs reject stale expiry atomically");
    store.TouchTabs({{archive_first,archive_now-13LL*3600000},{archive_second,archive_now-13LL*3600000}});
    command={red::TreeAction::Pin}; command.id=archive_second; command.value=true; apply(command);
    command={red::TreeAction::AutoArchive}; command.id=archive_first; command.not_after=archive_now-12LL*3600000;
    Check(apply(command).code==409 && store.Read().snapshot.splits.size()==1,"mixed Pinned/Today split is exempt");
  }
  for (const auto& suffix:{L"",L"-wal",L"-shm"}) { std::error_code error; std::filesystem::remove(archive_path+suffix,error); }
  wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring crash_command = L"\"" + std::wstring(exe) + L"\" --crash-write \"" + path.wstring() + L"\"";
  STARTUPINFOW startup{}; startup.cb = sizeof(startup); PROCESS_INFORMATION process{};
  if (CreateProcessW(exe, crash_command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
    auto wait = WaitForSingleObject(process.hProcess, 5000);
    if (wait != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 89);
    DWORD code = 0; GetExitCodeProcess(process.hProcess, &code);
    Check(code == 77, "interrupted writer executed");
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
    red::TreeStore store; const auto r = store.Open(path);
    Check(static_cast<bool>(r) && r.snapshot.nodes == expected.nodes && r.snapshot.revision == expected.revision,
          "recover database after process exit in uncommitted write");
  } else Check(false, "launch interrupted writer");
  for (const auto& suffix : {L"", L"-wal", L"-shm"}) {
    std::error_code error; std::filesystem::remove(path.wstring() + suffix, error);
  }
  {
    red::TreeStore store;auto start=store.Open(":memory:");const auto first=start.snapshot.active_space;
    red::TreeCommand create{red::TreeAction::CreateSpace};create.expected_revision=start.snapshot.revision;create.title="Palette scope";
    const auto second=store.Apply(create);Check(second&&second.snapshot.active_space!=first,"palette scope fixture switches space");
    red::ThemePalette palette;palette.count=2;palette.fill=47;
    const auto saved=store.SetTheme(40,42,1,11,first,palette);
    const auto old=std::find_if(saved.snapshot.spaces.begin(),saved.snapshot.spaces.end(),[&](const auto& item){return item.id==first;});
    Check(saved&&saved.snapshot.active_space==second.snapshot.active_space&&!saved.snapshot.ActiveSpace()->theme_palette&&
      old!=saved.snapshot.spaces.end()&&old->theme_palette==palette,"late explicit-space save leaves the active space untouched");
  }
  const auto profiles_path = path.wstring() + L"-profiles";
  std::string personal, work, work_space, personal_favorite, work_favorite;
  {
    red::TreeStore store; const auto initial = store.Open(profiles_path);
    personal = initial.snapshot.active_space;
    Check(initial && initial.snapshot.profiles.size() == 1 && initial.snapshot.profiles[0].id == "default" &&
      initial.snapshot.ActiveSpace()->profile == "default", "existing workspace defaults to original profile");
    auto apply = [&](red::TreeCommand command) { command.expected_revision=store.Read().snapshot.revision; return store.Apply(command); };
    red::TreeCommand command{red::TreeAction::CreateProfile}; command.title="Work";
    auto result = apply(command); work=result.created_id;
    Check(result && red::ValidBrowsingProfileId(work) && result.snapshot.active_space==personal, "profile creation keeps current Space");
    command={red::TreeAction::RenameProfile}; command.id=work; command.title="Office"; result=apply(command);
    const auto renamed=std::find_if(result.snapshot.profiles.begin(),result.snapshot.profiles.end(),[&](const auto& p){return p.id==work;});
    Check(result && renamed!=result.snapshot.profiles.end() && renamed->name=="Office", "profile rename preserves its identity");
    command={red::TreeAction::CreateTab}; command.title="Personal"; command.url="https://example.com/personal"; result=apply(command); personal_favorite=result.created_id;
    command={red::TreeAction::Place}; command.id=personal_favorite; command.section="favorites"; result=apply(command);
    Check(result && Find(result.snapshot,personal_favorite).profile=="default", "Favorite captures originating profile");
    command={red::TreeAction::CreateSpace}; command.title="Work"; command.profile=work; result=apply(command); work_space=result.created_id;
    command={red::TreeAction::SwitchSpace}; command.id=personal; result=apply(command);
    command={red::TreeAction::CreateTab}; command.title="Little Window"; command.url="https://example.com/little"; command.space=work_space;
    result=apply(command); const auto sent=result.created_id;
    Check(result && result.snapshot.active_space==personal && Find(result.snapshot,sent).space==work_space &&
        red::BrowsingProfileId(result.snapshot,sent)==work, "an inactive tab can be sent directly to a different Space and profile");
    command.space="ffffffff-ffff-ffff-ffff-ffffffffffff";
    Check(apply(command).code==400, "sending a tab to a missing Space is rejected");
    command={red::TreeAction::RemoveLeaf}; command.id=sent; result=apply(command);
    command={red::TreeAction::SwitchSpace}; command.id=work_space; result=apply(command);
    Check(result && result.snapshot.ActiveSpace()->profile==work && red::OrderedTabsForSpace(result.snapshot,work_space).empty(), "different profile hides personal Favorites");
    command={red::TreeAction::Activate}; command.id=personal_favorite;
    Check(apply(command).code==400, "cannot activate another profile's Favorite");
    command.space=work_space;
    Check(apply(command).code==400, "explicit Space must belong to the Favorite's profile");
    command.space=personal; result=apply(command);
    Check(result && result.snapshot.active_space==personal && result.snapshot.active_id==personal_favorite,
      "native activation selects the Favorite and its Space in one transaction");
    command={red::TreeAction::SwitchSpace}; command.id=work_space; result=apply(command);
    Check(result && result.snapshot.active_space==work_space, "return to Work after native activation");
    command={red::TreeAction::CreateTab}; command.title="Office"; command.url="https://example.com/office"; result=apply(command); work_favorite=result.created_id;
    command={red::TreeAction::Place}; command.id=work_favorite; command.section="favorites"; result=apply(command);
    Check(result && Find(result.snapshot,work_favorite).profile==work && red::OrderedTabsForSpace(result.snapshot,work_space)==std::vector<std::string>{work_favorite},
      "Favorites are scoped to the profile");
    command={red::TreeAction::CreateSpace}; command.title="Shared office"; result=apply(command);
    Check(result && result.snapshot.ActiveSpace()->profile==work && red::OrderedTabsForSpace(result.snapshot,result.created_id)==std::vector<std::string>{work_favorite},
      "new Space inherits profile and shares its Favorites");
    command={red::TreeAction::CreateTab}; command.title="Split anchor"; command.url="https://example.com/anchor"; result=apply(command); const auto anchor=result.created_id;
    command={red::TreeAction::CreateSplit}; command.id=anchor; command.parent=personal_favorite;
    Check(apply(command).code==400, "Split View cannot cross profile boundaries");
    auto invalid=store.Read().snapshot; invalid.active_id=personal_favorite;
    Check(!red::TreeStore::ValidateSnapshot(invalid), "snapshot rejects active Favorite from another profile");
    invalid=store.Read().snapshot; invalid.splits.push_back(red::SplitGroup::Pair(anchor,personal_favorite));
    Check(!red::TreeStore::ValidateSnapshot(invalid), "snapshot rejects imported cross-profile Split View");
    command={red::TreeAction::SetSpaceProfile}; command.id=work_space; command.profile="../escape";
    Check(apply(command).code==400 && red::ValidBrowsingProfileId("default") && !red::ValidBrowsingProfileId("../escape"), "unknown/path-shaped profiles are rejected");
    command.profile="default"; result=apply(command);
    const auto changed=std::find_if(result.snapshot.spaces.begin(),result.snapshot.spaces.end(),[&](const auto& s){return s.id==work_space;});
    Check(result && changed!=result.snapshot.spaces.end() && changed->profile=="default" && changed->active_id.empty(), "profile reassignment resets remembered landing page");
  }
  {
    red::TreeStore store; const auto restored=store.Open(profiles_path);
    Check(restored && restored.snapshot.profiles.size()==2 && red::BrowsingProfileId(restored.snapshot,personal_favorite)=="default" &&
      red::BrowsingProfileId(restored.snapshot,work_favorite)==work, "profile identities and Favorites survive SQLite restart");
  }
  for (const auto& suffix:{L"",L"-wal",L"-shm"}) { std::error_code error; std::filesystem::remove(profiles_path+suffix,error); }
  // Profile deletion: Spaces and Favorites move to the chosen profile; Favorites
  // beyond its 12 become Pinned tabs and leave their split views.
  const auto deletion_path = path.wstring() + L"-profile-delete";
  std::string doomed, doomed_space, kept_favorite, demoted_favorite, split_anchor;
  {
    red::TreeStore store; const auto initial=store.Open(deletion_path); const auto home=initial.snapshot.active_space;
    auto apply=[&](red::TreeCommand item){item.expected_revision=store.Read().snapshot.revision;return store.Apply(item);};
    auto favorite=[&](const std::string& title){
      red::TreeCommand item{red::TreeAction::CreateTab}; item.title=title; item.url="https://example.com/"+title; auto made=apply(item);
      item={red::TreeAction::Place}; item.id=made.created_id; item.section="favorites"; return apply(item) ? made.created_id : std::string();
    };
    for (int i=0;i<11;++i) Check(!favorite("home"+std::to_string(i)).empty(),"default profile Favorite fixture");
    red::TreeCommand item{red::TreeAction::CreateProfile}; item.title="Temporary"; auto result=apply(item); doomed=result.created_id;
    item={red::TreeAction::CreateSpace}; item.title="Temp"; item.profile=doomed; result=apply(item); doomed_space=result.created_id;
    kept_favorite=favorite("tempA"); demoted_favorite=favorite("tempB");
    // The first in sidebar order keeps the last free Favorite slot.
    if (const auto now=store.Read().snapshot; Find(now,demoted_favorite).position<Find(now,kept_favorite).position) std::swap(kept_favorite,demoted_favorite);
    item={red::TreeAction::CreateTab}; item.title="Anchor"; item.url="https://example.com/anchor"; result=apply(item); split_anchor=result.created_id;
    item={red::TreeAction::CreateSplit}; item.id=split_anchor; item.parent=demoted_favorite; result=apply(item);
    Check(result && result.snapshot.splits.size()==1 && Find(result.snapshot,kept_favorite).profile==doomed, "deletion fixture: two Favorites and a split in the doomed profile");
    item={red::TreeAction::DeleteProfile}; item.id="default"; item.profile=doomed;
    Check(apply(item).code==400, "the default profile cannot be deleted");
    item.id=doomed; item.profile=doomed; Check(apply(item).code==400, "a profile cannot hand its Spaces to itself");
    item.profile="ffffffff-ffff-ffff-ffff-ffffffffffff"; Check(apply(item).code==400, "an unknown destination profile is rejected");
    item.profile="default"; result=apply(item);
    const auto& tree=result.snapshot;
    const auto space=std::find_if(tree.spaces.begin(),tree.spaces.end(),[&](const auto& s){return s.id==doomed_space;});
    Check(result && tree.profiles.size()==1 && space!=tree.spaces.end() && space->profile=="default" && space->active_id.empty(),
      "deleting a profile reassigns its Space to the chosen profile");
    const auto kept=Find(tree,kept_favorite); const auto demoted=Find(tree,demoted_favorite);
    Check(kept.favorite && kept.profile=="default", "a Favorite that fits stays a Favorite of the chosen profile");
    Check(!demoted.favorite && demoted.pinned && demoted.space==home && demoted.parent.empty(),
      "a Favorite beyond the chosen profile's 12 becomes a Pinned tab of its first Space");
    Check(tree.splits.empty() && red::TreeStore::ValidateSnapshot(tree), "the demoted Favorite leaves its split view");
    item={red::TreeAction::DeleteProfile}; item.id=doomed; item.profile="default";
    Check(apply(item).code==400, "a deleted profile cannot be deleted twice");
  }
  {
    red::TreeStore store; const auto reopened=store.Open(deletion_path);
    Check(reopened && reopened.snapshot.profiles.size()==1 && reopened.snapshot.profiles[0].id=="default",
      "the deleted profile's row is gone after SQLite restart");
  }
  for (const auto& suffix:{L"",L"-wal",L"-shm"}) { std::error_code error; std::filesystem::remove(deletion_path+suffix,error); }
  {
    // Files of deleted profiles: removed at the next start unless Sync brought the profile back.
    namespace fs = std::filesystem;
    const fs::path root = path.wstring() + L"-profile-files";
    std::error_code error; fs::remove_all(root, error);
    const std::string gone = "11111111-2222-3333-4444-555555555555", back = "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee";
    const fs::path outside = root / "Outside";
    for (const auto& made : {root / ("Profile-" + gone) / "Default" / "Cache", root / "BrowserData" / ("Profile-" + gone),
                               root / ("Profile-" + back), root / "Default", outside})
      fs::create_directories(made, error);
    for (const auto& file : {root / ("Profile-" + gone) / "Default" / "Cookies", root / "BrowserData" / ("Profile-" + gone) / "history.sqlite3",
                             root / ("Profile-" + back) / "Preferences", outside / "keep.txt"})
      std::ofstream(file) << "x";
    Check(!red::QueueProfileDataRemoval(root, "default") && !red::QueueProfileDataRemoval(root, "../Default") &&
          !fs::exists(red::DeletedProfilesList(root)), "the default profile and path-shaped ids are never queued");
    Check(red::QueueProfileDataRemoval(root, gone) && red::QueueProfileDataRemoval(root, back) && red::QueueProfileDataRemoval(root, gone),
          "deleted profiles are queued once each");
    // A hand-edited list cannot reach outside the profile folders.
    std::ofstream(red::DeletedProfilesList(root), std::ios::app) << "..\\Outside\r\ndefault\r\n";
    const auto removal = red::RemoveDeletedProfileData(root, {"default", back});
    Check(removal.removed == 1 && removal.kept == 1 && removal.pending == 0, "one profile removed, one kept because it exists again");
    Check(!fs::exists(root / ("Profile-" + gone)) && !fs::exists(root / "BrowserData" / ("Profile-" + gone)),
          "both the Chromium folder and Sol's data folder of the deleted profile are gone");
    Check(fs::exists(root / ("Profile-" + back) / "Preferences") && fs::exists(root / "Default") && fs::exists(outside / "keep.txt"),
          "other profiles and folders are untouched");
    Check(!fs::exists(red::DeletedProfilesList(root)), "a finished list is removed");
    const auto again = red::RemoveDeletedProfileData(root, {"default"});
    Check(again.removed == 0 && again.pending == 0 && fs::exists(root / ("Profile-" + back)), "without a list nothing is removed");
    // A file still open (a crashed helper process) keeps the id listed for the next start.
    const std::string busy = "99999999-8888-7777-6666-555555555555";
    fs::create_directories(root / ("Profile-" + busy), error);
    const auto busy_file = root / ("Profile-" + busy) / "Cookies";
    std::ofstream(busy_file) << "x";
    const HANDLE held = CreateFileW(busy_file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    red::QueueProfileDataRemoval(root, busy);
    const auto blocked = red::RemoveDeletedProfileData(root, {"default"});
    Check(held != INVALID_HANDLE_VALUE && blocked.pending == 1 && blocked.removed == 0 && fs::exists(red::DeletedProfilesList(root)),
          "a profile whose files are in use stays listed");
    if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
    const auto retried = red::RemoveDeletedProfileData(root, {"default"});
    Check(retried.removed == 1 && !fs::exists(root / ("Profile-" + busy)) && !fs::exists(red::DeletedProfilesList(root)),
          "the next start finishes the removal");
    fs::remove_all(root, error);
  }
  {
    red::TreeStore store; const auto initial=store.Open(":memory:"); const auto first=initial.snapshot.active_space;
    auto apply=[&](red::TreeCommand item){item.expected_revision=store.Read().snapshot.revision;return store.Apply(item);};
    red::TreeCommand item{red::TreeAction::CreateSpace}; item.title="Project"; auto result=apply(item);const auto project=result.created_id;
    item={red::TreeAction::CreateFolder};item.title="Research";result=apply(item);const auto nested_folder=result.created_id;
    item={red::TreeAction::CreateTab};item.title="Nested";item.url="https://example.com/nested";item.parent=nested_folder;result=apply(item);const auto nested_page=result.created_id;
    item={red::TreeAction::CreateTab};item.title="Today";item.url="https://example.com/today";result=apply(item);const auto today=result.created_id;
    item={red::TreeAction::CreateTab};item.title="Archived";item.url="https://example.com/archived";result=apply(item);const auto archive=result.created_id;
    item={red::TreeAction::Archive};item.id=archive;apply(item);
    const auto before=store.Read().snapshot;
    item={red::TreeAction::CreateProfile};item.title="Client";item.spaces={project,"ffffffff-ffff-ffff-ffff-ffffffffffff"};
    Check(apply(item).code==400 && store.Read().snapshot.profiles==before.profiles && store.Read().snapshot.spaces==before.spaces,
      "profile creation with a missing Space rolls back every assignment and profile row");
    item.spaces={project,project};Check(apply(item).code==400,"duplicate profile Space assignment rejected atomically");
    item.spaces={first,project};result=apply(item);const auto client=result.created_id;
    Check(result && std::all_of(result.snapshot.spaces.begin(),result.snapshot.spaces.end(),[&](const auto& s){return s.profile==client;}),
      "profile and all selected Spaces commit together");
    item={red::TreeAction::CreateSpace};item.title="Destination";item.profile="default";result=apply(item);const auto destination=result.created_id;
    item={red::TreeAction::ExportSpace};item.id=project;item.space=project;
    Check(apply(item).code==400,"export cannot consume its own destination Space");
    item.space=destination;result=apply(item);const auto exported=result.created_id;
    const auto folder_node=Find(result.snapshot,exported);
    Check(result && result.snapshot.spaces.size()==2 && folder_node.folder && folder_node.title=="Project" && folder_node.space==destination,
      "Space exports as a named folder in its destination");
    Check(Find(result.snapshot,nested_folder).parent==exported && Find(result.snapshot,nested_page).parent==nested_folder &&
      Find(result.snapshot,today).parent==exported && Find(result.snapshot,today).pinned && Find(result.snapshot,archive).archived &&
      Find(result.snapshot,archive).space==destination && red::BrowsingProfileId(result.snapshot,today)=="default",
      "export retains nesting, Today pages, archived pages and destination profile ownership");
  }
  std::printf("Workspace storage tests: %s\n", failures ? "FAIL" : "PASS");
  return failures ? 1 : 0;
}
