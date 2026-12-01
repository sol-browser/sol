#pragma once
#include <charconv>
#include <cstdint>
#include <string_view>

namespace red {
// /download-icon/<s|r|w><id>/<px>[/<tag>]: s = this session's download (snapshot
// id), r = a saved download (downloads page id), w = a Windows screenshot
// (screenshots.h id); px in 16..256; the optional
// tag (letters and digits, at most 16) makes a new address once a download
// finishes; the tag "pv" asks for a preview only (none: 404, and the UI then
// asks for the icon). Anything else is rejected.
inline bool ParseDownloadIconPath(std::string_view path, char& kind, int64_t& id, int& size, bool& preview) {
  constexpr std::string_view kPrefix = "/download-icon/";
  if (!path.starts_with(kPrefix)) return false;
  path.remove_prefix(kPrefix.size());
  if (path.empty() || (path.front() != 's' && path.front() != 'r' && path.front() != 'w')) return false;
  kind = path.front();
  path.remove_prefix(1);
  const auto number = [](std::string_view& text, int64_t& out) {
    if (text.empty() || text.front() < '0' || text.front() > '9' ||
        (text.size() > 1 && text.front() == '0' && text[1] >= '0' && text[1] <= '9')) return false;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
    if (error != std::errc() || end == text.data()) return false;
    text.remove_prefix(static_cast<size_t>(end - text.data()));
    return true;
  };
  int64_t pixels = 0;
  if (!number(path, id) || id < (kind == 's' ? 0 : 1) || id > 9007199254740991LL || path.empty() || path.front() != '/') return false;
  path.remove_prefix(1);
  if (!number(path, pixels) || pixels < 16 || pixels > 256) return false;
  size = static_cast<int>(pixels);
  preview = path == "/pv";
  if (path.empty()) return true;
  if (path.front() != '/' || path.size() < 2 || path.size() > 17) return false;
  for (const char c : path.substr(1))
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
  return true;
}
}  // namespace red
