#pragma once
#include <windows.h>
#include <map>
#include <memory>
#include <string>
#include "app/state.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_window.h"
namespace red {
enum class ExtensionPopupSide { Left, Right };
// An extension's toolbar popup, Arc-style: a small owned frameless window
// (no caption buttons or icon) next to the site popover. It is an Alloy-style
// browser in the web profile: experiments showed that Chrome then resolves the
// popup's chrome.tabs.query({active, currentWindow}) to the visible workspace
// page, while a Chrome-style host resolves to the popup itself. With engine
// patch red_21 the browser is created with Chrome's popup view type, so the
// extension sees a popup (getViews({type: "popup"}), no tabs.getCurrent()) and
// takes the layout it has in Chrome (docs/workspace-extensions.md).
//
// The window follows the document's size within 320..800 × 25..600 DIP until the
// user drags its edges; from then on it keeps the user's size, remembered per
// extension, and a popup with a fixed-width layout is scaled to the window's
// width. A slim header moves the window and has a pin and a close button. It closes
// when it loses activation, on Escape or on window.close(), unless pinned ("Keep
// window open", also in the context menu): then it reloads when the visible tab changes.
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
  void Created(CefRefPtr<CefWindow> window, CefRefPtr<CefPanel> header, CefRefPtr<CefLabelButton> pin,
               CefRefPtr<CefLabelButton> close);
  // The header takes the popup page's background colour (reported by SampleBackground).
  void SetHeaderColor(cef_color_t color);
  void Resize(const CefSize& size);
  void Destroyed(CefRefPtr<CefWindow> window);
  bool Owns(int browser_id) const { return browser_id_ == browser_id; }
  void SetBrowser(CefRefPtr<CefBrowser> browser) { browser_id_ = browser->GetIdentifier(); browser_ = browser; }
  // The popup's main frame finished loading.
  void Loaded();
  // A download the popup started (an export button). Closing the browser would cancel it
  // (CEF), so a popup closed meanwhile is only hidden until its downloads end.
  void DownloadStarted(int browser_id) { ++downloads_[browser_id]; }
  void DownloadEnded(int browser_id);
  // The popup's own window.close() while its downloads run.
  void HideForDownloads(int browser_id);
  // The user resizes the window by its edges (Windows' size loop): sizing by the
  // document stops; at the end the size is kept for this extension.
  void UserSizeStarted();
  void UserSizeEnded();
  // The user moved the popup by its header: it stays where it was put.
  void UserMoved() { moved_ = true; }
  // Context menu: keep the window open (and movable) / forget the user's size.
  void ToggleKeepOpen();
  void ResetSize();
  bool keep_open() const { return keep_open_; }
  bool manual_size() const { return manual_; }
  // The workspace showed another page: a kept-open popup reloads, so it shows
  // the state of the tab it now belongs to (popups read it once, when they open).
  void VisibleTabChanged(int browser_id);
  // Whether a point (screen pixels) is on the header outside its buttons (moves the window).
  bool OnGrip(HWND root, POINT screen) const;
  // Probe only: the popup page reports how the extension sees itself (popup view,
  // tab, contexts) and its document size, as RED_EXT_POPUP_REPORT on the console.
  void ProbeReport();
  // Probe only: Windows' hit tests at the right edge, inside, and (kept open) on the
  // grip, asked of the page's window under the point and of the popup's own window.
  CefRefPtr<CefDictionaryValue> ProbeHitTests() const;
  // Probe only: what a drag of the edges does, without the mouse.
  void ProbeUserResize(const CefSize& size);
  CefRect ProbeBounds() const { return window_ ? window_->GetBounds() : CefRect(); }
  CefPoint ProbeAnchor() const { return anchor_; }
 private:
  void Place();
  void Show();
  // Scales a popup with a fixed-width layout to a window the user resized (CSS
  // zoom on the document, 0.6 to 2); a layout that follows the window stays at 1.
  void Fit();
  void WatchChildWindows();
  void ShowPinState();
  void SampleBackground();
  void LoadSizes();
  void SaveSizes() const;
  std::weak_ptr<State> state_;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefPanel> header_;
  CefRefPtr<CefLabelButton> pin_, close_;
  bool header_light_ = false;  // Dark glyphs on a light header.
  std::string id_, path_;
  unsigned long long closed_at_ = 0;  // GetTickCount64.
  CefPoint anchor_;
  ExtensionPopupSide side_ = ExtensionPopupSide::Right;
  CefSize size_;
  int browser_id_ = -1;
  CefRefPtr<CefBrowser> browser_;
  bool manual_ = false;     // The user's size; no sizing by the document.
  bool keep_open_ = false;  // Pinned: does not close on deactivation.
  bool moved_ = false;      // The user moved the popup by its header.
  int visible_tab_ = -1;    // The workspace page the popup was opened for.
  bool sizes_loaded_ = false;
  std::map<std::string, CefSize> sizes_;       // User sizes by extension id (persisted).
  std::map<std::string, CefSize> last_sizes_;  // Last document size by extension id (this run).
  std::map<int,int> downloads_;  // Unfinished downloads by popup browser.
  std::map<int,CefRefPtr<CefWindow>> lingering_;  // Hidden popups waiting for their downloads.
};
}  // namespace red
