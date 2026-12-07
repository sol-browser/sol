#pragma once
#include <filesystem>
#include <set>
#include <string>

// Files of deleted browsing profiles (docs/profiles.md, "Deleting a profile").
// Chromium keeps a loaded profile's databases open until Sol exits, so a
// deletion only records the profile here; its folders are removed at the next
// start, before any website profile is loaded. CEF-free; file thread or the
// workspace worker only.
namespace red {
// <root>/BrowserData/deleted_profiles.txt: one profile id per line.
std::filesystem::path DeletedProfilesList(const std::filesystem::path& root);
// Adds |id| (a non-default profile id) to the list; false when it cannot be written.
bool QueueProfileDataRemoval(const std::filesystem::path& root, const std::string& id);
struct ProfileDataRemoval {
  int removed = 0;   // Profiles whose folders are gone now.
  int kept = 0;      // Listed profiles that exist again (Sync brought them back); dropped from the list.
  int pending = 0;   // Folders that could not be removed yet (still listed).
};
// Removes <root>/Profile-<id> and <root>/BrowserData/Profile-<id> of every
// listed profile that is not in |live|, then rewrites the list.
ProfileDataRemoval RemoveDeletedProfileData(const std::filesystem::path& root, const std::set<std::string>& live);
}  // namespace red
