#include "easels/easel_store.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iterator>
#include <system_error>

#include "import/formats/json_lite.h"

namespace red {
namespace fs = std::filesystem;
namespace {
constexpr wchar_t kBoardFile[] = L"board.json";
constexpr wchar_t kDeletedMark[] = L".deleted";
constexpr size_t kMaxHeader = 2048;
constexpr size_t kMaxCard = 32 * 1024;

std::string RandomHex(size_t bytes) {
  std::array<unsigned char, 16> raw{};
  if (bytes > raw.size() || BCryptGenRandom(nullptr, raw.data(), static_cast<ULONG>(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return {};
  constexpr char digits[] = "0123456789abcdef";
  std::string out;
  for (size_t i = 0; i < bytes; ++i) { out += digits[raw[i] >> 4]; out += digits[raw[i] & 15]; }
  return out;
}
bool Hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

std::string Header(const EaselInfo& info) {
  std::string title;
  for (const char c : info.title) { if (c == '"' || c == '\\') title += '\\'; title += c; }
  return "{\"sol_easel\":1,\"revision\":" + std::to_string(info.revision) + ",\"updated\":" + std::to_string(info.updated_at) +
         ",\"title\":\"" + title + "\"}\n";
}
bool ParseHeader(std::string_view line, EaselInfo& info) {
  const auto json = importer::ParseJson(line);
  if (!json || !json->IsObject() || json->Int("sol_easel") != 1) return false;
  info.revision = json->Int("revision"); info.updated_at = json->Int("updated"); info.title = CleanEaselTitle(json->Str("title"));
  return info.revision >= 0;
}
bool ReadHeader(const fs::path& file, EaselInfo& info) {
  std::ifstream in(file, std::ios::binary);
  std::string line(kMaxHeader, '\0');
  if (!in) return false;
  in.read(line.data(), static_cast<std::streamsize>(line.size()));
  line.resize(static_cast<size_t>(in.gcount()));
  const auto end = line.find('\n');
  return end != std::string::npos && ParseHeader(std::string_view(line).substr(0, end), info);
}
// The new bytes replace the file in one step, so a crash leaves the old or the new one.
bool WriteWhole(const fs::path& file, std::initializer_list<std::string_view> parts) {
  const auto temporary = fs::path(file).concat(L".tmp");
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    for (const auto part : parts) out.write(part.data(), static_cast<std::streamsize>(part.size()));
    out.flush();
    if (!out) { out.close(); std::error_code ignored; fs::remove(temporary, ignored); return false; }
  }
  return MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
int64_t AgeMs(const fs::path& file, int64_t now) {
  std::error_code error;
  const auto time = fs::last_write_time(file, error);
  if (error) return 0;
  const auto system = std::chrono::clock_cast<std::chrono::system_clock>(time).time_since_epoch();
  return now - std::chrono::duration_cast<std::chrono::milliseconds>(system).count();
}
std::wstring CardFile(const std::string& picture) { return L"card-" + std::wstring(picture.begin(), picture.end()) + L".json"; }
const wchar_t* Extension(std::string_view mime) {
  return mime == "image/png" ? L".png" : mime == "image/jpeg" ? L".jpg" : mime == "image/webp" ? L".webp" : L".gif";
}
}  // namespace

bool ValidEaselId(std::string_view id) {
  if (id.size() != 36) return false;
  for (size_t i = 0; i < id.size(); ++i) {
    const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
    if (dash ? id[i] != '-' : !Hex(id[i])) return false;
  }
  return true;
}
bool ValidEaselPictureId(std::string_view id) { return id.size() == 32 && std::ranges::all_of(id, Hex); }

std::string EaselPictureType(std::string_view bytes) {
  using namespace std::string_view_literals;
  if (bytes.starts_with("\x89PNG\r\n\x1a\n"sv)) return "image/png";
  if (bytes.starts_with("\xff\xd8\xff"sv)) return "image/jpeg";
  if (bytes.size() > 12 && bytes.starts_with("RIFF"sv) && bytes.substr(8, 4) == "WEBP"sv) return "image/webp";
  if (bytes.starts_with("GIF87a"sv) || bytes.starts_with("GIF89a"sv)) return "image/gif";
  return {};
}

std::string CleanEaselTitle(std::string_view title) {
  std::string out;
  for (const char c : title) {
    const auto byte = static_cast<unsigned char>(c);
    const bool space = byte <= 32 || byte == 127;
    if (space && (out.empty() || out.back() == ' ')) continue;
    out += space ? ' ' : c;
  }
  if (out.size() > kMaxEaselTitle) {
    size_t end = kMaxEaselTitle;
    while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) --end;
    out.resize(end);
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

fs::path EaselStore::Board(const std::string& id) const { return folder_ / fs::path(id); }
fs::path EaselStore::Deleted(const std::string& id) const { return folder_ / fs::path(id).concat(kDeletedMark); }

std::vector<EaselInfo> EaselStore::List(int64_t now) const {
  std::vector<EaselInfo> boards;
  std::vector<fs::path> expired;
  std::error_code error;
  for (fs::directory_iterator item(folder_, error), end; !error && item != end; item.increment(error)) {
    const auto path = item->path();
    std::error_code ignored;
    if (!item->is_directory(ignored)) continue;
    if (path.extension() == kDeletedMark) {
      // Only folders this store named; the mark's time is the deletion's (Delete).
      if (ValidEaselId(path.stem().string()) && AgeMs(path / kBoardFile, now) > int64_t{kEaselTrashDays} * 24 * 3600 * 1000) expired.push_back(path);
      continue;
    }
    EaselInfo info;
    info.id = path.filename().string();
    if (ValidEaselId(info.id) && ReadHeader(path / kBoardFile, info)) boards.push_back(std::move(info));
  }
  for (const auto& path : expired) { std::error_code ignored; fs::remove_all(path, ignored); }
  std::ranges::sort(boards, [](const auto& a, const auto& b) { return a.updated_at != b.updated_at ? a.updated_at > b.updated_at : a.id < b.id; });
  return boards;
}

std::string EaselStore::Create(std::string_view title, int64_t now) const {
  auto hex = RandomHex(16);
  if (hex.empty()) return {};
  hex[12] = '4';
  hex[16] = "89ab"[(hex[16] <= '9' ? hex[16] - '0' : hex[16] - 'a' + 10) & 3];
  const auto id = hex.substr(0, 8) + '-' + hex.substr(8, 4) + '-' + hex.substr(12, 4) + '-' + hex.substr(16, 4) + '-' + hex.substr(20);
  std::error_code error;
  fs::create_directories(Board(id), error);
  if (error || !WriteWhole(Board(id) / kBoardFile, {Header({id, CleanEaselTitle(title), now, 0})})) return {};
  return id;
}

std::optional<EaselDocument> EaselStore::Load(const std::string& id) const {
  if (!ValidEaselId(id)) return std::nullopt;
  std::ifstream in(Board(id) / kBoardFile, std::ios::binary);
  if (!in) return std::nullopt;
  std::string text(std::istreambuf_iterator<char>(in), {});
  const auto end = text.find('\n');
  EaselDocument board;
  board.info.id = id;
  if (end == std::string::npos || !ParseHeader(std::string_view(text).substr(0, end), board.info)) return std::nullopt;
  board.json = text.substr(end + 1);
  return board;
}

int EaselStore::Save(const std::string& id, int64_t revision, std::string_view title, std::string_view json, int64_t now, EaselInfo& saved) const {
  EaselInfo current;
  if (!ValidEaselId(id) || !ReadHeader(Board(id) / kBoardFile, current)) return 404;
  if (current.revision != revision) return 409;
  if (json.size() > kMaxEaselDocument) return 413;
  const auto parsed = importer::ParseJson(json);
  const auto* items = parsed && parsed->IsObject() ? parsed->Get("items") : nullptr;
  if (!items || !items->IsArray()) return 400;
  saved = {id, CleanEaselTitle(title), now, revision + 1};
  return WriteWhole(Board(id) / kBoardFile, {Header(saved), json}) ? 0 : 500;
}

std::string EaselStore::AddPicture(const std::string& id, std::string_view bytes, int& code) const {
  EaselInfo info;
  if (!ValidEaselId(id) || !ReadHeader(Board(id) / kBoardFile, info)) { code = 404; return {}; }
  if (bytes.size() > kMaxEaselPicture) { code = 413; return {}; }
  const auto mime = EaselPictureType(bytes);
  if (mime.empty()) { code = 415; return {}; }
  std::error_code error;
  size_t count = 0;
  for (fs::directory_iterator item(Board(id), error), end; !error && item != end; item.increment(error)) ++count;
  if (count > kMaxEaselPictures) { code = 409; return {}; }
  const auto picture = RandomHex(16);
  if (picture.empty() || !WriteWhole(Board(id) / fs::path(picture).concat(Extension(mime)), {bytes})) { code = 500; return {}; }
  code = 0;
  return picture;
}

std::optional<EaselPicture> EaselStore::Picture(const std::string& id, const std::string& picture) const {
  if (!ValidEaselId(id) || !ValidEaselPictureId(picture)) return std::nullopt;
  for (const auto* extension : {L".png", L".jpg", L".webp", L".gif"}) {
    std::ifstream in(Board(id) / fs::path(picture).concat(extension), std::ios::binary);
    if (!in) continue;
    EaselPicture out;
    out.bytes.assign(std::istreambuf_iterator<char>(in), {});
    out.mime = EaselPictureType(out.bytes);
    if (!out.mime.empty()) return out;
  }
  return std::nullopt;
}

int EaselStore::DropUnusedPictures(const std::string& id, int64_t now, int64_t keep) const {
  const auto board = Load(id);
  if (!board) return 0;
  std::vector<fs::path> unused;
  std::error_code error;
  for (fs::directory_iterator item(Board(id), error), end; !error && item != end; item.increment(error)) {
    const auto name = item->path().stem().string();
    std::error_code ignored;
    if (ValidEaselPictureId(name) && board->json.find(name) == std::string::npos && AgeMs(item->path(), now) > keep &&
        !fs::exists(Board(id) / CardFile(name), ignored)) unused.push_back(item->path());
  }
  int dropped = 0;
  for (const auto& path : unused) { std::error_code ignored; dropped += fs::remove(path, ignored) ? 1 : 0; }
  return dropped;
}

bool EaselStore::DropPicture(const std::string& id, const std::string& picture) const {
  const auto board = ValidEaselPictureId(picture) ? Load(id) : std::nullopt;
  std::error_code ignored;
  if (!board || board->json.find(picture) != std::string::npos || fs::exists(Board(id) / CardFile(picture), ignored)) return false;
  bool dropped = false;
  for (const auto* extension : {L".png", L".jpg", L".webp", L".gif"}) dropped |= fs::remove(Board(id) / fs::path(picture).concat(extension), ignored);
  return dropped;
}

bool EaselStore::AddCard(const std::string& id, const std::string& picture, std::string_view json) const {
  EaselInfo info;
  return ValidEaselPictureId(picture) && ValidEaselId(id) && ReadHeader(Board(id) / kBoardFile, info) && json.size() <= kMaxCard &&
         WriteWhole(Board(id) / CardFile(picture), {json});
}
std::vector<std::string> EaselStore::Cards(const std::string& id) const {
  if (!ValidEaselId(id)) return {};
  std::vector<std::pair<fs::file_time_type, fs::path>> files;
  std::error_code error;
  for (fs::directory_iterator item(Board(id), error), end; !error && item != end; item.increment(error)) {
    const auto name = item->path().stem().string();
    if (name.starts_with("card-") && ValidEaselPictureId(std::string_view(name).substr(5)) && item->path().extension() == L".json") {
      std::error_code ignored;
      files.emplace_back(fs::last_write_time(item->path(), ignored), item->path());
    }
  }
  std::ranges::sort(files);
  std::vector<std::string> cards;
  for (const auto& [time, path] : files) {
    std::ifstream in(path, std::ios::binary);
    std::string text(std::istreambuf_iterator<char>(in), {});
    if (!text.empty() && text.size() <= kMaxCard) cards.push_back(std::move(text));
  }
  return cards;
}
bool EaselStore::DropCard(const std::string& id, const std::string& picture) const {
  std::error_code ignored;
  return ValidEaselId(id) && ValidEaselPictureId(picture) && fs::remove(Board(id) / CardFile(picture), ignored);
}

bool EaselStore::Delete(const std::string& id) const {
  const auto board = Load(id);
  if (!board) return false;
  // Written again so the file's time is the deletion's: List counts the days from it.
  if (!WriteWhole(Board(id) / kBoardFile, {Header(board->info), board->json})) return false;
  return MoveFileExW(Board(id).c_str(), Deleted(id).c_str(), 0) != 0;
}
bool EaselStore::Restore(const std::string& id) const {
  return ValidEaselId(id) && MoveFileExW(Deleted(id).c_str(), Board(id).c_str(), 0) != 0;
}
}  // namespace red
