#pragma once
#include "navigation/site_search.h"
#include "include/cef_values.h"
#include <optional>
#include <span>
#include <string_view>

namespace red {
struct CommandAddress {
  std::string url, scheme, host, port, path;
  bool userinfo = false;
};
struct CommandDestination {
  std::string url, title;
  bool search = false;
};
struct CommandSearchEngine { std::string_view title, prefix; };

std::string TrimCommandText(std::string_view text);
std::string NormalizeCommandText(std::string_view text);
std::string LowerCommandText(std::string_view text);
std::vector<std::string> CommandWords(std::string_view normalized);
bool CommandEndsInSpace(std::string_view text);
std::optional<std::string> CommandPredictionToken(std::string_view text);
std::optional<CommandAddress> ParseCommandAddress(std::string_view url);
std::optional<CommandDestination> ResolveCommandInput(std::string_view text, std::string_view engine = "google");
CommandSearchEngine CommandEngine(std::string_view id);
std::string EncodeCommandQuery(std::string_view text);
std::string_view MatchCommandInternalPage(std::string_view text);
std::string CommandShownAddress(std::string_view url);
const SiteSearch* MatchCommandSiteSearch(std::span<const SiteSearch> sites, std::string_view text);
std::string_view CommandWikipediaLanguage(std::string_view text);
std::string CommandSiteSearchTemplate(const SiteSearch& site, std::string_view text);
bool ReadSiteSearches(CefRefPtr<CefListValue> list, std::vector<SiteSearch>& sites);
std::optional<std::string> CommandSiteSearchUrl(const SiteSearch& site, std::string_view text);
bool CommandSiteSearchKey(std::string_view activation, std::string_view key);
}  // namespace red
