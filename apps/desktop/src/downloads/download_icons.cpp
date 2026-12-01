#include "downloads/download_icons.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <list>
#include <map>
#include <optional>
#include "app/browsing_profiles.h"
#include "app/state.h"
#include "downloads/download_manager.h"
#include "downloads/screenshots.h"
#include "history/history_service.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/cef_thread.h"
#include "include/wrapper/cef_closure_task.h"
#include "windows/shell_image.h"

namespace red {
namespace {
namespace fs = std::filesystem;

// One thread for shell pictures: previews run file-type handlers (image
// decoders, video splitters) that can take a while and must never hold up the
// UI or IO threads. The shell wants an STA. Created once and kept for the
// process (not stoppable, so nothing is released after CEF shuts down).
CefRefPtr<CefTaskRunner> IconRunner() {
  static CefThread* thread = [] {
    auto created = CefThread::CreateThread("Download icons", TP_NORMAL, ML_TYPE_UI, false, COM_INIT_MODE_STA);
    if (created) created->AddRef();
    return created.get();
  }();
  return thread ? thread->GetTaskRunner() : nullptr;
}

// Recent pictures by file, size, kind and the file's last change, so a list
// re-rendered by the UI asks Windows only once. Icon thread only.
// |preview|: Windows' preview of a finished file or nothing; otherwise its icon
// (the type's icon while it is unfinished or gone).
std::string Picture(const fs::path& path, const std::wstring& name, int size, bool finished, bool preview) {
  struct Cached { std::string key, png; };
  static std::list<Cached> recent;
  std::error_code error;
  const bool exists = finished && fs::is_regular_file(path, error);
  if (preview && (!exists || !HasFilePreview(path))) return {};
  std::wstring key = (exists ? path.wstring() : L"type:" + fs::path(name).extension().wstring()) + L"|" + std::to_wstring(size) +
      (preview ? L"|preview" : L"|icon");
  if (exists) {
    const auto written = fs::last_write_time(path, error).time_since_epoch().count();
    key += L"|" + std::to_wstring(written) + L"|" + std::to_wstring(fs::file_size(path, error));
  }
  const std::string narrow(reinterpret_cast<const char*>(key.data()), key.size() * sizeof(wchar_t));
  if (const auto hit = std::find_if(recent.begin(), recent.end(), [&](const Cached& c) { return c.key == narrow; }); hit != recent.end()) {
    recent.splice(recent.begin(), recent, hit);
    return hit->png;
  }
  std::string png = exists ? FileImagePng(path, size, preview) : std::string();
  if (png.empty() && !preview) png = FileTypeIconPng(name, size);
  recent.push_front({narrow, png});
  if (recent.size() > 240) recent.pop_back();
  return png;
}

class DownloadIconResource final : public CefResourceHandler {
 public:
  DownloadIconResource(std::shared_ptr<State> state, CefRefPtr<CefBrowser> browser, char kind, int64_t id, int size, bool preview)
      : state_(std::move(state)), browser_(std::move(browser)), kind_(kind), id_(id), size_(size), preview_(preview) {}

  bool Open(CefRefPtr<CefRequest>, bool& handle_request, CefRefPtr<CefCallback> callback) override {
    handle_request = false;
    CefRefPtr<DownloadIconResource> self(this);
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<DownloadIconResource> self, CefRefPtr<CefCallback> callback) {
      self->Resolve(callback);
    }, self, callback));
    return true;
  }
  void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t& length, CefString&) override {
    CefResponse::HeaderMap headers;
    headers.emplace("X-Content-Type-Options", "nosniff");
    headers.emplace("Cache-Control", "no-store");
    response->SetHeaderMap(headers);
    if (png_.empty()) { response->SetStatus(404); response->SetStatusText("Not Found"); length = 0; return; }
    response->SetStatus(200); response->SetStatusText("OK"); response->SetMimeType("image/png");
    length = static_cast<int64_t>(png_.size());
  }
  bool Read(void* out, int bytes_to_read, int& bytes_read, CefRefPtr<CefResourceReadCallback>) override {
    bytes_read = 0;
    if (offset_ >= png_.size()) return false;
    const size_t count = std::min(png_.size() - offset_, static_cast<size_t>(std::max(0, bytes_to_read)));
    std::memcpy(out, png_.data() + offset_, count);
    offset_ += count; bytes_read = static_cast<int>(count);
    return true;
  }
  void Cancel() override {}

 private:
  // UI thread: the id against the caller's profile (an internal page belongs
  // to one; the window's shell and popovers show the active profile).
  void Resolve(CefRefPtr<CefCallback> callback) {
    const auto profile = state_->internal_pages.contains(browser_->GetIdentifier()) ? ProfileForBrowser(state_, browser_) : nullptr;
    const auto downloads = profile ? profile->downloads : state_->downloads;
    const auto history = profile ? profile->history : state_->history;
    if (kind_ == 'w') {
      const auto file = ScreenshotPath(id_);
      if (!file) { callback->Continue(); return; }
      Render(*file, true, callback);
      return;
    }
    if (kind_ == 's') {
      const auto file = downloads && id_ <= 0xffffffffLL ? downloads->FileFor(static_cast<uint32_t>(id_)) : std::nullopt;
      if (!file) { callback->Continue(); return; }
      Render(file->path, file->finished, callback);
      return;
    }
    if (!history) { callback->Continue(); return; }
    CefRefPtr<DownloadIconResource> self(this);
    history->Download(id_, [self, callback](std::optional<DownloadRecord> record) {
      if (!record) { callback->Continue(); return; }
      self->Render(record->path, record->state == "complete", callback);
    });
  }
  void Render(const fs::path& path, bool finished, CefRefPtr<CefCallback> callback) {
    const auto runner = IconRunner();
    if (!runner) { callback->Continue(); return; }
    CefRefPtr<DownloadIconResource> self(this);
    runner->PostTask(CefCreateClosureTask(base::BindOnce([](CefRefPtr<DownloadIconResource> self, fs::path path, bool finished,
                                                            CefRefPtr<CefCallback> callback) {
      self->png_ = Picture(path, path.filename().wstring(), self->size_, finished, self->preview_);
      callback->Continue();  // Hands the bytes to the IO thread.
    }, self, path, finished, callback)));
  }

  std::shared_ptr<State> state_;
  CefRefPtr<CefBrowser> browser_;
  const char kind_;
  const int64_t id_;
  const int size_;
  const bool preview_;
  std::string png_;
  size_t offset_ = 0;
  IMPLEMENT_REFCOUNTING(DownloadIconResource);
};
}  // namespace

CefRefPtr<CefResourceHandler> CreateDownloadIconResource(std::shared_ptr<State> state, CefRefPtr<CefBrowser> browser,
                                                         const std::string& path) {
  char kind = 0; int64_t id = 0; int size = 0; bool preview = false;
  if (!state || !browser || !ParseDownloadIconPath(path, kind, id, size, preview)) return nullptr;
  return new DownloadIconResource(std::move(state), std::move(browser), kind, id, size, preview);
}
}  // namespace red
