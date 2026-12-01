#pragma once

#include <span>
#include <string>
#include <string_view>

namespace red {

struct BrowserLocale {
  std::string chromium;
  std::string accept_languages;
};

BrowserLocale ResolveBrowserLocale(std::span<const std::wstring_view> preferred_languages,
                                   std::wstring_view regional_format);
BrowserLocale ReadWindowsBrowserLocale();
bool ValidInterfaceLanguage(std::string_view value);
std::string ResolveInterfaceLanguage(std::string_view preference, std::string_view windows_locale);
// The system language for "system": Windows' own, unless a test run pins it
// (--probe-interface-language=en|uk, probe mode only; smokes read English text
// and must not depend on the PC's display language).
std::string SystemInterfaceLocale(std::string_view probe_override);

}  // namespace red
