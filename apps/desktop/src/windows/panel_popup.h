#pragma once
#include <string>
#include "app/state.h"
#include "include/cef_callback.h"
#include "include/views/cef_browser_view.h"
#include "include/wrapper/cef_message_router.h"
#include "translation/page_translator.h"
#include "windows/popup_presentation.h"
namespace red {
// Arc-style popover for the Archive (opens up from the sidebar's bottom bar)
// and Downloads (opens down from the top bar). Like the command bar it is an
// owned frameless Alloy window, because the shell cannot paint above native
// Chrome page windows. Its document only gets panel IPC: restore an archived
// tab, control downloads, resize and close itself.
class PanelPopup : public std::enable_shared_from_this<PanelPopup> {
 public:
  explicit PanelPopup(std::weak_ptr<State> state) : state_(std::move(state)) {}
  // |anchor| is the opening button in root client DIP coordinates.
  void Toggle(const std::string& kind, const CefRect& anchor, int automatic_offer = 0);
  void ShowPageTranslation();
  void ShowSelectionTranslation(CefRefPtr<CefBrowser> page, const CefString& text);
  // The page menu's QR code of |url| (the page or a picture), at the pointer.
  void ShowQrCode(const std::string& url);
  bool EditPinnedPage(const std::string& id);
  bool editing_pin() const { return open_ && kind_ == "editPinned"; }
  // Centered over the window with the page shaded and the window disabled.
  bool modal() const { return open_ && (kind_ == "editPinned" || kind_ == "moveToProfile" || kind_ == "installExtension" || kind_ == "deleteSpace" || kind_ == "deleteFolder" || kind_ == "protectedMedia"); }
  // Chrome's "Add extension?" prompt for a page of this window (engine patch
  // red_16, CefDialogHandler::OnExtensionInstallPrompt). Returns false when it
  // cannot be shown here, so Chrome shows its own dialog. Closing the modal, the
  // window or the page cancels; only the Add button continues.
  bool ConfirmExtensionInstall(int page, CefRefPtr<CefDictionaryValue> prompt, CefRefPtr<CefCallback> callback);
  void PageClosed(int page);
  // Confirms moving a loaded tab to a Space that uses another browsing profile.
  bool ConfirmProfileMove(const std::string& id, const std::string& space);
  // Library and sidebar: the window's modal asks before a Space is deleted.
  bool ConfirmSpaceDelete(const std::string& id);
  // A folder's glyph picker (docs/folder-icons.md), hanging from |anchor| (the folder's row,
  // root client DIP). Only this opening's folder can be changed from it.
  bool ChooseFolderIcon(const std::string& id, const CefRect& anchor);
  // The window's modal asks before a folder with contents is deleted: its tabs go to the
  // Archive. The counts shown are the ones confirmed (tree.removeFolder's confirmation).
  bool ConfirmFolderDelete(const std::string& id);
  // A supported service (|service| is its name) opened in an ordinary tab
  // because Protected content is not installed: the window's modal explains
  // the component, installs it on request and then reopens |url| protected.
  bool OfferProtectedMedia(const std::string& service, const std::string& url);
  bool PreviewIntegration(const std::string& node, const CefRect& anchor, HWND surface,
                          const std::string& pull = {});
  bool DismissIntegration();
  void Hide(bool restore_focus, bool animate = false);
  void Deactivated();
  void Shutdown();
  void Reposition(bool moving_card = false);
  void Publish(CefRefPtr<CefDictionaryValue> theme = nullptr);
  void Ready();
  void Created(CefRefPtr<CefBrowser> browser);
  void Closed(int id);
  void Destroyed();
  bool Query(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int64_t query, const CefString& request,
             bool persistent, CefRefPtr<CefMessageRouterBrowserSide::Callback> callback);
  void Cancel(int64_t query);
  void Attach(CefRefPtr<CefWindow> window) { window_ = window; presentation_.Attach(window, state_); Reposition(); }
  bool shutting_down() const { return shutdown_; }
  bool is_open() const { return open_ || presentation_.closing() || (hover_ && hover_->is_open()); }
  const std::string& kind() const { return kind_; }
  bool is_presented() const { return presented_; }
  CefRefPtr<CefWindow> parent() const;
  // The download menu closed; hide too if the person clicked outside.
  void MenuClosed();
  // "All Site Settings": switch the open site popover to its permissions view.
  void ShowSiteDetails();
  // A menu command runs before the menu reports closing; let it hide the popover.
  void MenuDone() { menu_open_ = false; }
  // A text field's context menu (UiContextMenu) holds the popover open the same way.
  void MenuOpened() { menu_open_ = true; }
  CefRefPtr<CefWindow> window() const { return window_; }
  // Probe-only fixed DOM driver: click the popover row containing |text|.
  void ProbeClick(const std::string& text, int attempts = 100);
  void ProbeClickSelector(const std::string& selector);
  CefRect ProbeAnchor() const { return anchor_; }
 private:
  void ProbeClickButton(const std::string& target, bool selector, int attempts);
  void RestoreModalOwner();
  std::string Response(CefRefPtr<CefDictionaryValue> theme = nullptr) const;
  bool PointerOverOpener() const;
  bool PointerOverIntegration() const;
  bool IntegrationOwnerVisible() const;
  void FinishOpenerPress(int request);
  void DismissInactive(int request);
  void SiteMenu(int x, int y, CefRefPtr<CefMessageRouterBrowserSide::Callback> callback);
  void DownloadMenu(int id, int x, int y, CefRefPtr<CefMessageRouterBrowserSide::Callback> callback);
  std::weak_ptr<State> state_;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefBrowser> browser_;
 public:
  CefRefPtr<CefBrowser> browser() const { return browser_; }  // Probes only.
  const PanelPopup* hover_panel() const { return hover_.get(); }  // Probes only.
 private:
  PanelPopup(std::weak_ptr<State> state, bool hover_only) : state_(std::move(state)), hover_only_(hover_only) {}
  // The passive hover widget and focusable editors cannot share one CEF window:
  // menu activation policy is fixed at creation.
  std::shared_ptr<PanelPopup> hover_;
  const bool hover_only_ = false;
  CefRefPtr<CefMessageRouterBrowserSide::Callback> observer_;
  int64_t observer_id_ = -1;
  std::string kind_ = "downloads";
  CefRefPtr<CefDictionaryValue> pinned_page_;
  HWND modal_owner_ = nullptr;
  bool saving_pin_ = false;
  CefRefPtr<CefDictionaryValue> profile_move_, space_delete_, protected_offer_, folder_icon_, folder_delete_;
  bool DescribeFolderDelete(const std::string& id);
  bool deleting_folder_ = false;
  std::string protected_url_;
  // Site popover: the built-in ad blocker on this page ({available, enabled, blocked}),
  // read from uBlock Origin after the popover opens (app/content_blocker_settings.h).
  void ReadSiteBlocker();
  CefRefPtr<CefDictionaryValue> site_blocker_;
  void CancelExtensionInstall();
  CefRefPtr<CefDictionaryValue> install_prompt_;  // Sanitized for the document.
  CefRefPtr<CefCallback> install_callback_;
  int install_page_ = 0;
  int install_delay_ms_ = 0;
  unsigned long long install_shown_at_ = 0;  // GetTickCount64 when presented.
  bool moving_tab_ = false, deleting_space_ = false;
  CefRect anchor_;
  float origin_x_ = .5f, integration_origin_y_ = 0.f;
  PopupPresentation presentation_;
  int height_ = 120, request_ = 0, site_details_ = 0;
  int translation_id_ = 0;
  int selection_document_ = 0, selection_browser_ = 0;
  SelectionTranslation selection_;
  std::string qr_url_;
  int qr_page_ = 0;  // The page in front when the code was opened.
  CefRect PointerAnchor(const std::shared_ptr<State>& state) const;
  unsigned long long opened_ms_ = 0;
  bool open_ = false, ready_ = false, shutdown_ = false, menu_open_ = false;
  // The new-space editor previews its theme on the window without saving; it
  // is dropped when the editor closes without creating the space.
  bool draft_theme_ = false;
  void DropDraftTheme();
  void ReadRecentDocuments(int opening, bool force);
  void WatchIntegration(int request);
  bool PreviewOpeningValid(const std::shared_ptr<State>& state) const;
  void SyncIntegrationPreview();
  void OpenCachedPreview(std::string token, bool compose, CefRefPtr<CefMessageRouterBrowserSide::Callback> cb);
  void OpenPreviewInPin(const std::string& url, std::string token, bool compose,
                        CefRefPtr<CefMessageRouterBrowserSide::Callback> cb, bool refresh_mail = false);
  HWND integration_surface_ = nullptr;
  CefRefPtr<CefDictionaryValue> integration_;
  std::string integration_source_;
  std::weak_ptr<BrowsingProfile> integration_profile_;
  bool integration_cached_ = false, integration_favorite_ = false;
  int integration_cache_revision_ = -1;
  std::shared_ptr<int> pending_integration_action_;
  unsigned long long integration_left_ = 0;
  bool prepared_ = false, presented_ = false;
};
}  // namespace red
