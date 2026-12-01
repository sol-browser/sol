#include "downloads/screenshots.h"
#include <windows.h>
#include <shlobj.h>
#include <map>
#include <vector>
#include "downloads/download_manager.h"
#include "downloads/screenshot_listing.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace red {
namespace {
namespace fs = std::filesystem;
constexpr size_t kPage = 60;

// Opaque ids for listed files, stable for this run (UI thread only). The UI
// sees the id and never the path.
struct Ids {
  std::map<std::wstring, int64_t> by_path;
  std::map<int64_t, fs::path> by_id;
  int64_t next = 1;
  int64_t For(const fs::path& path) {
    const auto key = path.wstring();
    if (const auto found = by_path.find(key); found != by_path.end()) return found->second;
    const int64_t id = next++;
    by_path.emplace(key, id); by_id.emplace(id, path);
    return id;
  }
};
Ids& ScreenshotIds() { static Ids ids; return ids; }

bool WholeNumber(CefRefPtr<CefValue> v, int64_t& out) {
  const auto type = v ? v->GetType() : VTYPE_NULL;
  const double value = type == VTYPE_INT ? v->GetInt() : type == VTYPE_DOUBLE ? v->GetDouble() : -1;
  if (value < 0 || value > 9007199254740991.0 || value != static_cast<double>(static_cast<int64_t>(value))) return false;
  out = static_cast<int64_t>(value); return true;
}
std::string Json(CefRefPtr<CefDictionaryValue> d) { auto v = CefValue::Create(); v->SetDictionary(d); return CefWriteJSON(v, JSON_WRITER_DEFAULT); }
}  // namespace

fs::path& ProbeFolder() { static fs::path folder; return folder; }
void SetScreenshotsDirectoryForProbe(fs::path folder) { ProbeFolder() = std::move(folder); }

fs::path ScreenshotsDirectory() {
  if (!ProbeFolder().empty()) return ProbeFolder();
  PWSTR raw = nullptr;
  fs::path result;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Screenshots, KF_FLAG_DEFAULT, nullptr, &raw))) result = raw;
  CoTaskMemFree(raw);
  return result;
}

std::optional<fs::path> ScreenshotPath(int64_t id) {
  const auto& ids = ScreenshotIds().by_id;
  if (const auto found = ids.find(id); found != ids.end()) return found->second;
  return std::nullopt;
}

bool HandleScreenshotsCommand(const std::string& method, CefRefPtr<CefDictionaryValue> d,
                              CefRefPtr<CefMessageRouterBrowserSide::Callback> cb, CefRefPtr<CefBrowser> browser) {
  if (!method.starts_with("screenshots.")) return false;
  int64_t number = 0;
  if (method == "screenshots.page" && d->GetSize() == 2 && WholeNumber(d->GetValue("before"), number)) {
    // The folder is read off the UI thread (it can hold thousands of files);
    // ids are handed out back on the UI thread.
    CefPostTask(TID_FILE_USER_VISIBLE, base::BindOnce([](int64_t before, CefRefPtr<CefMessageRouterBrowserSide::Callback> cb) {
      const auto folder = ScreenshotsDirectory();
      std::error_code ignored;
      const bool present = !folder.empty() && fs::is_directory(folder, ignored);
      bool more = false;
      auto files = present ? ListScreenshots(folder, before, kPage, more) : std::vector<ScreenshotFile>{};
      CefPostTask(TID_UI, base::BindOnce([](std::vector<ScreenshotFile> files, bool more, bool present,
                                            CefRefPtr<CefMessageRouterBrowserSide::Callback> cb) {
        auto items = CefListValue::Create();
        for (const auto& file : files) {
          auto row = CefDictionaryValue::Create();
          row->SetDouble("id", static_cast<double>(ScreenshotIds().For(file.path)));
          row->SetString("name", CefString(file.path.filename().wstring()).ToString().substr(0, 260));
          row->SetDouble("total", static_cast<double>(file.size));
          row->SetDouble("finishedAt", static_cast<double>(std::max<int64_t>(0, file.modified_ms)));
          items->SetDictionary(items->GetSize(), row);
        }
        auto result = CefDictionaryValue::Create();
        result->SetList("items", items); result->SetBool("more", more); result->SetBool("folder", present);
        result->SetString("consent", "show");
        cb->Success(Json(result));
      }, std::move(files), more, present, cb));
    }, number, cb));
    return true;
  }
  const auto action = d->GetType("action") == VTYPE_STRING ? d->GetString("action").ToString() : "";
  if (method == "screenshots.file" && d->GetSize() == 3 && WholeNumber(d->GetValue("id"), number) && number >= 1 &&
      (action == "open" || action == "show" || action == "copy" || action == "recycle" || action == "drag")) {
    const auto path = ScreenshotPath(number);
    if (!path) { cb->Failure(404, "The screenshot is no longer listed"); return true; }
    std::string error;
    if (action == "drag") {
      // Answered first: Windows runs its drag loop until the drop.
      cb->Success("{}");
      HWND window = browser && browser->GetHost() ? GetAncestor(browser->GetHost()->GetWindowHandle(), GA_ROOT) : nullptr;
      DownloadManager::DragFile(*path, window, error);
      return true;
    }
    if (const int code = DownloadManager::FileAction(*path, action, error)) { cb->Failure(code, error); return true; }
    cb->Success("{}");
    return true;
  }
  cb->Failure(400, "Invalid screenshots command");
  return true;
}
}  // namespace red
