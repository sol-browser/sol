#include "import/formats/chromium_extensions.h"
#include "import/formats/chromium_profile.h"
#include "import/formats/json_lite.h"
#include <algorithm>
#include <cctype>
#include <iterator>

namespace red::importer {
namespace {
constexpr size_t kMaxPreferences = 64 * 1024 * 1024, kMaxManifest = 4 * 1024 * 1024;
constexpr const char* kBuiltIn[] = {
  "cjpalhdlnbpafiamejdnhcphjbkeiagm",  // uBlock Origin
  "ddkjiahejlhfcafbddmgiahcphecmpfh",  // uBlock Origin Lite
};
std::optional<Json> ReadJson(const std::filesystem::path& path, size_t max) {
  std::string text;
  if (!ReadSmallFile(path, max, text)) return std::nullopt;
  if (text.starts_with("\xef\xbb\xbf")) text.erase(0, 3);
  return ParseJson(text);
}
std::string Lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}
// One folder name inside the profile: no separators, drives or parent folders.
bool PlainName(const std::string& name) {
  return !name.empty() && name.size() <= 64 && name != "." && name != ".." &&
      std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isalnum(c) || c == '.' || c == '_' || c == '-'; });
}
std::string CleanName(const std::string& raw) {
  std::string name;
  for (const char c : raw) name += static_cast<unsigned char>(c) < 0x20 || c == 0x7f ? ' ' : c;
  const auto first = name.find_first_not_of(' ');
  if (first == std::string::npos) return "";
  name = name.substr(first, name.find_last_not_of(' ') - first + 1);
  if (name.size() > 120) {
    size_t end = 120;
    while (end && (static_cast<unsigned char>(name[end]) & 0xc0) == 0x80) --end;
    name.resize(end);
  }
  return name;
}
// "__MSG_appName__" stands for a text in the extension's default language.
std::string LocalizedName(const std::filesystem::path& folder, const Json& manifest) {
  const auto name = manifest.Str("name");
  if (!name.starts_with("__MSG_") || !name.ends_with("__") || name.size() < 9) return CleanName(name);
  const auto locale = manifest.Str("default_locale");
  if (folder.empty() || !PlainName(locale)) return "";
  const auto messages = ReadJson(folder / "_locales" / locale / "messages.json", kMaxManifest);
  if (!messages || !messages->IsObject()) return "";
  const auto key = Lower(name.substr(6, name.size() - 8));
  for (const auto& [id, message] : messages->fields) if (Lower(id) == key) return CleanName(message.Str("message"));
  return "";
}
bool Enabled(const Json& entry) {
  // Older builds: state 1 = enabled. Newer ones keep only the reasons it is off, as a mask or a list.
  if (const auto* state = entry.Get("state"); state && entry.Int("state", 1) != 1) return false;
  const auto* reasons = entry.Get("disable_reasons");
  if (!reasons) return true;
  return reasons->IsArray() ? reasons->items.empty() : entry.Int("disable_reasons") == 0;
}
}  // namespace

bool ValidExtensionId(const std::string& id) {
  return id.size() == 32 && std::all_of(id.begin(), id.end(), [](char c) { return c >= 'a' && c <= 'p'; });
}

std::vector<ChromiumExtension> ReadChromiumExtensions(const std::filesystem::path& profile) {
  std::vector<ChromiumExtension> found;
  // Windows keeps the list in the integrity-protected file; other setups in the plain one.
  for (const char* file : {"Secure Preferences", "Preferences"}) {
    const auto preferences = ReadJson(profile / file, kMaxPreferences);
    const auto* extensions = preferences ? preferences->Get("extensions") : nullptr;
    const auto* settings = extensions ? extensions->Get("settings") : nullptr;
    if (!settings || !settings->IsObject()) continue;
    for (const auto& [id, entry] : settings->fields) {
      if (!ValidExtensionId(id) || !entry.IsObject() || !entry.Flag("from_webstore") || entry.Int("location") != 1 ||
          entry.Flag("was_installed_by_default") || !Enabled(entry) ||
          std::find(std::begin(kBuiltIn), std::end(kBuiltIn), id) != std::end(kBuiltIn) ||
          std::any_of(found.begin(), found.end(), [&](const auto& other) { return other.id == id; })) continue;
      // Installed copies live in Extensions/<id>/<version>; the saved path is exactly that.
      auto path = entry.Str("path");
      std::replace(path.begin(), path.end(), '\\', '/');
      std::filesystem::path folder;
      if (path.starts_with(id + "/") && PlainName(path.substr(id.size() + 1))) folder = profile / "Extensions" / id / path.substr(id.size() + 1);
      const auto* saved = entry.Get("manifest");
      const auto read = saved && saved->IsObject() ? std::nullopt : folder.empty() ? std::nullopt : ReadJson(folder / "manifest.json", kMaxManifest);
      const auto* manifest = saved && saved->IsObject() ? saved : read ? &*read : nullptr;
      if (!manifest || !manifest->IsObject() || manifest->Get("theme") || manifest->Get("app")) continue;
      auto name = LocalizedName(folder, *manifest);
      if (!name.empty()) found.push_back({id, std::move(name)});
    }
  }
  std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
    const auto x = Lower(a.name), y = Lower(b.name);
    return x != y ? x < y : a.id < b.id;
  });
  if (found.size() > kMaxListedExtensions) found.resize(kMaxListedExtensions);
  return found;
}
}  // namespace red::importer
