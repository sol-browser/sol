#include "app/browser_client_impl.h"

#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <filesystem>

#include "app/browsing_profiles.h"
#include "app/session.h"
#include "app/state.h"
#include "downloads/download_manager.h"
#include "experiments/audible_probe.h"
#include "experiments/input_probe.h"
#include "experiments/video_frames_probe.h"
#include "experiments/boost_probe.h"
#include "easels/easel_live.h"
#include "experiments/easel_board_probe.h"
#include "experiments/easel_probe.h"
#include "experiments/watch_probe.h"
#include "experiments/reader_probe.h"
#include "reader/reader_mode.h"
#include "experiments/browsing_probe.h"
#include "experiments/capture_mute_probe.h"
#include "experiments/close_motion_probe.h"
#include "experiments/downloads_page_probe.h"
#include "experiments/extension_observation.h"
#include "experiments/extension_popup_probe.h"
#include "experiments/fullscreen_probe.h"
#include "experiments/google_integrations_probe.h"
#include "experiments/live_folders_probe.h"
#include "experiments/history_probe.h"
#include "experiments/integration_live_check.h"
#include "experiments/lifecycle_probe.h"
#include "experiments/link_headers_probe.h"
#include "experiments/little_window_probe.h"
#include "experiments/menu_probe.h"
#include "experiments/organization_probe.h"
#include "experiments/page_load_trace.h"
#include "experiments/permissions_probe.h"
#include "experiments/pin_probe.h"
#include "experiments/pip_probe.h"
#include "experiments/private_probe.h"
#include "experiments/protocols_probe.h"
#include "experiments/shell_capture.h"
#include "experiments/sidebar_peek_probe.h"
#include "experiments/sidebar_perf_probe.h"
#include "experiments/site_probe.h"
#include "experiments/spaces_probe.h"
#include "experiments/split_probe.h"
#include "experiments/tab_actions_probe.h"
#include "experiments/tab_probe.h"
#include "experiments/theme_probe.h"
#include "experiments/ua_brand_probe.h"
#include "experiments/web_audio_probe.h"
#include "experiments/tab_volume_probe.h"
#include "site/site_volume.h"
#include "extensions/install_notice.h"
#include "history/favicon_cache.h"
#include "history/history_service.h"
#include "history/title_target.h"
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/cef_id_mappers.h"
#include "include/cef_parser.h"
#include "include/cef_process_message.h"
#include "include/cef_task.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "integrations/integration_previews.h"
#include "integrations/protected_media_host.h"
#include "integrations/protected_media_installer.h"
#include "interface_strings.h"
#include "navigation/external_launch.h"
#include "navigation/file_url.h"
#include "navigation/page_zoom.h"
#include "site/site_settings.h"
#include "translation/page_translation_model.h"
#include "translation/page_translator.h"
#include "trust_policy.h"
#include "web_url.h"
#include "windows/auto_pip.h"
#include "windows/boosts.h"
#include "windows/boost_library.h"
#include "windows/boost_window.h"
#include "windows/browser_identity.h"
#include "windows/command_bar.h"
#include "windows/devtools.h"
#include "windows/devtools_dock.h"
#include "windows/embedded_content.h"
#include "windows/extension_popup.h"
#include "windows/focus.h"
#include "windows/main_window.h"
#include "windows/menu_popup.h"
#include "windows/page_menu.h"
#include "windows/page_zoom.h"
#include "windows/panel_popup.h"
#include "windows/passwords_window.h"
#include "windows/settings_window.h"
#include "windows/sidebar_peek.h"
#include "windows/ui_context_menu.h"
#include "windows/website_popup.h"
#include "windows/website_popup_host.h"
#include "windows/window_close.h"
#include "windows/workspace_layout.h"

namespace red::main_detail {
namespace {
namespace fs = std::filesystem;

// Website tabs' clients by browser ID (UI thread), for live tab transfer.
std::map<int, Client*>& PageClients() { static std::map<int, Client*> clients; return clients; }
}  // namespace

Client::Client(std::shared_ptr<State> state, bool shell, std::string node_id, bool popup,
         std::pair<int, int> reservation, bool foreign, bool internal_page)
      : node_id_(std::move(node_id)), state_(state), shell_(shell), popup_(popup), foreign_(foreign),
        internal_page_(internal_page), reservation_(reservation) {
    router_ = CefMessageRouterBrowserSide::Create(CefMessageRouterConfig());
    router_->AddHandler(this, false);
  }

Client::~Client() {
    router_->RemoveHandler(this);
    // Popup creation was aborted after Sol made its window.
    if (popup_host_ && !popup_created_) red::ReleaseWebsitePopupHost(popup_host_);
  }

void Client::SetPopupHost(HWND host) { popup_host_ = host; }

CefRefPtr<CefLifeSpanHandler> Client::GetLifeSpanHandler() { return this; }

CefRefPtr<CefLoadHandler> Client::GetLoadHandler() { return this; }

CefRefPtr<CefDisplayHandler> Client::GetDisplayHandler() { return this; }

CefRefPtr<CefRequestHandler> Client::GetRequestHandler() { return this; }

CefRefPtr<CefFocusHandler> Client::GetFocusHandler() { return this; }

CefRefPtr<CefCommandHandler> Client::GetCommandHandler() { return this; }

CefRefPtr<CefJSDialogHandler> Client::GetJSDialogHandler() { return this; }

CefRefPtr<CefKeyboardHandler> Client::GetKeyboardHandler() { return this; }

CefRefPtr<CefDragHandler> Client::GetDragHandler() { return this; }

bool Client::OnDragEnter(CefRefPtr<CefBrowser>, CefRefPtr<CefDragData> data, DragOperationsMask) {
    if (!shell_) return false;
    state_->shell_drop_files.clear();
    if (!data || !data->IsFile()) return false;
    // GetFileNames returns display names/base names in pinned CEF 154, not
    // paths. Only GetFilePaths can be validated and opened as local files.
    std::vector<CefString> paths; data->GetFilePaths(paths);
    for (const auto& path : paths) {
      const auto url = red::LocalFileUrl(fs::path(path.ToWString()));
      if (!url.empty() && state_->shell_drop_files.size() < 10) state_->shell_drop_files.push_back(url);
    }
    return false;
  }

CefRefPtr<CefResourceRequestHandler> Client::GetResourceRequestHandler(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>,
      CefRefPtr<CefRequest> request, bool is_navigation, bool, const CefString&, bool&) {
    if (shell_ || internal_page_ || foreign_ || !is_navigation || !state_->workspace) return nullptr;
    if (auto fixture=red::IntegrationFixtureResource(state_,request->GetURL().ToString()))return fixture;
    // Reader mode: Sol answers the tab's own reader page; it never reaches the network.
    if (!popup_ && red::IsReaderUrl(request->GetURL().ToString())) {
      auto reader = red::ReaderResource(browser, request->GetURL().ToString());
      if (state_->probe) CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, bool found) {
        if (const auto state = weak.lock()) { auto data = CefDictionaryValue::Create(); data->SetBool("found", found); state->Record("reader_resource", data); }
      }, std::weak_ptr<State>(state_), reader != nullptr));
      if (reader) return reader;
    }
    CefURLParts parts;
    if (!CefParseURL(request->GetURL(), parts) || !red::IsExternalProtocolScheme(CefString(&parts.scheme).ToString())) return nullptr;
    return this;
  }

void Client::OnProtocolExecution(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request, bool& allow) {
    CefURLParts parts; CefParseURL(request->GetURL(), parts);
    allow = red::IsExternalProtocolScheme(CefString(&parts.scheme).ToString());
    auto data = CefDictionaryValue::Create(); data->SetString("scheme", CefString(&parts.scheme).ToString().substr(0, 64));
    data->SetBool("allowed", allow); state_->Record("external_protocol", data);
  }

CefRefPtr<CefDownloadHandler> Client::GetDownloadHandler() { return this; }

CefRefPtr<CefDialogHandler> Client::GetDialogHandler() {
#if RED_CEF_INSTALL_PROMPT
    // Website tabs: "Add extension?" from the Web Store opens Sol's own modal.
    if (!shell_ && !internal_page_) return this;
#endif
    return state_->screenshot_ask_probe ? this : nullptr;
  }

#if RED_CEF_INSTALL_PROMPT
bool Client::OnExtensionInstallPrompt(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> prompt,
                                CefRefPtr<CefCallback> callback) {
    CEF_REQUIRE_UI_THREAD();
    // Chrome's own dialog where Sol has no window modal (Little Sol, popups).
    if (shell_ || internal_page_ || !state_->panel_popup || state_->little_window) return false;
    return state_->panel_popup->ConfirmExtensionInstall(browser->GetIdentifier(), prompt, callback);
  }
#endif

bool Client::OnFileDialog(CefRefPtr<CefBrowser>, FileDialogMode mode, const CefString& title, const CefString& default_file_path,
                    const std::vector<CefString>&, const std::vector<CefString>&, const std::vector<CefString>&,
                    CefRefPtr<CefFileDialogCallback> callback) {
    if (!state_->screenshot_ask_probe || mode != FILE_DIALOG_SAVE || state_->downloads_directory.empty()) return false;
    // Answers as a person would: the name Sol suggested, in the folder it offered.
    const std::filesystem::path suggested = default_file_path.ToWString();
    auto data = CefDictionaryValue::Create();
    data->SetString("title", title); data->SetString("name", suggested.filename().wstring());
    data->SetBool("in_download_folder", suggested.parent_path() == state_->downloads_directory);
    state_->Record("file_dialog", data);
    callback->Continue({(state_->downloads_directory / (L"chosen " + suggested.filename().wstring())).wstring()});
    return true;
  }

CefRefPtr<CefPermissionHandler> Client::GetPermissionHandler() { return this; }

bool Client::CanDownload(CefRefPtr<CefBrowser>, const CefString&, const CefString&) {
    return !shell_ && !internal_page_ && state_->downloads != nullptr;
  }

bool Client::OnBeforeDownload(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item, const CefString& suggested_name,
                        CefRefPtr<CefBeforeDownloadCallback> callback) {
    if (shell_) return false;
    const auto profile = red::ProfileForBrowser(state_,browser);
    const auto downloads = profile ? profile->downloads : state_->downloads;
    const auto shell = state_->browsers.find(state_->shell_id.load());
    const auto dialog_browser = !popup_ && state_->workspace && shell != state_->browsers.end() ? shell->second : nullptr;
    return downloads && downloads->OnBeforeDownload(browser, dialog_browser, item, suggested_name, callback);
  }

void Client::OnDownloadUpdated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
                         CefRefPtr<CefDownloadItemCallback> callback) {
    const auto profile = red::ProfileForBrowser(state_,browser);
    const auto downloads = profile ? profile->downloads : state_->downloads;
    if (!shell_ && downloads && downloads->OnUpdated(item, callback) && !popup_ && !foreign_ && !internal_page_ &&
        state_->workspace) {
      // Keep the browser alive until the final native callback has been handled.
      CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<red::WorkspaceController> weak, CefRefPtr<CefBrowser> page,
                                          std::string original_url) {
        if (const auto workspace = weak.lock()) workspace->OnDownloadCompleted(page, original_url);
      }, std::weak_ptr<red::WorkspaceController>(state_->workspace), browser, item->GetOriginalUrl().ToString()));
    }
  }

CefRefPtr<CefContextMenuHandler> Client::GetContextMenuHandler() { if (shell_) return new red::UiContextMenu(state_); return this; }

namespace {
// What Chrome's "Create QR code" item is about: the picture under the pointer, or the page.
std::string QrAddress(CefRefPtr<CefBrowser> browser, CefRefPtr<CefContextMenuParams> params) {
  auto url = (params->GetMediaType() == CM_MEDIATYPE_IMAGE ? params->GetSourceUrl() : params->GetPageUrl()).ToString();
  if (red::IsReaderUrl(url)) url = red::PageAddress(browser);
  return red::HasWebScheme(url) && url.size() <= 8192 ? url : "";
}
}  // namespace

void Client::OnBeforeContextMenu(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>,
      CefRefPtr<CefContextMenuParams> params, CefRefPtr<CefMenuModel> model) {
    if (shell_ || foreign_ || !state_->workspace) return;
    if (internal_page_) { model->Clear(); return; }  // Trusted UI: no inspector, no page menu.
    const auto locale = state_->session ? state_->session->interface_locale : "en";
    if (state_->probe) {
      auto d = CefDictionaryValue::Create(); d->SetInt("items", static_cast<int>(model->GetCount()));
      auto labels = CefListValue::Create();
      for (size_t i = 0; i < model->GetCount(); ++i) labels->SetString(i, std::to_string(model->GetCommandIdAt(i)) + "|" + model->GetLabelAt(i).ToString());
      d->SetList("labels", labels);
      state_->Record("page_context_menu", d);
    }
    // Chrome Runtime already supplies Inspect. Replace it with our exact
    // point-targeted command instead of showing two inspector entries.
    const int builtin = cef_id_for_command_id_name("IDC_CONTENT_CONTEXT_INSPECTELEMENT");
    const bool replaced = builtin >= 0 && model->Remove(builtin);
    if (state_->probe) {
      auto d = CefDictionaryValue::Create(); d->SetBool("replaced_builtin", replaced);
      state_->Record("devtools_context_menu", d);
    }
    // "Open link as <profile>": Chrome lists Red's other profiles, and the only
    // other one is the trusted UI (Shell) profile. Websites never load there.
    for (size_t i = model->GetCount(); i-- > 0;) if (red::OpensLinkInProfile(model->GetCommandIdAt(i))) model->RemoveAt(i);
    // Chrome's QR code hangs from its own toolbar, which Sol has not: the item opens Sol's popover (OnContextMenuCommand).
    if (const int qr = cef_id_for_command_id_name("IDC_CONTENT_CONTEXT_GENERATE_QR_CODE"); qr >= 0 && (popup_ || QrAddress(browser, params).empty()))
      model->Remove(qr);
    // Chrome's incognito item opens the link in a Red private window (OnContextMenuCommand).
    if (const int private_link = cef_id_for_command_id_name("IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD"); private_link >= 0) {
      if (state_->private_window) model->Remove(private_link);  // Already private: "new window" opens one.
      else model->SetLabel(private_link, red::InterfaceText(locale, red::InterfaceMessage::MenuPrivateLink));
    }
    if (!state_->private_window && !state_->little_window && red::HasWebScheme(params->GetLinkUrl().ToString())) {
      const int next_to = model->GetIndexOf(cef_id_for_command_id_name("IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW"));
      if (next_to >= 0) model->InsertItemAt(next_to + 1, red::kOpenLittleWindowMenu, red::InterfaceText(locale, red::InterfaceMessage::MenuLittleLink));
    }
    // On-device translation for the page itself (not a link, picture, selection or field), as Chrome offers it.
    constexpr int kNotPage = CM_TYPEFLAG_LINK | CM_TYPEFLAG_MEDIA | CM_TYPEFLAG_SELECTION | CM_TYPEFLAG_EDITABLE;
    if (!popup_ && (params->GetTypeFlags() & CM_TYPEFLAG_SELECTION) && !(params->GetTypeFlags() & CM_TYPEFLAG_EDITABLE) &&
        red::HasWebScheme(params->GetPageUrl().ToString())) {
      const auto selection = params->GetSelectionText();
      if (!selection.empty() && selection.length() <= red::kMaxTranslationSelection) {
        const auto label = red::InterfaceText(locale, red::InterfaceMessage::MenuTranslateSelection);
        const int copy = model->GetIndexOf(cef_id_for_command_id_name("IDC_CONTENT_CONTEXT_COPY"));
        if (copy >= 0) model->InsertItemAt(copy + 1, red::kTranslateSelectionMenu, label);
        else model->AddItem(red::kTranslateSelectionMenu, label);
      }
    }
    if (!(params->GetTypeFlags() & kNotPage) && red::HasWebScheme(params->GetPageUrl().ToString())) {
      const bool translated = red::PageTranslated(browser->GetIdentifier());
      const auto label = translated ? std::string(red::InterfaceText(locale, red::InterfaceMessage::MenuOriginal)) :
          red::InterfaceTextWithName(locale, red::InterfaceMessage::MenuTranslate,
              CefString(red::LanguageDisplayName(red::PageTranslationTarget(state_))).ToString());
      const int source = model->GetIndexOf(cef_id_for_command_id_name("IDC_VIEW_SOURCE"));
      const int command = translated ? red::kShowOriginalMenu : red::kTranslatePageMenu;
      if (source >= 0) model->InsertItemAt(source, command, label);
      else model->AddItem(command, label);
    }
    if (model->GetCount()) model->AddSeparator();
    model->AddItem(red::kInspectElementMenu, red::InterfaceText(locale, red::InterfaceMessage::MenuInspect));
    if (state_->probe) {
      auto labels = CefListValue::Create();
      for (size_t i = 0; i < model->GetCount(); ++i) labels->SetString(i, std::to_string(model->GetCommandIdAt(i)) + "|" + model->GetLabelAt(i).ToString());
      auto d = CefDictionaryValue::Create(); d->SetList("labels", labels);
      state_->Record("page_context_menu_final", d);
    }
  }

bool Client::RunContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefContextMenuParams>, CefRefPtr<CefMenuModel> model,
      CefRefPtr<CefRunContextMenuCallback> callback) {
    if (shell_ || foreign_ || internal_page_ || !state_->workspace) return false;
    return red::ShowPageMenu(state_, model, callback);
  }

bool Client::OnContextMenuCommand(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>,
      CefRefPtr<CefContextMenuParams> params, int command, EventFlags) {
    if (red::OpensLinkInProfile(command)) return true;  // Removed above; never run it either.
    if (command == red::kTranslateSelectionMenu) {
      if (shell_ || popup_ || foreign_ || internal_page_ || !state_->workspace ||
          !(params->GetTypeFlags() & CM_TYPEFLAG_SELECTION) || (params->GetTypeFlags() & CM_TYPEFLAG_EDITABLE) ||
          !red::HasWebScheme(params->GetPageUrl().ToString())) return true;
      const auto selection = params->GetSelectionText();
      if (selection.empty() || selection.length() > red::kMaxTranslationSelection) return true;
      const auto frame = browser->GetMainFrame();
      if (!frame) return true;
      CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page, CefRefPtr<CefFrame> frame,
                                          CefString url, CefString selection) {
        const auto state = weak.lock();
        if (!state || !state->panel_popup || !page->IsValid() || !frame->IsValid() || frame->GetURL() != url) return;
        state->panel_popup->ShowSelectionTranslation(page, selection);
      }, std::weak_ptr<State>(state_), browser, frame, frame->GetURL(), selection));
      return true;
    }
    if (command == cef_id_for_command_id_name("IDC_CONTENT_CONTEXT_GENERATE_QR_CODE")) {
      const auto url = QrAddress(browser, params);
      if (shell_ || popup_ || foreign_ || internal_page_ || !state_->workspace || url.empty()) return true;
      CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, std::string url) {
        if (const auto state = weak.lock(); state && state->panel_popup) state->panel_popup->ShowQrCode(url);
      }, std::weak_ptr<State>(state_), url));
      return true;
    }
    if ((command == red::kTranslatePageMenu || command == red::kShowOriginalMenu) && !shell_ && !foreign_ && !internal_page_) {
      if (command == red::kTranslatePageMenu) {
        red::TranslatePage(state_, browser);
        if (state_->content && browser->GetIdentifier() == state_->content->GetIdentifier() && state_->panel_popup)
          state_->panel_popup->ShowPageTranslation();
      }
      else red::ShowOriginalPage(state_, browser);
      return true;
    }
    if (command == red::kOpenLittleWindowMenu && !shell_ && !foreign_ && !internal_page_) {
      const auto url = params->GetLinkUrl().ToString();
      if (!state_->private_window && !state_->little_window && red::HasWebScheme(url) && url.size() <= 8192 &&
          state_->session && state_->session->new_little_window)
        state_->session->new_little_window(state_, url);
      return true;
    }
    const bool private_link = command == cef_id_for_command_id_name("IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD");
    if ((private_link || command == cef_id_for_command_id_name("IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW")) && !shell_ && !foreign_ && !internal_page_) {
      // A new Red window (private: docs/private-windows.md) instead of Chrome's own browser window,
      // which Red would otherwise turn into a tab. A private page's "new window" stays private.
      const auto url = params->GetLinkUrl().ToString();
      if (red::HasWebScheme(url) && url.size() <= 8192 && state_->session && state_->session->new_window_with_link) {
        const bool opened = state_->session->new_window_with_link(state_, url, private_link || state_->private_window);
        if (state_->probe) { auto d = CefDictionaryValue::Create(); d->SetBool("opened", opened); d->SetBool("private", private_link); state_->Record("link_window_opened", d); }
      }
      return true;
    }
    if (command != red::kInspectElementMenu || shell_ || foreign_ || internal_page_) return false;
    return red::ShowPageDevTools(state_, browser, CefPoint(params->GetXCoord(), params->GetYCoord()));
  }

void Client::OnBeforeDevToolsPopup(CefRefPtr<CefBrowser> browser, CefWindowInfo& info,
      CefRefPtr<CefClient>& client, CefBrowserSettings&, CefRefPtr<CefDictionaryValue>& extra,
      bool* use_default_window) {
    client = red::DevToolsClient(state_, browser->GetIdentifier());
    extra = CefDictionaryValue::Create();  // Never inherit trusted_ui or UI capabilities.
    red::ConfigurePageDevTools(state_, browser->GetIdentifier(), info);
    *use_default_window = true;
  }

void Client::OnDraggableRegionsChanged(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      const std::vector<CefDraggableRegion>& regions) {
    if (!shell_ || !state_->workspace || !state_->window || !frame->IsMain() ||
        !red::IsTrustedUi(browser->GetIdentifier(), state_->shell_id.load(), true, frame->GetURL().ToString())) return;
    // The shell view fills the window from (0,0): view and window coordinates match.
    state_->window->SetDraggableRegions(regions);
  }

bool Client::OnPreKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event, CefEventHandle,
                    bool*) {
    if (event.type == KEYEVENT_RAWKEYDOWN && state_->embedded) state_->embedded->ClearToolbarHint();
    if (!shell_ && !popup_ && !foreign_ && !internal_page_ && state_->content &&
        browser->GetIdentifier() == state_->content->GetIdentifier() && !event.focus_on_editable_field &&
        event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == 'Z' && (event.modifiers & EVENTFLAG_CONTROL_DOWN) &&
        !(event.modifiers & (EVENTFLAG_SHIFT_DOWN | EVENTFLAG_ALT_DOWN | EVENTFLAG_COMMAND_DOWN)) &&
        red::UndoPageTranslationRestore(state_, browser)) return true;
    if (event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == VK_ESCAPE &&
        !(event.modifiers & (EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN | EVENTFLAG_SHIFT_DOWN | EVENTFLAG_COMMAND_DOWN)) &&
        state_->panel_popup && state_->panel_popup->DismissIntegration()) return true;
    if (!popup_ && state_->workspace && state_->content && state_->devtools_dock && event.type == KEYEVENT_RAWKEYDOWN &&
        event.windows_key_code == 'M' && (event.modifiers & EVENTFLAG_CONTROL_DOWN) && (event.modifiers & EVENTFLAG_SHIFT_DOWN) &&
        !(event.modifiers & (EVENTFLAG_ALT_DOWN | EVENTFLAG_COMMAND_DOWN)))
      return state_->devtools_dock->ToggleDevice(state_->content->GetIdentifier());
    // Reserved shortcuts only; the rest wait for the page (OnKeyEvent).
    if (const auto action = SolShortcut(event); action && red::ShortcutReserved(ShortcutKind(event, *action)))
      return red::ExecuteShortcut(state_, *action);
    return false;
  }

bool Client::OnKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event, CefEventHandle) {
    if (const auto action = SolShortcut(event); action && !red::ShortcutReserved(ShortcutKind(event, *action)))
      return red::ExecuteShortcut(state_, *action);
    return ZoomKey(browser, event);
  }

bool Client::ZoomKey(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event) {
    if (popup_ || !state_->workspace || event.type != KEYEVENT_RAWKEYDOWN || (event.modifiers & EVENTFLAG_COMMAND_DOWN)) return false;
    const auto key = red::PageZoomKeyFor(event.windows_key_code, (event.modifiers & EVENTFLAG_CONTROL_DOWN) != 0,
        (event.modifiers & EVENTFLAG_SHIFT_DOWN) != 0, (event.modifiers & EVENTFLAG_ALT_DOWN) != 0);
    if (!key) return false;
    if (!shell_ && !internal_page_)
      ZoomPage(state_, browser, *key == red::PageZoomKey::In ? CEF_ZOOM_COMMAND_IN : *key == red::PageZoomKey::Out ? CEF_ZOOM_COMMAND_OUT : CEF_ZOOM_COMMAND_RESET, "key");
    return true;
  }

std::optional<red::Shortcut> Client::SolShortcut(const CefKeyEvent& event) const {
    if (popup_ || !state_->workspace || event.type != KEYEVENT_RAWKEYDOWN || (event.modifiers & EVENTFLAG_COMMAND_DOWN)) return std::nullopt;
    return red::ShortcutKeyFor(state_, event.windows_key_code, (event.modifiers & EVENTFLAG_CONTROL_DOWN) != 0,
        (event.modifiers & EVENTFLAG_SHIFT_DOWN) != 0, (event.modifiers & EVENTFLAG_ALT_DOWN) != 0);
  }

red::Shortcut Client::ShortcutKind(const CefKeyEvent& event, red::Shortcut action) {
    if (action != red::Shortcut::Suppressed) return action;
    return red::ShortcutKey(event.windows_key_code, (event.modifiers & EVENTFLAG_CONTROL_DOWN) != 0,
        (event.modifiers & EVENTFLAG_SHIFT_DOWN) != 0, (event.modifiers & EVENTFLAG_ALT_DOWN) != 0).value_or(action);
  }

bool Client::OnBeforeUnloadDialog(CefRefPtr<CefBrowser> browser, const CefString&, bool is_reload,
      CefRefPtr<CefJSDialogCallback> callback) {
    if (!state_->workspace) return false;
    if (state_->window_close && state_->window_close->DiscardApproved(browser->GetIdentifier(), is_reload)) {
      state_->Record("window_close_unload_approved"); callback->Continue(true, ""); return true;
    }
    if (state_->workspace->AutoArchiveClosing(browser->GetIdentifier())) {
      callback->Continue(false,""); state_->workspace->CancelClose(browser->GetIdentifier());
      if (state_->window_close) state_->window_close->Cancel(browser->GetIdentifier());
      return true;
    }
    CefPostTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state, CefRefPtr<CefBrowser> browser, CefRefPtr<CefJSDialogCallback> callback) {
      const HWND owner = state->window ? state->window->GetWindowHandle() : nullptr;
      auto probe_decision = red::OrganizationUnloadDecision(state, browser->GetIdentifier());
      if (!probe_decision) probe_decision = red::LifecycleUnloadDecision(state, browser->GetIdentifier());
      const bool leave = probe_decision.has_value() ? *probe_decision : MessageBoxW(owner,
          L"This page may contain unsaved changes. Leave the page?", L"Leave page?", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
      if (!leave) {
        state->workspace->CancelClose(browser->GetIdentifier());
        if (state->window_close) state->window_close->Cancel(browser->GetIdentifier());
      }
      callback->Continue(leave, "");
    }, state_, browser, callback));
    return true;
  }

bool Client::OnChromeCommand(CefRefPtr<CefBrowser> browser, int command, cef_window_open_disposition_t disposition) {
    if (!state_->workspace || popup_) return false;
    if (command == cef_id_for_command_id_name("IDC_SHOW_PASSWORD_MANAGER") || command == cef_id_for_command_id_name("IDC_VIEW_PASSWORDS")) {
      // Resolve the source browser, which can belong to a background Space.
      if(const auto profile=red::ProfileForBrowser(state_,browser))red::ShowPasswords(state_,profile->id);
      return true;
    }
    if (command == cef_id_for_command_id_name("IDC_DEV_TOOLS")) {
      red::ShowPageDevTools(state_, shell_ ? state_->content : browser, CefPoint(), true); return true;
    }
    // F1 and Chrome's Help menu open support.google.com in a new tab. Sol has no
    // such page; the key still reaches the website, only Chrome's command is dropped.
    static const int help_key = cef_id_for_command_id_name("IDC_HELP_PAGE_VIA_KEYBOARD"), help_menu = cef_id_for_command_id_name("IDC_HELP_PAGE_VIA_MENU");
    if (command == help_key || command == help_menu) return true;
    static const int zoom_in = cef_id_for_command_id_name("IDC_ZOOM_PLUS"), zoom_out = cef_id_for_command_id_name("IDC_ZOOM_MINUS"),
        zoom_reset = cef_id_for_command_id_name("IDC_ZOOM_NORMAL");
    if (command == zoom_in || command == zoom_out || command == zoom_reset) {
      // Ctrl+wheel, Ctrl+=/-/0 on a page: zoom it and show Red's toast.
      // Chrome's own zoom bubble cannot be turned off yet (cef-patches.md).
      // Sol's own pages (History, Downloads) never zoom: they share the sol://ui
      // origin and profile with the sidebar and top bar, and Chrome keeps zoom
      // per origin, so zooming them scaled the whole browser.
      if (!shell_ && !internal_page_)
        ZoomPage(state_, browser, command == zoom_in ? CEF_ZOOM_COMMAND_IN : command == zoom_out ? CEF_ZOOM_COMMAND_OUT : CEF_ZOOM_COMMAND_RESET, "command");
      return true;  // Handled either way: Chrome's own zoom must not run.
    }
    if (auto action = red::ChromeShortcut(command)) return red::ExecuteShortcut(state_, *action);
    // Sol's own pages (trusted UI): none of Chrome's page commands (view source,
    // save or print the page, DevTools console), only find in page.
    if (internal_page_) {
      static const int find = cef_id_for_command_id_name("IDC_FIND"), next = cef_id_for_command_id_name("IDC_FIND_NEXT"),
          previous = cef_id_for_command_id_name("IDC_FIND_PREVIOUS");
      return command != find && command != next && command != previous;
    }
    return command == cef_id_for_command_id_name("IDC_NEW_WINDOW") ||
        command == cef_id_for_command_id_name("IDC_NEW_INCOGNITO_WINDOW");
  }

void Client::OnGotFocus(CefRefPtr<CefBrowser> browser) {
    // A click in the shell (address, composer) gives it CEF focus but can leave
    // the Win32 keyboard target on the page's own child window, so typing went
    // nowhere visible. Move only the Win32 target; CEF focus is already here.
    if (!red::BrowserIsForeground(browser) || !red::BrowserOwnsKeyboard(state_, browser)) return;
    if (!shell_ && !popup_ && !foreign_ && state_->workspace) state_->workspace->OnPageFocused(browser);
    if (shell_ && state_->ui_editing) state_->keyboard_target = browser->GetIdentifier();
    if (!shell_ && !popup_ && !foreign_ && state_->workspace && state_->content &&
        state_->content->GetIdentifier() == browser->GetIdentifier()) {
      state_->ui_editing = false; state_->keyboard_target = browser->GetIdentifier();
      const auto shell = state_->browsers.find(state_->shell_id);
      if (shell != state_->browsers.end()) {
        // Chrome child and Alloy Shell have separate focus managers. Moving
        // Win32 focus alone can leave both renderers reporting document focus.
        shell->second->GetHost()->SetFocus(false);
        shell->second->GetMainFrame()->ExecuteJavaScript(
            "{const e=document.activeElement;"
            "if(e instanceof HTMLInputElement&&e.closest('.developer-toolbar'))e.blur();"
            "else if(!document.hasFocus()&&e instanceof HTMLButtonElement&&e.closest('.topbar'))e.blur();}",
            std::string(red::kUiUrl), 0);
      }
    }
    RestoreContentStack(state_);
    if (!shell_ && !foreign_ && state_->tabs) state_->tabs->OnFocus(browser->GetIdentifier());
    // A service tab that loaded in the background offers Protected content once it is shown.
    if (!shell_ && !popup_ && !foreign_ && !internal_page_ && browser->GetMainFrame())
      OfferProtectedMedia(browser, browser->GetMainFrame()->GetURL().ToString());
    // A protected tab's empty CEF mount never keeps the keyboard: pass it to the helper.
    if (!shell_ && !popup_ && !foreign_ && state_->workspace && state_->content &&
        state_->content->GetIdentifier() == browser->GetIdentifier() && state_->workspace->ActiveProtectedMedia())
      CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<red::WorkspaceController> weak) {
        if (const auto workspace = weak.lock()) workspace->ControlProtectedMedia("focus");
      }, std::weak_ptr<red::WorkspaceController>(state_->workspace)));
  }

void Client::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
    CEF_REQUIRE_UI_THREAD();
    if (shell_ || internal_page_) red::RegisterSessionUi(state_, browser->GetIdentifier());
    state_->browsers[browser->GetIdentifier()] = browser;
    if (!shell_ && state_->workspace) {
      auto profile = red::ProfileForBrowser(state_,browser);
      if (!profile && internal_page_) profile = state_->workspace->ProfileForNode(node_id_);
      if (profile) {
        state_->browser_profiles[browser->GetIdentifier()] = profile;
        if (!internal_page_ && !profile->install_watch) profile->install_watch = red::WatchExtensionInstalls(state_,profile->context);
      }
    }
    if (MovablePage()) {
      const int id = browser->GetIdentifier();
      PageClients()[id] = this;
      if (state_->workspace && browser->GetHost()->GetRuntimeStyle() == CEF_RUNTIME_STYLE_CHROME &&
          !SetWindowSubclass(browser->GetHost()->GetWindowHandle(), PageWindowMessage, id, 0))
        state_->Record("page_activation_observer_failed");
      else if (state_->workspace) WatchPageEdges(browser->GetHost()->GetWindowHandle(), id);
    }
    if (foreign_) { OnForeignCreated(browser); return; }
    if (reservation_.first != -1) state_->popup_pending.erase(reservation_);
    if (popup_) state_->popup_browsers.insert(browser->GetIdentifier());
    if (popup_host_) { popup_created_ = true; red::AttachWebsitePopupBrowser(popup_host_, browser); }
    if (internal_page_) state_->internal_pages.insert(browser->GetIdentifier());
    if (!shell_ && !popup_ && !internal_page_) page_load_trace_ = red::TracePageLoad(state_, browser);
    if (!shell_ && !popup_ && !internal_page_) red::InstallVideoPipButton(state_, browser);
    if (!shell_ && !popup_ && !internal_page_) red::InstallBoosts(state_, browser);
    if (shell_) state_->shell_id = browser->GetIdentifier();
    // Workspace selection/visibility is committed by EnsureActive after the
    // child's automatic initial Show(), including the first restored page.
    else if (!popup_ && !state_->content && !state_->workspace_mode) state_->content = browser;
    auto details = CefDictionaryValue::Create();
    details->SetString("role", shell_ ? "shell" : popup_ ? "popup" : "content");
    details->SetInt("browser_id", browser->GetIdentifier());
    state_->Record("browser_created", details);
    if (!shell_ && !popup_ && state_->embedded) state_->embedded->OnCreated(browser);
    if (!shell_ && !popup_ && state_->workspace) {
      if (named_tab_url_.empty()) state_->workspace->OnCreated(browser, node_id_);
      else state_->workspace->RegisterNamedTab(browser, named_tab_url_, reservation_.first, named_tab_foreground_);
    }
    if (!shell_ && !popup_ && state_->tabs) state_->tabs->OnCreated(browser);
  }

bool Client::MovablePage() const { return !shell_ && !popup_ && !foreign_ && !internal_page_; }

void Client::Retarget(std::shared_ptr<State> state, std::string node_id) {
    state_ = std::move(state); node_id_ = std::move(node_id); page_load_trace_ = nullptr;
  }

bool Client::DoClose(CefRefPtr<CefBrowser> browser) {
    if (!internal_page_ || browser->GetHost()->GetRuntimeStyle() != CEF_RUNTIME_STYLE_ALLOY) return false;
    // An Alloy child would send WM_CLOSE to our root window (re-entering the
    // window close sequence); destroy only this tab's child window instead.
    const HWND handle = browser->GetHost()->GetWindowHandle();
    CefPostTask(TID_UI, base::BindOnce([](HWND window) { if (IsWindow(window)) DestroyWindow(window); }, handle));
    return true;
  }

void Client::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
    // Its unfinished downloads end with it (CEF cancels them; downloads/download_manager.h).
    if (!shell_) {
      const auto profile = red::ProfileForBrowser(state_, browser);
      if (const auto downloads = profile ? profile->downloads : state_->downloads) downloads->BrowserClosed(browser->GetIdentifier());
    }
    if (!shell_) red::ForgetPageTranslation(browser->GetIdentifier());
    if (!shell_ && state_->panel_popup) state_->panel_popup->PageClosed(browser->GetIdentifier());
    if (MovablePage()) RemoveWindowSubclass(browser->GetHost()->GetWindowHandle(), PageWindowMessage, browser->GetIdentifier());
    PageClients().erase(browser->GetIdentifier());
    red::UnregisterSessionUi(state_, browser->GetIdentifier());
    if (internal_page_) red::StopLiveEasels(browser->GetIdentifier());
    state_->internal_pages.erase(browser->GetIdentifier());
    state_->pip_buttons.erase(browser->GetIdentifier());
    if (state_->session) red::ForgetBoostPage(*state_->session, browser->GetIdentifier());
    if (!shell_) red::ClosePageDevTools(state_, browser->GetIdentifier());
    lifecycle_capture_ = nullptr;
    library_captures_.clear();
    page_load_trace_ = nullptr;
    router_->OnBeforeClose(browser);
    queries_->pending.clear();
    if (queries_->subscription && state_->workspace) state_->workspace->SetObserver({});
    queries_->subscription.reset();
    // A foreign root stays suppressed until Windows destroys it: Chrome shows
    // it after our close callbacks (measured), see embedded_content.cpp.
    const bool page = !shell_ && !popup_ && !foreign_;
    if (page && state_->embedded) state_->embedded->OnClosed(browser->GetIdentifier());
    if (page && state_->workspace) state_->workspace->OnClosed(browser->GetIdentifier(), red::PageAddress(browser));
    if (!shell_) red::ForgetReaderBrowser(browser->GetIdentifier());  // After the tab took its address and articles.
    if (page && state_->tabs) state_->tabs->OnClosed(browser->GetIdentifier());
    state_->popup_browsers.erase(browser->GetIdentifier());
    if (state_->media_access.erase(browser->GetIdentifier()) && state_->workspace) state_->workspace->Refresh();
    if (state_->audible_frames.erase(browser->GetIdentifier()) && state_->workspace) state_->workspace->Refresh();
    std::erase_if(state_->popup_pending, [&](const auto& key) { return key.first == browser->GetIdentifier(); });
    state_->browsers.erase(browser->GetIdentifier());
    state_->browser_profiles.erase(browser->GetIdentifier());
    if (shell_) state_->shell_id = -1;
    else if (state_->content == browser) state_->content = nullptr;
    if (popup_host_) red::ReleaseWebsitePopupHost(popup_host_);
    state_->Record(shell_ ? "shell_closed" : popup_ ? "popup_closed" : foreign_ ? "foreign_closed" : "content_closed");
    if (state_->window_close) state_->window_close->OnClosed(browser->GetIdentifier());
    if (state_->browsers.empty() && (!state_->window_close || !state_->window)) red::QuitIfLastWindow(state_);
  }

bool Client::OpenInLittleSol(const std::string& url, cef_window_open_disposition_t disposition, bool gesture) {
    if (!gesture || shell_ || foreign_ || internal_page_ || state_->private_window || state_->little_window || !state_->session) return false;
    // Blink turns Ctrl+Alt+click (and Alt+middle click) into its own "open in split view"
    // disposition (navigation_policy.cc), not a background tab.
    if (disposition != CEF_WOD_NEW_SPLIT_VIEW) return false;
    if (!red::HasWebScheme(url) || url.size() > 8192) return false;
    const auto& preferences = state_->session->preferences;
    if ((preferences && !preferences->Get().little_sol_click) || !state_->session->new_little_window) return false;
    const bool opened = state_->session->new_little_window(state_, url);
    state_->Record(opened ? "little_sol_click" : "little_sol_click_failed");
    return opened;
  }

bool Client::OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup_id,
      const CefString& target_url, const CefString& frame_name, cef_window_open_disposition_t disposition, bool gesture,
      const CefPopupFeatures& features, CefWindowInfo& window_info, CefRefPtr<CefClient>& client,
      CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) {
    if (shell_ || foreign_ || internal_page_ || !state_->workspace || state_->workspace->WindowClosing() || !gesture) return true;
    CefURLParts parts;
    const bool website = CefParseURL(target_url, parts) && parts.host.length && !parts.username.length && !parts.password.length &&
        (CefString(&parts.scheme) == "https" || CefString(&parts.scheme) == "http");
    if (!website && target_url != "about:blank") return true;
    if (website && !features.isPopup && OpenInLittleSol(target_url.ToString(), disposition, gesture)) return true;
    const bool shift=(GetAsyncKeyState(VK_SHIFT)&0x8000)!=0, explicit_tab=(GetAsyncKeyState(VK_CONTROL)&0x8000) || (GetAsyncKeyState(VK_MENU)&0x8000);
    if (website && !features.isPopup && !explicit_tab && (frame_name.empty() || frame_name=="_blank") &&
        (disposition==CEF_WOD_NEW_FOREGROUND_TAB || (shift && disposition==CEF_WOD_NEW_WINDOW))) {
      if (state_->workspace->IsLinkPeekBrowser(browser->GetIdentifier())) { browser->GetMainFrame()->LoadURL(target_url); return true; }
      if (state_->workspace->RouteLinkPeek(browser,target_url,shift)) return true;
    }
    // Ctrl+Alt+click with Little Sol links off: a background tab, as Ctrl+click.
    if (disposition == CEF_WOD_NEW_SPLIT_VIEW) disposition = CEF_WOD_NEW_BACKGROUND_TAB;
    const bool tab = website && !features.isPopup &&
        (disposition == CEF_WOD_NEW_FOREGROUND_TAB || disposition == CEF_WOD_NEW_BACKGROUND_TAB);
    const bool foreground = disposition != CEF_WOD_NEW_BACKGROUND_TAB;
    // Chrome Runtime normalizes ordinary target=_blank links to an empty name.
    if (tab && (frame_name.empty() || frame_name == "_blank")) {
      // The opening frame is the link's initiator (Referer, Sec-Fetch-Site).
      state_->workspace->OpenLink(target_url, foreground, {}, frame ? frame->GetURL().ToString() : "", browser);
      state_->Record("link_popup_routed_to_tab"); return true;
    }
    if (state_->popup_pending.size() + state_->popup_browsers.size() >= 8) return true;
    const auto key = std::make_pair(browser->GetIdentifier(), popup_id);
    if (tab && !state_->little_window && state_->window && state_->embedded && browser->GetHost()->GetRequestContext()->IsSharingWith(state_->WebContext())) {
      // Keep Chromium's browsing context for a named target. Cancelling and
      // loading its URL in a fresh tab loses target reuse, the opener and POST.
      CefRefPtr<Client> named = new Client(state_, false, "", false, key);
      named->named_tab_url_ = target_url.ToString();
      named->named_tab_foreground_ = foreground;
      client = named;
      state_->popup_pending.insert(key);
      state_->embedded->ConfigureNewTabWindow(window_info);
      return false;
    }
    state_->popup_pending.insert(key);
    CefRefPtr<Client> popup = new Client(state_, false, "", true, key);
    client = popup;
    // Left to CEF this is a full Chrome window (tabs, toolbar) on the primary monitor, and with Sol
    // as parent CEF embeds it inside Sol's window (both measured). Sol makes a plain window owned by
    // its own, centred over it on its monitor and sized as the page asked, and creates the popup as
    // that window's child. Chrome style is kept: popups match their opener's runtime style.
    if (state_->window) {
      const HWND owner = state_->window->GetWindowHandle();
      MONITORINFO monitor{sizeof(monitor)};
      RECT owner_rect{};
      if (owner && GetWindowRect(owner, &owner_rect) && GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor)) {
        const UINT dpi = std::max(96u, GetDpiForWindow(owner));
        const double scale = dpi / 96.0;
        const RECT& work = monitor.rcWork;
        const CefSize content = red::WebsitePopupContentSize(features.widthSet, features.width, features.heightSet, features.height,
            CefSize(static_cast<int>((work.right - work.left) / scale), static_cast<int>((work.bottom - work.top) / scale)));
        RECT outer{0, 0, static_cast<LONG>(content.width * scale), static_cast<LONG>(content.height * scale)};
        AdjustWindowRectExForDpi(&outer, red::kWebsitePopupStyle, FALSE, 0, dpi);
        const CefRect bounds = red::WebsitePopupBounds(
            CefRect(owner_rect.left, owner_rect.top, owner_rect.right - owner_rect.left, owner_rect.bottom - owner_rect.top),
            CefRect(work.left, work.top, work.right - work.left, work.bottom - work.top),
            CefSize(outer.right - outer.left, outer.bottom - outer.top));
        if (const HWND host = red::CreateWebsitePopupHost(owner, bounds, state_->theme_dark)) {
          RECT client_rect{};
          GetClientRect(host, &client_rect);
          window_info.SetAsChild(host, CefRect(0, 0, client_rect.right, client_rect.bottom));
          window_info.runtime_style = CEF_RUNTIME_STYLE_CHROME;
          popup->SetPopupHost(host);
        }
      }
    }
    state_->Record("native_popup_allowed");
    return false;  // CEF creates the real browsing context, retaining window.opener.
  }

void Client::OnBeforePopupAborted(CefRefPtr<CefBrowser> browser, int id) {
    state_->popup_pending.erase({browser->GetIdentifier(), id});
  }

bool Client::OnOpenURLFromTab(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString& url,
                       cef_window_open_disposition_t disposition, bool gesture) {
    if (foreign_) return true;
    if (shell_ || !state_->workspace || disposition == CEF_WOD_CURRENT_TAB) return false;
    if (OpenInLittleSol(url.ToString(), disposition, gesture)) return true;
    // Ctrl+Alt+click with Little Sol links off: a background tab, as Ctrl+click.
    if (disposition == CEF_WOD_NEW_SPLIT_VIEW) disposition = CEF_WOD_NEW_BACKGROUND_TAB;
    const bool shift=(GetAsyncKeyState(VK_SHIFT)&0x8000)!=0, explicit_tab=(GetAsyncKeyState(VK_CONTROL)&0x8000) || (GetAsyncKeyState(VK_MENU)&0x8000);
    if (gesture && !explicit_tab && (disposition==CEF_WOD_NEW_FOREGROUND_TAB || (shift && disposition==CEF_WOD_NEW_WINDOW))) {
      CefURLParts parts;
      const bool website=CefParseURL(url,parts) && parts.host.length && !parts.username.length && !parts.password.length &&
        (CefString(&parts.scheme)=="http" || CefString(&parts.scheme)=="https");
      if (website && state_->workspace->IsLinkPeekBrowser(browser->GetIdentifier())) { browser->GetMainFrame()->LoadURL(url); return true; }
      if (state_->workspace->RouteLinkPeek(browser,url,shift)) return true;
    }
    // A file dropped on a page: Blink opens it in a new foreground tab, without
    // a page gesture. Chrome rewrites file:// to about:blank#blocked before this
    // point unless the person's drop granted that file to the renderer.
    if (red::IsLocalFileUrl(url.ToString()) && (disposition == CEF_WOD_NEW_FOREGROUND_TAB || disposition == CEF_WOD_NEW_BACKGROUND_TAB)) {
      state_->workspace->OpenFile(url.ToString(), disposition == CEF_WOD_NEW_FOREGROUND_TAB);
      state_->Record("file_drop_opened"); return true;
    }
    if (gesture && (disposition == CEF_WOD_NEW_BACKGROUND_TAB || disposition == CEF_WOD_NEW_FOREGROUND_TAB || disposition == CEF_WOD_NEW_WINDOW))
      state_->workspace->OpenLink(url, disposition != CEF_WOD_NEW_BACKGROUND_TAB, {}, frame ? frame->GetURL().ToString() : "", browser);
    state_->Record("link_open_disposition"); return true;
  }

bool Client::OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request, bool gesture, bool redirect) {
    router_->OnBeforeBrowse(browser, frame);
    if (shell_ && frame->IsMain() && state_->embedded) state_->embedded->ClearToolbarHint();
    if (!shell_ && !popup_ && !foreign_ && !internal_page_ && frame->IsMain() && state_->tab_trace.is_open()) {
      auto metrics = CefDictionaryValue::Create(); metrics->SetInt("browser_id", browser->GetIdentifier());
      state_->Record("page_load_navigation", metrics);
    }
    if (shell_) return request->GetURL().ToString() != red::kUiUrl || !frame->IsMain();
    // The gear on a reader page links to kReaderSettingsUrl: never loaded; it opens the reader settings
    // when the tab shows its own reader page (reader/reader_mode.h). Before Link Peek routing.
    if (request->GetURL().ToString() == red::kReaderSettingsUrl) {
      if (!popup_ && !foreign_ && !internal_page_ && frame->IsMain() && red::Readers().Allowed(frame->GetURL().ToString(), browser->GetIdentifier()))
        CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, int id) {
          if (const auto state = weak.lock()) red::OpenReaderSettings(state, id);
        }, std::weak_ptr<State>(state_), browser->GetIdentifier()));
      return true;
    }
    if (!popup_ && !foreign_ && !internal_page_ && state_->workspace) {
      const auto url = request->GetURL().ToString();
      if (state_->workspace->IsProtectedMedia(node_id_)) return !frame->IsMain() || url != "about:blank";
      if (frame->IsMain() && request->GetMethod() == "GET" && state_->workspace->RoutesProtectedMedia(url) &&
          (gesture || state_->content == browser)) {
        CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<red::WorkspaceController> workspace, std::string url, bool foreground) {
          if (const auto owner = workspace.lock()) owner->OpenLink(url, foreground);
        }, std::weak_ptr<red::WorkspaceController>(state_->workspace), url, state_->content == browser));
        return true;
      }
    }
    if (!state_->spotify_probe_slot.empty() && frame->IsMain() &&
        frame->GetURL().ToString() == state_->spotify_probe_slot)
      return request->GetURL().ToString() != state_->spotify_probe_slot;
    // The history page is locked to its own document; pages open in new tabs.
    if (internal_page_) return !red::IsInternalPageUrl(request->GetURL().ToString()) || !frame->IsMain();
    if (foreign_) {
      // Nothing of a foreign page loads in place; its address is reopened.
      const auto url = request->GetURL().ToString();
      if (!frame->IsMain()) return true;
      if (red::ClassifyForeignPage(url) == red::ForeignPage::Wait) return false;
      ResolveForeign(browser, url); return true;
    }
    CefURLParts parts;
    if (!CefParseURL(request->GetURL(), parts)) return true;
    auto scheme = CefString(&parts.scheme).ToString();
    if (!popup_ && state_->workspace && frame->IsMain()) state_->workspace->OnTopLevelNavigation(browser->GetIdentifier(), request->GetURL(), redirect);
    if (!popup_ && state_->workspace && frame->IsMain() && gesture && !redirect && request->GetMethod()=="GET" &&
        (request->GetTransitionType()&TT_SOURCE_MASK)==TT_LINK && !(GetAsyncKeyState(VK_CONTROL)&0x8000) && !(GetAsyncKeyState(VK_MENU)&0x8000) &&
        state_->workspace->RouteLinkPeek(browser,request->GetURL(),(GetAsyncKeyState(VK_SHIFT)&0x8000)!=0)) return true;
    // Extension pages reach workspace tabs only through AdoptExtensionPage or
    // an extension page's own navigation; Chrome still enforces
    // web_accessible_resources for website-initiated loads.
    // Local files: Chrome itself blocks website-initiated navigation to
    // file://, so what reaches a page is the person's own (drop, typed path).
    // External protocols continue to Chrome's handler (OnProtocolExecution).
    // Chrome's print preview shows the page through two frames of its own dialog, which CEF
    // reports as subframes of the printed page: allow exactly those (websites cannot navigate
    // to chrome:// or chrome-untrusted:// themselves).
    if (!frame->IsMain() && (request->GetURL().ToString().starts_with("chrome://print/") ||
        request->GetURL().ToString().starts_with("chrome-untrusted://print/"))) return false;
    return scheme != "https" && scheme != "http" && scheme != "about" &&
           !(state_->workspace && scheme == "chrome-extension") &&
           !(state_->workspace && scheme == "file") &&
           !(state_->workspace && red::IsExternalProtocolScheme(scheme)) &&
           !(state_->probe && scheme == "chrome");
  }

void Client::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status,
      int error_code, const CefString&) {
    router_->OnRenderProcessTerminated(browser);
    if (shell_ && state_->embedded) state_->embedded->ClearToolbarHint();
    // A dead renderer cannot report that its frames stopped playing.
    if (state_->audible_frames.erase(browser->GetIdentifier()) && state_->workspace) state_->workspace->Refresh();
    if (foreign_) return;
    const bool recoverable = !shell_ && !popup_ && state_->workspace && state_->workspace->OnCrashed(browser);
    if (!recoverable) state_->exit_code = 2;
    auto details = CefDictionaryValue::Create(); details->SetInt("browser_id", browser->GetIdentifier());
    details->SetInt("status", status); details->SetInt("error_code", error_code);
    details->SetBool("recoverable", recoverable); state_->Record("renderer_terminated", details);
  }

bool Client::OnShowPermissionPrompt(CefRefPtr<CefBrowser> browser, uint64_t prompt_id, const CefString& origin,
                              uint32_t permissions, CefRefPtr<CefPermissionPromptCallback>) {
    red::RecordPermissionRequest(state_, browser, "prompt", origin.ToString(), permissions);
    return false;
  }

bool Client::OnRequestMediaAccessPermission(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>, const CefString& origin,
                                      uint32_t permissions, CefRefPtr<CefMediaAccessCallback> callback) {
    red::RecordPermissionRequest(state_, browser, "media", origin.ToString(), permissions);
    if (!shell_ && state_->workspace) state_->workspace->ProtectMediaRequest(browser->GetIdentifier());
    return !shell_ && red::DecideMediaAccess(browser, origin.ToString(), permissions, callback);
  }

#if CEF_API_ADDED(CEF_EXPERIMENTAL)
void Client::OnAudibleStateChange(CefRefPtr<CefBrowser> browser, bool audible) {
    if (shell_ || popup_ || foreign_ || internal_page_) return;
    red::SetFrameAudible(state_, browser->GetIdentifier(), "chromium", audible);
    if (audible && state_->workspace) state_->workspace->TouchAudibleActivity(browser->GetIdentifier());
  }

void Client::OnMediaSessionChanged(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> info) {
    if (shell_ || popup_ || foreign_ || internal_page_ || !state_->workspace) return;
    state_->workspace->OnMediaSession(browser, info);
  }

#ifdef RED_CEF_PAGE_COLORS
bool Client::GetPageColors(CefRefPtr<CefBrowser>, const CefString& url, CefRefPtr<CefDictionaryValue> colors) {
    return !shell_ && !popup_ && !foreign_ && !internal_page_ && state_->session && red::BoostPageColors(*state_->session, url.ToString(), colors);
  }
#endif
#endif

void Client::OnMediaAccessChange(CefRefPtr<CefBrowser> browser, bool video, bool audio) {
    if (shell_ || foreign_) return;
    red::SetMediaAccess(state_, browser->GetIdentifier(), video, audio);
    red::OnSiteProbeMedia(state_, video, audio);
  }

void Client::OnFullscreenModeChange(CefRefPtr<CefBrowser> browser, bool fullscreen) {
    // Chrome style starts its own transition; the page is a child of our
    // window, so we make the window fullscreen and give the page all of it.
    if (shell_ || popup_ || foreign_ || !state_->embedded) return;
    state_->embedded->SetFullscreen(browser, fullscreen);
    if (state_->workspace && (state_->embedded->HasSplit() || state_->embedded->HasLinkPeek())) state_->workspace->Refresh();
    red::OnFullscreenProbeChange(state_, browser, fullscreen);
  }

void Client::OnStatusMessage(CefRefPtr<CefBrowser> browser, const CefString& value) {
    if (!shell_ && !popup_ && state_->embedded) state_->embedded->SetLinkStatus(browser, value);
  }

void Client::OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, TransitionType) {
    if (!frame->IsMain()) return;
    const int browser_id = browser->GetIdentifier();
    const auto url = frame->GetURL();
    const bool translation_reset = red::BeginPageTranslationNavigation(browser_id, red::HasWebScheme(url.ToString()));
    if (translation_reset && state_->workspace && state_->content && state_->content->GetIdentifier() == browser_id)
      state_->workspace->Refresh();
    if (!shell_ && !popup_ && !foreign_ && !internal_page_ && state_->workspace)
      state_->workspace->OnDocumentStarted(browser_id, url);
  }

void Client::OnAddressChange(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString& url) {
    if (!shell_ && !popup_ && frame->IsMain() && state_->embedded) state_->embedded->SetLinkStatus(browser, "");
    if (foreign_) { if (frame->IsMain()) ResolveForeign(browser, url.ToString()); return; }
    if (!shell_ && !popup_ && !internal_page_ && frame->IsMain()) red::ScheduleIntegrationLiveCheck(state_,browser);
    if (!shell_ && !popup_ && !foreign_ && !internal_page_ && frame->IsMain()) red::UpdateReaderBackground(browser, url.ToString());
    // The site's own volume (site/site_volume.h); 100% on any other page.
    if (!shell_ && !popup_ && !foreign_ && !internal_page_ && frame->IsMain()) red::ApplySiteVolume(state_, browser, url.ToString());
    // The Boost editor closes when its page leaves the site (windows/boost_window.cpp).
    if (!shell_ && !popup_ && frame->IsMain() && state_->boost_window) state_->boost_window->PageNavigated(browser, url.ToString());
    if (!shell_ && !popup_ && frame->IsMain() && state_->workspace) {
      state_->workspace->OnTitleChanged(browser);
      state_->workspace->OnPageChanged(browser);
    }
    if (state_->probe && !shell_ && !popup_ && frame->IsMain()) {
      auto data = CefDictionaryValue::Create(); data->SetString("url", url.ToString().substr(0, 200));
      data->SetBool("can_go_back", browser->CanGoBack()); state_->Record("address_change", data);
    }
  }

bool Client::OnContentsBoundsChange(CefRefPtr<CefBrowser> browser, const CefRect& bounds) {
    if (popup_ || popup_host_) return false;
    if (state_->probe) {
      auto data = CefDictionaryValue::Create(); data->SetInt("width", bounds.width); data->SetInt("height", bounds.height);
      data->SetBool("shell", shell_); state_->Record("contents_bounds_kept", data);
    }
    return true;
  }

void Client::OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString& title) {
    // A website popup's own window shows its page title (taskbar previews, Alt+Tab).
    if (popup_host_) red::SetWebsitePopupTitle(popup_host_, title.ToWString());
    if (!shell_ && !popup_ && !foreign_ && state_->workspace) {
      state_->workspace->OnTitleChanged(browser);
      if (const auto previews = state_->workspace->integration_previews()) previews->ObserveMailTitle(browser, title.ToString());
    }
    const auto profile = red::ProfileForBrowser(state_,browser);
    const auto history = profile ? profile->history : state_->history;
    if (!shell_ && !popup_ && !foreign_ && history && !state_->private_window && !red::IsReaderUrl(browser->GetMainFrame()->GetURL().ToString())) {
      // Titles usually arrive before the load ends; remember it for the visit.
      title_url_ = browser->GetMainFrame()->GetURL().ToString(); title_ = title.ToString();
      history->UpdateTitle(title_url_, title_);
      // The page changed its address in place before setting the title (history/title_target.h).
      if (red::TitleBelongsToVisit(visit_url_, title_url_)) history->UpdateTitle(visit_url_, title_);
    }
  }

void Client::OnFaviconURLChange(CefRefPtr<CefBrowser> browser, const std::vector<CefString>& icon_urls) {
    if (!shell_ && !popup_ && !foreign_ && state_->workspace) state_->workspace->OnFaviconChanged(browser, icon_urls);
  }

void Client::OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool loading, bool, bool) {
    if (foreign_) { ResolveForeign(browser, MainUrl(browser)); return; }
    RestoreContentStack(state_);
    if (!shell_ && !popup_ && state_->workspace) {
      if (state_->embedded) state_->embedded->OnPresentationLoading(browser, loading);
      state_->workspace->OnPageChanged(browser);
    }
  }

bool Client::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      CefProcessId source, CefRefPtr<CefProcessMessage> message) {
    if (source == PID_RENDERER && message->GetName() == "red.audible") {
      // One boolean per website frame of a workspace page; anything else is dropped.
      const auto args = message->GetArgumentList();
      if (!shell_ && !popup_ && !foreign_ && !internal_page_ && state_->workspace && frame && args->GetSize() == 1 && args->GetType(0) == VTYPE_BOOL)
        red::SetFrameAudible(state_, browser->GetIdentifier(), frame->GetIdentifier().ToString(), args->GetBool(0));
      return true;
    }
    if (state_->probe && source == PID_RENDERER && frame->IsMain() &&
        message->GetName() == "red.probe.token") {
      auto received = message->GetArgumentList()->GetDictionary(0);
      auto token = received ? received->Copy(false) : nullptr;
      if (token) {
        const bool restricted = token->GetBool("token_query_ok") &&
            (token->GetBool("restricted") || token->GetBool("app_container")) &&
            token->GetInt("integrity_rid") <= SECURITY_MANDATORY_LOW_RID;
        if (shell_) state_->shell_sandbox = restricted;
        else if (!popup_) state_->content_sandbox = restricted;
        token->SetString("role", shell_ ? "shell" : popup_ ? "popup" : "content");
        state_->Record("renderer_token", token);
      }
      return true;
    }
    return router_->OnProcessMessageReceived(browser, frame, source, message);
  }

void Client::OfferProtectedMedia(CefRefPtr<CefBrowser> browser, const std::string& url) {
    const auto session = state_->session;
    const auto* service = red::ProtectedMediaForUrl(url);
    if (!service || !session || state_->private_window) return;
    const char* skipped = !state_->embedded ? "embedded" :
        !state_->content || state_->content->GetIdentifier() != browser->GetIdentifier() ? "background" :
        !session->protected_media_installer || !session->protected_media ? "unavailable" :
        session->protected_media->Available() ? "installed" :
        session->protected_media_offered.contains(service->id) ? "offered" : nullptr;
    auto details = CefDictionaryValue::Create();
    details->SetString("service", service->id);
    if (skipped) { details->SetString("skipped", skipped); state_->Record("protected_media_offer", details); return; }
    session->protected_media_offered.insert(service->id);
    state_->Record("protected_media_offer", details);
    // The window's modal offers the install; a toast points to Settings when the modal cannot open now.
    if (state_->panel_popup && state_->panel_popup->OfferProtectedMedia(service->title, url)) return;
    const auto text = red::InterfaceTextWithName(session->interface_locale, red::InterfaceMessage::WindowProtectedMediaOffer, service->title);
    state_->embedded->Notify("protected", CefString(text).ToWString(), {}, L"", 7000);
  }

void Client::OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int status) {
    if (!shell_ && !popup_ && !foreign_ && !internal_page_) red::OnProtocolsProbeFrame(state_, browser, frame->GetURL().ToString(), frame->IsMain());
    if (!frame->IsMain()) return;
    if (page_load_trace_) CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
      if (auto state = weak.lock()) red::SamplePageLoad(state, page);
    }, std::weak_ptr<State>(state_), browser), 200);
    if (foreign_) { ResolveForeign(browser, frame->GetURL().ToString()); return; }
    // Red's UI never zooms (the UI blocks Ctrl+wheel); undo a zoom level saved
    // for its origin before that, which every Red UI surface shares. Only when
    // it differs: resetting on every load broke the shell's navigation requests.
    if (shell_) {
      const auto host = browser->GetHost();
      auto zoom = CefDictionaryValue::Create(); zoom->SetDouble("level", host->GetZoomLevel()); zoom->SetDouble("default", host->GetDefaultZoomLevel());
      zoom->SetString("url", frame->GetURL().ToString()); state_->Record("shell_zoom", zoom);
      if (std::abs(host->GetZoomLevel() - host->GetDefaultZoomLevel()) > 1e-6) host->SetZoomLevel(host->GetDefaultZoomLevel());
    }
    RestoreContentStack(state_);
    if (!shell_ && !popup_ && state_->workspace) state_->workspace->OnLoadFinished(browser);
    if (!shell_ && !popup_ && !internal_page_) {
      if ((!state_->probe || state_->menu_translate_offer) && status >= 200 && status < 300)
        red::CheckPageTranslationOffer(state_, browser);
      else red::CancelPageTranslationCheck(state_, browser);
    }
    if (!shell_ && !popup_ && !internal_page_) OfferProtectedMedia(browser, frame->GetURL().ToString());
    if (!shell_ && !popup_ && !foreign_ && !internal_page_) red::OnGoogleIntegrationsProbeLoad(state_,browser);
    if (!shell_ && !popup_ && !foreign_ && !internal_page_) red::OnLiveFoldersProbeLoad(state_,browser);
    if (!shell_ && !popup_ && !foreign_ && !internal_page_) red::ScheduleIntegrationLiveCheck(state_,browser);
    auto details = CefDictionaryValue::Create();
    details->SetInt("http_status", status);
    details->SetString("role", shell_ ? "shell" : popup_ ? "popup" : "content");
    details->SetInt("browser_id", browser->GetIdentifier());
    state_->Record("load_end", details);
    if (!shell_ && !popup_ && state_->tabs) state_->tabs->OnLoad(browser, status);
    if (!shell_ && !popup_ && !internal_page_) red::InstallVideoPipButton(state_, browser);
    if (!shell_ && !popup_ && !internal_page_) red::InstallBoosts(state_, browser);
    // Library → Boosts → Edit: the editor opens once the site is on screen (windows/boost_library.cpp).
    if (!shell_ && !popup_ && !internal_page_) red::OpenPendingBoostEditor(state_, browser);
    // Before the status check: a kept profile may open on a page that is refused.
    if (!shell_ && !popup_ && !foreign_ && !internal_page_) red::OnWatchProbeLoad(state_, browser);
    if (!shell_ && !popup_ && status >= 200 && status < 400) {
      if (state_->history && !foreign_) {
        const auto url = frame->GetURL().ToString();
        const auto profile = red::ProfileForBrowser(state_,browser);
        const auto history = profile ? profile->history : state_->history;
        if (!state_->private_window && !red::IsReaderUrl(url)) { history->RecordVisit(url, url == title_url_ ? title_ : ""); visit_url_ = url; }
        red::OnPrivateProbeLoad(state_, url);
        red::OnLittleWindowProbeLoad(state_, url);
        red::OnHistoryProbeLoad(state_, browser, url);
        red::OnTabActionsProbeLoad(state_, url);
        red::OnAudibleProbeLoad(state_, browser, url);
        red::OnReaderProbeLoad(state_, browser, url);
        red::OnEaselProbeLoad(state_, browser, url);
        red::OnEaselBoardProbeLoad(state_, browser, url);
        red::OnVideoFramesProbeLoad(state_, browser, url);
        red::OnWebAudioProbeLoad(state_, browser, url);
        red::OnTabVolumeProbeLoad(state_, browser, url);
        red::OnPipProbeLoad(state_, browser, url);
        red::OnSplitProbeLoad(state_, url);
        red::OnCaptureMuteProbeLoad(state_, browser, url);
        red::OnThemeProbeLoad(state_, url);
        red::OnSpacesProbeLoad(state_, url);
        red::OnUaBrandProbeLoad(state_, browser, url);
        red::OnBoostProbeLoad(state_, browser, url);
        red::OnMenuProbeLoad(state_, url);
        red::OnPinProbeLoad(state_, url);
        red::OnLinkHeadersProbeLoad(state_, browser, url);
        red::OnDownloadsPageProbeLoad(state_, browser, url);
        red::OnExtensionPopupProbeLoad(state_, url);
        red::OnCloseMotionProbeLoad(state_, url);
        red::OnSidebarPeekProbeLoad(state_, url);
        red::OnSidebarPerfProbeLoad(state_, url);
      }
      state_->content_loaded = true;
      if (state_->content && state_->content->GetIdentifier() == browser->GetIdentifier()) {
        red::StartFullscreenProbe(state_, browser);
        red::StartPermissionsProbe(state_, browser);
        red::StartSiteProbe(state_, browser);
      }
      ++state_->content_loads;
      if (state_->probe_navigation && state_->content_loads == 1) {
        auto shell_browser = state_->browsers.find(state_->shell_id.load());
        if (shell_browser != state_->browsers.end())
          shell_browser->second->GetMainFrame()->ExecuteJavaScript(
              "document.querySelector('form').requestSubmit()", std::string(red::kUiUrl), 0);
      }
    }
    if (!shell_ && state_->probe) {
      // Fixed diagnostic code only; never evaluate an IPC-supplied script.
      frame->ExecuteJavaScript("console.info('RED_PROBE_BRIDGE:' + typeof window.cefQuery)", frame->GetURL(), 0);
    }
  }

void Client::OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode code,
                   const CefString&, const CefString&) {
    if (!frame->IsMain() || code == ERR_ABORTED) return;
    if (!shell_ && !popup_ && !foreign_ && !internal_page_) red::CancelPageTranslationCheck(state_, browser);
    auto details = CefDictionaryValue::Create();
    details->SetString("role", shell_ ? "shell" : "content");
    details->SetInt("code", code);
    state_->Record("load_error", details);
  }

bool Client::OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t severity,
      const CefString& message, const CefString&, int) {
    if (state_->probe && shell_ && state_->live_folders_probe && message.ToString().starts_with("RED_LIVE:")) {
      const auto parsed = CefParseJSON(message.ToString().substr(9), JSON_PARSER_RFC);
      if (parsed && parsed->GetType() == VTYPE_DICTIONARY) {
        const auto data = parsed->GetDictionary();
        state_->Record("live_folders_dom", data);
        if (data->GetString("step") == "pointer") red::OnLiveFolderRowBounds(state_, browser, data);
      }
    }
    if (state_->probe && shell_ && !state_->protocols_probe.empty() && message == "RED_PROTOCOLS_LOCAL_ICON:pdf")
      state_->Record("protocols_local_pdf_icon");
    if (state_->probe && state_->menu_probe && CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-menu") == "library") {
      if (shell_ && state_->library_open && message == "RED_LIBRARY_RESIZE" && state_->window) {
        auto bounds = state_->window->GetBounds(); bounds.width = bounds.width >= 800 ? 752 : 920;
        state_->window->SetBounds(bounds);
      }
      if (shell_ && state_->library_open && message == "RED_LIBRARY_BOARD_SIZE" && state_->window) {
        auto bounds = state_->window->GetBounds(); bounds.width = 1200;
        state_->window->SetBounds(bounds);
      }
      if (shell_ && state_->library_open && message.ToString().starts_with("RED_LIBRARY_PREVIEW:")) {
        const auto name = message.ToString().substr(20);
        if (name == "spaces" || name == "archive" || name == "downloads" || name == "routes" || name == "editor")
          library_captures_[name] = red::CaptureShell(browser, state_->evidence_directory / ("library-" + name + ".png"));
      }
      if (shell_ && message == "RED_LIBRARY_LAYOUT_DONE" && state_->content && state_->embedded) {
        auto data = CefDictionaryValue::Create();
        data->SetBool("native_bounds", state_->embedded->ActiveMatchesBounds());
        data->SetBool("native_input", state_->embedded->ActiveOwnsInputArea());
        data->SetBool("foreground", state_->window && GetForegroundWindow() == state_->window->GetWindowHandle());
        data->SetBool("page_keyboard", red::BrowserOwnsKeyboard(state_, state_->content));
        state_->Record("library_layout", data);
        const auto frame = state_->content->GetMainFrame();
        frame->ExecuteJavaScript("console.info('RED_LIBRARY_FORM:'+ (document.getElementById('library-fixture')?.value==='unsaved'));", frame->GetURL(), 0);
      }
      if (!shell_ && state_->content && browser->IsSame(state_->content) && message.ToString().starts_with("RED_LIBRARY_FORM:"))
        state_->Record(message == "RED_LIBRARY_FORM:true" ? "library_form_preserved" : "library_form_lost");
      if (shell_ && message.ToString().starts_with("RED_LIBRARY_GLIDE:")) {
        auto data = CefDictionaryValue::Create(); data->SetString("trace", message.ToString().substr(18, 8000));
        state_->Record("library_shell_glide", data);
      }
      if (shell_ && message.ToString().starts_with("RED_LIBRARY_RESULT:")) {
        auto data = CefDictionaryValue::Create(); data->SetString("result", message.ToString().substr(19, 400));
        state_->Record("library_result", data);
        state_->menu_done = message == "RED_LIBRARY_RESULT:pass";
      }
    }
    if (state_->probe && state_->menu_translate_offer && shell_ && message.ToString().starts_with("RED_TRANSLATION_OFFER:")) {
      const bool passed = message == "RED_TRANSLATION_OFFER:pass";
      auto data = CefDictionaryValue::Create(); data->SetBool("passed", passed); state_->Record("translation_offer_probe", data);
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<red::State> weak) {
        if (const auto state = weak.lock()) state->menu_done = true;
      }, std::weak_ptr<red::State>(state_)), passed ? 1200 : 0);
    }
    if (state_->probe && state_->sidebar_peek_probe && shell_ && message.ToString().starts_with("RED_PEEK:")) {
      auto data = CefDictionaryValue::Create(); data->SetString("result", message.ToString().substr(9, 1000)); state_->Record("peek_document", data);
    }
    if(state_->probe&&state_->link_headers_minimize&&shell_&&message.ToString().starts_with("RED_SIDEBAR_RESTORE:")){
      const auto value=CefParseJSON(message.ToString().substr(20),JSON_PARSER_RFC);
      if(value&&value->GetType()==VTYPE_DICTIONARY)state_->Record("sidebar_restore_dom",value->GetDictionary()->Copy(false));
    }
    if(state_->theme_preview_probe&&shell_&&message.ToString().starts_with("RED_THEME_PREVIEW:")) {
      const auto value=CefParseJSON(message.ToString().substr(18),JSON_PARSER_RFC);
      const bool passed=value&&value->GetType()==VTYPE_DICTIONARY&&value->GetDictionary()->GetBool("passed");
      if(value&&value->GetType()==VTYPE_DICTIONARY)state_->Record("theme_preview_shell",value->GetDictionary()->Copy(false));
      state_->theme_preview_checks=passed;state_->theme_done=true;
    }
    if (state_->probe && shell_ && severity >= LOGSEVERITY_ERROR) {
      auto data = CefDictionaryValue::Create(); data->SetString("message", message.ToString().substr(0, 1024));
      state_->Record("probe_shell_error", data);
    }
    if (state_->probe && !shell_ && message.ToString().find("chrome-extension://") != std::string::npos) {
      // Diagnostic for extension resource loading; fixed-size excerpt only.
      auto data = CefDictionaryValue::Create(); data->SetString("message", message.ToString().substr(0, 400));
      data->SetInt("severity", severity); state_->Record("page_extension_console", data);
    }
    red::ObserveExtensionProbe(state_, browser, message.ToString());
    if (!shell_) red::ObserveExtensionActionProbe(state_, message.ToString());
    if (!shell_) red::ObserveUaBrandProbe(state_, message.ToString());
    if (!shell_) red::ObserveBoostProbe(state_, message.ToString());
    red::ObserveOrganizationProbe(state_, browser, message.ToString());
    red::ObserveBrowsingProbe(state_, browser, message.ToString());
    if (!shell_ && !popup_) red::ObserveFullscreenProbe(state_, browser, message.ToString());
    if (!shell_ && !popup_) red::ObservePermissionsProbe(state_, browser, message.ToString());
    if (!shell_ && !popup_) red::ObserveSiteProbe(state_, browser, message.ToString());
    red::ObserveHistoryProbe(state_, message.ToString());
    red::ObserveAudibleProbe(state_, message.ToString());
    if (!shell_) red::ObserveVideoFramesProbe(state_, message.ToString());
    if (!shell_) red::ObserveWebAudioProbe(state_, message.ToString());
    if (!shell_) red::ObservePipProbe(state_, message.ToString());
    red::ObserveDownloadsPageProbe(state_, message.ToString());
    red::ObserveEaselBoardProbe(state_, message.ToString());
    if (shell_) red::ObserveCloseMotionProbe(state_, message.ToString());
    if (shell_) red::ObserveSidebarPerfProbe(state_, message.ToString());
    red::ObserveLifecycleProbe(state_, browser, message.ToString());
    if (state_->lifecycle_probe && shell_ && message == "RED_LIFE:capture-crash")
      lifecycle_capture_ = red::CaptureShell(browser, state_->evidence_directory / "crash.png");
    if (state_->tabs) state_->tabs->OnConsole(browser, message.ToString());
    if (state_->probe && !shell_ && message == "RED_PROBE_BRIDGE:undefined") {
      if (!popup_) state_->content_bridge_absent = true;
      state_->Record(popup_ ? "popup_bridge_absent" : "content_bridge_absent");
    }
    if (state_->probe && state_->input_probe && shell_ && message.ToString().starts_with("RED_HINT:")) {
      const auto value = CefParseJSON(message.ToString().substr(9), JSON_PARSER_RFC);
      if (value && value->GetType() == VTYPE_DICTIONARY) state_->Record("toolbar_hint_targets", value->GetDictionary());
    }
    if (state_->probe && shell_ && message == "RED_PROBE_IPC_REJECTIONS:pass") {
      if (state_->input_probe) red::ProbeToolbarHints(browser, CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-input"));
      state_->ipc_rejections = true;
      state_->Record("ipc_rejections_pass");
    }
    if (state_->downloads_probe && shell_ && message.ToString().starts_with("RED_LIBRARY_PREVIEW:downloads")) {
      const auto name = message.ToString().substr(20);
      if (name == "downloads" || name == "downloads-filter" || name == "downloads-menu")
        library_captures_[name] = red::CaptureShell(browser, state_->evidence_directory / ("library-" + name + ".png"));
    }
    if (state_->downloads_probe && shell_ && message.ToString().starts_with("RED_LIBRARY_DOWNLOADS:")) {
      auto parsed = CefParseJSON(message.ToString().substr(22), JSON_PARSER_RFC);
      if (parsed && parsed->GetType() == VTYPE_DICTIONARY) state_->Record("library_downloads", parsed->GetDictionary());
    }
    if (state_->downloads_probe && shell_ && message == "RED_DOWNLOADS:pass") { state_->downloads_checks = true; state_->Record("downloads_checks_pass"); }
    if (state_->workspace_probe && shell_ && message.ToString().starts_with("RED_SIDEBAR_RESIZE_COST:")) {
      auto data = CefDictionaryValue::Create(); data->SetString("result", message.ToString().substr(24, 2000));
      state_->Record("sidebar_resize_cost", data);
    }
    if (state_->workspace_probe && shell_ && message == "RED_WORKSPACE_CHECKS:pass") {
      state_->workspace_checks = true; state_->Record("workspace_checks_pass");
      red::SignalWorkspaceProbeReady(state_);
    }
    return false;
  }

bool Client::PassesResizeBorder(HWND window, LPARAM lparam) {
    static thread_local bool asking = false;
    const HWND root = GetAncestor(window, GA_ROOT);
    if (asking || !root || root == window) return false;
    asking = true;
    const LRESULT hit = SendMessageW(root, WM_NCHITTEST, 0, lparam);
    asking = false;
    return hit >= HTLEFT && hit <= HTBOTTOMRIGHT;
  }

LRESULT CALLBACK Client::PageEdgeMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR) {
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, PageEdgeMessage, id);
    if (message == WM_NCHITTEST && PassesResizeBorder(window, lparam)) return HTTRANSPARENT;
    if (message == WM_LBUTTONDOWN || message == WM_POINTERDOWN) OnPagePointerDown(window, static_cast<int>(id));
    return DefSubclassProc(window, message, wparam, lparam);
  }

void Client::WatchPageEdges(HWND page, UINT_PTR id) {
    EnumChildWindows(page, [](HWND child, LPARAM value) -> BOOL {
      SetWindowSubclass(child, PageEdgeMessage, static_cast<UINT_PTR>(value), 0);
      return TRUE;
    }, static_cast<LPARAM>(id));
  }

void Client::OnPagePointerDown(HWND window, int id) {
    const auto owner = PageClients().find(id);
    if (owner == PageClients().end()) return;
    const auto& state = owner->second->state_;
    if (!state->window || !state->ui_editing || state->keyboard_target != state->shell_id) return;
    const HWND root = state->window->GetWindowHandle();
    if (GetAncestor(window, GA_ROOT) != root || GetForegroundWindow() != root) return;
    const auto shell = state->browsers.find(state->shell_id);
    if (shell == state->browsers.end()) return;
    // A page can already own CEF focus while the browser shell still has a
    // DOM selection. The pointer message identifies the actual page click.
    if (state->devtools_regression) state->Record("developer_address_page_pointer");
    shell->second->GetMainFrame()->ExecuteJavaScript(
        "{const e=document.activeElement;if(e instanceof HTMLInputElement&&e.closest('.developer-toolbar'))e.blur();}",
        std::string(red::kUiUrl), 0);
  }

LRESULT CALLBACK Client::PageWindowMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                             UINT_PTR id, DWORD_PTR) {
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, PageWindowMessage, id);
    if (message == WM_NCHITTEST && PassesResizeBorder(window, lparam)) return HTTRANSPARENT;
    if (message == WM_WINDOWPOSCHANGED) WatchPageEdges(window, id);
    if (message == WM_LBUTTONDOWN || message == WM_POINTERDOWN ||
        (message == WM_PARENTNOTIFY && (LOWORD(wparam) == WM_LBUTTONDOWN || LOWORD(wparam) == WM_POINTERDOWN)))
      OnPagePointerDown(window, static_cast<int>(id));
    if (message == WM_WINDOWPOSCHANGING) {
      auto& position = *reinterpret_cast<WINDOWPOS*>(lparam);
      if (position.flags == (SWP_NOACTIVATE | SWP_NOZORDER)) {
        const auto client = PageClients().find(static_cast<int>(id));
        if (client != PageClients().end() && client->second->state_->embedded)
          client->second->state_->embedded->KeepFullscreenPageInClient(static_cast<int>(id), window, position);
      }
      // Chrome's Activate() requests this exact z-order change. Video PiP uses
      // it to return to its opener. Sol's layout changes all use SWP_NOACTIVATE.
      if (position.hwndInsertAfter == HWND_TOP && position.flags == (SWP_NOMOVE | SWP_NOSIZE)) {
        const auto client = PageClients().find(static_cast<int>(id));
        if (client == PageClients().end() || !client->second->state_->workspace ||
            (client->second->state_->menu_popup && client->second->state_->menu_popup->handing_off_focus()) ||
            client->second->state_->workspace->NativePageActivationPending())
          return DefSubclassProc(window, message, wparam, lparam);
        const auto& state = client->second->state_;
        // Check before posting too: the cold switch may finish before the task runs.
        if (state->embedded && state->embedded->BlocksPageActivation(static_cast<int>(id)))
          return DefSubclassProc(window, message, wparam, lparam);
        const auto& content = state->content;
        const bool was_selected = content && content->GetIdentifier() == static_cast<int>(id);
        const bool visible = IsWindowVisible(window);
        const bool enabled = IsWindowEnabled(window);
        CefPostTask(TID_UI, base::BindOnce([](int id, HWND window, bool was_selected, bool visible, bool enabled) {
          const auto client = PageClients().find(id);
          if (client == PageClients().end()) return;
          // Resolve the current owner after native activation unwinds. The
          // same page and client can move live to another Sol window.
          const auto state = client->second->state_;
          const auto page = state->browsers.find(id);
          if (!state->workspace || !state->window || !state->embedded || page == state->browsers.end() || !page->second->IsValid() ||
              page->second->GetHost()->GetWindowHandle() != window ||
              GetAncestor(window, GA_ROOT) != state->window->GetWindowHandle()) return;
          // A departing tab can stay visible as a backdrop. Chrome's focus
          // changes during that handoff must not select it again.
          const bool selected = state->content && state->content->GetIdentifier() == id;
          if (was_selected && !selected) return;
          if (visible && !selected && (!enabled || !state->embedded->IsSplitPage(id))) return;
          state->workspace->OnPageActivationRequested(id);
        }, static_cast<int>(id), window, was_selected, visible, enabled));
      }
    }
    return DefSubclassProc(window, message, wparam, lparam);
  }

void Client::OnForeignCreated(CefRefPtr<CefBrowser> browser) {
    // Chrome put the page in a separate normal window. Keep it out of sight;
    // never reparent it. Its address is reopened as a workspace page instead.
    foreign_root_ = GetAncestor(browser->GetHost()->GetWindowHandle(), GA_ROOT);
    if (foreign_root_) {
      // Off-screen as well as hidden: if Chrome shows it again before our
      // re-hide runs, nothing appears on any monitor.
      state_->suppressed_windows.insert(foreign_root_);
      // Tool-window style: a later show creates no taskbar button either.
      SetWindowLongPtrW(foreign_root_, GWL_EXSTYLE, (GetWindowLongPtrW(foreign_root_, GWL_EXSTYLE) | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW);
      SetWindowPos(foreign_root_, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
      ShowWindow(foreign_root_, SW_HIDE);
    }
    const bool content_profile = browser->GetHost()->GetRequestContext()->IsSharingWith(state_->WebContext()) ||
        red::ProfileForBrowser(state_,browser) != nullptr;
    auto details = CefDictionaryValue::Create();
    details->SetInt("browser_id", browser->GetIdentifier()); details->SetBool("content_profile", content_profile);
    details->SetString("root", std::to_string(reinterpret_cast<uintptr_t>(foreign_root_)));
    state_->Record("foreign_browser_created", details);
    if (!content_profile) { foreign_profile_rejected_ = true; ResolveForeign(browser, "", true); return; }
    ResolveForeign(browser, MainUrl(browser));
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<Client> self, CefRefPtr<CefBrowser> browser) {
      // The browser may already be closed; then it was resolved before.
      if (!self->foreign_resolved_) self->ResolveForeign(browser, MainUrl(browser), true);
    }, CefRefPtr<Client>(this), browser), 5000);
  }

std::string Client::MainUrl(CefRefPtr<CefBrowser> browser) {
    const auto frame = browser->GetMainFrame();
    return frame ? frame->GetURL().ToString() : "";
  }

void Client::ResolveForeign(CefRefPtr<CefBrowser> browser, const std::string& url, bool settled) {
    if (foreign_resolved_) return;
    auto kind = foreign_profile_rejected_ ? red::ForeignPage::Reject : red::ClassifyForeignPage(url);
    if (kind == red::ForeignPage::Wait) { if (!settled) return; kind = red::ForeignPage::Reject; }
    foreign_resolved_ = true;
    CefPostTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state, CefRefPtr<CefBrowser> browser,
                                          red::ForeignPage kind, std::string url, bool wrong_profile) {
      std::string outcome = "rejected";
      if (state->workspace && !wrong_profile) {
        if (kind == red::ForeignPage::NewTab) {
          // After a store install Chrome opens a new tab page only to host its
          // "added" bubble. The preference update can trail the window, so
          // decide shortly afterwards.
          outcome = "new_tab";
          CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
            auto state = weak.lock();
            if (!state || !state->workspace) return;
            const bool after_install = state->last_extension_install_ms && GetTickCount64() - state->last_extension_install_ms < 15000;
            state->Record(after_install ? "install_new_tab_dropped" : "foreign_new_tab_opened");
            if (!after_install) state->workspace->OpenNewTab();
          }, std::weak_ptr<State>(state)), 1500);
        }
        else if (kind == red::ForeignPage::Passwords) {
          // Chrome's save-bubble footer navigates directly, bypassing Chrome
          // command callbacks. Reopen only the manager in the actual source
          // profile; never adopt chrome:// into a workspace or fall back to
          // whichever Space happens to be active now.
          if(const auto profile=red::ProfileForBrowser(state,browser))
            if(red::ShowPasswords(state,profile->id,url.starts_with("chrome://password-manager/settings")))outcome="password_manager";
        }
        else if (kind == red::ForeignPage::Adopt) {
          // A spanning extension runs in the main profile even for a private window, so
          // Chrome puts the tabs its popup opens there. Open a website in the private
          // window whose popup asked for it (nothing loaded yet; see OnBeforeBrowse).
          if (red::HasWebScheme(url) && state->session)
            for (const auto& window : state->session->Windows())
              if (window->private_window && window->workspace && window->window && window->extension_popup &&
                  window->extension_popup->recently_open()) {
                window->workspace->OpenLink(url, true);
                window->window->Activate();
                state->Record("foreign_private_link");
                outcome = "private_window";
                break;
              }
          if (outcome == "private_window") { browser->GetHost()->CloseBrowser(true); return; }
          const auto profile = red::ProfileForBrowser(state,browser);
          if (state->workspace->AdoptExtensionPage(url,profile ? profile->id : state->active_profile)) outcome = "adopted";
        }
      }
      // A page from the Shell profile is closed silently: the user cannot act
      // on it, and the Shell profile guard handles the underlying violation.
      if (state->workspace && outcome == "rejected" && !wrong_profile)
        state->workspace->Notify(kind == red::ForeignPage::Passwords ? "Could not open the password manager for this profile." :
            kind == red::ForeignPage::Adopt ? "An extension tried to open a page while tabs were busy. Try again." :
            "An extension tried to open a page Sol does not support, so it was blocked.");
      auto details = CefDictionaryValue::Create();
      details->SetInt("browser_id", browser->GetIdentifier()); details->SetString("outcome", outcome);
      CefURLParts parts; details->SetString("scheme", CefParseURL(url, parts) ? CefString(&parts.scheme).ToString() : "");
      if (state->probe) details->SetString("url", url.substr(0, 1024));
      state->Record("foreign_browser_resolved", details);
      if (auto host = browser->GetHost()) host->CloseBrowser(true);
    }, state_, browser, kind, url, foreign_profile_rejected_));
  }

CefRefPtr<CefClient> CreateBrowserClient(std::shared_ptr<State> state, bool shell, std::string node_id, bool popup,
                                         std::pair<int, int> reservation, bool foreign, bool internal_page) {
  return new Client(std::move(state), shell, std::move(node_id), popup, reservation, foreign, internal_page);
}

bool HasPageClient(int browser_id) {
  return PageClients().contains(browser_id);
}

void RetargetPageClient(int browser_id, std::shared_ptr<State> state, std::string node_id) {
  PageClients()[browser_id]->Retarget(std::move(state), std::move(node_id));
}
}  // namespace red::main_detail
