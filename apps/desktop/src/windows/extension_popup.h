#pragma once
#include <map>
#include <memory>
#include <string>
#include "app/state.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_window.h"
namespace red {
enum class ExtensionPopupSide { Left, Right };
// An extension's toolbar popup, Arc-style: a small owned frameless window
// (no caption buttons or icon) next to the site popover. It is an Alloy-style
// browser in the web profile: experiments showed that Chrome then resolves the
// popup's chrome.tabs.query({active, currentWindow}) to the visible workspace
// page, while a Chrome-style host resolves to the popup itself. The window
// follows the document's size within 320..800 × 25..600 DIP and
// closes when it loses activation, on Escape or on window.close().
// Opens an installed extension as a click on its toolbar button would: its action (with the
// visible page's per-tab grants), its popup aligned to |anchor| (screen DIP),
// or its options page. Nothing for an unknown id.
void RunExtension(const std::shared_ptr<State>& state, const std::string& id, const CefPoint& anchor,
                  ExtensionPopupSide side = ExtensionPopupSide::Right);
class ExtensionPopup : public std::enable_shared_from_this<ExtensionPopup> {
 public:
  explicit ExtensionPopup(std::weak_ptr<State> state) : state_(std::move(state)) {}
  // |anchor|: the top corner specified by |side|, in screen DIP coordinates.
  void Open(const std::string& id, const std::string& path, const CefPoint& anchor,
            ExtensionPopupSide side = ExtensionPopupSide::Right);
  // |which|: close only if that window is still the current popup.
  void Close(CefRefPtr<CefWindow> which = nullptr);
  bool is_open() const { return window_ != nullptr; }
  const std::string& id() const { return id_; }
  // Open now or closed within the last few seconds: a tab an extension creates
  // from its popup (tabs.create) belongs to this popup's window.
  bool recently_open() const;
  // Callbacks from the popup's browser and window.
  void Created(CefRefPtr<CefWindow> window);
  void Resize(const CefSize& size);
  void Destroyed(CefRefPtr<CefWindow> window);
  bool Owns(int browser_id) const { return browser_id_ == browser_id; }
  void SetBrowser(int browser_id) { browser_id_ = browser_id; }
  // A download the popup started (an export button). Closing the browser would cancel it
  // (CEF), so a popup closed meanwhile is only hidden until its downloads end.
  void DownloadStarted(int browser_id) { ++downloads_[browser_id]; }
  void DownloadEnded(int browser_id);
  // The popup's own window.close() while its downloads run.
  void HideForDownloads(int browser_id);
 private:
  void Place();
  std::weak_ptr<State> state_;
  CefRefPtr<CefWindow> window_;
  std::string id_;
  unsigned long long closed_at_ = 0;  // GetTickCount64.
  CefPoint anchor_;
  ExtensionPopupSide side_ = ExtensionPopupSide::Right;
  CefSize size_;
  int browser_id_ = -1;
  std::map<int,int> downloads_;  // Unfinished downloads by popup browser.
  std::map<int,CefRefPtr<CefWindow>> lingering_;  // Hidden popups waiting for their downloads.
};
}  // namespace red
