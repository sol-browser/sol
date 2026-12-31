#include "app/browser_client_impl.h"

#include <windows.h>
#include <string_view>

#include "app/browsing_profiles.h"
#include "app/session.h"
#include "app/state.h"
#include "app/theme.h"
#include "downloads/download_manager.h"
#include "downloads/downloads_page.h"
#include "downloads/screenshots.h"
#include "easels/easel_commands.h"
#include "extensions/extension_catalog.h"
#include "history/history_commands.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/views/cef_window.h"
#include "interface_strings.h"
#include "navigation/file_url.h"
#include "site/site_settings.h"
#include "translation/page_translator.h"
#include "trust_policy.h"
#include "windows/boost_library.h"
#include "windows/browser_identity.h"
#include "windows/clipboard.h"
#include "windows/command_bar.h"
#include "windows/device_emulation.h"
#include "windows/devtools_dock.h"
#include "windows/embedded_content.h"
#include "windows/extension_popup.h"
#include "windows/focus.h"
#include "windows/main_menu.h"
#include "windows/main_window.h"
#include "windows/page_menu.h"
#include "windows/page_zoom.h"
#include "windows/panel_popup.h"
#include "windows/settings_window.h"
#include "windows/sidebar_actions.h"
#include "windows/sidebar_menu.h"
#include "windows/sidebar_peek.h"
#include "windows/top_bar_reveal.h"
#include "windows/workspace_layout.h"

namespace red::main_detail {

bool Client::OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      int64_t query_id, const CefString& request, bool persistent,
      CefRefPtr<CefMessageRouterBrowserSide::Callback> callback) {
    if (internal_page_) {
      // Only a registered internal tab, main frame, exact URL; each page has its own methods only.
      if (!red::IsInternalPageUi(state_->internal_pages.contains(browser->GetIdentifier()), frame->IsMain(), frame->GetURL().ToString())) {
        callback->Failure(403, "Unauthorized caller"); return true;
      }
      const auto page_url = frame->GetURL().ToString();
      const bool easel = page_url == red::kEaselsUrl || !red::EaselIdFromUrl(page_url).empty();
      if (request.length() > (easel ? red::kMaxEaselRequest : 8192) || persistent) { callback->Failure(400, "Invalid page request"); return true; }
      auto parsed = CefParseJSON(request, JSON_PARSER_RFC);
      auto dict = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
      if (!dict || dict->GetType("method") != VTYPE_STRING ||
          !(easel ? red::HandleEaselCommand(state_, browser, page_url, dict->GetString("method").ToString(), dict, callback)
              : page_url == red::kHistoryUrl
              ? red::HandleHistoryCommand(state_, dict->GetString("method").ToString(), dict, callback, {}, red::ProfileForBrowser(state_,browser))
              : red::HandleDownloadsPageCommand(state_, dict->GetString("method").ToString(), dict, callback, red::ProfileForBrowser(state_,browser), browser)))
        callback->Failure(403, "Not a command of this page");
      return true;
    }
    if (!red::IsTrustedUi(browser->GetIdentifier(), state_->shell_id.load(),
                         frame->IsMain(), frame->GetURL().ToString())) {
      callback->Failure(403, "Unauthorized caller");
      return true;
    }
    if (request.length() > 65536) { callback->Failure(413, "Request too large"); return true; }
    auto parsed = CefParseJSON(request, JSON_PARSER_RFC);
    auto dict = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
    if (!dict || dict->GetType("method") != VTYPE_STRING) {
      callback->Failure(400, "Invalid command"); return true;
    }
    auto method = dict->GetString("method").ToString();
    if (request.length() > 8192 && method != "library.saveRoutes") { callback->Failure(413, "Request too large"); return true; }
    // A passive tooltip check must not raise the native page stack.
    if (method == "toolbar.hint") {
      const int result = !persistent && state_->workspace && state_->embedded
          ? state_->embedded->ToolbarHintQuery(browser, dict) : -1;
      if (result < 0) callback->Failure(400, "Invalid toolbar hint");
      else callback->Success(std::to_string(result));
      return true;
    }
    if (method == "workspace.sidebarHovered" || method == "workspace.pointerGuard")
      return red::HandleSidebarAction(state_, browser, method, dict, persistent, callback);
    // Passive as well (sent after layout changes): it must not raise the native page stack.
    if (method == "workspace.addressAnchor") {
      // The docked sidebar header's address field (sidebar address layout), or none (width 0):
      // the command bar opens over it. Trusted shell only; checked against the window.
      const bool numbers = dict->GetType("x") == VTYPE_INT && dict->GetType("y") == VTYPE_INT &&
          dict->GetType("width") == VTYPE_INT && dict->GetType("height") == VTYPE_INT;
      const auto bounds = state_->window ? state_->window->GetClientAreaBoundsInScreen() : CefRect();
      if (!state_->workspace || persistent || dict->GetSize() != 5 || !numbers || dict->GetInt("x") < 0 || dict->GetInt("y") < 0 ||
          dict->GetInt("width") < 0 || dict->GetInt("height") < 0 || dict->GetInt("height") > 80 ||
          dict->GetInt("x") + dict->GetInt("width") > bounds.width || dict->GetInt("y") + dict->GetInt("height") > bounds.height) {
        callback->Failure(400, "Invalid address anchor"); return true;
      }
      if (dict->GetInt("width") > 0 && dict->GetInt("height") > 0)
        state_->address_anchor = CefRect(dict->GetInt("x"), dict->GetInt("y"), dict->GetInt("width"), dict->GetInt("height"));
      else state_->address_anchor.reset();
      callback->Success("{}"); return true;
    }
    // The page card started its half of a Library glide (passive as well): the
    // page edge starts on the card's clock (WorkspaceController::BeginRail).
    if (method == "library.glideStarted") {
      if (!state_->workspace || persistent || dict->GetSize() != 3 || dict->GetType("id") != VTYPE_INT ||
          dict->GetType("elapsed") != VTYPE_INT) { callback->Failure(400, "Invalid Library glide"); return true; }
      state_->workspace->StartLibraryGlide(dict->GetInt("id"), dict->GetInt("elapsed"));
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    RestoreContentStack(state_);
    if (red::HandleUiFocus(state_, browser, method, dict->GetSize(), persistent, callback)) return true;
    if (method == "workspace.sidebarResizeHovered") {
      // Trusted shell only (checked above). Never expose global pointer
      // coordinates or rely on DOM mouse-leave across native child HWNDs.
      if (!state_->workspace || persistent || dict->GetSize() != 2 || dict->GetType("width") != VTYPE_INT ||
          (dict->GetInt("width") != 2 && dict->GetInt("width") != 8)) {
        callback->Failure(400, "Invalid sidebar hover request"); return true;
      }
      bool hovered = false;
      if (state_->window && state_->sidebar_visible && !state_->window->IsMinimized() && !state_->window->IsFullscreen()) {
        const HWND root = state_->window->GetWindowHandle();
        POINT cursor{}; RECT client{};
        if (GetCursorPos(&cursor) && GetClientRect(root, &client) && GetAncestor(WindowFromPoint(cursor), GA_ROOT) == root && ScreenToClient(root, &cursor)) {
          const float scale = state_->window->GetDisplay()->GetDeviceScaleFactor();
          const int width = red::SidebarWidth(state_->sidebar_width, state_->window->GetClientAreaBoundsInScreen().width);
          const int left = static_cast<int>((width + red::kContentInset - dict->GetInt("width")) * scale + .5f);
          hovered = cursor.x >= left && cursor.x < static_cast<int>((width + red::kContentInset) * scale + .5f) &&
              cursor.y >= static_cast<int>(red::WorkspaceTop(state_->sidebar_address) * scale + .5f) && cursor.y < client.bottom - static_cast<int>(8 * scale + .5f);
        }
      }
      if (state_->input_probe) {
        auto details = CefDictionaryValue::Create(); details->SetBool("hovered", hovered);
        state_->Record("sidebar_resize_pointer_checked", details);
      }
      callback->Success(hovered ? "true" : "false"); return true;
    }
    if (const auto menu = red::SidebarMenuMethod(method)) {
      // A Library column names its Space; the sidebar's menu is for the one on screen.
      const bool targeted = *menu == red::SidebarMenuKind::Space && dict->HasKey("space");
      if (!state_->sidebar_menu || persistent || dict->GetSize() != (targeted ? 5U : 4U) || dict->GetType("id") != VTYPE_STRING ||
          (dict->GetString("id").length() != 36 && !dict->GetString("id").empty()) || dict->GetType("x") != VTYPE_INT || dict->GetType("y") != VTYPE_INT ||
          (targeted && (dict->GetType("space") != VTYPE_STRING || dict->GetString("space").length() != 36))) {
        callback->Failure(400, "Invalid sidebar menu request"); return true;
      }
      state_->sidebar_menu->Open(dict->GetString("id"), dict->GetInt("x"), dict->GetInt("y"), query_id, callback, nullptr, *menu,
                                 targeted ? dict->GetString("space").ToString() : std::string()); return true;
    }
    if (method == "probe.contextMenuSelect" && state_->probe && state_->sidebar_menu && !persistent && (state_->organization_probe ||
        (state_->menu_probe && state_->library_open && CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-menu") == "library"))) {
      const auto action=dict->HasKey("action") ? dict->GetString("action").ToString() : "rename";
      if (dict->GetSize()!=(dict->HasKey("action") ? 2U : 1U) || (dict->HasKey("action") && dict->GetType("action")!=VTYPE_STRING) ||
          (action!="rename" && action!="removeFolder" && action!="editTheme")) { callback->Failure(400,"Invalid probe menu action"); return true; }
      if (!state_->sidebar_menu->ProbeSelect(action)) { callback->Failure(409, "Menu is not shown"); return true; }
      auto result = CefValue::Create(); result->SetDictionary(state_->workspace->Snapshot()); callback->Success(CefWriteJSON(result, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "probe.translationPanel" && state_->probe && state_->menu_translate_offer && state_->panel_popup && !persistent &&
        dict->GetSize() == 2 && dict->GetType("action") == VTYPE_STRING) {
      const auto action = dict->GetString("action").ToString();
      if (action == "activate" && state_->window && state_->content) {
        state_->window->Activate();
        red::FocusBrowser(state_->content);
        if (!red::PopupOwnerIsForeground(state_->window)) {
          state_->Record("translation_probe_foreground_unavailable");
          callback->Failure(409, "Test window is not in the foreground"); return true;
        }
      } else if (action == "shown" || action == "hidden") {
        if (state_->panel_popup->is_presented() != (action == "shown")) {
          callback->Failure(409, "Translation panel has not changed visibility"); return true;
        }
      } else if (action == "options" || action == "choose" || action == "original" || action == "never" || action == "settings" || action == "start")
        state_->panel_popup->ProbeClickSelector("[data-action=\"translation-" + action + "\"]");
      else if (action == "english") state_->panel_popup->ProbeClickSelector("[data-language=\"en\"]");
      else if (action == "excluded") {
        if (!state_->session || !state_->session->preferences ||
            !state_->session->preferences->Get().translation_excluded_sites.contains(red::SiteOrigin(state_->content))) {
          callback->Failure(409, "The site exclusion has not been saved"); return true;
        }
      } else if (action == "known") {
        if (!state_->session || !state_->session->preferences ||
            !state_->session->preferences->Get().translation_known_languages.contains("de")) {
          callback->Failure(409, "Known language has not been saved"); return true;
        }
        if (state_->settings_window) state_->settings_window->Close();
      } else if (action == "selectText" && state_->content) {
        const auto page = state_->content;
        page->GetMainFrame()->ExecuteJavaScript(
            "const r = document.createRange(); r.selectNodeContents(document.querySelector('#t')); getSelection().removeAllRanges(); getSelection().addRange(r);",
            page->GetMainFrame()->GetURL(), 0);
      } else if (action == "selectionMenu" && state_->content && state_->window) {
        state_->window->Activate();
        red::FocusBrowser(state_->content);
        auto host = state_->content->GetHost();
        for (const char* type : {"mousePressed", "mouseReleased"}) {
          auto input = CefDictionaryValue::Create(); input->SetString("type", type);
          input->SetDouble("x", 50); input->SetDouble("y", 32);
          input->SetString("button", "right"); input->SetInt("clickCount", 1);
          host->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", input);
        }
      } else if (action == "selectionPick" && state_->menu_popup && state_->menu_popup->is_open()) {
        state_->menu_popup->ProbeChoose(0, std::to_string(red::kTranslateSelectionMenu));
      } else if (action == "undo" && state_->content && state_->window) {
        state_->window->Activate();
        red::FocusBrowser(state_->content);
        if (!red::BrowserIsForeground(state_->content) || !red::BrowserOwnsKeyboard(state_, state_->content)) {
          callback->Failure(409, "The page does not own keyboard focus"); return true;
        }
        INPUT keys[4]{};
        for (auto& key : keys) key.type = INPUT_KEYBOARD;
        keys[0].ki.wVk = keys[3].ki.wVk = VK_CONTROL;
        keys[1].ki.wVk = keys[2].ki.wVk = 'Z';
        keys[2].ki.dwFlags = keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
        if (SendInput(4, keys, sizeof(INPUT)) != 4) { callback->Failure(409, "Could not send Ctrl+Z"); return true; }
      } else { callback->Failure(400, "Invalid translation panel probe action"); return true; }
      auto result = CefValue::Create(); result->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(result, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "probe.panelClick" && state_->probe && (state_->organization_probe || state_->downloads_probe) &&
        state_->panel_popup && !persistent && dict->GetSize() == 2 &&
        ((dict->GetType("text") == VTYPE_STRING && dict->GetString("text").length() <= 200) ||
         (dict->GetType("selector") == VTYPE_STRING && dict->GetString("selector").length() <= 200))) {
      // A selector does not depend on the interface language.
      if (dict->HasKey("selector")) state_->panel_popup->ProbeClickSelector(dict->GetString("selector"));
      else state_->panel_popup->ProbeClick(dict->GetString("text"));
      auto result = CefValue::Create(); result->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(result, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "probe.commandInput" && state_->probe && (state_->organization_probe || state_->browsing_probe) &&
        state_->command_bar && !persistent && dict->GetSize() == 2 && dict->GetType("url") == VTYPE_STRING && dict->GetString("url").length() <= 4096) {
      state_->command_bar->ProbeInput(dict->GetString("url"));
      auto result = CefValue::Create(); result->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(result, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "probe.commandCancel" && state_->probe && state_->browsing_probe && state_->command_bar &&
        !persistent && dict->GetSize() == 1) {
      state_->command_bar->ProbeCancel();
      auto result = CefValue::Create(); result->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(result, JSON_WRITER_DEFAULT)); return true;
    }
    if (state_->workspace && state_->workspace->WindowClosing() && method != "browser.getSnapshot" && method != "browser.subscribe") {
      callback->Failure(409, "Window is closing"); return true;
    }
    if (red::HandleSidebarAction(state_,browser,method,dict,persistent,callback)) return true;
    if (red::HandleEaselLibrary(state_, method, dict, persistent, callback)) return true;
    if (red::HandleBoostLibrary(state_, method, dict, persistent, callback)) return true;
    if (method == "library.getRoutes" || method == "library.saveRoutes") {
      const bool save = method == "library.saveRoutes";
      const auto preferences = state_->session ? state_->session->preferences : nullptr;
      if (!state_->library_open || !preferences || !preferences->error().empty()) {
        callback->Failure(409, "Library settings are unavailable"); return true;
      }
      if (persistent || dict->GetSize() != (save ? 3 : 1) || (save && dict->GetType("expectedRevision") != VTYPE_INT)) {
        callback->Failure(400, "Invalid link routing request"); return true;
      }
      const auto respond = [callback, preferences](int code, const std::string& error) {
        if (code) { callback->Failure(code, error); return; }
        auto value = CefValue::Create(); value->SetDictionary(preferences->LinkRoutingSnapshot());
        callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
      };
      if (save) preferences->SaveLinkRouting(dict->GetDictionary("routing"), dict->GetInt("expectedRevision"), respond);
      else respond(0, "");
      return true;
    }
    if (method == "workspace.openDroppedFiles") {
      // Files the OS drag carried into the shell (recorded natively in
      // OnDragEnter; the shell document never supplies paths).
      if (!state_->workspace || persistent || dict->GetSize() != 1) { callback->Failure(400, "Invalid drop command"); return true; }
      auto files = std::move(state_->shell_drop_files); state_->shell_drop_files.clear();
      if (files.empty()) { state_->Record("shell_drop_without_files"); callback->Failure(409, "Only files from this computer can be dropped here"); return true; }
      bool first = true;
      for (const auto& file : files) { state_->workspace->OpenFile(file, first); first = false; }
      auto data = CefDictionaryValue::Create(); data->SetInt("files", static_cast<int>(files.size())); state_->Record("shell_files_dropped", data);
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "navigation.copyLink") {
      if (!state_->workspace || persistent || dict->GetSize() != 1) {
        callback->Failure(400, "Invalid copy link command"); return true;
      }
      const auto snapshot = state_->workspace->Snapshot();
      if (!snapshot->GetBool("ready") || snapshot->GetString("activeId").empty() || snapshot->GetString("url").empty()) {
        callback->Failure(409, "No page address to copy"); return true;
      }
      const int code = red::CopyLinkText(state_->window ? state_->window->GetWindowHandle() : nullptr,
          CefString(std::string(red::ShownAddress(snapshot->GetString("url").ToString()))).ToWString());
      std::string_view locale = "en";
      if (state_->session) locale = state_->session->interface_locale;
      if (code) {
        callback->Failure(code, red::InterfaceText(locale, code == 409 ? red::InterfaceMessage::WindowClipboardBusy : red::InterfaceMessage::WindowCopyFailed));
        return true;
      }
      red::FocusBrowser(state_->content);
      if (state_->embedded) state_->embedded->Notify("copy", CefString(red::InterfaceText(locale, red::InterfaceMessage::WindowCopied)).ToWString());
      auto value = CefValue::Create(); value->SetDictionary(snapshot);
      state_->Record("page_link_copied"); callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "browser.shortcut") {
      const auto action = dict->GetType("action") == VTYPE_STRING ? red::ShortcutNamed(dict->GetString("action").ToString()) : std::nullopt;
      if (!state_->workspace || persistent || dict->GetSize() != 2 || !action) {
        callback->Failure(400, "Invalid shortcut command"); return true;
      }
      red::ExecuteShortcut(state_, *action);
      auto result = CefValue::Create(); result->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(result, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "extension.open" || method == "extension.menu") {
      // A pinned extension's top-bar button (DIP rect): its popup opens under the button, right
      // edges aligned; its menu (right click) opens under the button.
      const bool numbers = dict->GetType("x") == VTYPE_INT && dict->GetType("y") == VTYPE_INT &&
          dict->GetType("width") == VTYPE_INT && dict->GetType("height") == VTYPE_INT;
      const auto bounds = state_->window ? state_->window->GetClientAreaBoundsInScreen() : CefRect();
      const auto id = dict->GetType("id") == VTYPE_STRING ? dict->GetString("id").ToString() : "";
      if (!state_->workspace || persistent || dict->GetSize() != 6 || !numbers || !red::ValidExtensionId(id) || state_->private_window ||
          !state_->extensions || !state_->extensions->Find(id) || dict->GetInt("x") < 0 || dict->GetInt("y") < 0 ||
          dict->GetInt("width") < 1 || dict->GetInt("height") < 1 ||
          dict->GetInt("x") + dict->GetInt("width") > bounds.width || dict->GetInt("y") + dict->GetInt("height") > bounds.height) {
        callback->Failure(400, "Invalid extension command"); return true;
      }
      const CefPoint below(bounds.x + dict->GetInt("x"), bounds.y + dict->GetInt("y") + dict->GetInt("height") + 6);
      const CefPoint popup(bounds.x + dict->GetInt("x") + dict->GetInt("width"), below.y);
      if (method == "extension.open") red::RunExtension(state_, id, popup);
      else red::ShowExtensionMenu(state_, id, below, popup);
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "navigation.resetZoom") {
      const auto page = state_->content;
      if (!state_->workspace || persistent || !page || state_->internal_pages.contains(page->GetIdentifier())) {
        callback->Failure(409, "No page"); return true;
      }
      if (dict->GetSize() != 1) { callback->Failure(400, "Invalid zoom command"); return true; }
      ZoomPage(state_, page, CEF_ZOOM_COMMAND_RESET, "badge");
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
      return true;
    }
    if (method == "menu.copy") {
      // Right click on the copy-link button: Copy Link / Super Copy, under the button (DIP).
      const bool numbers = dict->GetType("x") == VTYPE_INT && dict->GetType("y") == VTYPE_INT &&
          dict->GetType("width") == VTYPE_INT && dict->GetType("height") == VTYPE_INT;
      const auto bounds = state_->window ? state_->window->GetClientAreaBoundsInScreen() : CefRect();
      if (!state_->workspace || persistent || dict->GetSize() != 5 || !numbers || dict->GetInt("x") < 0 || dict->GetInt("y") < 0 ||
          dict->GetInt("width") < 1 || dict->GetInt("height") < 1 ||
          dict->GetInt("x") + dict->GetInt("width") > bounds.width || dict->GetInt("y") + dict->GetInt("height") > bounds.height) {
        callback->Failure(400, "Invalid menu command"); return true;
      }
      red::ShowCopyMenu(state_, CefRect(dict->GetInt("x"), dict->GetInt("y"), dict->GetInt("width"), dict->GetInt("height")));
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "menu.main" || method == "menu.littleSpaces") {
      const bool little_spaces = method == "menu.littleSpaces";
      // The logo button: the browser menu, anchored under the button (DIP).
      const bool numbers = dict->GetType("x") == VTYPE_INT && dict->GetType("y") == VTYPE_INT &&
          dict->GetType("width") == VTYPE_INT && dict->GetType("height") == VTYPE_INT;
      const auto bounds = state_->window ? state_->window->GetClientAreaBoundsInScreen() : CefRect();
      if (!state_->workspace || (little_spaces && !state_->little_window) || persistent || dict->GetSize() != 5 || !numbers || dict->GetInt("x") < 0 || dict->GetInt("y") < 0 ||
          dict->GetInt("width") < 1 || dict->GetInt("height") < 1 ||
          dict->GetInt("x") + dict->GetInt("width") > bounds.width || dict->GetInt("y") + dict->GetInt("height") > bounds.height) {
        callback->Failure(400, "Invalid menu command"); return true;
      }
      const CefRect anchor(dict->GetInt("x"), dict->GetInt("y"), dict->GetInt("width"), dict->GetInt("height"));
      if (little_spaces) red::ShowLittleSpaces(state_, anchor);
      else red::ShowMainMenu(state_, anchor);
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "panel.open") {
      // The shell names which popover to open and where its button is (DIP,
      // root client coordinates). Native code positions the popover itself.
      const auto kind = dict->GetType("kind") == VTYPE_STRING ? dict->GetString("kind").ToString() : "";
      const bool automatic = dict->HasKey("offerId");
      const int offer_id = dict->GetType("offerId") == VTYPE_INT ? dict->GetInt("offerId") : 0;
      const bool numbers = dict->GetType("x") == VTYPE_INT && dict->GetType("y") == VTYPE_INT &&
          dict->GetType("width") == VTYPE_INT && dict->GetType("height") == VTYPE_INT;
      const auto bounds = state_->window ? state_->window->GetClientAreaBoundsInScreen() : CefRect();
      if (!state_->panel_popup || persistent || dict->GetSize() != (automatic ? 7 : 6) ||
          (automatic && (kind != "translation" || offer_id <= 0)) ||
          (kind != "archive" && kind != "downloads" && kind != "site" && kind != "history" && kind != "space" && kind != "newSpace" && kind != "spaceTheme" && kind != "translation") || !numbers ||
          dict->GetInt("x") < 0 || dict->GetInt("y") < 0 || dict->GetInt("width") < 1 || dict->GetInt("height") < 1 ||
          dict->GetInt("x") + dict->GetInt("width") > bounds.width || dict->GetInt("y") + dict->GetInt("height") > bounds.height) {
        callback->Failure(400, "Invalid panel command"); return true;
      }
      state_->panel_popup->Toggle(kind, CefRect(dict->GetInt("x"), dict->GetInt("y"), dict->GetInt("width"), dict->GetInt("height")), offer_id);
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "screenshots.page" || method == "screenshots.file" || method == "screenshots.consent") {
      // Windows screenshots beside the downloads, only while Library shows them.
      if (!state_->workspace || !state_->library_open || state_->library_section != "downloads") {
        callback->Failure(409, "Library downloads are not open"); return true;
      }
      if (persistent) { callback->Failure(400, "Only subscriptions may persist"); return true; }
      const auto preferences = state_->session ? state_->session->preferences : nullptr;
      if (!preferences || !preferences->error().empty()) { callback->Failure(409, "Settings are unavailable"); return true; }
      // The folder is read only once the person said yes (Library asks first,
      // its filter changes it): "ask" and "hide" list nothing.
      if (method == "screenshots.consent") {
        const auto value = dict->GetSize() == 2 && dict->GetType("value") == VTYPE_STRING ? dict->GetString("value").ToString() : "";
        if (value != "show" && value != "hide") { callback->Failure(400, "Invalid screenshots choice"); return true; }
        if (preferences->busy()) { callback->Failure(409, "Settings are saving"); return true; }
        auto next = preferences->Get(); next.library_screenshots = value;
        preferences->Save(std::move(next), [callback](const std::string& error) {
          if (!error.empty()) callback->Failure(500, error); else callback->Success("{}");
        });
        return true;
      }
      if (method == "screenshots.page" && (dict->GetSize() != 2 ||
          (dict->GetType("before") != VTYPE_INT && dict->GetType("before") != VTYPE_DOUBLE))) {
        callback->Failure(400, "Invalid screenshots command"); return true;
      }
      if (const auto consent = preferences->Get().library_screenshots; consent != "show") {
        if (method == "screenshots.file") { callback->Failure(409, "Screenshots are not shown"); return true; }
        auto empty = CefDictionaryValue::Create();
        empty->SetList("items", CefListValue::Create()); empty->SetBool("more", false); empty->SetBool("folder", false);
        empty->SetString("consent", consent);
        auto value = CefValue::Create(); value->SetDictionary(empty);
        callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
      }
      red::HandleScreenshotsCommand(method, dict, callback, browser);
      return true;
    }
    if (method == "downloads.page" || method == "downloads.file" || method == "downloads.clearAll") {
      // Library's Downloads section uses the downloads page's commands, for
      // the window's active profile, only while that section is on screen.
      if (!state_->workspace || !state_->downloads || !state_->library_open || state_->library_section != "downloads") {
        callback->Failure(409, "Library downloads are not open"); return true;
      }
      if (persistent) { callback->Failure(400, "Only subscriptions may persist"); return true; }
      red::HandleDownloadsPageCommand(state_, method, dict, callback, nullptr, browser);
      return true;
    }
    if (method == "downloads.control" || method == "downloads.clear") {
      if (!state_->workspace || !state_->downloads) { callback->Failure(404, "Unknown method"); return true; }
      if (persistent) { callback->Failure(400, "Only subscriptions may persist"); return true; }
      std::string failure; int code = 0;
      if (method == "downloads.clear") {
        if (dict->GetSize() != 1) { callback->Failure(400, "Invalid downloads command"); return true; }
        state_->downloads->ClearFinished(false);
      } else {
        // IDs come from native snapshots; actions are a closed set.
        const auto action = dict->GetType("action") == VTYPE_STRING ? dict->GetString("action").ToString() : "";
        if (dict->GetSize() != 3 || dict->GetType("id") != VTYPE_INT || dict->GetInt("id") < 0 ||
            (action != "cancel" && action != "pause" && action != "resume" && action != "open" && action != "show" && action != "remove")) {
          callback->Failure(400, "Invalid downloads command"); return true;
        }
        code = state_->downloads->Control(static_cast<uint32_t>(dict->GetInt("id")), action, failure);
      }
      if (code) { callback->Failure(code, failure); return true; }
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "window.control") {
      const auto action = dict->GetType("action") == VTYPE_STRING ? dict->GetString("action").ToString() : "";
      if (!state_->workspace || !state_->window || dict->GetSize() != 2 ||
          (action != "minimize" && action != "toggleMaximize" && action != "close")) {
        callback->Failure(400, "Invalid window command"); return true;
      }
      if (action == "minimize") state_->window->Minimize();
      else if (action == "toggleMaximize") { if (state_->window->IsMaximized()) state_->window->Restore(); else state_->window->Maximize(); }
      // Close goes through the normal coordinator (unload prompts, consent).
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
      if (action == "close") state_->window->Close();
      return true;
    }
    if (method == "window.sendToSpace") {
      if (!state_->little_window || !state_->workspace || persistent || dict->GetSize() != 2 ||
          dict->GetType("space") != VTYPE_STRING || dict->GetString("space").length() != 36) {
        callback->Failure(400, "Invalid Little Sol destination");
        return true;
      }
      state_->workspace->SendLittlePage(dict->GetString("space").ToString(),
          [callback](int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) {
        if (code) { callback->Failure(code, error); return; }
        auto value = CefValue::Create(); value->SetDictionary(snapshot);
        callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
      });
      return true;
    }
    if (method == "workspace.setTheme") {
      // The shell re-sends the current theme when Windows' app mode changes
      // (System mode); the theme popover edits it (panel_popup.cpp).
      red::Theme theme; bool save = false;
      if (!state_->workspace || persistent || !red::WorkspaceController::ParseThemeCommand(dict, theme, save)) {
        callback->Failure(400, "Invalid theme command"); return true;
      }
      state_->workspace->SetTheme(theme, save, [callback](int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) {
        if (code) { callback->Failure(code, error); return; }
        auto value = CefValue::Create(); value->SetDictionary(snapshot);
        callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
      },dict->GetString("spaceId").ToString());
      return true;
    }
    if (method == "devtools.emulate") {
      auto number = [&](const char* key) { return dict->GetType(key) == VTYPE_INT || dict->GetType(key) == VTYPE_DOUBLE; };
      auto numeric = [&](const char* key) -> double { return dict->GetType(key) == VTYPE_INT ? dict->GetInt(key) : dict->GetDouble(key); };
      if (!state_->devtools_dock || persistent || dict->GetSize() != 9 || dict->GetType("id") != VTYPE_INT ||
          dict->GetType("enabled") != VTYPE_BOOL || dict->GetType("mobile") != VTYPE_BOOL || dict->GetType("touch") != VTYPE_BOOL ||
          dict->GetType("width") != VTYPE_INT || dict->GetInt("width") < 50 || dict->GetInt("width") > 9999 ||
          dict->GetType("height") != VTYPE_INT || dict->GetInt("height") < 50 || dict->GetInt("height") > 9999 ||
          !number("dpr") || numeric("dpr") < 1 || numeric("dpr") > 4 ||
          !number("scale") || numeric("scale") < 0 || numeric("scale") > 2) {
        callback->Failure(400, "Invalid device preview settings"); return true;
      }
      red::DeviceConfig config; config.enabled = dict->GetBool("enabled"); config.mobile = dict->GetBool("mobile"); config.touch = dict->GetBool("touch");
      config.width = dict->GetInt("width"); config.height = dict->GetInt("height"); config.dpr = numeric("dpr"); config.scale = numeric("scale");
      if (!state_->devtools_dock->SetDevice(dict->GetInt("id"), config)) callback->Failure(409, "Device preview target changed");
      else { auto result = CefValue::Create(); result->SetDictionary(state_->workspace->Snapshot()); callback->Success(CefWriteJSON(result, JSON_WRITER_DEFAULT)); }
      return true;
    }
    if (method == "split.resizeHovered") {
      if (!state_->workspace || persistent || dict->GetSize() != 2 || dict->GetType("id") != VTYPE_STRING || dict->GetString("id").length() != 36) {
        callback->Failure(400,"Invalid split hover request"); return true;
      }
      callback->Success(state_->workspace->SplitResizeHovered(dict->GetString("id")) ? "true" : "false"); return true;
    }
    if (method == "devtools.resizeHovered") {
      if (!state_->devtools_dock || persistent || dict->GetSize() != 2 || dict->GetType("id") != VTYPE_INT) {
        callback->Failure(400, "Invalid developer tools hover request"); return true;
      }
      callback->Success(state_->devtools_dock->Hovered(dict->GetInt("id")) ? "true" : "false"); return true;
    }
    if (method == "devtools.control" || method == "devtools.resize" || method == "devtools.resizeLive") {
      const bool live = method == "devtools.resizeLive", resize = live || method == "devtools.resize";
      if (!state_->devtools_dock || persistent || dict->GetSize() != 3 || dict->GetType("id") != VTYPE_INT ||
          (resize ? dict->GetType("extent") != VTYPE_INT || dict->GetInt("extent") < 80 || dict->GetInt("extent") > 4096 :
            dict->GetType("action") != VTYPE_STRING || (dict->GetString("action") != "right" && dict->GetString("action") != "bottom" &&
              dict->GetString("action") != "left" && dict->GetString("action") != "window" && dict->GetString("action") != "close" && dict->GetString("action") != "device" && dict->GetString("action") != "focus"))) {
        callback->Failure(400, "Invalid developer tools command"); return true;
      }
      const bool applied = resize ? state_->devtools_dock->Resize(dict->GetInt("id"), dict->GetInt("extent"), live) :
          state_->devtools_dock->Control(dict->GetInt("id"), dict->GetString("action"));
      if (!applied) callback->Failure(409, "Developer tools changed");
      else {
        auto result = CefValue::Create(); result->SetDictionary(live ? state_->workspace->LayoutSnapshot() : state_->workspace->Snapshot());
        const auto json = CefWriteJSON(result, JSON_WRITER_DEFAULT).ToString();
        // A live divider step replies after the page's frame (AfterPageFrame), pacing the drag.
        if (live && state_->embedded) state_->embedded->AfterPageFrame([callback, json] { callback->Success(json); });
        else callback->Success(json);
      }
      return true;
    }
    if (method == "workspace.setSidebarWidth") {
      if (!state_->workspace || persistent || dict->GetSize() != 3 || dict->GetType("width") != VTYPE_INT ||
          dict->GetInt("width") < red::kSidebarMinWidth || dict->GetInt("width") > red::kSidebarMaxWidth ||
          dict->GetType("save") != VTYPE_BOOL) {
        callback->Failure(400, "Invalid sidebar width command"); return true;
      }
      // A live drag step replies once the page has rendered at its new size, so the
      // Shell's next step (one in flight) follows the site's frames (AfterPageFrame).
      const bool live = !dict->GetBool("save");
      state_->workspace->SetSidebarWidth(dict->GetInt("width"), dict->GetBool("save"),
          [callback, live, weak = std::weak_ptr<red::State>(state_)](int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) {
            if (code) { callback->Failure(code, error); return; }
            auto value = CefValue::Create(); value->SetDictionary(snapshot);
            const auto json = CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
            const auto state = weak.lock();
            if (live && state && state->embedded) state->embedded->AfterPageFrame([callback, json] { callback->Success(json); });
            else callback->Success(json);
          }); return true;
    }
    // The archive of every Space (not in the snapshot); the Archive panel gets it with its own payload.
    if (method == "workspace.archive" && state_->workspace && !persistent && dict->GetSize() == 1) {
      auto archive = CefDictionaryValue::Create(); archive->SetList("archive", state_->workspace->ArchiveSnapshot());
      auto value = CefValue::Create(); value->SetDictionary(archive);
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "translation.accept") {
      if (!state_->workspace || persistent || dict->GetSize() != 2 || dict->GetType("id") != VTYPE_INT || dict->GetInt("id") <= 0) {
        callback->Failure(400, "Invalid translation offer command"); return true;
      }
      if (red::AcceptPageTranslationOffer(state_, dict->GetInt("id"))) red::FocusBrowser(state_->content);
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    if (method == "browser.subscribe" && state_->workspace) {
      if (!persistent || dict->GetSize() != 1 || queries_->subscription) {
        callback->Failure(400, "Invalid or duplicate subscription"); return true;
      }
      queries_->subscription = query_id; queries_->pending[query_id] = callback;
      std::weak_ptr<Queries> weak = queries_;
      std::weak_ptr<red::State> weak_state = state_;
      state_->workspace->SetObserver([weak, weak_state, query_id](CefRefPtr<CefDictionaryValue> snapshot) {
        if (auto queries = weak.lock()) {
          const auto pending = queries->pending.find(query_id);
          if (pending != queries->pending.end()) {
            auto value = CefValue::Create(); value->SetDictionary(snapshot);
            const auto json = CefWriteJSON(value, JSON_WRITER_DEFAULT);
            if (const auto state = weak_state.lock()) {
              auto& counters = state->snapshot_counters;
              ++counters.shell_messages; counters.shell_bytes += json.length(); counters.last_bytes = json.length();
            }
            pending->second->Success(json);
          }
        }
      });
      return true;
    }
    if (persistent) { callback->Failure(400, "Only subscriptions may persist"); return true; }
    if (state_->workspace && method == "developer.action") {
      queries_->pending[query_id] = callback;
      state_->workspace->DeveloperAction(dict, AsyncReply(query_id)); return true;
    }
    if (state_->workspace && red::IsTreeMethod(method)) {
      queries_->pending[query_id] = callback;
      state_->workspace->Handle(dict, AsyncReply(query_id)); return true;
    }
    if (!red::IsAllowedMethod(method)) { callback->Failure(404, "Unknown method"); return true; }
    if (dict->GetSize() != (method == "navigation.load" ? 2U : 1U)) {
      callback->Failure(400, "Unexpected command fields"); return true;
    }
    if (method == "browser.getSnapshot" && state_->workspace) {
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); state_->shell_ready = true;
      return true;
    }
    auto content = state_->content;
    // An empty space has no page: Back/Forward/Reload/Stop do nothing (no error).
    if (!content && method != "navigation.load" && state_->workspace) {
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    if (!content && method != "navigation.load") { callback->Failure(503, "Content browser not ready"); return true; }
    if (method == "navigation.load") {
      if (dict->GetType("url") != VTYPE_STRING || dict->GetString("url").length() > 4096) {
        callback->Failure(400, "Invalid URL"); return true;
      }
      auto url = dict->GetString("url");
      // sol://history or sol://downloads typed on the empty space: their one tab.
      if (const auto page = red::InternalPageForAddress(url.ToString()); !page.empty() && state_->workspace) {
        state_->workspace->OpenInternalAddress(page);
        auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
        callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
      }
      CefURLParts parts;
      const bool local_file = state_->workspace && red::IsLocalFileUrl(url.ToString());
      if (!local_file && (!CefParseURL(url, parts) || !parts.host.length || parts.username.length ||
          parts.password.length || (CefString(&parts.scheme) != "https" &&
                                    CefString(&parts.scheme) != "http"))) {
        callback->Failure(400, "Only HTTP(S) URLs without credentials or local files are allowed"); return true;
      }
      if (state_->workspace) {
        queries_->pending[query_id] = callback;
        state_->workspace->Navigate(url, AsyncReply(query_id));
        return true;
      }
      if (!content) { callback->Failure(503, "Content browser not ready"); return true; }
      content->GetMainFrame()->LoadURL(url);
    } else if (method == "navigation.back") content->GoBack();
    else if (method == "navigation.forward") content->GoForward();
    else if (method == "navigation.reload") { if (state_->workspace) state_->workspace->Reload(); else content->Reload(); }
    else if (method == "navigation.stop") content->StopLoad();
    if (method != "browser.getSnapshot") {
      ++state_->revision;
      state_->navigation_command = true;
    }
    if (state_->workspace) {
      auto value = CefValue::Create(); value->SetDictionary(state_->workspace->Snapshot());
      callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); return true;
    }
    auto result = CefDictionaryValue::Create();
    result->SetInt("revision", state_->revision);
    result->SetBool("canGoBack", content->CanGoBack());
    result->SetBool("canGoForward", content->CanGoForward());
    result->SetBool("probeMode", state_->probe);
    auto response = CefValue::Create(); response->SetDictionary(result);
    callback->Success(CefWriteJSON(response, JSON_WRITER_DEFAULT));
    state_->shell_ready = true;
    auto log = CefDictionaryValue::Create(); log->SetString("method", method);
    state_->Record("trusted_query", log);
    return true;
  }

void Client::OnQueryCanceled(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int64_t query_id) {
    if (shell_ && state_->sidebar_menu) state_->sidebar_menu->Cancel(query_id, false);
    queries_->pending.erase(query_id);
    if (queries_->subscription == query_id) {
      queries_->subscription.reset();
      if (state_->workspace) state_->workspace->SetObserver({});
    }
  }

red::WorkspaceController::Reply Client::AsyncReply(int64_t id) {
    std::weak_ptr<Queries> weak = queries_;
    return [weak, id](int code, const std::string& error, CefRefPtr<CefDictionaryValue> data) {
      if (auto queries = weak.lock()) {
        auto pending = queries->pending.find(id);
        if (pending == queries->pending.end()) return;
        if (code) pending->second->Failure(code, error);
        else { auto value = CefValue::Create(); value->SetDictionary(data); pending->second->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT)); }
        queries->pending.erase(pending);
      }
    };
  }
}  // namespace red::main_detail
