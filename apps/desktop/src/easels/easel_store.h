#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace red {
// Easel boards on disk (docs/easels.md), no CEF. One folder per board under the profile's
// BrowserData/Easels: board.json (a header line, then the page's document) and the board's pictures.
// A deleted board's folder keeps its files under another name for kEaselTrashDays, for Undo.
//
// The object holds only the folder, so any thread may use it; writes happen on the UI thread.
constexpr size_t kMaxEaselDocument = 8 * 1024 * 1024;
constexpr size_t kMaxEaselPicture = 24 * 1024 * 1024;
constexpr size_t kMaxEaselPictures = 2000;
constexpr size_t kMaxEaselTitle = 120;  // Bytes of UTF-8.
constexpr int kEaselTrashDays = 30;

struct EaselInfo {
  std::string id;
  std::string title;        // As typed; empty for a board without a name.
  int64_t updated_at = 0;   // Unix milliseconds of the last save.
  int64_t revision = 0;     // Grows by one with every save.
};
struct EaselDocument {
  EaselInfo info;
  std::string json;  // Empty for a new board.
};
struct EaselPicture {
  std::string mime;
  std::string bytes;
};

// A board id: a lowercase UUID, safe as a folder name.
bool ValidEaselId(std::string_view id);
// A picture id: 32 lowercase hex digits.
bool ValidEaselPictureId(std::string_view id);
// image/png, image/jpeg, image/webp or image/gif by the file's own first bytes; empty otherwise (SVG
// is a document, not a picture).
std::string EaselPictureType(std::string_view bytes);
// One line, no control characters, cut to kMaxEaselTitle on a UTF-8 boundary.
std::string CleanEaselTitle(std::string_view title);

class EaselStore {
 public:
  explicit EaselStore(std::filesystem::path folder) : folder_(std::move(folder)) {}
  // Newest first. Boards deleted more than kEaselTrashDays ago are erased here.
  std::vector<EaselInfo> List(int64_t now) const;
  // The new board's id, empty when it could not be written.
  std::string Create(std::string_view title, int64_t now) const;
  std::optional<EaselDocument> Load(const std::string& id) const;
  // 0, or an HTTP-like code: 404 no such board, 409 it was saved elsewhere since |revision|,
  // 400 not a board document, 413 too large, 500 not written (the previous file stays).
  // |saved| gets the new header.
  int Save(const std::string& id, int64_t revision, std::string_view title, std::string_view json, int64_t now, EaselInfo& saved) const;
  // The picture's id, or empty with |code| set.
  std::string AddPicture(const std::string& id, std::string_view bytes, int& code) const;
  std::optional<EaselPicture> Picture(const std::string& id, const std::string& picture) const;
  // Erases pictures the saved document does not mention and that are older than |keep| milliseconds
  // (an undo in an open board may still bring younger ones back). Returns how many.
  int DropUnusedPictures(const std::string& id, int64_t now, int64_t keep) const;
  // Erases one picture now, unless the saved document or a waiting card uses it.
  bool DropPicture(const std::string& id, const std::string& picture) const;
  // Page cards made outside the board's page wait next to it, by their picture, until the page has saved them.
  bool AddCard(const std::string& id, const std::string& picture, std::string_view json) const;
  std::vector<std::string> Cards(const std::string& id) const;  // Oldest first.
  bool DropCard(const std::string& id, const std::string& picture) const;
  bool Delete(const std::string& id) const;
  bool Restore(const std::string& id) const;

 private:
  std::filesystem::path Board(const std::string& id) const;
  std::filesystem::path Deleted(const std::string& id) const;
  std::filesystem::path folder_;
};
}  // namespace red
