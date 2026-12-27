#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/browser_client.h"
#include "include/cef_command_handler.h"
#include "include/cef_dialog_handler.h"
#include "include/cef_download_handler.h"
#include "include/cef_drag_handler.h"
#include "include/cef_jsdialog_handler.h"
#include "include/cef_keyboard_handler.h"
#include "include/cef_permission_handler.h"
#include "include/cef_resource_request_handler.h"
#include "include/wrapper/cef_message_router.h"
#include "navigation/shortcuts.h"
#include "workspace/controller.h"

namespace red::main_detail {

class Client final : public CefClient, public CefLifeSpanHandler,
    public CefLoadHandler, public CefDisplayHandler, public CefRequestHandler,
    public CefFocusHandler, public CefJSDialogHandler, public CefKeyboardHandler,
    public CefCommandHandler, public CefDragHandler, public CefResourceRequestHandler, public CefContextMenuHandler, public CefDownloadHandler, public CefPermissionHandler, public CefDialogHandler,
    public CefMessageRouterBrowserSide::Handler {
 public:
  // |foreign|: a workspace browser that Chrome created itself (extension
  // tabs.create, onboarding/options pages) rather than one our host created.
  // |internal_page|: our history/downloads page tab (trusted UI profile, page IPC only).
  Client(std::shared_ptr<State> state, bool shell, std::string node_id = "", bool popup = false,
         std::pair<int, int> reservation = {-1, -1}, bool foreign = false, bool internal_page = false);
  ~Client() override;
  void SetPopupHost(HWND host);
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override;
  CefRefPtr<CefLoadHandler> GetLoadHandler() override;
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override;
  CefRefPtr<CefRequestHandler> GetRequestHandler() override;
  CefRefPtr<CefFocusHandler> GetFocusHandler() override;
  CefRefPtr<CefCommandHandler> GetCommandHandler() override;
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override;
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override;
  CefRefPtr<CefDragHandler> GetDragHandler() override;
  // The shell accepts local files dropped on the sidebar; remember their paths
  // from the OS drag so the drop command opens exactly those (up to 10).
  bool OnDragEnter(CefRefPtr<CefBrowser>, CefRefPtr<CefDragData> data, DragOperationsMask) override;
  // Only for navigations to external protocols (mailto:, tg:, ...).
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
      CefRefPtr<CefRequest> request, bool is_navigation, bool, const CefString&, bool&) override;
  // Hand the link to Chrome's external protocol handler: it blocks denied
  // schemes (shell:, vbscript:, ...), applies its gesture rules and asks
  // "Open <app>?" with a per-site "always allow", like Chrome.
  void OnProtocolExecution(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request, bool& allow) override;
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override;
  // Only for the capture experiment: Windows' file dialogs stay as they are for websites and for Sol.
  CefRefPtr<CefDialogHandler> GetDialogHandler() override;
#if RED_CEF_INSTALL_PROMPT
  bool OnExtensionInstallPrompt(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> prompt,
                                CefRefPtr<CefCallback> callback) override;
#endif
  bool OnFileDialog(CefRefPtr<CefBrowser>, FileDialogMode mode, const CefString& title, const CefString& default_file_path,
                    const std::vector<CefString>&, const std::vector<CefString>&, const std::vector<CefString>&,
                    CefRefPtr<CefFileDialogCallback> callback) override;
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override;
  // Websites in the workspace download through our manager; the trusted shell never downloads.
  bool CanDownload(CefRefPtr<CefBrowser>, const CefString&, const CefString&) override;
  bool OnBeforeDownload(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item, const CefString& suggested_name,
                        CefRefPtr<CefBeforeDownloadCallback> callback) override;
  void OnDownloadUpdated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
                         CefRefPtr<CefDownloadItemCallback> callback) override;
  // Red's own UI (the shell) gets no browser page menu; website pages get Chrome's, drawn as Red's.
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override;
  void OnBeforeContextMenu(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>,
      CefRefPtr<CefContextMenuParams> params, CefRefPtr<CefMenuModel> model) override;
  // Website pages: Chrome's menu, drawn as Red's own (windows/page_menu.cpp); the choice goes back to Chrome.
  bool RunContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefContextMenuParams>, CefRefPtr<CefMenuModel> model,
      CefRefPtr<CefRunContextMenuCallback> callback) override;
  bool OnContextMenuCommand(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>,
      CefRefPtr<CefContextMenuParams> params, int command, EventFlags) override;
  void OnBeforeDevToolsPopup(CefRefPtr<CefBrowser> browser, CefWindowInfo& info,
      CefRefPtr<CefClient>& client, CefBrowserSettings&, CefRefPtr<CefDictionaryValue>& extra,
      bool* use_default_window) override;
  // Frameless workspace window: only the trusted shell's main frame may define
  // where the window can be dragged. Websites never move the window.
  void OnDraggableRegionsChanged(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      const std::vector<CefDraggableRegion>& regions) override;
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event, CefEventHandle,
                    bool*) override;
  // The page had the key and left it alone (no preventDefault): Sol's shortcut runs now. A chord that
  // was moved to another key (Suppressed) is swallowed here, after the page, so Chrome's own
  // command on it (Ctrl+D: bookmark) does not run either.
  bool OnKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event, CefEventHandle) override;
  // Chrome's zoom keys (Ctrl+=/-/0), after the page left them alone as in Chrome.
  // Sol zooms here, before Chrome's own accelerator, and shows the level (added
  // while engine 158 skipped OnChromeCommand, cef-patches.md #18; kept so keys
  // never depend on Chrome's command path). Sol's own UI never zooms: it shares the sol://ui origin and
  // Chrome keeps zoom per origin, so zooming History scaled the whole browser.
  bool ZoomKey(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event);
  std::optional<red::Shortcut> SolShortcut(const CefKeyEvent& event) const;
  // What a key stands for: a Suppressed chord counts as the action it used to have, so Chrome's
  // reserved Ctrl+T stays blocked before the page after New tab moved elsewhere.
  static red::Shortcut ShortcutKind(const CefKeyEvent& event, red::Shortcut action);
  bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser> browser, const CefString&, bool is_reload,
      CefRefPtr<CefJSDialogCallback> callback) override;
  bool OnChromeCommand(CefRefPtr<CefBrowser> browser, int command, cef_window_open_disposition_t disposition) override;
  void OnGotFocus(CefRefPtr<CefBrowser> browser) override;

  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  // A website tab (not the shell, a popup, an extension-made or internal page)
  // can move live to another window.
  bool MovablePage() const;
  // After a live move every callback of this page serves its new window.
  void Retarget(std::shared_ptr<State> state, std::string node_id);
  bool DoClose(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;
  // Ctrl+Alt+click on a website link (Settings > Links): Little Sol instead of a background tab.
  bool OpenInLittleSol(const std::string& url, cef_window_open_disposition_t disposition, bool gesture);
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup_id,
      const CefString& target_url, const CefString& frame_name, cef_window_open_disposition_t disposition, bool gesture,
      const CefPopupFeatures& features, CefWindowInfo& window_info, CefRefPtr<CefClient>& client,
      CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override;
  void OnBeforePopupAborted(CefRefPtr<CefBrowser> browser, int id) override;
  bool OnOpenURLFromTab(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString& url,
                       cef_window_open_disposition_t disposition, bool gesture) override;
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request, bool gesture, bool redirect) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status,
      int error_code, const CefString&) override;
  bool OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      int64_t query_id, const CefString& request, bool persistent,
      CefRefPtr<CefMessageRouterBrowserSide::Callback> callback) override;
  void OnQueryCanceled(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int64_t query_id) override;
  // Prompts stay Chrome's; see DecideMediaAccess for camera/microphone.
  bool OnShowPermissionPrompt(CefRefPtr<CefBrowser> browser, uint64_t prompt_id, const CefString& origin,
                              uint32_t permissions, CefRefPtr<CefPermissionPromptCallback>) override;
  bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>, const CefString& origin,
                                      uint32_t permissions, CefRefPtr<CefMediaAccessCallback> callback) override;
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
  // Chromium's own audible state (tab speaker icon): media elements, Web
  // Audio and calls. Red engine patch 04; replaces the renderer heuristic.
  void OnAudibleStateChange(CefRefPtr<CefBrowser> browser, bool audible) override;
  // The page's Media Session (engine patch 09): previous/next and artwork for the sidebar player.
  void OnMediaSessionChanged(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> info) override;
#ifdef RED_CEF_PAGE_COLORS
  // A Boost's dark mode and tint (engine patch red_23).
  bool GetPageColors(CefRefPtr<CefBrowser> browser, const CefString& url, CefRefPtr<CefDictionaryValue> colors) override;
#endif
#endif
  void OnMediaAccessChange(CefRefPtr<CefBrowser> browser, bool video, bool audio) override;
  void OnFullscreenModeChange(CefRefPtr<CefBrowser> browser, bool fullscreen) override;
  void OnStatusMessage(CefRefPtr<CefBrowser> browser, const CefString& value) override;
  void OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, TransitionType) override;
  void OnAddressChange(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString& url) override;
  // Sol's layout owns the geometry of its tabs and UI: window.resizeTo/moveTo and, with the
  // engine's ChromeBrowserView::SetBounds patch, an extension's windows.update (Bitwarden's
  // pop-out) ask here first. A website popup in its own window keeps Chrome's handling.
  // docs/cef-patches.md, "Extensions move Sol's page windows".
  bool OnContentsBoundsChange(CefRefPtr<CefBrowser> browser, const CefRect& bounds) override;
  void OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString& title) override;
  void OnFaviconURLChange(CefRefPtr<CefBrowser> browser, const std::vector<CefString>& icon_urls) override;
  void OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool loading, bool, bool) override;
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      CefProcessId source, CefRefPtr<CefProcessMessage> message) override;
  // A supported service opened in an ordinary tab because Protected content is
  // not installed: offer it once per session (docs/codecs.md#protected-content-install).
  void OfferProtectedMedia(CefRefPtr<CefBrowser> browser, const std::string& url);
  void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int status) override;
  void OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode code,
                   const CefString&, const CefString&) override;
  bool OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t severity,
      const CefString& message, const CefString&, int) override;
 private:
  // A page's windows let the Sol window's resize border through. With the
  // Library open the page is shifted right at its sidebar-layout width and
  // reaches under the window's right edge, so its content window took the
  // mouse where the frame resizes (user report 2026-12-01: no resize at the
  // right edge with the Library open). The Sol window decides what is border.
  static bool PassesResizeBorder(HWND window, LPARAM lparam);
  static LRESULT CALLBACK PageEdgeMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR);
  // Chrome creates and replaces the page's inner windows itself (the content
  // window); each layout change covers the current ones.
  static void WatchPageEdges(HWND page, UINT_PTR id);
  static void OnPagePointerDown(HWND window, int id);
  static LRESULT CALLBACK PageWindowMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                             UINT_PTR id, DWORD_PTR);
  struct Queries {
    std::map<int64_t, CefRefPtr<CefMessageRouterBrowserSide::Callback>> pending;
    std::optional<int64_t> subscription;
  };
  void OnForeignCreated(CefRefPtr<CefBrowser> browser);
  // GetMainFrame() is null once a browser is closing.
  static std::string MainUrl(CefRefPtr<CefBrowser> browser);
  // Decides once per foreign browser, then closes it. |final| turns a still
  // blank page into a visible rejection instead of waiting forever.
  void ResolveForeign(CefRefPtr<CefBrowser> browser, const std::string& url, bool settled = false);
  red::WorkspaceController::Reply AsyncReply(int64_t id);
  std::shared_ptr<Queries> queries_ = std::make_shared<Queries>();
  std::string node_id_;
  std::shared_ptr<State> state_;
  bool shell_;
  bool popup_;
  bool foreign_;
  bool internal_page_ = false;
  bool foreign_resolved_ = false, foreign_profile_rejected_ = false;
  HWND foreign_root_ = nullptr;
  std::string title_, title_url_;  // Latest page title and the URL it belongs to.
  std::string visit_url_;  // URL of the last visit recorded for this tab.
  std::pair<int, int> reservation_;
  HWND popup_host_ = nullptr;  // A website popup's own window (windows/website_popup_host.h).
  std::string named_tab_url_;
  bool named_tab_foreground_ = false;
  bool popup_created_ = false;
  CefRefPtr<CefMessageRouterBrowserSide> router_;
  CefRefPtr<CefRegistration> lifecycle_capture_;
  std::map<std::string, CefRefPtr<CefRegistration>> library_captures_;
  CefRefPtr<CefRegistration> page_load_trace_;
  IMPLEMENT_REFCOUNTING(Client);
};
}  // namespace red::main_detail
