#include "windows/default_browser_rules.h"

#include <windows.h>
#include <shellapi.h>
#include <climits>
#include <cstdio>
#include <map>
#include <set>

// Sol's Windows registration rules (docs/settings.md): which Chromium
// registrations Sol may remove, and which file types it offers.
int wmain(int argc, wchar_t** argv) {
  int failures = 0;
  auto check = [&](bool condition, const char* description) {
    if (!condition) { std::fprintf(stderr, "FAIL: %s\n", description); ++failures; }
  };
  // Chromium's own shell integration names: "Chromium" and "Chromium.<suffix>".
  check(red::ChromiumRegistrationSuffix(L"Chromium") == std::wstring(), "plain Chromium");
  check(red::ChromiumRegistrationSuffix(L"Chromium.RLEAMMB5RN5VLIGS5SPARXCWK4") == std::wstring(L".RLEAMMB5RN5VLIGS5SPARXCWK4"),
        "per-user suffix");
  for (const wchar_t* name : {L"", L"Sol", L"Google Chrome", L"Chromium.", L"ChromiumX", L"Chromium.A B", L"Chromium..A",
                              L"Chromium.A\\B", L"chromium.ABC", L"Microsoft Edge", L"ChromiumHTM.ABC"})
    check(!red::ChromiumRegistrationSuffix(name), "not a Chromium registration name");

  // Only registrations that start the installed Sol are Sol's to remove.
  const std::filesystem::path sol = L"C:\\Users\\a\\AppData\\Local\\SolBrowser\\current\\sol.exe";
  for (const wchar_t* value : {L"\"C:\\Users\\a\\AppData\\Local\\SolBrowser\\current\\sol.exe\" --single-argument %1",
                               L"C:\\Users\\a\\AppData\\Local\\SolBrowser\\current\\sol.exe,0",
                               L"c:\\users\\a\\appdata\\local\\solbrowser\\current\\SOL.EXE",
                               L"C:\\Users\\a\\AppData\\Local\\SolBrowser\\current\\sol.exe -- \"%1\""})
    check(red::StartsExecutable(value, sol), "starts Sol");
  for (const wchar_t* value : {L"", L"\"C:\\Program Files\\Chromium\\chrome.exe\" -- \"%1\"",
                               L"C:\\Users\\a\\AppData\\Local\\SolBrowser\\current\\sol.exe.bak",
                               L"\"C:\\Users\\a\\AppData\\Local\\SolBrowser\\current\\sol.exe2\" %1",
                               L"D:\\C:\\Users\\a\\AppData\\Local\\SolBrowser\\current\\sol.exe"})
    check(!red::StartsExecutable(value, sol), "does not start Sol");
  check(!red::StartsExecutable(L"anything", std::filesystem::path{}), "no installed Sol");

  const std::map<std::wstring, std::wstring> expected = {
    {L".htm", L"SolBrowserHTML"}, {L".html", L"SolBrowserHTML"}, {L".shtml", L"SolBrowserHTML"},
    {L".xht", L"SolBrowserHTML"}, {L".xhtml", L"SolBrowserHTML"}, {L".mhtml", L"SolBrowserHTML"},
    {L".pdf", L"SolBrowserPDF"}, {L".svg", L"SolBrowserSVG"}, {L".webp", L"SolBrowserWebP"},
  };
  std::map<std::wstring, std::wstring> offered;
  std::set<int> icon_ids;
  check(argc == 2, "path to built sol.dll is required");
  for (const auto& file_class : red::kSolFileClasses) {
    for (const auto* extension : file_class.extensions)
      check(offered.emplace(extension, file_class.prog_id).second, "extension is offered once");
    check(icon_ids.insert(file_class.icon_resource).second, "each ProgID has its own icon");
    const auto icon = red::SolFileIcon(L"C:\\Folder with spaces\\sol.exe", file_class.icon_resource);
    check(icon == L"\"C:\\Folder with spaces\\sol.dll\",-" + std::to_wstring(file_class.icon_resource),
          "icon location quotes the DLL and selects its resource id");
    if (argc == 2) {
      HICON large = nullptr, small = nullptr;
      const auto extracted = ExtractIconExW(argv[1], -file_class.icon_resource, &large, &small, 1);
      check(extracted != 0 && extracted != UINT_MAX && large && small, "Windows extracts large and small icons");
      if (large) DestroyIcon(large);
      if (small) DestroyIcon(small);
    }
  }
  check(offered == expected, "offered types and ProgIDs");

  if (failures) return 1;
  std::puts("default_browser_rules: all checks passed");
  return 0;
}
