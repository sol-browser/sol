#include "navigation/command_model.h"
#include "windows/command_actions.h"
#include "trust_policy.h"
#include <ranges>
#include <set>

namespace red {
namespace {
struct CatalogSite { std::string_view name, host; std::array<std::string_view, 4> aliases; };
constexpr CatalogSite kCatalog[] = {
    {"YouTube", "youtube.com", {"youtube", "yt", "ютуб", "ютюб"}},
    {"GitHub", "github.com", {"github", "gh", "гитхаб"}},
    {"Google", "google.com", {"google", "гугл"}},
    {"Gmail", "mail.google.com", {"gmail", "гмейл"}},
    {"Wikipedia", "wikipedia.org", {"wikipedia", "wiki", "википедия"}},
    {"Twitch", "twitch.tv", {"twitch", "твич"}},
    {"Reddit", "reddit.com", {"reddit", "реддит"}},
    {"Discord", "discord.com", {"discord", "дискорд"}},
    {"Spotify", "open.spotify.com", {"spotify", "спотифай"}},
};
constexpr size_t kMaxRows = 6;

struct RankedRow { CommandRow row; std::string origin; double score; int position; };
struct ActionRow { CommandRow row; bool exact; };

bool OneEdit(std::wstring_view a, std::wstring_view b) {
  if (a.size() > b.size()) return OneEdit(b, a);
  if (b.size() > a.size() + 1) return false;
  size_t i = 0;
  while (i < a.size() && a[i] == b[i]) ++i;
  if (a.size() < b.size()) return a.substr(i) == b.substr(i + 1);
  return i < a.size() && (a.substr(i + 1) == b.substr(i + 1) ||
      (i + 1 < a.size() && a[i] == b[i + 1] && a[i + 1] == b[i] && a.substr(i + 2) == b.substr(i + 2)));
}

std::map<std::string, RankedRow, std::less<>> PredictSites(std::string_view token) {
  std::map<std::string, RankedRow, std::less<>> sites;
  const auto wide = CefString(std::string(token)).ToWString();
  for (const auto& site : kCatalog) {
    int score = 0;
    for (const auto alias : site.aliases) {
      if (alias.empty()) continue;
      const auto candidate = CefString(std::string(alias)).ToWString();
      if (alias == token) score = 150;
      else if (wide.size() >= 3 && alias.starts_with(token)) score = std::max(score, 140);
      else if (wide.size() >= 5 && candidate.size() >= 5 && OneEdit(wide, candidate)) score = std::max(score, 65);
    }
    if (!score) continue;
    const auto origin = "https://" + std::string(site.host), url = origin + '/';
    sites.emplace(origin, RankedRow{{CommandKind::Visit, url, std::string(site.name), std::string(site.host), url, url}, origin,
        static_cast<double>(score), 0});
  }
  return sites;
}

std::string WithoutWww(std::string_view host) { return std::string(host.starts_with("www.") ? host.substr(4) : host); }

std::optional<CommandAddress> Website(std::string_view url) {
  const auto address = ParseCommandAddress(url);
  return address && HasWebScheme(address->url) && !address->userinfo ? address : std::nullopt;
}

std::string AddressOrigin(const CommandAddress& address) {
  return address.scheme + "://" + WithoutWww(address.host) + (address.port.empty() ? "" : ':' + address.port);
}

std::string SiteLabel(std::string_view url, std::string_view locale) {
  const auto page = MatchCommandInternalPage(url);
  if (!page.empty()) return InterfaceText(locale, page == kHistoryUrl ? InterfaceMessage::HistoryTitle :
      page == kDownloadsUrl ? InterfaceMessage::SettingsSectionDownloads :
      page == kEaselsUrl ? InterfaceMessage::EaselListTitle : InterfaceMessage::EaselTitle);
  const auto address = ParseCommandAddress(url);
  return address ? WithoutWww(address->host) + (address->port.empty() ? "" : ':' + address->port) : std::string(url);
}

bool AllWords(std::string_view haystack, std::span<const std::string> words) {
  return std::ranges::all_of(words, [haystack](const std::string& word) { return haystack.find(word) != haystack.npos; });
}

const std::string& DisplayTitle(const CommandTab& tab) {
  return !tab.custom_title && !tab.page_title.empty() ? tab.page_title : tab.title;
}

CommandRow TabRow(const CommandTab& tab, std::string_view locale) {
  auto site = SiteLabel(tab.url, locale);
  CommandRow row{CommandKind::Tab, tab.id, DisplayTitle(tab).empty() ? site : DisplayTitle(tab), std::move(site), tab.id,
      CommandShownAddress(tab.url), tab.favicon};
  row.live = tab.live;
  return row;
}

std::vector<ActionRow> Actions(const CommandSnapshot& snapshot, const CommandTab* current, std::string_view query,
    std::span<const std::string> words, const CommandOptions& options) {
  if (snapshot.closing || !options.include_actions) return {};
  std::vector<ActionRow> actions;
  for (const auto& action : kCommandActions) {
    if (action.name == "developerSite" && snapshot.private_window) continue;
    if (!CommandAvailable(action.shortcut, current && current->live, snapshot.standalone, snapshot.back, snapshot.forward)) continue;
    if (!CommandDocumentUrl(action.name).empty() && EnabledDocumentUrl(action.name, "googleDocs", snapshot.integrations).empty()) continue;
    const bool unpin = action.shortcut == Shortcut::Pin && current && current->pinned;
    const auto id = unpin ? InterfaceMessage::CommandUnpin : action.label;
    const auto name = InterfaceText(options.locale, id);
    bool match = false, exact = false;
    const auto test = [&](std::string_view label) {
      const auto normalized = NormalizeCommandText(label);
      match |= AllWords(normalized, words);
      exact |= !query.empty() && normalized == query;
    };
    test(name);
    if (options.locale != "en") test(InterfaceText("en", id));
    for (const auto alias : action.aliases) if (!alias.empty()) test(alias);
    if (!match) continue;
    const auto shortcut = snapshot.shortcuts.find(action.name);
    actions.push_back({{CommandKind::Action, "action:" + std::string(action.name), name, {}, std::string(action.name), {}, {},
        std::string(unpin ? "unpin" : action.icon), shortcut == snapshot.shortcuts.end() ? std::string() : shortcut->second}, exact});
  }
  std::stable_partition(actions.begin(), actions.end(), [](const ActionRow& action) { return action.exact; });
  return actions;
}

CommandRow SearchRow(std::string key, std::string_view query, std::string_view locale, CommandSearchEngine engine) {
  const auto title = FormatInterfaceText(InterfaceText(locale, InterfaceMessage::CommandWebQuery), {{"query", query}, {"engine", engine.title}});
  return {CommandKind::Search, std::move(key), title, {}, std::string(engine.prefix) + EncodeCommandQuery(query)};
}

std::vector<RankedRow> Rank(const CommandSnapshot& snapshot, const CommandTab* current, std::string_view text,
    bool unchanged, bool search, const CommandRow* primary, const CommandRow* alternate, std::span<const CommandVisit> history,
    std::string_view locale) {
  const auto words = CommandWords(unchanged ? "" : NormalizeCommandText(text));
  const auto token = search ? CommandPredictionToken(text) : std::nullopt;
  const auto sites = token ? PredictSites(*token) : std::map<std::string, RankedRow, std::less<>>{};
  std::set<std::string, std::less<>> known, matched_origins;
  std::vector<RankedRow> ranked;
  std::string phrase;
  for (const auto& word : words) { if (!phrase.empty()) phrase += ' '; phrase += word; }
  const auto prefix = [&](const std::optional<CommandAddress>& address) {
    return token && CefString(*token).length() >= 3 && address && WithoutWww(address->host).starts_with(*token);
  };
  for (const auto& tab : snapshot.tabs) {
    known.insert(tab.url);
    if (unchanged && &tab == current) continue;
    const auto title = NormalizeCommandText(DisplayTitle(tab));
    const auto haystack = title + ' ' + NormalizeCommandText(tab.title) + ' ' + NormalizeCommandText(tab.page_title) + ' ' + NormalizeCommandText(tab.url);
    const auto address = token ? Website(tab.url) : std::nullopt;
    const auto origin = address ? AddressOrigin(*address) : std::string();
    const auto site = sites.find(origin);
    const double score = site != sites.end() ? site->second.score + 20 : prefix(address) ? 110 :
        AllWords(haystack, words) ? (title.starts_with(phrase) ? 8 : 0) : -1;
    if (score < 0) continue;
    matched_origins.insert(origin);
    ranked.push_back({TabRow(tab, locale), origin, score + (tab.live ? 4 : 0) + (tab.favorite ? 2 : tab.pinned ? 1 : 0), tab.position});
  }
  for (const auto& [origin, site] : sites) {
    known.insert(site.row.target);
    if (!matched_origins.contains(origin)) ranked.push_back(site);
  }
  for (const auto* row : {primary, alternate}) if (row) known.insert(row->target);
  if (!unchanged && !words.empty()) {
    int index = 0;
    for (const auto& entry : history) {
      if (known.contains(entry.url)) continue;
      const int position = index++;
      const auto address = Website(entry.url);
      if (!address || entry.url.size() > 4096) continue;
      const auto haystack = NormalizeCommandText(entry.title) + ' ' + NormalizeCommandText(entry.url);
      const double score = prefix(address) ? 104.0 - position : AllWords(haystack, words) ? 6 - position * .1 : -1;
      if (score < 0) continue;
      auto site = SiteLabel(entry.url, locale);
      ranked.push_back({{CommandKind::History, "history:" + entry.url, entry.title.empty() ? site : entry.title, std::move(site),
          entry.url, entry.url}, AddressOrigin(*address), score, 1000 + position});
    }
  }
  std::ranges::sort(ranked, [](const RankedRow& a, const RankedRow& b) {
    if (a.score != b.score) return a.score > b.score;
    if (a.position != b.position) return a.position < b.position;
    return a.row.key < b.row.key;
  });
  return ranked;
}
}  // namespace

CommandSnapshot ReadCommandSnapshot(CefRefPtr<CefDictionaryValue> value) {
  CommandSnapshot snapshot;
  if (!value) return snapshot;
  snapshot.active = value->GetString("activeId");
  if (value->HasKey("searchEngine")) snapshot.engine = value->GetString("searchEngine");
  snapshot.standalone = value->GetString("windowKind") == "standalone";
  snapshot.private_window = value->GetBool("privateWindow");
  // Typed text in a private window never goes to Google for completions.
  snapshot.suggestions = !snapshot.private_window && (!value->HasKey("searchSuggestions") || value->GetBool("searchSuggestions"));
  snapshot.closing = value->GetBool("windowClosing");
  snapshot.back = value->GetBool("canGoBack");
  snapshot.forward = value->GetBool("canGoForward");
  if (const auto shortcuts = value->GetDictionary("shortcutLabels")) {
    CefDictionaryValue::KeyList keys;
    shortcuts->GetKeys(keys);
    for (const auto& key : keys) snapshot.shortcuts.emplace(key.ToString(), shortcuts->GetString(key).ToString());
  }
  if (const auto integrations = value->GetDictionary("integrations")) {
    CefDictionaryValue::KeyList keys;
    integrations->GetKeys(keys);
    for (const auto& key : keys) if (integrations->GetType(key) == VTYPE_BOOL)
      snapshot.integrations.emplace(key.ToString(), integrations->GetBool(key));
  }
  if (const auto nodes = value->GetList("nodes")) for (size_t i = 0; i < nodes->GetSize(); ++i) {
    const auto row = nodes->GetDictionary(i);
    if (!row || row->GetString("kind") != "tab" || row->GetBool("archived") || row->GetBool("closing")) continue;
    const auto live_url = row->GetString("currentUrl").ToString();
    snapshot.tabs.push_back({row->GetString("id"), row->GetString("title"), row->GetString("pageTitle"),
        live_url.empty() ? row->GetString("url").ToString() : live_url, row->GetString("favicon"), row->GetInt("position"),
        row->GetBool("live"), row->GetBool("favorite"), row->GetBool("pinned"), row->GetBool("customTitle")});
  }
  return snapshot;
}

std::vector<CommandRow> CommandRows(const CommandSnapshot& snapshot, std::string_view input, bool new_tab, std::string_view source_url,
    std::span<const CommandVisit> history, std::span<const std::string> completions, const CommandOptions& options) {
  const auto text = TrimCommandText(input), query = NormalizeCommandText(text);
  const auto current_at = std::ranges::find(snapshot.tabs, snapshot.active, &CommandTab::id);
  const auto* current = current_at == snapshot.tabs.end() ? nullptr : &*current_at;
  auto actions = Actions(snapshot, current, query, CommandWords(query), options);
  std::vector<CommandRow> rows;
  const auto append = [&](CommandRow row) { if (rows.size() < kMaxRows) rows.push_back(std::move(row)); };
  if (options.actions_only) {
    for (auto& action : actions) append(std::move(action.row));
    return rows;
  }
  const bool trailing_space = CommandEndsInSpace(input);
  const bool unchanged = !new_tab && text == source_url && current && !trailing_space;
  std::optional<CommandRow> primary, alternate;
  if (unchanged) {
    primary = TabRow(*current, options.locale);
    primary->key = "current";
    primary->kind = CommandKind::Current;
    primary->target = source_url;
    primary->detail = SiteLabel(source_url, options.locale);
    primary->edit_text.clear();
  } else if (const auto page = MatchCommandInternalPage(text); !page.empty()) {
    const auto shown = CommandShownAddress(page);
    primary = CommandRow{CommandKind::Visit, "destination", SiteLabel(page, options.locale), shown, shown};
  } else if (const auto destination = ResolveCommandInput(text, snapshot.engine)) {
    const auto engine = CommandEngine(snapshot.engine);
    if (destination->search) primary = SearchRow("destination", text, options.locale, engine);
    else {
      const bool file = destination->url.starts_with("file:");
      primary = CommandRow{CommandKind::Visit, "destination", text,
          InterfaceText(options.locale, file ? InterfaceMessage::CommandFile : InterfaceMessage::CommandWebsite), destination->url};
      if (!file) {
        alternate = SearchRow("web-search", text, options.locale, engine);
        if (trailing_space) { primary->key = "website"; alternate->key = "destination"; primary.swap(alternate); }
      }
    }
  }
  const bool search = primary && primary->kind == CommandKind::Search;
  auto ranked = Rank(snapshot, current, text, unchanged, search, primary ? &*primary : nullptr, alternate ? &*alternate : nullptr,
      history, options.locale);
  const auto rival = ranked.empty() ? ranked.end() : std::ranges::find_if(ranked, [&](const RankedRow& row) { return row.origin != ranked.front().origin; });
  const bool promoted = search && !trailing_space && !ranked.empty() && ranked.front().score >= 100 &&
      (rival == ranked.end() || ranked.front().score - rival->score >= 12);
  const bool exact = search && !trailing_space && !actions.empty() && actions.front().exact;
  if (exact) append(std::move(actions.front().row));
  if (promoted) append(std::move(ranked.front().row));
  if (primary) append(std::move(*primary));
  if (alternate) append(std::move(*alternate));
  if (search) for (size_t i = exact ? 1 : 0; i < (exact ? actions.size() : std::min<size_t>(2, actions.size())); ++i)
    append(std::move(actions[i].row));
  for (size_t i = promoted ? 1 : 0; i < ranked.size(); ++i) append(std::move(ranked[i].row));
  if (search && snapshot.engine == "google" && snapshot.suggestions) {
    std::set<std::string, std::less<>> seen{query};
    size_t at = std::min<size_t>(4, rows.size());
    size_t added = 0;
    for (const auto& title : completions) {
      if (added == 3 || at == kMaxRows) break;
      auto normalized = NormalizeCommandText(title);
      if (normalized.empty() || !seen.insert(normalized).second) continue;
      auto row = SearchRow("suggest:" + normalized, title, options.locale, CommandEngine("google"));
      row.title = row.edit_text = title;
      rows.insert(rows.begin() + at++, std::move(row));
      if (rows.size() > kMaxRows) rows.pop_back();
      ++added;
    }
  }
  return rows;
}

int CommandSelectionIndex(std::span<const CommandRow> rows, const std::optional<std::string>& key) {
  if (!key) return rows.empty() ? -1 : 0;
  const auto row = std::ranges::find(rows, *key, &CommandRow::key);
  return row == rows.end() ? -1 : static_cast<int>(row - rows.begin());
}

std::optional<std::string> InlineCommandCompletion(const CommandSnapshot& snapshot, std::string_view input, const CommandRow* first) {
  if (!first || input.empty() || CommandWords(input).size() != 1 || TrimCommandText(input) != input ||
      first->kind == CommandKind::Search || first->kind == CommandKind::Current || first->kind == CommandKind::Action) return std::nullopt;
  auto url = first->target;
  if (first->kind == CommandKind::Tab) {
    const auto tab = std::ranges::find(snapshot.tabs, url, &CommandTab::id);
    if (tab == snapshot.tabs.end()) return std::nullopt;
    url = tab->url;
  }
  const auto parsed = Website(url);
  if (!parsed) return std::nullopt;
  auto value = parsed->url;
  const auto prefix = LowerCommandText(input);
  if (!HasWebScheme(prefix)) {
    const auto path_start = value.find('/', value.find("://") + 3);
    auto suffix = path_start == value.npos ? std::string() : value.substr(path_start);
    if (suffix == "/") suffix.clear();
    value = (prefix.starts_with("www.") ? parsed->host : WithoutWww(parsed->host)) +
        (parsed->port.empty() ? "" : ':' + parsed->port) + suffix;
    const auto destination = ResolveCommandInput(value);
    if (!destination || destination->search || !destination->url.starts_with(parsed->scheme + ':')) return std::nullopt;
  }
  if (value.size() <= input.size() || value.size() > 4096 || !LowerCommandText(value).starts_with(prefix)) return std::nullopt;
  return std::string(input) + value.substr(input.size());
}
}  // namespace red
