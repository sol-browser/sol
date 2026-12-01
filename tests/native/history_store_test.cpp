#include "storage/history_store.h"
#include "history/title_target.h"
#include <windows.h>
#include <cstdio>
#include <sqlite3.h>
#include <tuple>

namespace {
int failures = 0;
void Check(bool test, const char* name) { if (!test) { ++failures; std::fprintf(stderr, "FAIL: %s\n", name); } }
constexpr int64_t kMinute = 60 * 1000;

void CheckSearchUpgrade(const std::filesystem::path& path) {
  constexpr int64_t t = 1'800'000'000'000;
  sqlite3* legacy = nullptr;
  const int opened = sqlite3_open16(path.c_str(), &legacy);
  const int seeded = opened == SQLITE_OK ? sqlite3_exec(legacy, R"SQL(
    PRAGMA application_id=1380271176;
    PRAGMA user_version=2;
    CREATE TABLE visits(id INTEGER PRIMARY KEY, url TEXT NOT NULL, title TEXT NOT NULL, visited_at INTEGER NOT NULL);
    CREATE INDEX visits_time ON visits(visited_at);
    CREATE INDEX visits_url ON visits(url, visited_at);
    CREATE TABLE downloads(id INTEGER PRIMARY KEY, name TEXT NOT NULL, path TEXT NOT NULL, origin TEXT NOT NULL,
      state TEXT NOT NULL, received INTEGER NOT NULL, total INTEGER NOT NULL, finished_at INTEGER NOT NULL);
    CREATE TABLE favicons(host TEXT PRIMARY KEY, png BLOB NOT NULL, updated_at INTEGER NOT NULL);
    INSERT INTO visits VALUES
      (1,'https://a.test/older','100%_done with "literal" OR \home Україна 📚🧪',1800000000000),
      (2,'https://a.test/older','100%_done again',1800000060000),
      (3,'https://a.test/older','100%_done same time',1800000060000),
      (4,'https://b.test/unique-url','100XXdone and україна',1800000120000),
      (5,'https://c.test/common','zoo ooX XYZ xyl',1800000180000);
    INSERT INTO downloads VALUES(1,'keep.txt','C:\keep.txt','','complete',5,5,1800000000000);
    INSERT INTO favicons VALUES('a.test',X'1122',1800000000000);
    CREATE TABLE visit_search(block_migration INTEGER);
  )SQL", nullptr, nullptr, nullptr) : opened;
  sqlite3_close(legacy);
  Check(seeded == SQLITE_OK, "seed a populated v2 database");
  if (seeded != SQLITE_OK) return;

  const std::vector<std::string> queries = {
    "%", "_", "100%_done", "100XXdone", R"("literal" OR \home)", "UNIQUE-URL", "Україна", "україна", "📚🧪",
    "zooXYZ", "xyl", "OR ", std::string("100%\0xyz", 8), "no match"
  };
  const auto ids = [](const std::vector<red::Visit>& visits) {
    std::vector<int64_t> result;
    for (const auto& visit : visits) result.push_back(visit.id);
    return result;
  };
  const auto days = [](const std::vector<red::VisitDay>& values) {
    std::vector<std::tuple<std::string, int64_t, int64_t>> result;
    for (const auto& day : values) result.emplace_back(day.date, day.count, day.latest);
    return result;
  };
  std::vector<std::vector<int64_t>> baseline_visits, baseline_paged, baseline_suggest;
  std::vector<std::vector<std::tuple<std::string, int64_t, int64_t>>> baseline_days;
  std::vector<int64_t> baseline_top, baseline_boundary;
  {
    red::HistoryStore scan;
    Check(scan.Open(path), "migration failure leaves v2 open for search and writes");
    Check(scan.AddVisit("https://fallback.test/", "fallback is writable", t + 240'000) != 0,
          "a failed index migration preserves history writes");
    const auto fallback = scan.Visits(0, 5, "fallback");
    Check(fallback.size() == 1 && scan.DeleteVisit(fallback.front().id), "fallback scan sees a new visit");
    for (const auto& query : queries) {
      baseline_visits.push_back(ids(scan.Visits(0, 10, query)));
      baseline_paged.push_back(ids(scan.Visits(t + kMinute, 10, query)));
      baseline_suggest.push_back(ids(scan.Suggest(query, 3)));
      baseline_days.push_back(days(scan.Days(10, query)));
    }
    // Dense recent history and a time tie that straddles the bounded window.
    for (int i = 0; i < 270; ++i)
      Check(scan.AddVisit("https://dense.test/" + std::to_string(i), "dense history", t - kMinute) != 0, "seed dense time tie");
    Check(scan.AddVisit("https://dense.test/newer", "dense history", t + kMinute / 2) != 0, "seed dense recent match");
    baseline_top = ids(scan.Suggest("dense", 1));
    baseline_boundary = ids(scan.Suggest("dense", 5));
  }
  if (sqlite3_open16(path.c_str(), &legacy) != SQLITE_OK) { sqlite3_close(legacy); Check(false, "reopen v2 fixture"); return; }
  Check(sqlite3_exec(legacy, "DROP TABLE visit_search", nullptr, nullptr, nullptr) == SQLITE_OK, "remove migration blocker");
  sqlite3_close(legacy);

  {
    red::HistoryStore indexed;
    Check(indexed.Open(path), "migrate the v2 fixture");
    for (size_t i = 0; i < queries.size(); ++i) {
      const auto& query = queries[i];
      Check(ids(indexed.Visits(0, 10, query)) == baseline_visits[i], "indexed visit filter matches the v2 scan");
      Check(ids(indexed.Visits(t + kMinute, 10, query)) == baseline_paged[i], "indexed paging matches the v2 scan");
      Check(ids(indexed.Suggest(query, 3)) == baseline_suggest[i], "indexed suggestions match the v2 scan");
      Check(days(indexed.Days(10, query)) == baseline_days[i], "indexed day counts match the v2 scan");
    }
    Check(ids(indexed.Suggest("dense", 1)) == baseline_top && ids(indexed.Suggest("dense", 5)) == baseline_boundary,
          "recent suggestions and ties across their cutoff match the full scan");
    Check(indexed.Visits(t, 5, "dense").size() == 5 && indexed.Visits(0, 10, "").size() == 10, "dense paged and unfiltered history");
    Check(indexed.Downloads(5).size() == 1 && indexed.Favicons(5).size() == 1, "upgrade preserves downloads and favicons");
    Check(indexed.Downloads(5)[0].url.empty() && indexed.Download(1) && indexed.Download(1)->name == "keep.txt",
          "an older downloads table gains an empty link column");
    const auto id = indexed.AddVisit("https://keep.test/token", "First child", t + 4 * kMinute);
    Check(id != 0 && indexed.AddVisit("https://keep.test/token", "Middle child", t + 5 * kMinute) == id,
          "a collapsed visit keeps its row ID while replacing its title");
    Check(indexed.Suggest("First child", 5).empty() && ids(indexed.Suggest("Middle child", 5)) == std::vector{id},
          "collapsed titles update the same index row");
    indexed.UpdateTitle("https://keep.test/token", "Final child");
    Check(indexed.Suggest("Middle child", 5).empty() && ids(indexed.Suggest("Final child", 5)) == std::vector{id},
          "title change replaces searchable text");
    const red::Visit imported{0, "https://import.test/a", "Migration sentinel", t + 7 * kMinute};
    Check(indexed.ImportVisits({imported, imported}) == 1 && indexed.Visits(0, 10, "sentinel").size() == 1,
          "imports update index and preserve deduplication");
    Check(indexed.DeleteVisit(id) && indexed.Suggest("Final child", 5).empty(), "single deletion removes suggestions");
    indexed.Prune(t + 2 * kMinute);
    Check(indexed.Visits(0, 10, "100%_done").empty(), "retention removes indexed rows");
    Check(indexed.DeleteRange(t, t + 8 * kMinute) == 3, "time range deletion keeps the affected row count");
  }
  {
    red::HistoryStore reopened;
    Check(reopened.Open(path) && reopened.Visits(0, 10, "").empty() && reopened.Suggest("sentinel", 5).empty(),
          "indexed deletions persist across reopen");
  }
  if (sqlite3_open16(path.c_str(), &legacy) != SQLITE_OK) { sqlite3_close(legacy); Check(false, "inspect v3 fixture"); return; }
  sqlite3_stmt* verify = nullptr;
  Check(sqlite3_prepare_v2(legacy, "SELECT (SELECT user_version FROM pragma_user_version),"
      " (SELECT v FROM visit_search_config WHERE k='secure-delete'),"
      " (SELECT count(*) FROM visit_search WHERE visit_search MATCH 'sen')", -1, &verify, nullptr) == SQLITE_OK &&
      sqlite3_step(verify) == SQLITE_ROW && sqlite3_column_int(verify, 0) == 3 &&
      sqlite3_column_int(verify, 1) == 1 && sqlite3_column_int(verify, 2) == 0, "v3 keeps secure-delete and no stale postings");
  sqlite3_finalize(verify);
  Check(sqlite3_exec(legacy, "INSERT INTO visit_search(visit_search,rank) VALUES('integrity-check',1)",
                     nullptr, nullptr, nullptr) == SQLITE_OK, "index and content remain consistent after deletions");
  sqlite3_close(legacy);
}

void CheckBulkDelete(const std::filesystem::path& path) {
  constexpr int kBulk = 4'100;
  constexpr int64_t t = 1'800'000'000'000;
  red::HistoryStore store;
  Check(store.Open(path), "open history for a large range deletion");
  std::vector<red::Visit> imported;
  for (int i = 0; i < kBulk; ++i)
    imported.push_back({0, "https://bulk.test/" + std::to_string(i), "Bulk removal fixture", t + i});
  Check(store.ImportVisits(imported) == kBulk, "index a bulk import");
  const auto kept = store.AddVisit("https://kept.test/", "Persistent survivor", t + kBulk);

  sqlite3* db = nullptr;
  if (sqlite3_open16(path.c_str(), &db) != SQLITE_OK) { sqlite3_close(db); Check(false, "open bulk test control"); return; }
  Check(sqlite3_exec(db, "CREATE TRIGGER fail_bulk BEFORE DELETE ON visits WHEN old.url='https://bulk.test/2010'"
                         " BEGIN SELECT raise(ABORT,'fixture'); END;", nullptr, nullptr, nullptr) == SQLITE_OK,
        "inject a failed bulk delete");
  Check(store.DeleteRange(t, t + kBulk) == 0 && store.Visits(0, kBulk + 2, "Bulk removal fixture").size() == kBulk,
        "failed bulk delete rolls back visits and index");
  Check(sqlite3_exec(db, "DROP TRIGGER fail_bulk", nullptr, nullptr, nullptr) == SQLITE_OK, "remove bulk test failure");
  Check(store.DeleteRange(t, t + kBulk) == kBulk && store.Suggest("Bulk removal fixture", 5).empty() &&
        store.Visits(0, 10, "Persistent survivor").size() == 1, "bulk delete rebuilds the remaining index rows");
  Check(kept != 0 && store.DeleteVisit(kept) && store.Suggest("Persistent survivor", 5).empty(),
        "the delete trigger still runs after the bulk transaction");
  Check(sqlite3_exec(db, "INSERT INTO visit_search(visit_search,rank) VALUES('integrity-check',1)",
                     nullptr, nullptr, nullptr) == SQLITE_OK, "index integrity after bulk delete and the following single delete");
  sqlite3_close(db);
}
}
int wmain() {
  {
    using red::TitleBelongsToVisit;
    // Figma: the visit is recorded before Figma adds the file name and node to the address.
    Check(TitleBelongsToVisit("https://www.figma.com/design/KEY?fuid=1", "https://www.figma.com/design/KEY/Abyss-Cup?node-id=0-1") &&
          TitleBelongsToVisit("https://www.figma.com/design/KEY/Untitled?t=a", "https://www.figma.com/design/KEY/Untitled?node-id=0-1&t=a") &&
          TitleBelongsToVisit("https://mail.google.com/mail/u/0/", "https://mail.google.com/mail/u/0/#inbox/abc"),
          "in-place address change keeps the title on the page's visit");
    Check(!TitleBelongsToVisit("https://www.youtube.com/watch?v=A", "https://www.youtube.com/watch?v=B") &&
          !TitleBelongsToVisit("https://www.figma.com/design/KEY", "https://www.figma.com/design/KEY2/Other") &&
          !TitleBelongsToVisit("https://www.figma.com/design/KEY", "https://figma.com/design/KEY/Abyss") &&
          !TitleBelongsToVisit("https://x.com/home", "https://x.com/home/status/1") &&
          !TitleBelongsToVisit("", "https://www.figma.com/design/KEY") &&
          !TitleBelongsToVisit("https://www.figma.com/design/KEY", "https://www.figma.com/design/KEY"),
          "other pages, origins and one-segment paths keep their own titles");
  }
  const auto base = std::filesystem::temp_directory_path() / (L"red-history-" + std::to_wstring(GetCurrentProcessId()));
  const auto path = base.wstring() + L".sqlite3", foreign = base.wstring() + L"-foreign.sqlite3";
  const auto upgrade = base.wstring() + L"-upgrade.sqlite3";
  const auto bulk = base.wstring() + L"-bulk.sqlite3";
  CheckSearchUpgrade(upgrade);
  CheckBulkDelete(bulk);
  {
    sqlite3* db = nullptr; sqlite3_open16(foreign.c_str(), &db);
    sqlite3_exec(db, "CREATE TABLE other(value);", nullptr, nullptr, nullptr); sqlite3_close(db);
    red::HistoryStore store; Check(!store.Open(foreign), "refuse an unrelated database");
  }
  {
    red::HistoryStore store;
    Check(store.Open(path), "open new history");
    const int64_t t = 1'800'000'000'000;
    const auto a = store.AddVisit("https://example.com/", "Example", t);
    Check(store.AddVisit("https://example.com/", "", t + kMinute) == a, "repeat within 30 minutes refreshes");
    Check(store.Visits(0, 10, "").size() == 1 && store.Visits(0, 10, "")[0].title == "Example", "refresh keeps title when new title is empty");
    store.AddVisit("https://news.test/a", "Breaking 100% news_", t + 2 * kMinute);
    store.AddVisit("https://example.com/", "Example again", t + 3 * kMinute);  // Not the latest URL: new row.
    Check(store.Visits(0, 10, "").size() == 3, "different URL in between adds a row");
    store.AddVisit("https://example.com/", "Later", t + 40 * kMinute);
    Check(store.Visits(0, 10, "").size() == 4, "after 30 minutes a new row");
    Check(store.Visits(0, 10, "")[0].url == "https://example.com/" && store.Visits(0, 10, "")[0].visited_at == t + 40 * kMinute, "newest first");
    Check(store.Visits(t + 3 * kMinute, 10, "").size() == 2, "paging before a time");
    Check(store.Visits(0, 10, "100%").size() == 1 && store.Visits(0, 10, "news_").size() == 1, "wildcards match literally");
    Check(store.Visits(0, 10, "%").size() == 1 && store.Visits(0, 10, "_").size() == 1, "bare wildcard is plain text");
    Check(store.Visits(0, 10, "NEWS.TEST").size() == 1, "case-insensitive ASCII match");
    store.AddVisit("https://old.test/", "Old", t - 2 * 24 * 60 * kMinute);  // Pruned below.
    const auto days = store.Days(10, "");
    Check(days.size() == 2 && days[0].count == 4 && days[0].latest == t + 40 * kMinute && days[1].count == 1 &&
          days[1].latest == t - 2 * 24 * 60 * kMinute && days[0].date > days[1].date && days[0].date.size() == 10, "days: newest first, counts, latest visit");
    Check(store.Days(10, "news").size() == 1 && store.Days(10, "news")[0].count == 1 && store.Days(1, "").size() == 1, "days follow the search and the limit");
    const auto suggestions = store.Suggest("example", 10);
    Check(suggestions.size() == 1 && suggestions[0].title == "Later", "one suggestion per URL, latest title");
    store.UpdateTitle("https://news.test/a", "Updated");
    Check(store.Visits(0, 10, "Updated").size() == 1, "title update");
    Check(store.DeleteVisit(store.Visits(0, 10, "Updated")[0].id) && store.Visits(0, 10, "news").empty(), "delete one visit");
    Check(!store.DeleteVisit(999999), "delete unknown visit");
    Check(store.DeleteRange(t + 30 * kMinute, t + 50 * kMinute) == 1, "delete a time range");
    store.Prune(t + 2 * kMinute);
    Check(store.Visits(0, 10, "").size() == 1, "prune old visits");

    red::DownloadRecord record{0, "report.pdf", "example.com", "complete", L"C:\\Downloads\\report.pdf", 10, 10, t};
    const auto id = store.SaveDownload(record);
    Check(id > 0, "insert download");
    record.id = id; record.state = "interrupted";
    Check(store.SaveDownload(record) == id && store.Downloads(10).size() == 1 && store.Downloads(10)[0].state == "interrupted", "update download in place");
    Check(store.Downloads(10)[0].path == std::filesystem::path(L"C:\\Downloads\\report.pdf"), "path round trip");
    record.url = "https://github.com/owner/repo/releases/download/v1/report.pdf";
    store.SaveDownload(record);
    Check(store.Download(id) && store.Download(id)->url == record.url && store.DownloadsBefore(0, 5)[0].url == record.url,
          "download link round trip");
    red::DownloadRecord unicode{0, "отчёт.pdf", "пример.рф", "complete", L"C:\\Загрузки\\отчёт.pdf", 1, 1, t + 1};
    store.SaveDownload(unicode);
    Check(store.Downloads(10)[0].path == std::filesystem::path(L"C:\\Загрузки\\отчёт.pdf"), "non-ASCII path round trip");
    Check(store.SaveDownload({0, "bad", "", "in_progress", L"C:\\x", 0, 0, t}) == 0, "only finished states are stored");
    for (int i = 0; i < 40; ++i) store.SaveDownload({0, "f" + std::to_string(i), "", "complete", L"C:\\f", 0, 0, t + 10 + i});
    Check(store.Downloads(100).size() == 42 && store.Downloads(30).size() == 30, "page keeps all; popover takes 30");
    Check(store.DownloadsBefore(t + 20, 100).size() == 12 && store.Download(store.Downloads(1)[0].id).has_value() && !store.Download(999999), "paging and lookup");
    store.DeleteDownload(store.Downloads(1)[0].id);
    Check(store.Downloads(100).size() == 41, "delete one download");
    store.ClearDownloads();
    Check(store.Downloads(100).empty(), "clear downloads");
    store.SaveFavicon("example.com", std::string("PNG\0data", 9), t);
    store.SaveFavicon("example.com", std::string("PNG\0newer", 10), t + 1);
    store.SaveFavicon("other.test", "png", t + 2);
    store.SaveFavicon("", "png", t); store.SaveFavicon("big.test", std::string(17 * 1024, 'x'), t);
    auto icons = store.Favicons(10);
    Check(icons.size() == 2 && icons[0].first == "other.test" && icons[1].second == std::string("PNG\0newer", 10), "favicons by host, binary-safe, newest first, bounded size");
    const auto imported = store.ImportFavicons({{"example.com", "replacement"}, {"new.test", "new icon"}}, t + 3);
    Check(imported && imported->size() == 1 && imported->contains("new.test"), "import adds missing favicons only");
    const auto repeat = store.ImportFavicons({{"new.test", "different icon"}}, t + 4);
    Check(repeat && repeat->empty(), "repeat favicon import is idempotent");
  }
  {
    red::HistoryStore again; Check(again.Open(path), "reopen existing history");
    Check(again.Visits(0, 10, "").size() == 1, "visits persist");
    const auto icons = again.Favicons(10);
    Check(icons.size() == 3 && icons[0] == std::pair<std::string, std::string>{"new.test", "new icon"} &&
          icons[2].second == std::string("PNG\0newer", 10), "favicons persist without overwriting existing entries");
  }
  std::error_code ignored;
  for (const auto& file : {path, path + L"-wal", path + L"-shm", foreign, upgrade, upgrade + L"-wal", upgrade + L"-shm",
                          bulk, bulk + L"-wal", bulk + L"-shm"})
    std::filesystem::remove(file, ignored);
  if (failures) return 1;
  std::puts("history store: ok");
  return 0;
}
