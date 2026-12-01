#include "storage/history_store.h"
#include <windows.h>
#include <sqlite3.h>
#include <array>
#include <limits>
#include <string_view>

namespace red {
namespace {
constexpr int kApplicationId = 0x52454448;  // "REDH"
constexpr int64_t kCollapseMs = 30LL * 60 * 1000;
constexpr int kRecentSearchRows = 256;
constexpr int kDayIndexCandidates = 16'384;
constexpr int kRebuildDeleteRows = 4'096;
constexpr char kSearchDeleteTrigger[] =
    "CREATE TRIGGER visit_search_delete AFTER DELETE ON visits BEGIN"
    " INSERT INTO visit_search(visit_search, rowid, title, url) VALUES('delete', old.id, old.title, old.url); END;";
constexpr char kRebuildSearch[] = "INSERT INTO visit_search(visit_search) VALUES('rebuild');";
constexpr char kSearchSchema[] =
    "CREATE VIRTUAL TABLE visit_search USING fts5(title, url, content='visits', content_rowid='id',"
    " tokenize='trigram', detail=none, columnsize=0);"
    "INSERT INTO visit_search(visit_search, rank) VALUES('secure-delete', 1);"
    "CREATE TRIGGER visit_search_insert AFTER INSERT ON visits BEGIN"
    " INSERT INTO visit_search(rowid, title, url) VALUES(new.id, new.title, new.url); END;"
    "CREATE TRIGGER visit_search_update AFTER UPDATE OF title, url ON visits"
    " WHEN old.title != new.title OR old.url != new.url BEGIN"
    " INSERT INTO visit_search(visit_search, rowid, title, url) VALUES('delete', old.id, old.title, old.url);"
    " INSERT INTO visit_search(rowid, title, url) VALUES(new.id, new.title, new.url); END;";
constexpr char kPruneFavicons[] = "DELETE FROM favicons WHERE host NOT IN (SELECT host FROM favicons ORDER BY updated_at DESC LIMIT 1000)";
bool ValidFaviconRecord(const std::string& host, const std::string& png) {
  return !host.empty() && host.size() <= 253 && !png.empty() && png.size() <= 16 * 1024;
}
class Statement {
 public:
  Statement(sqlite3* db, const char* sql) { sqlite3_prepare_v2(db, sql, -1, &value, nullptr); }
  ~Statement() { sqlite3_finalize(value); }
  Statement(const Statement&) = delete;
  Statement& operator=(const Statement&) = delete;
  void Text(int index, const std::string& text) { sqlite3_bind_text(value, index, text.c_str(), static_cast<int>(text.size()), SQLITE_TRANSIENT); }
  void Int(int index, int64_t number) { sqlite3_bind_int64(value, index, number); }
  bool Row() { return value && sqlite3_step(value) == SQLITE_ROW; }
  bool Done() { return value && sqlite3_step(value) == SQLITE_DONE; }
  std::string Column(int index) {
    const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(value, index));
    return text ? text : "";
  }
  int64_t Number(int index) { return sqlite3_column_int64(value, index); }
  sqlite3_stmt* value = nullptr;
};
// Escapes LIKE wildcards so the query is matched as plain text.
std::string Pattern(const std::string& query) {
  std::string out = "%";
  for (const char c : query) { if (c == '%' || c == '_' || c == '\\') out.push_back('\\'); out.push_back(c); }
  return out + "%";
}
// A compact FTS index stores which rows contain each trigram. A few separate
// grams narrow the candidates; the original LIKE still decides every match.
std::string SearchTerms(const std::string& query, bool indexed) {
  if (!indexed || query.size() < 3 || query.size() > 800 || query.find('\0') != std::string::npos ||
      !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, query.data(), static_cast<int>(query.size()), nullptr, 0)) return {};
  std::vector<size_t> starts;
  starts.reserve(query.size() + 1);
  for (size_t i = 0; i < query.size(); ++i)
    if ((static_cast<unsigned char>(query[i]) & 0xc0) != 0x80) starts.push_back(i);
  if (starts.size() < 3) return {};
  starts.push_back(query.size());
  const size_t last = starts.size() - 4;
  const std::array positions{size_t{0}, last / 2, last};
  std::string terms;
  size_t previous = starts.size();
  for (const size_t pos : positions) {
    if (pos == previous) continue;
    if (!terms.empty()) terms += " AND ";
    terms += '"';
    for (size_t i = starts[pos]; i < starts[pos + 3]; ++i) {
      if (query[i] == '"') terms += '"';
      terms += query[i];
    }
    terms += '"';
    previous = pos;
  }
  return terms;
}
std::string SearchSql(std::string_view select, std::string_view condition, bool indexed,
                      std::string_view scan = "visits v") {
  std::string sql(select);
  sql += " FROM ";
  if (indexed) sql += "visit_search CROSS JOIN visits v ON v.id=visit_search.rowid WHERE visit_search MATCH ?5 AND ";
  else { sql += scan; sql += " WHERE "; }
  sql += condition;
  return sql;
}
Visit ReadVisit(Statement& s) { return {s.Number(0), s.Column(1), s.Column(2), s.Number(3)}; }
}  // namespace

HistoryStore::~HistoryStore() { if (db_) sqlite3_close(db_); }
bool HistoryStore::Exec(const char* sql) { return sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) == SQLITE_OK; }
bool HistoryStore::Open(const std::filesystem::path& path) {
  if (db_) return false;
  if (OpenDatabase(path)) return true;
  // A refused or unreadable file is left untouched: no reads or writes go to
  // it through a half-opened connection (Sol 0.12.1 and earlier kept one).
  if (db_) sqlite3_close(db_);
  db_ = nullptr;
  search_index_ = false;
  return false;
}
bool HistoryStore::OpenDatabase(const std::filesystem::path& path) {
  const auto encoded = path.u8string();
  if (sqlite3_open_v2(reinterpret_cast<const char*>(encoded.c_str()), &db_,
      SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) return false;
  sqlite3_busy_timeout(db_, 1500);
  if (!Exec("PRAGMA trusted_schema=OFF; PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA secure_delete=ON;")) return false;
  int schema = -1, application = -1;
  { Statement v(db_, "PRAGMA user_version"); if (v.Row()) schema = static_cast<int>(v.Number(0)); }
  { Statement a(db_, "PRAGMA application_id"); if (a.Row()) application = static_cast<int>(a.Number(0)); }
  if (schema < 0 || application < 0 || schema > 3 || (application != 0 && application != kApplicationId)) return false;
  if (schema == 0) {
    { Statement t(db_, "SELECT count(*) FROM sqlite_schema WHERE name NOT LIKE 'sqlite_%'");
      if (!t.Row() || t.Number(0) != 0) return false; }  // Never adopt an unrelated database.
    if (!Exec("BEGIN IMMEDIATE;"
        "CREATE TABLE visits(id INTEGER PRIMARY KEY, url TEXT NOT NULL, title TEXT NOT NULL, visited_at INTEGER NOT NULL);"
        "CREATE INDEX visits_time ON visits(visited_at); CREATE INDEX visits_url ON visits(url, visited_at);"
        "CREATE TABLE downloads(id INTEGER PRIMARY KEY, name TEXT NOT NULL, path TEXT NOT NULL, origin TEXT NOT NULL,"
        " state TEXT NOT NULL CHECK(state IN('complete','canceled','interrupted')), received INTEGER NOT NULL,"
        " total INTEGER NOT NULL, finished_at INTEGER NOT NULL);"
        "PRAGMA application_id=1380271176; PRAGMA user_version=1; COMMIT;")) { Exec("ROLLBACK"); return false; }
  } else if (application != kApplicationId) return false;
  // v2: site icons survive restarts.
  if (schema < 2 && !Exec("BEGIN IMMEDIATE;"
      "CREATE TABLE favicons(host TEXT PRIMARY KEY, png BLOB NOT NULL, updated_at INTEGER NOT NULL);"
      "CREATE INDEX favicons_time ON favicons(updated_at); PRAGMA user_version=2; COMMIT;")) { Exec("ROLLBACK"); return false; }
  // The index is derived data. An interrupted or failed backfill leaves v2
  // usable with the original search and can be retried at the next open.
  search_index_ = schema == 3 || (Exec("BEGIN IMMEDIATE") && Exec(kSearchSchema) && Exec(kRebuildSearch) &&
      Exec(kSearchDeleteTrigger) && Exec("PRAGMA user_version=3; COMMIT;"));
  if (!search_index_) Exec("ROLLBACK");
  // The download's own address (Retry, Copy download link), added in place
  // without a version bump: an older Sol still reads and writes this table.
  bool has_url = false;
  { Statement c(db_, "SELECT count(*) FROM pragma_table_info('downloads') WHERE name='url'"); has_url = c.Row() && c.Number(0) == 1; }
  if (!has_url && !Exec("ALTER TABLE downloads ADD COLUMN url TEXT NOT NULL DEFAULT ''")) return false;
  return true;
}
int64_t HistoryStore::AddVisit(const std::string& url, const std::string& title, int64_t now) {
  if (!db_) return 0;
  {
    Statement last(db_, "SELECT id, url, visited_at FROM visits ORDER BY visited_at DESC, id DESC LIMIT 1");
    if (last.Row() && last.Column(1) == url && now - last.Number(2) < kCollapseMs) {
      const int64_t id = last.Number(0);
      Statement update(db_, "UPDATE visits SET visited_at=?1, title=CASE WHEN ?2='' THEN title ELSE ?2 END WHERE id=?3");
      update.Int(1, now); update.Text(2, title); update.Int(3, id);
      return update.Done() ? id : 0;
    }
  }
  Statement insert(db_, "INSERT INTO visits(url, title, visited_at) VALUES(?1, ?2, ?3)");
  insert.Text(1, url); insert.Text(2, title); insert.Int(3, now);
  return insert.Done() ? sqlite3_last_insert_rowid(db_) : 0;
}
int HistoryStore::ImportVisits(const std::vector<Visit>& visits) {
  if (!db_ || !Exec("BEGIN IMMEDIATE")) return -1;
  Statement put(db_, "INSERT INTO visits(url,title,visited_at) SELECT ?1,?2,?3 WHERE NOT EXISTS(SELECT 1 FROM visits WHERE url=?1 AND visited_at=?3)");
  if (!put.value) { Exec("ROLLBACK"); return -1; }
  int count = 0;
  for (const auto& v : visits) {
    put.Text(1,v.url); put.Text(2,v.title); put.Int(3,v.visited_at);
    if (!put.Done()) { Exec("ROLLBACK"); return -1; }
    count += sqlite3_changes(db_); sqlite3_reset(put.value);
  }
  if (!Exec("COMMIT")) { Exec("ROLLBACK"); return -1; } return count;
}
void HistoryStore::UpdateTitle(const std::string& url, const std::string& title) {
  if (!db_ || title.empty()) return;
  Statement s(db_, "UPDATE visits SET title=?1 WHERE id=(SELECT id FROM visits WHERE url=?2 ORDER BY visited_at DESC LIMIT 1)");
  s.Text(1, title); s.Text(2, url); s.Done();
}
std::vector<Visit> HistoryStore::Visits(int64_t before, int limit, const std::string& query) {
  std::vector<Visit> out;
  if (!db_ || before == std::numeric_limits<int64_t>::min()) return out;
  const auto latest = before == 0 ? std::numeric_limits<int64_t>::max() : before - 1;
  const auto pattern = Pattern(query);
  if (search_index_ && !query.empty() && limit > 0 && limit <= kRecentSearchRows) {
    // A common query already fills the page from the most recent rows. Let
    // the time index do that bounded work before enumerating all FTS matches.
    Statement recent(db_, "SELECT id, url, title, visited_at FROM (SELECT id, url, title, visited_at FROM visits"
        " WHERE visited_at<=?1 ORDER BY visited_at DESC, id DESC LIMIT ?2)"
        " WHERE title LIKE ?3 ESCAPE '\\' OR url LIKE ?3 ESCAPE '\\' ORDER BY visited_at DESC, id DESC LIMIT ?4");
    recent.Int(1, latest); recent.Int(2, kRecentSearchRows); recent.Text(3, pattern); recent.Int(4, limit);
    while (recent.Row()) out.push_back(ReadVisit(recent));
    if (out.size() == static_cast<size_t>(limit)) return out;
    out.clear();
  }
  const auto terms = SearchTerms(query, search_index_);
  const auto sql = SearchSql("SELECT v.id, v.url, v.title, v.visited_at", "v.visited_at<=?1"
      " AND (?2='' OR v.title LIKE ?3 ESCAPE '\\' OR v.url LIKE ?3 ESCAPE '\\') ORDER BY v.visited_at DESC, v.id DESC LIMIT ?4", !terms.empty());
  Statement s(db_, sql.c_str());
  s.Int(1, latest); s.Text(2, query); s.Text(3, pattern); s.Int(4, limit);
  if (!terms.empty()) s.Text(5, terms);
  while (s.Row()) out.push_back(ReadVisit(s));
  return out;
}
std::vector<VisitDay> HistoryStore::Days(int limit, const std::string& query) {
  std::vector<VisitDay> out;
  if (!db_) return out;
  auto terms = SearchTerms(query, search_index_);
  if (!terms.empty()) {
    // Day counts need every matching visit. For a dense query it's cheaper
    // to scan visits directly than to look up a long list of FTS row IDs.
    Statement candidates(db_, "SELECT count(*) FROM (SELECT rowid FROM visit_search WHERE visit_search MATCH ?1 LIMIT ?2)");
    candidates.Text(1, terms); candidates.Int(2, kDayIndexCandidates);
    if (!candidates.Row() || candidates.Number(0) == kDayIndexCandidates) terms.clear();
  }
  const auto sql = SearchSql("SELECT date(v.visited_at/1000,'unixepoch','localtime') AS day, count(*), max(v.visited_at)",
      "(?1='' OR v.title LIKE ?2 ESCAPE '\\' OR v.url LIKE ?2 ESCAPE '\\') GROUP BY day ORDER BY day DESC LIMIT ?3", !terms.empty());
  Statement s(db_, sql.c_str());
  s.Text(1, query); s.Text(2, Pattern(query)); s.Int(3, limit);
  if (!terms.empty()) s.Text(5, terms);
  while (s.Row()) out.push_back({s.Column(0), s.Number(1), s.Number(2)});
  return out;
}
std::vector<Visit> HistoryStore::Suggest(const std::string& query, int limit) {
  std::vector<Visit> out;
  if (!db_ || query.empty()) return out;
  const auto pattern = Pattern(query);
  if (search_index_ && limit > 0 && limit <= kRecentSearchRows) {
    Statement recent(db_, "WITH recent AS MATERIALIZED (SELECT id, url, title, visited_at FROM visits"
        " ORDER BY visited_at DESC, id DESC LIMIT ?3), matches AS (SELECT id, url, title, visited_at,"
        " row_number() OVER (PARTITION BY url ORDER BY visited_at DESC, id) AS pos FROM recent"
        " WHERE title LIKE ?1 ESCAPE '\\' OR url LIKE ?1 ESCAPE '\\')"
        " SELECT id, url, title, visited_at, (SELECT min(visited_at) FROM recent) FROM matches WHERE pos=1"
        " ORDER BY visited_at DESC, url LIMIT ?2");
    recent.Text(1, pattern); recent.Int(2, limit); recent.Int(3, kRecentSearchRows);
    int64_t cutoff = 0;
    while (recent.Row()) { out.push_back(ReadVisit(recent)); cutoff = recent.Number(4); }
    // Falling exactly on the cutoff could leave another URL or an earlier ID
    // with the same timestamp outside this bounded slice.
    if (out.size() == static_cast<size_t>(limit) && out.back().visited_at > cutoff) return out;
    out.clear();
  }
  const auto terms = SearchTerms(query, search_index_);
  // For short or otherwise unindexable queries, scan original rows in order
  // instead of looking each row up through the URL grouping index.
  const auto sql = SearchSql("SELECT v.id, v.url, v.title, max(v.visited_at) AS last",
      "(v.title LIKE ?1 ESCAPE '\\' OR v.url LIKE ?1 ESCAPE '\\') GROUP BY v.url ORDER BY last DESC, v.url LIMIT ?2",
      !terms.empty(), search_index_ ? "visits v NOT INDEXED" : "visits v");
  Statement s(db_, sql.c_str());
  s.Text(1, pattern); s.Int(2, limit);
  if (!terms.empty()) s.Text(5, terms);
  while (s.Row()) out.push_back(ReadVisit(s));
  return out;
}
bool HistoryStore::DeleteVisit(int64_t id) {
  if (!db_) return false;
  Statement s(db_, "DELETE FROM visits WHERE id=?1"); s.Int(1, id);
  return s.Done() && sqlite3_changes(db_) == 1;
}
int HistoryStore::DeleteRange(int64_t from, int64_t to) {
  if (!db_ || from >= to) return 0;
  bool bulk = false;
  if (search_index_) {
    Statement count(db_, "SELECT 1 FROM visits WHERE visited_at>=?1 AND visited_at<?2 LIMIT 1 OFFSET ?3");
    count.Int(1, from); count.Int(2, to); count.Int(3, kRebuildDeleteRows - 1);
    bulk = count.Row();
  }
  // Secure per-row FTS deletion is expensive for large ranges. Rebuild from
  // the surviving visits, with the delete trigger removed only inside this
  // transaction. A failure rolls back the visits, index and trigger together.
  if (bulk) {
    if (!Exec("BEGIN IMMEDIATE")) return 0;
    if (!Exec("DROP TRIGGER visit_search_delete")) { Exec("ROLLBACK"); return 0; }
  }
  int removed = -1;
  {
    Statement s(db_, "DELETE FROM visits WHERE visited_at>=?1 AND visited_at<?2"); s.Int(1, from); s.Int(2, to);
    if (s.Done()) removed = sqlite3_changes(db_);
  }
  if (bulk && (removed < 0 || !Exec(kRebuildSearch) || !Exec(kSearchDeleteTrigger) || !Exec("COMMIT"))) {
    Exec("ROLLBACK");
    return 0;
  }
  return removed < 0 ? 0 : removed;
}
void HistoryStore::Prune(int64_t older_than) {
  DeleteRange(std::numeric_limits<int64_t>::min(), older_than);
}
int64_t HistoryStore::SaveDownload(const DownloadRecord& r) {
  if (!db_) return 0;
  // id 0 inserts a new row (store-assigned ID; CEF IDs restart every session).
  Statement s(db_, "INSERT OR REPLACE INTO downloads(id, name, path, origin, state, received, total, finished_at, url)"
      " VALUES(nullif(?1, 0), ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9)");
  const auto path = r.path.u8string();
  s.Int(1, r.id); s.Text(2, r.name); s.Text(3, std::string(path.begin(), path.end())); s.Text(4, r.origin);
  s.Text(5, r.state); s.Int(6, r.received); s.Int(7, r.total); s.Int(8, r.finished_at); s.Text(9, r.url.substr(0, 8192));
  if (!s.Done()) return 0;
  const int64_t id = r.id ? r.id : sqlite3_last_insert_rowid(db_);
  // Bounded; the popover shows the newest 30, the downloads page all of these.
  Exec("DELETE FROM downloads WHERE id NOT IN (SELECT id FROM downloads ORDER BY finished_at DESC, id DESC LIMIT 1000)");
  return id;
}
std::vector<DownloadRecord> HistoryStore::Downloads(int limit) {
  std::vector<DownloadRecord> out;
  if (!db_) return out;
  Statement s(db_, "SELECT id, name, path, origin, state, received, total, finished_at, url FROM downloads"
      " ORDER BY finished_at DESC, id DESC LIMIT ?1");
  s.Int(1, limit);
  while (s.Row()) {
    const auto path = s.Column(2);
    out.push_back({s.Number(0), s.Column(1), s.Column(3), s.Column(4),
                   std::filesystem::path(std::u8string(path.begin(), path.end())), s.Number(5), s.Number(6), s.Number(7), s.Column(8)});
  }
  return out;
}
std::vector<DownloadRecord> HistoryStore::DownloadsBefore(int64_t before, int limit) {
  std::vector<DownloadRecord> out;
  if (!db_) return out;
  Statement s(db_, "SELECT id, name, path, origin, state, received, total, finished_at, url FROM downloads"
      " WHERE (?1=0 OR finished_at<?1) ORDER BY finished_at DESC, id DESC LIMIT ?2");
  s.Int(1, before); s.Int(2, limit);
  while (s.Row()) {
    const auto path = s.Column(2);
    out.push_back({s.Number(0), s.Column(1), s.Column(3), s.Column(4),
                   std::filesystem::path(std::u8string(path.begin(), path.end())), s.Number(5), s.Number(6), s.Number(7), s.Column(8)});
  }
  return out;
}
std::optional<DownloadRecord> HistoryStore::Download(int64_t id) {
  if (!db_) return std::nullopt;
  Statement s(db_, "SELECT id, name, path, origin, state, received, total, finished_at, url FROM downloads WHERE id=?1"); s.Int(1, id);
  if (!s.Row()) return std::nullopt;
  const auto path = s.Column(2);
  return DownloadRecord{s.Number(0), s.Column(1), s.Column(3), s.Column(4),
                        std::filesystem::path(std::u8string(path.begin(), path.end())), s.Number(5), s.Number(6), s.Number(7), s.Column(8)};
}
void HistoryStore::DeleteDownload(int64_t id) {
  if (!db_) return;
  Statement s(db_, "DELETE FROM downloads WHERE id=?1"); s.Int(1, id); s.Done();
}
void HistoryStore::ClearDownloads() { if (db_) Exec("DELETE FROM downloads"); }
void HistoryStore::SaveFavicon(const std::string& host, const std::string& png, int64_t now) {
  if (!db_ || !ValidFaviconRecord(host, png)) return;
  Statement s(db_, "INSERT OR REPLACE INTO favicons(host, png, updated_at) VALUES(?1, ?2, ?3)");
  s.Text(1, host); sqlite3_bind_blob(s.value, 2, png.data(), static_cast<int>(png.size()), SQLITE_TRANSIENT); s.Int(3, now);
  if (!s.Done()) return;
  Exec(kPruneFavicons);
}
std::optional<std::map<std::string, std::string>> HistoryStore::ImportFavicons(std::map<std::string, std::string> icons, int64_t now) {
  if (!db_ || !Exec("BEGIN IMMEDIATE")) return std::nullopt;
  Statement put(db_, "INSERT INTO favicons(host,png,updated_at) VALUES(?1,?2,?3) ON CONFLICT(host) DO NOTHING");
  if (!put.value) { Exec("ROLLBACK"); return std::nullopt; }
  for (auto it = icons.begin(); it != icons.end();) {
    const auto& [host, png] = *it;
    if (!ValidFaviconRecord(host, png)) { it = icons.erase(it); continue; }
    put.Text(1, host);
    sqlite3_bind_blob(put.value, 2, png.data(), static_cast<int>(png.size()), SQLITE_TRANSIENT);
    put.Int(3, now);
    if (!put.Done()) { Exec("ROLLBACK"); return std::nullopt; }
    const bool added = sqlite3_changes(db_) != 0;
    sqlite3_reset(put.value);
    if (added) ++it; else it = icons.erase(it);
  }
  if ((!icons.empty() && !Exec(kPruneFavicons)) || !Exec("COMMIT")) { Exec("ROLLBACK"); return std::nullopt; }
  return icons;
}
std::vector<std::pair<std::string, std::string>> HistoryStore::Favicons(int limit) {
  std::vector<std::pair<std::string, std::string>> out;
  if (!db_) return out;
  Statement s(db_, "SELECT host, png FROM favicons ORDER BY updated_at DESC LIMIT ?1"); s.Int(1, limit);
  while (s.Row()) {
    const auto* bytes = static_cast<const char*>(sqlite3_column_blob(s.value, 1));
    out.emplace_back(s.Column(0), std::string(bytes ? bytes : "", static_cast<size_t>(sqlite3_column_bytes(s.value, 1))));
  }
  return out;
}
}  // namespace red
