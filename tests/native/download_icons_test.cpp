// The download picture address (download_icon_path.h) and the Windows shell
// pictures behind it (shell_image.h), exercised against real files.
#include "downloads/download_icon_path.h"
#include "downloads/screenshot_listing.h"
#include "windows/shell_image.h"
#include <windows.h>
#include <objbase.h>
#include <cstdio>
#include <chrono>
#include <fstream>
#include <string>
#include <vector>

namespace {
int failures = 0;
void Check(bool condition, const char* description) {
  if (!condition) { std::fprintf(stderr, "FAIL: %s\n", description); ++failures; }
}
bool IsPng(const std::string& bytes) { return bytes.size() > 8 && bytes.compare(0, 8, "\x89PNG\r\n\x1a\n") == 0; }
// Width and height from the PNG header (IHDR).
std::pair<int, int> PngSize(const std::string& png) {
  if (png.size() < 24) return {0, 0};
  const auto at = [&](size_t i) { return (static_cast<unsigned char>(png[i]) << 24) | (static_cast<unsigned char>(png[i + 1]) << 16) |
                                         (static_cast<unsigned char>(png[i + 2]) << 8) | static_cast<unsigned char>(png[i + 3]); };
  return {static_cast<int>(at(16)), static_cast<int>(at(20))};
}
// A 200 x 100 opaque 24-bit BMP: Windows makes a preview of it.
void WriteBitmap(const std::filesystem::path& path) {
  const int width = 200, height = 100, stride = width * 3;
  BITMAPFILEHEADER file{}; BITMAPINFOHEADER info{};
  info.biSize = sizeof(info); info.biWidth = width; info.biHeight = height; info.biPlanes = 1; info.biBitCount = 24;
  info.biSizeImage = stride * height;
  file.bfType = 0x4d42; file.bfOffBits = sizeof(file) + sizeof(info); file.bfSize = file.bfOffBits + info.biSizeImage;
  std::vector<char> pixels(info.biSizeImage);
  for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
    char* p = &pixels[y * stride + x * 3]; p[0] = static_cast<char>(x); p[1] = static_cast<char>(y * 2); p[2] = static_cast<char>(200);
  }
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(&file), sizeof(file));
  out.write(reinterpret_cast<const char*>(&info), sizeof(info));
  out.write(pixels.data(), static_cast<std::streamsize>(pixels.size()));
}
}  // namespace

int main() {
  char kind = 0; int64_t id = 0; int size = 0; bool preview = false;
  using red::ParseDownloadIconPath;
  Check(ParseDownloadIconPath("/download-icon/r12/48", kind, id, size, preview) && kind == 'r' && id == 12 && size == 48, "saved id and size");
  Check(ParseDownloadIconPath("/download-icon/s0/32/done", kind, id, size, preview) && kind == 's' && id == 0 && size == 32, "session id with tag");
  Check(!ParseDownloadIconPath("/download-icon/r0/32", kind, id, size, preview), "saved ids start at 1");
  Check(ParseDownloadIconPath("/download-icon/w3/64/done", kind, id, size, preview) && kind == 'w' && id == 3 && size == 64 && !preview, "screenshot id");
  Check(ParseDownloadIconPath("/download-icon/r4/128/pv", kind, id, size, preview) && preview, "preview tag");
  Check(!ParseDownloadIconPath("/download-icon/w0/64", kind, id, size, preview), "screenshot ids start at 1");
  Check(!ParseDownloadIconPath("/download-icon/x1/32", kind, id, size, preview), "unknown kind");
  Check(!ParseDownloadIconPath("/download-icon/r1/8", kind, id, size, preview) && !ParseDownloadIconPath("/download-icon/r1/512", kind, id, size, preview), "size bounds");
  Check(!ParseDownloadIconPath("/download-icon/r01/32", kind, id, size, preview), "leading zero");
  Check(!ParseDownloadIconPath("/download-icon/r-1/32", kind, id, size, preview) && !ParseDownloadIconPath("/download-icon/r1/+32", kind, id, size, preview), "signs");
  Check(!ParseDownloadIconPath("/download-icon/r1/32/..", kind, id, size, preview) && !ParseDownloadIconPath("/download-icon/r1/32/a/b", kind, id, size, preview), "tag characters");
  Check(!ParseDownloadIconPath("/download-icon/r1/32/", kind, id, size, preview), "empty tag");
  Check(!ParseDownloadIconPath("/download-icon/r99999999999999999999/32", kind, id, size, preview), "overflow");
  Check(!ParseDownloadIconPath("/download-icon/r1", kind, id, size, preview) && !ParseDownloadIconPath("/favicon/r1/32", kind, id, size, preview), "shape");

  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) { std::fprintf(stderr, "FAIL: COM\n"); return 1; }
  Check(red::HasFilePreview(L"Photo.JPG") && red::HasFilePreview(L"clip.mp4") && !red::HasFilePreview(L"setup.exe"), "preview kinds");
  const auto type = red::FileTypeIconPng(L"report.txt", 32);
  Check(IsPng(type) && PngSize(type).first <= 32 && PngSize(type).first > 0, "type icon for a name only");
  wchar_t temp[MAX_PATH]{};
  GetTempPathW(MAX_PATH, temp);
  const auto folder = std::filesystem::path(temp) / L"sol-download-icons-test";
  std::error_code ignored;
  std::filesystem::create_directories(folder, ignored);
  const auto picture = folder / L"preview.bmp";
  WriteBitmap(picture);
  const auto bitmap_preview = red::FileImagePng(picture, 96, true);
  const auto [w, h] = PngSize(bitmap_preview);
  Check(IsPng(bitmap_preview) && w == 96 && h == 48, "picture preview keeps its aspect within the size");
  const auto icon = red::FileImagePng(picture, 48, false);
  Check(IsPng(icon) && PngSize(icon).first <= 48 && PngSize(icon).first > 0, "icon of an existing file");
  // A program's own icon, as Chrome shows for .exe downloads.
  wchar_t system[MAX_PATH]{};
  GetSystemDirectoryW(system, MAX_PATH);
  const auto program = red::FileImagePng(std::filesystem::path(system) / L"notepad.exe", 48, false);
  Check(IsPng(program) && program != red::FileTypeIconPng(L"x.exe", 48), "program icon differs from the generic .exe icon");
  Check(red::FileImagePng(folder / L"missing.png", 48, true).empty(), "missing file has no picture");
  const auto text = folder / L"notes.txt";
  std::ofstream(text) << "plain";
  Check(red::FileImagePng(text, 96, true).empty() && IsPng(red::FileImagePng(text, 48, false)), "no preview for text; its icon instead");
  // The Screenshots listing: pictures only, newest first, pages that never
  // split one moment, nothing from subfolders.
  const auto shots = folder / L"shots";
  std::filesystem::create_directories(shots / L"nested", ignored);
  const auto base = std::chrono::floor<std::chrono::seconds>(std::filesystem::file_time_type::clock::now());
  const auto stamp = [&](const wchar_t* name, int minutes) {
    const auto file = shots / name;
    std::ofstream(file, std::ios::binary) << "x";
    std::filesystem::last_write_time(file, base - std::chrono::minutes(minutes), ignored);
  };
  stamp(L"Screenshot 1.png", 30); stamp(L"Screenshot 2.png", 20); stamp(L"Screenshot 3.JPG", 10);
  stamp(L"Screenshot 3b.png", 10); stamp(L"notes.txt", 5); stamp(L"nested/deep.png", 1);
  bool more = false;
  auto page = red::ListScreenshots(shots, 0, 2, more);
  Check(page.size() == 2 && more && page[0].path.filename() == L"Screenshot 3b.png" && page[1].path.filename() == L"Screenshot 3.JPG",
        "newest pictures first; a tie stays on one page");
  page = red::ListScreenshots(shots, 0, 1, more);
  Check(page.size() == 2 && more, "a page grows to keep pictures of the same moment together");
  auto rest = red::ListScreenshots(shots, page.back().modified_ms, 10, more);
  Check(rest.size() == 2 && !more && rest[0].path.filename() == L"Screenshot 2.png", "next page continues before the last time");
  Check(red::ListScreenshots(folder / L"absent", 0, 10, more).empty() && !more, "missing folder lists nothing");
  std::filesystem::remove_all(folder, ignored);
  CoUninitialize();
  if (!failures) std::puts("download_icons_test: all checks passed");
  return failures ? 1 : 0;
}
