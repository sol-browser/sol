#include "downloads/download_manager.h"
#include "app/session.h"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include "downloads/download_names.h"
#include <algorithm>
#include <chrono>
#include "history/history_service.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "workspace/controller.h"

namespace red {
namespace {
std::string Origin(const std::string& url) {
  CefURLParts parts;
  if (!CefParseURL(url, parts)) return "";
  std::string host = CefString(&parts.host).ToString();
  if (host.starts_with("www.")) host.erase(0, 4);
  return host.substr(0, 120);
}

class SaveDownloadPath final : public CefRunFileDialogCallback {
 public:
  SaveDownloadPath(CefRefPtr<CefBrowser> browser, CefRefPtr<CefBeforeDownloadCallback> download)
      : browser_(browser), download_(download) {}

  void OnFileDialogDismissed(const std::vector<CefString>& paths) override {
    auto download = std::move(download_);
    if (download && browser_->IsValid() && paths.size() == 1 && std::filesystem::path(paths.front().ToWString()).is_absolute())
      download->Continue(paths.front(), false);
    // Releasing an uncontinued callback cancels the download.
  }

 private:
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefBeforeDownloadCallback> download_;
  IMPLEMENT_REFCOUNTING(SaveDownloadPath);
};
}  // namespace

DownloadManager::DownloadManager(std::weak_ptr<State> state, std::filesystem::path directory)
    : state_(std::move(state)), directory_(std::move(directory)) {
  if (const auto owner=state_.lock()) session_=owner->session;
}
std::shared_ptr<State> DownloadManager::Owner() const {
  if (const auto state=state_.lock()) return state;
  if (const auto session=session_.lock()) for (const auto& window : session->Windows())
    if (!window->private_window && window->workspace && window->window) return window;
  return nullptr;
}

std::filesystem::path DownloadManager::DefaultDirectory() {
  PWSTR raw = nullptr;
  std::filesystem::path result;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DEFAULT, nullptr, &raw))) result = raw;
  CoTaskMemFree(raw);
  return result;
}

namespace {
// Test runs only: the visible top-level windows of this process, to see whether
// Chromium's own "download started" animation (a popup widget flying towards
// its hidden toolbar) appears. Sol's engine turns it off (red_20).
std::vector<HWND> ProcessTopWindows() {
  std::vector<HWND> windows;
  EnumWindows([](HWND window, LPARAM data) -> BOOL {
    DWORD process = 0; GetWindowThreadProcessId(window, &process);
    if (process == GetCurrentProcessId() && IsWindowVisible(window)) reinterpret_cast<std::vector<HWND>*>(data)->push_back(window);
    return TRUE;
  }, reinterpret_cast<LPARAM>(&windows));
  return windows;
}
void WatchNewWindows(std::weak_ptr<State> weak, std::vector<HWND> before, CefRefPtr<CefListValue> seen, int remaining) {
  for (const HWND window : ProcessTopWindows()) {
    if (std::find(before.begin(), before.end(), window) != before.end()) continue;
    before.push_back(window);
    wchar_t name[64] = {}; GetClassNameW(window, name, 64);
    RECT rect{}; GetWindowRect(window, &rect);
    const auto ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
    auto row = CefDictionaryValue::Create();
    row->SetString("class", CefString(name));
    row->SetInt("width", rect.right - rect.left); row->SetInt("height", rect.bottom - rect.top);
    row->SetBool("transparent", (ex & WS_EX_TRANSPARENT) != 0); row->SetBool("layered", (ex & WS_EX_LAYERED) != 0);
    row->SetBool("noactivate", (ex & WS_EX_NOACTIVATE) != 0); row->SetBool("titled", GetWindowTextLengthW(window) > 0);
    seen->SetDictionary(seen->GetSize(), row);
  }
  if (remaining > 0) {
    CefPostDelayedTask(TID_UI, base::BindOnce(&WatchNewWindows, weak, std::move(before), seen, remaining - 1), 50);
    return;
  }
  if (const auto state = weak.lock()) {
    auto details = CefDictionaryValue::Create(); details->SetList("windows", seen);
    state->Record("download_new_windows", details);
  }
}
}  // namespace

bool DownloadManager::OnBeforeDownload(CefRefPtr<CefBrowser> browser, CefRefPtr<CefBrowser> dialog_browser,
                                       CefRefPtr<CefDownloadItem> item, const CefString& suggested_name,
                                       CefRefPtr<CefBeforeDownloadCallback> callback) {
  auto directory = directory_;
  bool ask = false;
  if (const auto state = Owner(); state && !state->probe && state->session && state->session->preferences) {
    const auto& prefs = state->session->preferences->Get();
    if (!prefs.download_directory.empty()) directory = prefs.download_directory;
    ask = prefs.ask_download;
  }
  std::error_code error;
  if (directory.empty() || (!std::filesystem::is_directory(directory, error) &&
                             !std::filesystem::create_directories(directory, error))) {
    // Returning true without continuing cancels; never fall back to Chrome's own UI.
    if (auto state = Owner(); state && state->workspace) state->workspace->Notify("The download could not start: the Downloads folder is unavailable.");
    return true;
  }
  const auto name = SanitizeDownloadName(suggested_name.ToWString());
  const auto path = UniqueDownloadPath(directory, name, [](const std::filesystem::path& p) {
    std::error_code ignored; return std::filesystem::exists(p, ignored);
  });
  auto& entry = entries_[item->GetId()];
  if (!entry.id) order_.push_back(item->GetId());
  entry.id = item->GetId();
  entry.browser_id = browser ? browser->GetIdentifier() : 0;
  entry.name = CefString(path.filename().wstring()).ToString();
  entry.path = path;
  entry.origin = Origin(item->GetURL().ToString());
  // The address the person started from (stable for Retry; the final one is often a signed, expiring link).
  entry.url = item->GetOriginalUrl().ToString();
  if (entry.url.empty()) entry.url = item->GetURL().ToString();
  entry.total = item->GetTotalBytes();
  ++started_;
  if (ask && dialog_browser && dialog_browser->IsValid()) {
    // Chromium dismisses a picker attached to a hidden page. The window's
    // shell stays visible when a middle-click opens a background tab.
    const auto extension = path.extension().wstring();
    std::vector<CefString> filters;
    if (!extension.empty()) filters.emplace_back(extension);
    dialog_browser->GetHost()->RunFileDialog(FILE_DIALOG_SAVE, {}, path.wstring(), filters,
                                            new SaveDownloadPath(browser, callback));
  } else {
    callback->Continue(path.wstring(), ask);
  }
  if (auto state = Owner()) {
    auto details = CefDictionaryValue::Create(); details->SetInt("id", static_cast<int>(entry.id));
    if (state->probe) details->SetString("file", entry.name);
    state->Record("download_started", details);
    if (state->downloads_probe && started_ == 1)
      WatchNewWindows(state, ProcessTopWindows(), CefListValue::Create(), 30);
  }
  SchedulePublish();
  return true;
}

bool DownloadManager::OnUpdated(CefRefPtr<CefDownloadItem> item, CefRefPtr<CefDownloadItemCallback> callback) {
  const auto found = entries_.find(item->GetId());
  // Updates can precede OnBeforeDownload; only accepted downloads are shown.
  if (found == entries_.end()) return false;
  auto& entry = found->second;
  entry.received = item->GetReceivedBytes();
  entry.total = item->GetTotalBytes();
  entry.speed = item->GetCurrentSpeed();
  const std::string previous = entry.state;
  entry.state = item->IsComplete() ? "complete" : item->IsCanceled() ? "canceled" : item->IsInterrupted() ? "interrupted" :
      item->IsPaused() ? "paused" : "in_progress";
  entry.control = entry.state == "in_progress" || entry.state == "paused" ? callback : nullptr;
  if (const auto full = item->GetFullPath().ToWString(); !full.empty()) {
    entry.path = full; entry.name = CefString(entry.path.filename().wstring()).ToString();
  }
  if (entry.state != previous) if (auto state = Owner()) {
    auto details = CefDictionaryValue::Create(); details->SetInt("id", static_cast<int>(entry.id));
    details->SetString("state", entry.state); details->SetDouble("received", static_cast<double>(entry.received));
    if (entry.state == "interrupted") details->SetInt("reason", item->GetInterruptReason());
    state->Record("download_state", details);
  }
  const bool finished = entry.state == "complete" || entry.state == "canceled" || entry.state == "interrupted";
  if (finished && entry.state != previous) Persist(entry);
  SchedulePublish();
  return entry.state == "complete" && previous != entry.state;
}

void DownloadManager::BrowserClosed(int browser_id) {
  bool changed = false;
  for (auto& [id, entry] : entries_) {
    if (entry.browser_id != browser_id || (entry.state != "in_progress" && entry.state != "paused" && !entry.state.empty())) continue;
    entry.state = "interrupted"; entry.control = nullptr; entry.speed = 0; changed = true;
    Persist(entry);
    if (auto state = Owner()) {
      auto details = CefDictionaryValue::Create(); details->SetInt("id", static_cast<int>(entry.id));
      details->SetString("state", entry.state); details->SetBool("browserClosed", true);
      state->Record("download_state", details);
    }
  }
  if (changed) SchedulePublish();
}

CefRefPtr<CefListValue> DownloadManager::List() const {
  auto list = CefListValue::Create();
  size_t index = 0;
  for (auto it = order_.rbegin(); it != order_.rend() && index < 30; ++it) {
    const auto found = entries_.find(*it);
    if (found == entries_.end()) continue;
    const auto& entry = found->second;
    auto row = CefDictionaryValue::Create();
    row->SetInt("id", static_cast<int>(entry.id));
    row->SetString("name", entry.name); row->SetString("origin", entry.origin); row->SetString("state", entry.state);
    // Doubles: byte counts exceed 32-bit ints.
    row->SetDouble("received", static_cast<double>(std::max<int64_t>(0, entry.received)));
    row->SetDouble("total", static_cast<double>(std::max<int64_t>(-1, entry.total)));
    row->SetDouble("speed", static_cast<double>(std::max<int64_t>(0, entry.speed)));
    list->SetDictionary(index++, row);
  }
  return list;
}

int DownloadManager::Control(uint32_t id, const std::string& action, std::string& error, void* window) {
  const auto found = entries_.find(id);
  if (found == entries_.end()) { error = "Unknown download"; return 404; }
  auto& entry = found->second;
  const bool active = entry.state == "in_progress" || entry.state == "paused";
  if (action == "cancel" || action == "pause" || action == "resume") {
    if (!active || !entry.control) { error = "Download is not active"; return 409; }
    if (action == "cancel") entry.control->Cancel();
    else if (action == "pause") entry.control->Pause();
    else entry.control->Resume();
    return 0;
  }
  if (action == "drag") {
    if (entry.state != "complete") { error = "The file is not available"; return 409; }
    return DragFile(entry.path, window, error);
  }
  if (action == "open" || action == "show" || action == "copy" || action == "recycle") {
    if (entry.state != "complete") { error = "The file is not available"; return 409; }
    if (const int code = FileAction(entry.path, action, error)) return code;
    if (action == "recycle") { Forget(entry); entries_.erase(found); std::erase(order_, id); SchedulePublish(); }
    return 0;
  }
  if (action == "remove") {
    if (active) { error = "Cancel the download first"; return 409; }
    Forget(entry); entries_.erase(found); std::erase(order_, id); SchedulePublish();
    return 0;
  }
  error = "Unknown download action"; return 400;
}

int DownloadManager::FileAction(const std::filesystem::path& path, const std::string& action, std::string& error) {
  std::error_code ignored;
  if (!std::filesystem::is_regular_file(path, ignored)) { error = "The file is not available"; return 409; }
  if (action == "open" || action == "show") {
    // A person's explicit click. Windows applies its own Mark-of-the-Web checks
    // (SmartScreen) when opening files downloaded from the internet.
    const auto result = action == "open"
        ? ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, path.parent_path().c_str(), SW_SHOWNORMAL)
        : ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + path.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) { error = "Windows could not open the file"; return 500; }
    return 0;
  }
  const std::wstring wide = path.wstring();
  if (action == "copy") {
    // The file itself, as Ctrl+C in File Explorer: CF_HDROP with a double-NUL list.
    const size_t bytes = sizeof(DROPFILES) + (wide.size() + 2) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (!memory) { error = "Could not copy the file"; return 500; }
    auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
    drop->pFiles = sizeof(DROPFILES); drop->fWide = TRUE;
    std::copy(wide.begin(), wide.end(), reinterpret_cast<wchar_t*>(reinterpret_cast<char*>(drop) + sizeof(DROPFILES)));
    GlobalUnlock(memory);
    if (!OpenClipboard(nullptr)) { GlobalFree(memory); error = "The clipboard is busy"; return 409; }
    EmptyClipboard();
    if (!SetClipboardData(CF_HDROP, memory)) { GlobalFree(memory); CloseClipboard(); error = "Could not copy the file"; return 500; }
    CloseClipboard();
    return 0;
  }
  if (action == "recycle") {
    // Reversible: the Recycle Bin, never a permanent delete.
    std::wstring from = wide; from.push_back(L'\0');
    SHFILEOPSTRUCTW operation{}; operation.wFunc = FO_DELETE; operation.pFrom = from.c_str();
    operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    if (SHFileOperationW(&operation) != 0 || operation.fAnyOperationsAborted) { error = "Could not move the file to the Recycle Bin"; return 500; }
    return 0;
  }
  error = "Unknown file action"; return 400;
}
int DownloadManager::DragFile(const std::filesystem::path& path, void* window, std::string& error) {
  std::error_code ignored;
  if (!std::filesystem::is_regular_file(path, ignored)) { error = "The file is not available"; return 409; }
  // The press that began the drag in the UI must still be held; a released
  // button would drop the file wherever the pointer is.
  const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
  if (!(GetAsyncKeyState(button) & 0x8000)) { error = "The drag already ended"; return 409; }
  Microsoft::WRL::ComPtr<IShellItem> item;
  Microsoft::WRL::ComPtr<IDataObject> data;
  if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
      FAILED(item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)))) { error = "Could not drag the file"; return 500; }
  // Windows' own drag (its drag image, Explorer's copy/link rules, drops into
  // other apps and web pages). Returns after the drop or Escape.
  DWORD effect = DROPEFFECT_NONE;
  const HRESULT result = SHDoDragDrop(static_cast<HWND>(window), data.Get(), nullptr, DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
  if (FAILED(result)) { error = "Could not drag the file"; return 500; }
  return 0;
}

std::optional<DownloadManager::FileRef> DownloadManager::FileFor(uint32_t id) const {
  const auto found = entries_.find(id);
  if (found == entries_.end() || found->second.path.empty()) return std::nullopt;
  return FileRef{found->second.path, found->second.state == "complete"};
}

void DownloadManager::ForgetRecord(int64_t record_id) {
  for (auto it = entries_.begin(); it != entries_.end(); ++it) {
    if (it->second.record_id != record_id) continue;
    std::erase(order_, it->first); entries_.erase(it); SchedulePublish(); return;
  }
}
CefRefPtr<CefListValue> DownloadManager::ActiveList() const {
  auto list = CefListValue::Create();
  for (auto it = order_.rbegin(); it != order_.rend(); ++it) {
    const auto found = entries_.find(*it);
    if (found == entries_.end() || (found->second.state != "in_progress" && found->second.state != "paused")) continue;
    const auto& entry = found->second;
    auto row = CefDictionaryValue::Create();
    row->SetInt("id", static_cast<int>(entry.id)); row->SetString("name", entry.name); row->SetString("origin", entry.origin);
    row->SetString("state", entry.state);
    row->SetDouble("received", static_cast<double>(std::max<int64_t>(0, entry.received)));
    row->SetDouble("total", static_cast<double>(std::max<int64_t>(-1, entry.total)));
    row->SetDouble("speed", static_cast<double>(std::max<int64_t>(0, entry.speed)));
    list->SetDictionary(list->GetSize(), row);
  }
  return list;
}
bool DownloadManager::HasActiveForBrowser(int browser_id) const {
  return std::any_of(entries_.begin(), entries_.end(), [&](const auto& item) {
    const auto& entry = item.second;
    return entry.browser_id == browser_id && (entry.state == "in_progress" || entry.state == "paused");
  });
}
void DownloadManager::ClearFinished(bool saved) {
  std::erase_if(order_, [&](uint32_t id) {
    const auto found = entries_.find(id);
    const bool done = found == entries_.end() || (found->second.state != "in_progress" && found->second.state != "paused");
    if (done && found != entries_.end()) entries_.erase(found);
    return done;
  });
  if (!saved) { SchedulePublish(); return; }
  if (history_) history_->ClearDownloads();
  SchedulePublish();
}

void DownloadManager::AddFinishedFile(const std::filesystem::path& path, const std::string& url) {
  std::error_code error;
  const auto size = std::filesystem::file_size(path, error);
  const uint32_t id = next_local_id_++;
  auto& entry = entries_[id];
  entry.id = id; entry.path = path; entry.name = CefString(path.filename().wstring()).ToString();
  entry.origin = Origin(url); entry.state = "complete";
  entry.received = entry.total = error ? 0 : static_cast<int64_t>(size);
  order_.push_back(id);
  ++started_;  // The toolbar's Downloads button appears (and pulses) as for a download.
  Persist(entry);
  SchedulePublish();
  if (auto state = Owner()) {
    auto details = CefDictionaryValue::Create(); details->SetInt("id", static_cast<int>(id));
    if (state->probe) details->SetString("file", entry.name);
    state->Record("download_added", details);
  }
}
void DownloadManager::Persist(Entry& entry) {
  if (!history_) return;  // Only persistent profiles bind a history service.
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  DownloadRecord record{entry.record_id, entry.name, entry.origin, entry.state, entry.path, entry.received, entry.total, now, entry.url};
  history_->SaveDownload(record, [weak = weak_from_this(), id = entry.id](int64_t stored) {
    auto self = weak.lock(); if (!self || !stored) return;
    if (const auto found = self->entries_.find(id); found != self->entries_.end()) found->second.record_id = stored;
  });
}
void DownloadManager::Forget(const Entry& entry) {
  if (!entry.record_id) return;
  if (history_) history_->DeleteDownload(entry.record_id);
}

void DownloadManager::SchedulePublish() {
  if (publish_pending_) return;
  publish_pending_ = true;
  // Progress callbacks are frequent; four snapshots per second keep the UI live.
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<DownloadManager> weak) {
    auto self = weak.lock();
    if (!self) return;
    self->publish_pending_ = false;
    if (auto state = self->Owner(); state && state->workspace) {
      if (state->session) {
        for (const auto& window : state->session->Windows())
          if (window->workspace && window->downloads.get()==self.get()) window->workspace->Refresh();
      } else state->workspace->Refresh();
    }
  }, weak_from_this()), 250);
}
}  // namespace red
