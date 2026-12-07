#include "storage/profile_deletion.h"
#include "storage/tree_store.h"
#include <windows.h>
#include <fstream>
#include <vector>

namespace red {
namespace {
namespace fs = std::filesystem;
std::vector<std::string> ReadList(const fs::path& list) {
  std::vector<std::string> ids;
  std::ifstream in(list, std::ios::binary);
  std::string line;
  while (ids.size() < 64 && std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != "default" && ValidBrowsingProfileId(line) && std::find(ids.begin(), ids.end(), line) == ids.end()) ids.push_back(line);
  }
  return ids;
}
bool WriteList(const fs::path& list, const std::vector<std::string>& ids) {
  std::error_code error;
  if (ids.empty()) { fs::remove(list, error); return !error; }
  fs::create_directories(list.parent_path(), error);
  const auto temporary = fs::path(list).concat(L".tmp");
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    for (const auto& id : ids) out << id << '\n';
    out.flush();
    if (!out) return false;
  }
  fs::rename(temporary, list, error);
  return !error;
}
// A junction or link is removed itself; what it points to is never touched.
bool RemoveFolder(const fs::path& folder) {
  const DWORD attributes = GetFileAttributesW(folder.c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES) return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
  std::error_code error;
  if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(folder.c_str()) != 0 : fs::remove(folder, error);
  }
  fs::remove_all(folder, error);
  return !error && !fs::exists(folder, error);
}
}  // namespace

fs::path DeletedProfilesList(const fs::path& root) { return root / "BrowserData" / "deleted_profiles.txt"; }

bool QueueProfileDataRemoval(const fs::path& root, const std::string& id) {
  if (id == "default" || !ValidBrowsingProfileId(id)) return false;
  auto ids = ReadList(DeletedProfilesList(root));
  if (std::find(ids.begin(), ids.end(), id) != ids.end()) return true;
  ids.push_back(id);
  return WriteList(DeletedProfilesList(root), ids);
}

ProfileDataRemoval RemoveDeletedProfileData(const fs::path& root, const std::set<std::string>& live) {
  ProfileDataRemoval out;
  const auto list = DeletedProfilesList(root);
  std::error_code error;
  if (!fs::exists(list, error)) return out;
  std::vector<std::string> remaining;
  for (const auto& id : ReadList(list)) {
    if (live.contains(id)) { ++out.kept; continue; }
    // Both before deciding: a folder left behind is retried at the next start.
    const bool cache = RemoveFolder(root / ("Profile-" + id));
    const bool data = RemoveFolder(root / "BrowserData" / ("Profile-" + id));
    if (cache && data) ++out.removed;
    else { ++out.pending; remaining.push_back(id); }
  }
  WriteList(list, remaining);
  return out;
}
}  // namespace red
