#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace red::importer {
struct ChromiumExtension {
  std::string id, name;
  bool operator==(const ChromiumExtension&) const = default;
};
inline constexpr size_t kMaxListedExtensions = 40;
bool ValidExtensionId(const std::string& id);
// Enabled extensions a person installed from the Chrome Web Store, by name. Left out: themes and
// apps, the browser's own and policy-installed ones, and uBlock Origin, which Sol already has.
std::vector<ChromiumExtension> ReadChromiumExtensions(const std::filesystem::path& profile);
}  // namespace red::importer
