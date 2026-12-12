#pragma once
#include <string>
#include <string_view>

namespace red {
// Canonical host from CEF. Only the three loopback names are automatic.
inline bool IsDevelopmentHost(std::string_view host) {
  return host == "localhost" || host == "[::1]" || host == "127.0.0.1";
}

template <class Choices>
bool DevelopmentEnabled(const Choices& choices, const std::string& host, const std::string& origin) {
  if (const auto it = choices.find(origin); it != choices.end()) return it->second;
  if (const auto it = choices.find(host); it != choices.end()) return it->second;
  return IsDevelopmentHost(host);
}
}  // namespace red
