#include "navigation/command_model.h"
#include "include/cef_api_hash.h"
#include "include/cef_app.h"
#include "include/cef_parser.h"
#include "include/cef_sandbox_win.h"
#include <fstream>
#include <iostream>

namespace {
using namespace red;
std::string String(CefRefPtr<CefListValue> list, size_t index) { return list->GetString(index); }

SiteSearch Site(CefRefPtr<CefDictionaryValue> s) {
  return {s->GetString("name"), s->GetString("keyword"), s->GetString("url"),
      !s->HasKey("enabled") || s->GetBool("enabled")};
}

CefRefPtr<CefValue> Json(std::string_view value) {
  auto result = CefValue::Create();
  result->SetString(std::string(value));
  return result;
}
CefRefPtr<CefValue> Null() {
  auto result = CefValue::Create();
  result->SetNull();
  return result;
}
bool RowEqual(const CommandRow& actual, CefRefPtr<CefDictionaryValue> expected) {
  constexpr std::string_view kinds[] = {"search", "visit", "tab", "current", "history", "action"};
  const auto action = expected->GetDictionary("action");
  const auto method = action->GetString("method").ToString();
  return expected->GetString("kind").ToString() == kinds[static_cast<int>(actual.kind)] &&
      expected->GetString("key") == actual.key && expected->GetString("title") == actual.title &&
      expected->GetString("detail") == actual.detail && expected->GetString("icon") == actual.favicon &&
      expected->GetString("actionIcon") == actual.glyph && expected->GetString("shortcut") == actual.shortcut &&
      expected->GetString("editText") == actual.edit_text && expected->GetBool("live") == actual.live &&
      action->GetString(method == "command.activate" ? "id" : method == "command.action" ? "action" : "url") == actual.target;
}
bool ValidSite(CefRefPtr<CefDictionaryValue> d) {
  if (!d) return false;
  const auto list = CefListValue::Create();
  list->SetDictionary(0, d->Copy(false));
  std::vector<SiteSearch> sites;
  return ReadSiteSearches(list, sites);
}
bool Run(CefRefPtr<CefDictionaryValue> record) {
  const auto method = record->GetString("name").ToString();
  const auto args = record->GetList("args");
  const auto expected = record->GetValue("result");
  const bool rejected = record->GetBool("rejected");
  if (method == "commandRows") {
    std::vector<CommandVisit> visits;
    std::vector<std::string> completions;
    if (const auto rows = args->GetList(4)) for (size_t i = 0; i < rows->GetSize(); ++i) {
      const auto row = rows->GetDictionary(i);
      visits.push_back({row->GetString("url"), row->GetString("title")});
    }
    if (const auto list = args->GetList(5)) for (size_t i = 0; i < list->GetSize(); ++i)
      completions.push_back(String(list, i));
    CommandOptions options;
    if (const auto d = args->GetDictionary(6)) {
      options.actions_only = d->GetBool("actionsOnly");
      options.include_actions = !d->HasKey("includeActions") || d->GetBool("includeActions");
    }
    const auto result = CommandRows(ReadCommandSnapshot(args->GetDictionary(0)), String(args, 1),
        String(args, 2) == "new", String(args, 3), visits, completions, options);
    const auto list = expected->GetList();
    if (result.size() != list->GetSize()) {
      std::cerr << "  row count " << result.size() << " vs " << list->GetSize() << '\n';
      for (const auto& row : result) std::cerr << "  " << row.key << ' ' << row.title << '\n';
      return false;
    }
    for (size_t i = 0; i < result.size(); ++i) {
      if (!RowEqual(result[i], list->GetDictionary(i))) {
        const auto& row = result[i];
        std::cerr << "  native row " << i << " [" << row.key << "] " << row.title << " / " << row.detail
            << " / " << row.target << " / " << row.edit_text << '\n';
        std::cerr << "  expected " << CefWriteJSON(list->GetValue(i), JSON_WRITER_DEFAULT).ToString() << '\n';
        return false;
      }
    }
    return true;
  }
  if (method == "commandSelectionIndex") {
    const auto list = args->GetList(0);
    std::vector<CommandRow> rows;
    for (size_t i = 0; i < list->GetSize(); ++i) rows.push_back({CommandKind::Visit, list->GetDictionary(i)->GetString("key")});
    const std::optional<std::string> key = args->GetType(1) == VTYPE_STRING ? std::optional(String(args, 1)) : std::nullopt;
    return CommandSelectionIndex(rows, key) == expected->GetInt();
  }
  if (method == "inlineAddressCompletion") {
    const auto first = args->GetDictionary(2);
    CommandRow row{};
    if (first) {
      const auto kind = first->GetString("kind").ToString();
      row.kind = kind == "visit" ? CommandKind::Visit : kind == "tab" ? CommandKind::Tab : CommandKind::Search;
      row.key = first->GetString("key");
      row.edit_text = first->GetString("editText");
      if (const auto action = first->GetDictionary("action"))
        row.target = action->GetString(row.kind == CommandKind::Tab ? "id" : "url");
    }
    const auto result = InlineCommandCompletion(ReadCommandSnapshot(args->GetDictionary(0)), String(args, 1), first ? &row : nullptr);
    return expected->IsEqual(result ? Json(std::string_view(*result)) : Null());
  }
  if (method == "resolveNavigationInput") {
    const auto destination = ResolveCommandInput(String(args, 0), args->GetSize() > 1 ? String(args, 1) : "google");
    if (rejected) return !destination;
    if (!destination) return false;
    const auto d = expected->GetDictionary();
    if (d->GetString("url") == destination->url && d->GetString("title") == destination->title && d->GetBool("search") == destination->search)
      return true;
    std::cerr << "  native address: " << destination->url << " / " << destination->title << '\n';
    return false;
  }
  if (method == "matchingSiteSearch") {
    const auto snapshot = args->GetDictionary(0);
    auto sites = DefaultSiteSearches();
    if (const auto list = snapshot->GetList("siteSearches")) {
      sites.clear();
      for (size_t i = 0; i < list->GetSize(); ++i) sites.push_back(Site(list->GetDictionary(i)));
    }
    const auto site = MatchCommandSiteSearch(sites, String(args, 1));
    return site ? expected->GetType() == VTYPE_DICTIONARY && expected->GetDictionary()->GetString("keyword") == site->keyword
        : expected->GetType() == VTYPE_NULL;
  }
  if (method == "siteSearchKey")
    return CommandSiteSearchKey(args->GetDictionary(0)->GetString("siteSearchActivation").ToString(), String(args, 1)) == expected->GetBool();
  if (method == "wikipediaLanguage") return expected->IsEqual(Json(CommandWikipediaLanguage(String(args, 0))));
  if (method == "siteSearchTemplate") {
    return expected->GetString() == CommandSiteSearchTemplate(Site(args->GetDictionary(0)), String(args, 1));
  }
  if (method == "siteSearchUrl") {
    const auto query = record->GetBool("invalidUtf16") ? std::string("\xed\xa0\x80") : String(args, 1);
    const auto result = CommandSiteSearchUrl(Site(args->GetDictionary(0)), query);
    return rejected ? !result : result && expected->GetString() == *result;
  }
  if (method == "validSiteSearch") return ValidSite(args->GetDictionary(0)) == expected->GetBool();
  if (method == "validSiteSearches") {
    std::vector<SiteSearch> sites;
    return ReadSiteSearches(args->GetList(0), sites) == expected->GetBool();
  }
  return false;
}

// A visited site whose host starts with the typed word leads the rows and completes inline
// (user report 2026-12-05: "staging" offered the web search first).
bool HistoryHostLeads() {
  const CommandVisit visits[] = {{"https://staging-abyss.darte.gg/tournaments", "Abyss Cup - Tournaments"},
      {"https://staging-abyss.darte.gg/drafts", "Abyss Cup - Drafts"}};
  const auto rows = CommandRows({}, "staging", true, "", visits);
  if (rows.size() < 2 || rows[0].kind != CommandKind::History || rows[0].target != visits[0].url ||
      rows[1].kind != CommandKind::Search) return false;
  return InlineCommandCompletion({}, "staging", &rows[0]) == "staging-abyss.darte.gg/tournaments" &&
      !InlineCommandCompletion({}, "staging", &rows[1]);
}
bool EdgeCases() {
  auto command_context = CefDictionaryValue::Create();
  command_context->SetString("activeId", "test-tab");
  auto tabs = CefListValue::Create();
  auto tab = CefDictionaryValue::Create();
  tab->SetString("id", "test-tab");
  tab->SetString("kind", "tab");
  tab->SetString("url", "https://example.com/");
  tab->SetBool("live", true);
  tabs->SetDictionary(0, tab);
  command_context->SetList("nodes", tabs);
  const auto developer_actions = [&] {
    return CommandRows(ReadCommandSnapshot(command_context), "developer mode", false, "", {}, {}, {.actions_only = true});
  };
  if (std::ranges::none_of(developer_actions(), [](const auto& row) { return row.target == "developerSite"; })) return false;
  command_context->SetBool("privateWindow", true);
  if (std::ranges::any_of(developer_actions(), [](const auto& row) { return row.target == "developerSite"; })) return false;
  // A private window never asks for or shows Google's completions, whatever the setting says.
  command_context->SetBool("searchSuggestions", true);
  const std::string completions[] = {"weather tomorrow morning"};
  const auto completion_shown = [&] {
    const auto snapshot = ReadCommandSnapshot(command_context);
    const auto rows = CommandRows(snapshot, "weather tomorrow", true, "", {}, completions);
    return snapshot.suggestions || std::ranges::any_of(rows, [&](const auto& row) { return row.title.starts_with(completions[0]); });
  };
  if (completion_shown()) return false;
  command_context->SetBool("privateWindow", false);
  if (!completion_shown()) return false;

  const auto address = ResolveCommandInput("https://[2001:db8::1]:443/a");
  if (!address || address->url != "https://[2001:db8::1]/a") return false;
  const auto file = ResolveCommandInput("\"C:\\files\\new #1.pdf\"");
  if (!file || file->url != "file:///C:/files/new%20%231.pdf" || file->title != "new #1.pdf") return false;
  const auto maximum = ResolveCommandInput(std::string(4096, 'x'));
  if (!maximum || !maximum->search || ResolveCommandInput(std::string(4097, 'x'))) return false;
  if (MatchCommandInternalPage(" SOL://HISTORY/ ").empty() || CommandShownAddress("sol://ui/history.html") != "sol://history" ||
      !MatchCommandInternalPage("sol://ui/settings.html").empty()) return false;
  const CommandVisit visits[] = {{"javascript:alert(1)", "guide"}, {"https://user:pass@example.com/", "guide"},
      {"https://example.com/guide", "guide"}};
  const auto rows = CommandRows({}, "guide", true, "", visits);
  if (std::ranges::count(rows, CommandKind::History, &CommandRow::kind) != 1) return false;
  return HistoryHostLeads();
}
}  // namespace

int RunConsoleMain(int argc, char* argv[], void* sandbox_info, cef_version_info_t*) {
  cef_api_hash(CEF_API_VERSION, 0);
  CefMainArgs args(GetModuleHandleW(nullptr));
  const int child = CefExecuteProcess(args, nullptr, sandbox_info);
  if (child >= 0) return child;
  if (argc != 2) return 2;
  CefSettings settings;
  settings.command_line_args_disabled = true;
  settings.log_severity = LOGSEVERITY_DISABLE;
  if (!CefInitialize(args, settings, nullptr, sandbox_info)) return 2;
  size_t count = 0, failures = 0;
  {
    std::ifstream fixture(argv[1], std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(fixture)), std::istreambuf_iterator<char>());
    const auto parsed = CefParseJSON(text, JSON_PARSER_RFC);
    const auto records = parsed ? parsed->GetList() : nullptr;
    count = records ? records->GetSize() : 0;
    for (size_t i = 0; i < count; ++i) {
      const auto record = records->GetDictionary(i);
      if (record && Run(record)) continue;
      ++failures;
      std::cerr << "case " << i + 1;
      if (record) std::cerr << ": " << record->GetString("test").ToString() << " / " << record->GetString("name").ToString();
      std::cerr << std::endl;
    }
    if (!EdgeCases()) { ++failures; std::cerr << "Additional native address or history edge cases failed" << std::endl; }
  }
  CefShutdown();
  std::cout << count << " command model cases, " << failures << " failed" << std::endl;
  return !count || failures ? 1 : 0;
}
