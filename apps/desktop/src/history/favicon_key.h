#pragma once

#include "navigation/development_page.h"
#include "web_url.h"
#include <charconv>
#include <string>
#include <string_view>

namespace red {
// DNS host used for the general cache, separate from scoped icon keys.
inline std::string FaviconHost(std::string_view host) {
  if (host.empty() || host.size() > 253 || host.front() == '.') return {};
  std::string out;
  for (const char c : host) {
    const char lower = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    if (!((lower >= 'a' && lower <= 'z') || (lower >= '0' && lower <= '9') || lower == '.' || lower == '-')) return {};
    out.push_back(lower);
  }
  return out;
}

// A dotted-decimal IPv4 address ("10.10.10.10"), as CEF canonicalizes one.
inline bool IsIpv4Literal(std::string_view host) {
  int parts = 0;
  while (!host.empty()) {
    const auto dot = host.find('.');
    const auto part = host.substr(0, dot);
    unsigned value = 0;
    const auto end = part.data() + part.size();
    const auto parsed = std::from_chars(part.data(), end, value);
    if (part.empty() || part.size() > 3 || parsed.ec != std::errc{} || parsed.ptr != end || value > 255) return false;
    ++parts;
    if (dot == std::string_view::npos) break;
    host.remove_prefix(dot + 1);
    if (host.empty()) return false;
  }
  return parts == 4;
}

inline bool IsGoogleEditor(std::string_view app) {
  return app == "document" || app == "spreadsheets" || app == "forms" || app == "presentation" || app == "drawings";
}

inline std::string FaviconKey(std::string_view host, std::string_view scheme, std::string_view port,
                              std::string_view path = {}) {
  const auto canonical = host == "[::1]" ? "[::1]" : FaviconHost(host);
  if (canonical.empty()) return {};
  unsigned number = scheme == "https" ? 443 : 80;
  if (!port.empty()) {
    const auto end = port.data() + port.size();
    const auto result = std::from_chars(port.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end || number > 65535) return {};
  }
  if (canonical == "docs.google.com" && scheme == "https" && number == 443) {
    if (path.starts_with("/a/")) {
      path.remove_prefix(3);
      const auto end = path.find('/');
      path = end == std::string_view::npos ? std::string_view{} : path.substr(end);
    }
    if (path.starts_with('/')) path.remove_prefix(1);
    const auto app = path.substr(0, path.find('/'));
    if (IsGoogleEditor(app)) return "google:" + std::string(app);
  }
  // A site's icon belongs to its host, except where one host commonly serves several apps:
  // a non-default port (intranet services on 10.10.10.10:8080, :9000, ...) or an IP address.
  // Those, like development servers, get one icon per origin (implementation-plan.md, "Favicons by origin").
  if (!IsDevelopmentHost(canonical)) {
    const unsigned standard = scheme == "https" ? 443 : 80;
    if ((scheme != "http" && scheme != "https") || (number == standard && !IsIpv4Literal(canonical))) return canonical;
    return "origin:" + std::string(scheme) + ":" + canonical + ":" + std::to_string(number);
  }
  if (scheme != "http" && scheme != "https") return {};
  // A development server at one origin must never seed other local apps.
  return "loopback:" + std::string(scheme) + ":" + (canonical == "[::1]" ? "ipv6" : canonical) + ":" + std::to_string(number);
}

// Source browser databases use serialized web URLs. Accept only DNS hosts and
// the local IPv6 address supported by the icon cache, without user information.
inline std::string FaviconKeyFromWebUrl(std::string_view url) {
  const auto start = WebSchemeLength(url);
  if (!start) return {};
  const auto end = url.find_first_of("/?#", start);
  const auto authority = url.substr(start, end == std::string_view::npos ? end : end - start);
  if (authority.empty() || authority.find('@') != std::string_view::npos) return {};
  const auto separator = authority.starts_with("[::1]") ?
      (authority.size() == 5 ? std::string_view::npos : size_t{5}) : authority.find(':');
  if (separator != std::string_view::npos &&
      (authority[separator] != ':' || separator + 1 == authority.size())) return {};
  const auto path = end != std::string_view::npos && url[end] == '/' ? url.substr(end) : std::string_view{};
  return FaviconKey(authority.substr(0, separator), url.substr(0, start - 3),
                    separator == std::string_view::npos ? std::string_view{} : authority.substr(separator + 1),
                    path.substr(0, path.find_first_of("?#")));
}
}  // namespace red
