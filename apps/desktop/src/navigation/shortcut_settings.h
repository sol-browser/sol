#pragma once
#include "app/preferences.h"
#include "navigation/shortcuts.h"
namespace red {
bool ConfigureShortcut(Preferences& prefs, const std::string& action, const KeyBinding* binding, std::string& error,
                       std::string_view locale = "en");
// Spaces 1-9 on Alt+number (|alt|) or Ctrl+number; refused when another shortcut uses one of the keys.
bool SetSpaceShortcutsAlt(Preferences& prefs, bool alt, std::string& error, std::string_view locale = "en");
std::optional<KeyBinding> PrimaryShortcut(const Preferences& prefs, Shortcut action);
CefRefPtr<CefListValue> DescribeShortcuts(const Preferences& prefs, std::string_view locale);
CefRefPtr<CefDictionaryValue> ShortcutLabels(const Preferences& prefs);
}  // namespace red
