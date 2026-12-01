#pragma once
// Pure rules of Sol's Windows registration (default_browser.cpp), without CEF,
// for tests/native/default_browser_rules_test.cpp.
#include <cwchar>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include "windows/branding_ids.h"
namespace red {
struct SolFileClass {
  const wchar_t* prog_id;
  const wchar_t* name;
  int icon_resource;
  std::span<const wchar_t* const> extensions;
};
inline constexpr wchar_t kSolHtmlId[] = L"SolBrowserHTML";
inline constexpr const wchar_t* kSolHtmlExtensions[] = {L".htm", L".html", L".shtml", L".xht", L".xhtml", L".mhtml"};
inline constexpr const wchar_t* kSolPdfExtensions[] = {L".pdf"};
inline constexpr const wchar_t* kSolSvgExtensions[] = {L".svg"};
inline constexpr const wchar_t* kSolWebpExtensions[] = {L".webp"};
inline constexpr SolFileClass kSolFileClasses[] = {
  {kSolHtmlId, L"Sol HTML Document", IDI_SOL_FILE_HTML, kSolHtmlExtensions},
  {L"SolBrowserPDF", L"Sol PDF Document", IDI_SOL_FILE_PDF, kSolPdfExtensions},
  {L"SolBrowserSVG", L"Sol SVG Image", IDI_SOL_FILE_SVG, kSolSvgExtensions},
  {L"SolBrowserWebP", L"Sol WebP Image", IDI_SOL_FILE_WEBP, kSolWebpExtensions},
};
inline std::wstring SolFileIcon(const std::filesystem::path& executable, int resource) {
  return L"\"" + (executable.parent_path() / L"sol.dll").wstring() + L"\",-" + std::to_wstring(resource);
}
// A key name Chromium's own shell integration writes ("Chromium" or
// "Chromium.<per-user suffix>"): the suffix part, or nothing for other names.
inline std::optional<std::wstring> ChromiumRegistrationSuffix(std::wstring_view name) {
  constexpr std::wstring_view prefix = L"Chromium";
  if (!name.starts_with(prefix)) return std::nullopt;
  const auto suffix = name.substr(prefix.size());
  if (suffix.empty()) return std::wstring{};
  if (suffix.size() < 2 || suffix.size() > 65 || suffix[0] != L'.') return std::nullopt;
  for (const wchar_t c : suffix.substr(1))
    if (!((c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9'))) return std::nullopt;
  return std::wstring(suffix);
}
// A registry command or icon value that starts |executable| ("\"path\" args",
// "path,0"), compared without case. Only those registrations are Sol's to remove.
inline bool StartsExecutable(std::wstring_view value, const std::filesystem::path& executable) {
  const auto path = executable.wstring();
  if (path.empty()) return false;
  if (!value.empty() && value.front() == L'"') value.remove_prefix(1);
  if (value.size() < path.size() || _wcsnicmp(value.data(), path.c_str(), path.size()) != 0) return false;
  const auto rest = value.substr(path.size());
  return rest.empty() || rest.front() == L'"' || rest.front() == L',' || rest.front() == L' ';
}
}  // namespace red
