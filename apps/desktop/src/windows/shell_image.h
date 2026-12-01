#pragma once
#include <filesystem>
#include <string>

struct IShellItem;

namespace red {
// Pictures of files as File Explorer draws them, encoded as PNG (empty on
// failure). COM must be initialized on the calling thread; shell extensions
// can be slow, so callers outside the UI thread are preferred.

// |item|'s icon (a program's own icon, an app from the Start menu's list).
std::string ShellItemIconPng(IShellItem* item, int size);

// A file on disk: with |preview|, Windows' preview of it (a picture, a video
// frame, a PDF page) or nothing; otherwise its icon (a program's own icon for
// .exe, the registered type's icon for the rest). At most |size| pixels on the
// longer side; a preview keeps its aspect ratio.
std::string FileImagePng(const std::filesystem::path& path, int size, bool preview);

// The registered icon of a file type, from the name alone (the file need not
// exist: a download still in progress, a file that was moved).
std::string FileTypeIconPng(const std::wstring& name, int size);

// Kinds of files whose previews are worth showing (pictures, video, PDF), by
// extension. Everything else shows its icon.
bool HasFilePreview(const std::filesystem::path& name);
}  // namespace red
