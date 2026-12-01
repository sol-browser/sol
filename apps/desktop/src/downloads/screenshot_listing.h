#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace red {
// Pictures directly in Windows' Screenshots folder (Win+Print Screen, the
// Snipping Tool), newest first. No CEF: shared by the native listing and tests.
struct ScreenshotFile {
  std::filesystem::path path;
  int64_t size = 0;
  int64_t modified_ms = 0;  // Unix epoch ms of the last write.
};

inline bool IsScreenshotPicture(const std::filesystem::path& name) {
  static constexpr std::array<std::wstring_view, 7> kPictures{L".png", L".jpg", L".jpeg", L".gif", L".webp", L".bmp", L".jxr"};
  std::wstring extension = name.extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return std::find(kPictures.begin(), kPictures.end(), extension) != kPictures.end();
}

// Files changed before |before_ms| (0: from the newest), at most |limit|, plus
// any more with the same time as the last one so a page never splits a
// moment in two. |more| tells whether older pictures remain. Hidden, system
// and reparse-point entries and subfolders are skipped.
inline std::vector<ScreenshotFile> ListScreenshots(const std::filesystem::path& folder, int64_t before_ms, size_t limit, bool& more) {
  namespace fs = std::filesystem;
  more = false;
  std::vector<ScreenshotFile> files;
  std::error_code error;
  fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, error), end;
  for (; !error && it != end; it.increment(error)) {
    const auto& entry = *it;
    std::error_code ignored;
    if (!entry.is_regular_file(ignored) || entry.is_symlink(ignored) || !IsScreenshotPicture(entry.path().filename())) continue;
    const auto name = entry.path().filename().wstring();
    if (name.empty() || name.front() == L'.') continue;
    const auto written = entry.last_write_time(ignored);
    if (ignored) continue;
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(written);
    const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(system.time_since_epoch()).count();
    if (before_ms > 0 && ms >= before_ms) continue;
    const auto size = entry.file_size(ignored);
    files.push_back({entry.path(), ignored ? 0 : static_cast<int64_t>(size), ms});
  }
  std::sort(files.begin(), files.end(), [](const ScreenshotFile& a, const ScreenshotFile& b) {
    return a.modified_ms != b.modified_ms ? a.modified_ms > b.modified_ms : a.path.filename() > b.path.filename();
  });
  if (files.size() > limit) {
    size_t keep = limit;
    while (keep > 0 && keep < files.size() && files[keep].modified_ms == files[keep - 1].modified_ms) ++keep;
    more = keep < files.size();
    files.resize(keep);
  }
  return files;
}
}  // namespace red
