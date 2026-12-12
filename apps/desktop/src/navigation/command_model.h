#pragma once
#include "navigation/command_navigation.h"
#include "integrations/providers.h"
#include "include/cef_values.h"

namespace red {
enum class CommandKind { Search, Visit, Tab, Current, History, Action };
struct CommandRow {
  CommandKind kind;
  std::string key, title, detail, target, edit_text, favicon, glyph, shortcut;
  bool live = false;
};
struct CommandTab {
  std::string id, title, page_title, url, favicon;
  int position = 0;
  bool live = false, favorite = false, pinned = false, custom_title = false;
};
struct CommandSnapshot {
  std::vector<CommandTab> tabs;
  std::string active, engine = "google";
  std::map<std::string, std::string, std::less<>> shortcuts;
  IntegrationSettings integrations;
  bool suggestions = true, standalone = false, closing = false, back = false, forward = false;
  bool private_window = false;
  // Returned by value with a std::map inside: explicit noexcept moves (Sonar S5018).
  CommandSnapshot() = default;
  CommandSnapshot(const CommandSnapshot&) = default;
  CommandSnapshot(CommandSnapshot&&) noexcept = default;
  CommandSnapshot& operator=(const CommandSnapshot&) = default;
  CommandSnapshot& operator=(CommandSnapshot&&) noexcept = default;
  ~CommandSnapshot() = default;
};
struct CommandVisit { std::string url, title; };
struct CommandOptions {
  bool actions_only = false, include_actions = true;
  std::string_view locale = "en";
};

CommandSnapshot ReadCommandSnapshot(CefRefPtr<CefDictionaryValue> snapshot);
std::vector<CommandRow> CommandRows(const CommandSnapshot& snapshot, std::string_view input, bool new_tab,
    std::string_view source_url, std::span<const CommandVisit> history = {}, std::span<const std::string> completions = {},
    const CommandOptions& options = {});
int CommandSelectionIndex(std::span<const CommandRow> rows, const std::optional<std::string>& key);
std::optional<std::string> InlineCommandCompletion(const CommandSnapshot& snapshot, std::string_view input, const CommandRow* first);
}  // namespace red
