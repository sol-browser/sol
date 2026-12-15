#pragma once
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include "app/state.h"
#include "include/cef_download_handler.h"
#include "storage/history_store.h"

namespace red {
// Browser-owned downloads for workspace pages. Files go straight to one
// directory (the user's Downloads folder; probes may override it) under a
// sanitized, never-overwriting name. The trusted UI sees names, origins,
// progress and state by ID — never file system paths — and asks native code to
// cancel, pause, resume, open or reveal a download.
class DownloadManager : public std::enable_shared_from_this<DownloadManager> {
 public:
  DownloadManager(std::weak_ptr<State> state, std::filesystem::path directory);
  void SetHistory(std::shared_ptr<HistoryService> history) { history_ = std::move(history); }
  // Default directory: FOLDERID_Downloads. Empty if Windows cannot provide it.
  static std::filesystem::path DefaultDirectory();
  bool OnBeforeDownload(CefRefPtr<CefBrowser> browser, CefRefPtr<CefBrowser> dialog_browser,
                        CefRefPtr<CefDownloadItem> item, const CefString& suggested_name,
                        CefRefPtr<CefBeforeDownloadCallback> callback);
  // True on the first successful completion of a download accepted here.
  bool OnUpdated(CefRefPtr<CefDownloadItem> item, CefRefPtr<CefDownloadItemCallback> callback);
  // The page or popup that started downloads is gone. CEF stops reporting its downloads and
  // cancels them at their next update, so unfinished ones are shown as interrupted, not
  // "in progress" forever.
  void BrowserClosed(int browser_id);
  // This session's downloads, newest first, at most 30, for the workspace
  // snapshot (the popover). Earlier sessions live on the downloads page only.
  CefRefPtr<CefListValue> List() const;
  int started() const { return started_; }
  // action: cancel | pause | resume | open | show | copy | recycle | remove | drag (with |window|). Returns an HTTP-like
  // status (0 on success) and an error message for the trusted UI.
  int Control(uint32_t id, const std::string& action, std::string& error, void* window = nullptr);
  // Drops finished downloads from this session's list (the popover). With
  // |saved|, also clears the downloads page's saved list (files stay).
  void ClearFinished(bool saved);
  // open | show | copy | recycle on a finished file (a person's explicit action).
  static int FileAction(const std::filesystem::path& path, const std::string& action, std::string& error);
  // Drags a finished file out of Sol, as from File Explorer (copy or link, never
  // move: the download stays where it is). Starts only while the primary mouse
  // button is still down and returns once the drop ends (Windows runs its own
  // modal loop). |window| is the source browser's window.
  static int DragFile(const std::filesystem::path& path, void* window, std::string& error);
  // This session's download |id| for the trusted icon resource: its file (the
  // target while it is still downloading) and whether it finished.
  struct FileRef { std::filesystem::path path; bool finished = false; };
  std::optional<FileRef> FileFor(uint32_t id) const;
  // A saved download was removed elsewhere (downloads page): drop it from the list.
  void ForgetRecord(int64_t record_id);
  // In-progress and paused downloads of this session, for the downloads page.
  CefRefPtr<CefListValue> ActiveList() const;
  bool HasActiveForBrowser(int browser_id) const;
  // A file Sol wrote itself (a screenshot of |url|): listed and kept on the downloads page as a finished download,
  // with the same Open / Show in folder / Copy / Delete actions.
  void AddFinishedFile(const std::filesystem::path& path, const std::string& url);
 private:
  struct Entry {
    uint32_t id = 0;
    int browser_id = 0;
    std::string name, origin, state = "in_progress", url;
    std::filesystem::path path;
    int64_t received = 0, total = -1, speed = 0;
    CefRefPtr<CefDownloadItemCallback> control;
    int64_t record_id = 0;  // Row in history.sqlite3 once finished.
  };
  void Persist(Entry& entry);
  void Forget(const Entry& entry);
  void SchedulePublish();
  std::shared_ptr<State> Owner() const;
  std::weak_ptr<State> state_;
  std::weak_ptr<AppSession> session_;
  std::shared_ptr<HistoryService> history_;
  std::filesystem::path directory_;
  std::map<uint32_t, Entry> entries_;
  std::vector<uint32_t> order_;  // Oldest first.
  int started_ = 0;
  uint32_t next_local_id_ = 0x40000000u;  // Files Sol wrote: far above Chrome's download ids, still a positive int.
  bool publish_pending_ = false;
};
}  // namespace red
