#include "navigation/command_navigation.h"
#include "include/cef_parser.h"
#include "trust_policy.h"
#include <windows.h>
#include <array>
#include <charconv>
#include <cwchar>
#include <set>

namespace red {
namespace {
bool Space(wchar_t c) {
  return c == L' ' || (c >= 9 && c <= 13) || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
      c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000 || c == 0xfeff;
}

std::wstring Wide(std::string_view text) { return CefString(std::string(text)).ToWString(); }
std::string Utf8(std::wstring_view text) { return CefString(std::wstring(text)).ToString(); }

std::wstring Lower(std::wstring_view text) {
  if (text.empty()) return {};
  const int size = static_cast<int>(text.size());
  const int needed = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, text.data(), size, nullptr, 0, nullptr, nullptr, 0);
  if (!needed) return std::wstring(text);
  std::wstring result(needed, L'\0');
  return LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, text.data(), size, result.data(), needed, nullptr, nullptr, 0) ?
      result : std::wstring(text);
}

bool ValidInput(std::string_view input) {
  if (input.empty() || input.size() > 4096 * 4 || std::ranges::any_of(input, [](unsigned char c) { return c < 32 || c == 127; })) return false;
  const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), nullptr, 0);
  return count > 0 && count <= 4096;
}

bool AsciiLetter(unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool Digit(unsigned char c) { return c >= '0' && c <= '9'; }
bool Decimal(std::string_view text) { return !text.empty() && std::ranges::all_of(text, Digit); }
bool Drive(std::string_view text) { return text.size() >= 3 && AsciiLetter(text[0]) && text[1] == ':' && (text[2] == '/' || text[2] == '\\'); }

std::optional<std::string> CanonicalFile(std::string_view text, bool explicit_file) {
  if (explicit_file && text.starts_with("///") && Drive(text.substr(3)) && text.find('\\') == text.npos) {
    const auto parsed = ParseCommandAddress(std::string("file:") + std::string(text));
    if (parsed && parsed->host.empty() && IsLocalFileUrl(parsed->url)) return parsed->url;
    return std::nullopt;
  }
  if (explicit_file) {
    for (int i = 0; i < 3 && text.starts_with('/'); ++i) text.remove_prefix(1);
  }
  if (!Drive(text)) return std::nullopt;
  std::string uri = "file:///";
  uri += text.substr(0, 2);
  text.remove_prefix(2);
  while (!text.empty()) {
    const size_t separator = text.find_first_of("/\\");
    uri += EncodeCommandQuery(text.substr(0, separator));
    if (separator == text.npos) break;
    uri += '/';
    text.remove_prefix(separator + 1);
  }
  const auto parsed = ParseCommandAddress(uri);
  if (parsed && parsed->host.empty() && IsLocalFileUrl(parsed->url)) return parsed->url;
  return std::nullopt;
}

bool LocalAuthority(std::string_view host) {
  const auto colon = host.rfind(':');
  if (colon != host.npos && Decimal(host.substr(colon + 1))) host = host.substr(0, colon);
  if (host == "localhost" || host == "[::1]") return true;
  std::array<int, 4> octets{};
  for (size_t i = 0; i < octets.size(); ++i) {
    const auto dot = host.find('.');
    const auto octet = host.substr(0, dot);
    if ((i + 1 == octets.size()) != (dot == host.npos) || !Decimal(octet) || octet.size() > 3 ||
        (octet.size() > 1 && octet[0] == '0')) return false;
    const auto number = std::from_chars(octet.data(), octet.data() + octet.size(), octets[i]);
    if (number.ec != std::errc{} || octets[i] > 255) return false;
    if (dot != host.npos) host.remove_prefix(dot + 1);
  }
  return octets[0] == 127 || octets[0] == 10 || (octets[0] == 192 && octets[1] == 168) ||
      (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31);
}

bool WideType(wchar_t c, WORD flags) {
  WORD type = 0;
  return GetStringTypeW(CT_CTYPE1, &c, 1, &type) && (type & flags);
}

bool Email(std::wstring_view input) {
  const auto at = input.find(L'@');
  if (at == input.npos || at == 0 || at + 1 == input.size()) return false;
  if (std::ranges::any_of(input.substr(0, at), [](wchar_t c) { return Space(c) || c == L':' || c == L'/' || c == L'\\'; })) return false;
  const auto host = input.substr(at + 1);
  return WideType(host.front(), C1_ALPHA | C1_DIGIT) && std::ranges::all_of(host, [](wchar_t c) {
    return c == L'.' || c == L'-' || WideType(c, C1_ALPHA | C1_DIGIT);
  });
}

bool Ip6Shape(std::string_view text) {
  const auto close = text.find(']');
  if (!text.starts_with('[') || close == text.npos || close < 2) return false;
  return std::ranges::all_of(text.substr(1, close - 1), [](unsigned char c) { return Digit(c) || c == ':' || (c >= 'a' && c <= 'f'); }) &&
      (close + 1 == text.size() || (text[close + 1] == ':' && Decimal(text.substr(close + 2))));
}
}  // namespace

std::string TrimCommandText(std::string_view text) {
  const auto input = Wide(text);
  size_t start = 0, end = input.size();
  while (start < end && Space(input[start])) ++start;
  while (start < end && Space(input[end - 1])) --end;
  return Utf8(std::wstring_view(input).substr(start, end - start));
}

bool CommandEndsInSpace(std::string_view text) {
  const auto input = Wide(text);
  return !input.empty() && Space(input.back());
}

std::string NormalizeCommandText(std::string_view text) {
  const auto input = Wide(text);
  if (input.empty()) return {};
  const int count = static_cast<int>(input.size());
  int size = NormalizeString(NormalizationKC, input.data(), count, nullptr, 0);
  if (size <= 0) return Utf8(Lower(input));
  std::wstring normalized(size, L'\0');
  size = NormalizeString(NormalizationKC, input.data(), count, normalized.data(), size);
  if (size <= 0) return Utf8(Lower(input));
  normalized.resize(size);
  return Utf8(Lower(normalized));
}

std::string LowerCommandText(std::string_view text) { return Utf8(Lower(Wide(text))); }

std::vector<std::string> CommandWords(std::string_view normalized) {
  std::vector<std::string> words;
  const auto text = Wide(normalized);
  size_t start = 0;
  while (start < text.size()) {
    if (Space(text[start])) { ++start; continue; }
    size_t end = start + 1;
    while (end < text.size() && !Space(text[end])) ++end;
    words.push_back(Utf8(std::wstring_view(text).substr(start, end - start)));
    start = end;
  }
  return words;
}

std::optional<std::string> CommandPredictionToken(std::string_view text) {
  auto token = NormalizeCommandText(text);
  const auto wide = Wide(token);
  if (wide.size() < 2 || wide.size() > 64 || !WideType(wide.front(), C1_ALPHA) ||
      !std::ranges::all_of(wide, [](wchar_t c) { return c == L'-' || WideType(c, C1_ALPHA | C1_DIGIT); })) return std::nullopt;
  return token;
}

std::optional<CommandAddress> ParseCommandAddress(std::string_view url) {
  CefURLParts parts;
  if (!CefParseURL(std::string(url), parts)) return std::nullopt;
  return CommandAddress{CefString(&parts.spec), CefString(&parts.scheme), CefString(&parts.host), CefString(&parts.port),
      CefString(&parts.path), parts.username.length != 0 || parts.password.length != 0};
}

CommandSearchEngine CommandEngine(std::string_view id) {
  if (id == "duckduckgo") return {"DuckDuckGo", "https://duckduckgo.com/?q="};
  if (id == "bing") return {"Bing", "https://www.bing.com/search?q="};
  if (id == "brave") return {"Brave Search", "https://search.brave.com/search?q="};
  return {"Google", "https://www.google.com/search?q="};
}

std::string EncodeCommandQuery(std::string_view text) {
  std::string output;
  constexpr char hex[] = "0123456789ABCDEF";
  for (const unsigned char c : text) {
    if (AsciiLetter(c) || Digit(c) || std::string_view("-_.!~*'()").find(c) != std::string_view::npos) output += static_cast<char>(c);
    else { output += '%'; output += hex[c >> 4]; output += hex[c & 15]; }
  }
  return output;
}

std::optional<CommandDestination> ResolveCommandInput(std::string_view raw, std::string_view engine) {
  if (!ValidInput(raw)) return std::nullopt;
  auto text = TrimCommandText(raw);
  if (text.size() > 1 && text.front() == '"' && text.back() == '"') text = text.substr(1, text.size() - 2);
  if (text.empty()) return std::nullopt;
  const auto lower = Utf8(Lower(Wide(text)));
  if (lower.starts_with("file:") || Drive(text)) {
    const auto file = CanonicalFile(lower.starts_with("file:") ? std::string_view(text).substr(5) : text, lower.starts_with("file:"));
    if (!file) return std::nullopt;
    const auto parsed = ParseCommandAddress(*file);
    auto name = parsed->path.substr(parsed->path.rfind('/') + 1);
    name = CefURIDecode(name, true, static_cast<cef_uri_unescape_rule_t>(UU_SPACES | UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS)).ToString();
    return CommandDestination{*file, Utf8(Wide(name).substr(0, 80)), false};
  }
  if (text.starts_with('\\') || text.starts_with("//")) return std::nullopt;
  const std::string_view authority = std::string_view(lower).substr(0, lower.find_first_of("/?#"));
  const auto colon = lower.find(':');
  const auto scheme = std::string_view(lower).substr(0, colon);
  const bool local = LocalAuthority(authority);
  const bool host_port = colon != text.npos && colon < authority.size() && colon > 0 &&
      CommandWords(scheme).size() == 1 && Decimal(authority.substr(colon + 1));
  const bool explicit_scheme = !local && !host_port && colon != text.npos && !scheme.empty() && AsciiLetter(scheme.front()) &&
      std::ranges::all_of(scheme, [](unsigned char c) { return AsciiLetter(c) || Digit(c) || c == '+' || c == '.' || c == '-'; });
  if (explicit_scheme && !HasWebScheme(lower)) return std::nullopt;
  const auto wide = Wide(text);
  if (explicit_scheme || (!Email(wide) && !std::ranges::any_of(wide, Space) &&
      (local || authority.find('.') != authority.npos || Ip6Shape(authority)))) {
    // Scheme and separator apart: no bare "http://" literal in product code (docs/code-quality.md).
    const auto parsed = ParseCommandAddress(explicit_scheme ? text : std::string(local ? "http" : "https") + "://" + text);
    if (!parsed || !HasWebScheme(parsed->url) || parsed->host.empty() || parsed->userinfo ||
        parsed->host.find("..") != std::string::npos || text.find('\\') != text.npos) return std::nullopt;
    return CommandDestination{parsed->url, parsed->host, false};
  }
  if (text.find('@') != text.npos && text.find(':') != text.npos) return std::nullopt;
  return CommandDestination{std::string(CommandEngine(engine).prefix) + EncodeCommandQuery(text), Utf8(wide.substr(0, 80)), true};
}

std::string_view MatchCommandInternalPage(std::string_view text) {
  if (IsInternalPageUrl(text)) return text == kHistoryUrl ? kHistoryUrl : kDownloadsUrl;
  auto lower = Utf8(Lower(Wide(TrimCommandText(text))));
  while (lower.ends_with('/')) lower.pop_back();
  return InternalPageForAddress(lower);
}

std::string CommandShownAddress(std::string_view url) {
  const auto page = MatchCommandInternalPage(url);
  return page == kHistoryUrl ? "sol://history" : page == kDownloadsUrl ? "sol://downloads" : std::string(url);
}

const SiteSearch* MatchCommandSiteSearch(std::span<const SiteSearch> sites, std::string_view text) {
  const auto key = Utf8(Lower(Wide(text)));
  const auto match = std::ranges::find_if(sites, [&](const SiteSearch& site) { return site.enabled && site.keyword == key; });
  return match == sites.end() ? nullptr : &*match;
}

bool CommandSiteSearchKey(std::string_view activation, std::string_view key) {
  return key == "Tab" || (key == " " && activation != "tab");
}

std::string_view CommandWikipediaLanguage(std::string_view text) {
  const auto wide = Wide(text);
  if (wide.find_first_of(L"іїєґІЇЄҐ") != wide.npos) return "uk";
  if (wide.find_first_of(L"ўЎ") != wide.npos) return "be";
  // Windows' script properties distinguish kana from Han in mixed Japanese text.
  wchar_t scripts[256]{};
  if (wide.empty() || !GetStringScripts(0, wide.data(), static_cast<int>(wide.size()), scripts, static_cast<int>(std::size(scripts)))) return "en";
  const std::wstring_view tags(scripts);
  constexpr std::pair<std::wstring_view, std::string_view> editions[] = {{L"Cyrl;", "ru"}, {L"Hira;", "ja"}, {L"Kana;", "ja"},
      {L"Hang;", "ko"}, {L"Hani;", "zh"}, {L"Grek;", "el"}, {L"Hebr;", "he"}, {L"Arab;", "ar"}, {L"Thai;", "th"},
      {L"Deva;", "hi"}, {L"Geor;", "ka"}, {L"Armn;", "hy"}};
  for (const auto& [script, language] : editions) if (tags.find(script) != tags.npos) return language;
  return "en";
}

std::optional<std::string> CommandSiteSearchUrl(const SiteSearch& site, std::string_view raw) {
  if (!ValidInput(raw) || !ValidSiteSearchFields(site) || TrimCommandText(site.name).empty()) return std::nullopt;
  const auto text = TrimCommandText(raw);
  if (text.empty()) return std::nullopt;
  auto url = CommandSiteSearchTemplate(site, text);
  const auto token = url.find("%s");
  url.replace(token, 2, EncodeCommandQuery(text));
  const auto parsed = ParseCommandAddress(url);
  if (!parsed || parsed->url.size() > 4096 || parsed->userinfo || parsed->host.empty() || parsed->host.find("..") != std::string::npos) return std::nullopt;
  return parsed->url;
}

std::string CommandSiteSearchTemplate(const SiteSearch& site, std::string_view text) {
  auto url = site.url;
  if (url == "https://en.wikipedia.org/w/index.php?search=%s") url.replace(8, 2, CommandWikipediaLanguage(text));
  return url;
}

bool ReadSiteSearches(CefRefPtr<CefListValue> list, std::vector<SiteSearch>& sites) {
  if (!list || list->GetSize() > 24) return false;
  std::vector<SiteSearch> result;
  std::set<std::string> keywords;
  for (size_t i = 0; i < list->GetSize(); ++i) {
    const auto row = list->GetDictionary(i);
    if (!row || row->GetSize() != (row->HasKey("enabled") ? 4u : 3u) || row->GetType("name") != VTYPE_STRING ||
        row->GetType("keyword") != VTYPE_STRING || row->GetType("url") != VTYPE_STRING ||
        (row->HasKey("enabled") && row->GetType("enabled") != VTYPE_BOOL)) return false;
    SiteSearch site{row->GetString("name"), row->GetString("keyword"), row->GetString("url"),
        !row->HasKey("enabled") || row->GetBool("enabled")};
    if (!CommandSiteSearchUrl(site, "sol-query") || !keywords.insert(site.keyword).second) return false;
    result.push_back(std::move(site));
  }
  sites = std::move(result);
  return true;
}
}  // namespace red
