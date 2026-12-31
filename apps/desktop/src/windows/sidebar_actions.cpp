#include "windows/sidebar_actions.h"
#include "integrations/integration_previews.h"
#include "integrations/providers.h"
#include <ctime>
#include <cmath>
#include "app/updates.h"
#include "app/session.h"
#include "easels/easel_commands.h"
#include "navigation/shortcuts.h"
#include "windows/settings_window.h"
#include "windows/tab_history_menu.h"
#include "windows/main_menu.h"
#include "windows/command_bar.h"
#include "windows/extension_popup.h"
#include "windows/clipboard.h"
#include "windows/embedded_content.h"
#include "extensions/extension_catalog.h"
#include "interface_strings.h"
#include "windows/page_zoom.h"
#include "extensions/pinned_extensions.h"
#include "trust_policy.h"
#include "windows/sidebar_peek.h"
#include "windows/panel_popup.h"
#include "windows/focus.h"
#include "windows/workspace_layout.h"
#include "workspace/controller.h"
#include "include/cef_parser.h"
namespace red {
namespace {
void Reply(CefRefPtr<CefMessageRouterBrowserSide::Callback> callback,CefRefPtr<CefDictionaryValue> snapshot) {
  auto value=CefValue::Create();value->SetDictionary(snapshot);callback->Success(CefWriteJSON(value,JSON_WRITER_DEFAULT));
}
bool PointerOverSidebar(const State& state, CefRefPtr<CefBrowser> source) {
  if (!source || !state.window || state.window->IsMinimized()) return false;
  const auto widget = source->GetHost()->GetWindowHandle();
  POINT cursor{};
  if (!widget || !GetCursorPos(&cursor)) return false;
  const HWND hit = WindowFromPoint(cursor);
  if (hit != widget && !IsChild(widget, hit)) return false;
  if (source->GetIdentifier() == state.peek_id) {
    return state.sidebar_peek && state.sidebar_peek->is_open() && state.sidebar_peek->window_visible();
  }
  if (!state.sidebar_visible) return false;
  const HWND root = state.window->GetWindowHandle();
  RECT client{};
  if (!ScreenToClient(root, &cursor) || !GetClientRect(root, &client) || !PtInRect(&client, cursor)) return false;
  const double scale = GetDpiForWindow(root) / 96.0;
  const int width = SidebarWidth(state.sidebar_width, state.window->GetClientAreaBoundsInScreen().width);
  return cursor.x < std::lround(width * scale) && cursor.y >= std::lround(WorkspaceTop(state.sidebar_address) * scale);
}
}  // namespace

bool PointerOverDocument(const State& state, CefRefPtr<CefBrowser> source, POINT& cursor) {
  const auto widget = source ? source->GetHost()->GetWindowHandle() : nullptr;
  if (!widget || !GetCursorPos(&cursor)) return false;
  const HWND hit = WindowFromPoint(cursor);
  if (hit == widget) return true;
  if (!IsChild(widget, hit)) return false;
  // The shell can report the root HWND. A native page can then also be
  // its child, including a non-focused pane in Split View.
  if (source->GetIdentifier() != state.shell_id.load()) return true;
  const auto page_hit = [hit](CefRefPtr<CefBrowser> page) {
    const HWND hwnd = page->GetHost()->GetWindowHandle();
    return hwnd && (hit == hwnd || IsChild(hwnd, hit));
  };
  if (state.content && page_hit(state.content)) return false;
  if (state.embedded && state.embedded->HasSplit()) {
    for (const auto& [id, browser] : state.browsers)
      if (state.embedded->IsSplitPage(id) && page_hit(browser)) return false;
  }
  return true;
}

namespace {
// x/y/width/height (DIP in |source|, the docked or floating sidebar) as root client DIP.
// False when they are not numbers inside that sidebar document.
bool SidebarAnchor(const State& s, CefRefPtr<CefBrowser> source, CefRefPtr<CefDictionaryValue> d, int max_width, int max_height, CefRect& out) {
  for (const auto* key : {"x", "y", "width", "height"}) if (d->GetType(key) != VTYPE_INT || d->GetInt(key) < 0 || d->GetInt(key) > 16384) return false;
  if (!source || !s.window) return false;
  const auto handle = source->GetHost()->GetWindowHandle(); const auto root = s.window->GetWindowHandle();
  POINT origin{}, parent{}; RECT client{}; const float scale = GetDpiForWindow(root) / 96.f;
  const int x = d->GetInt("x"), y = d->GetInt("y"), w = d->GetInt("width"), h = d->GetInt("height");
  if (!handle || !GetClientRect(handle, &client) || !ClientToScreen(handle, &origin) || !ClientToScreen(root, &parent) ||
      w < 1 || h < 1 || w > max_width || h > max_height || (x + w) * scale > client.right + 2 || (y + h) * scale > client.bottom + 2) return false;
  out = CefRect(x + static_cast<int>((origin.x - parent.x) / scale), y + static_cast<int>((origin.y - parent.y) / scale), w, h);
  return true;
}
// The floating sidebar's page controls (validated like the shell's own, main_win.cpp).
bool HandlePeekPageAction(const std::shared_ptr<State>& s, CefRefPtr<CefBrowser> source, const std::string& method,
                          CefRefPtr<CefDictionaryValue> d, CefRefPtr<CefMessageRouterBrowserSide::Callback> cb) {
  const auto respond = [s, cb] { Reply(cb, s->workspace->Snapshot()); };
  const auto locale = [&]() -> std::string_view { return s->session ? std::string_view(s->session->interface_locale) : "en"; };
  if (method == "navigation.copyLink" || method == "navigation.resetZoom") {
    if (d->GetSize() != 1) { cb->Failure(400, "Invalid page command"); return true; }
    if (method == "navigation.resetZoom") {
      const auto page = s->content;
      if (!page || s->internal_pages.contains(page->GetIdentifier())) { cb->Failure(409, "No page"); return true; }
      ResetPageZoom(s, page);
      respond(); return true;
    }
    const auto snapshot = s->workspace->Snapshot();
    if (!snapshot->GetBool("ready") || snapshot->GetString("activeId").empty() || snapshot->GetString("url").empty()) {
      cb->Failure(409, "No page address to copy"); return true;
    }
    const int code = CopyLinkText(s->window ? s->window->GetWindowHandle() : nullptr,
        CefString(std::string(ShownAddress(snapshot->GetString("url").ToString()))).ToWString());
    if (code) {
      cb->Failure(code, InterfaceText(locale(), code == 409 ? InterfaceMessage::WindowClipboardBusy : InterfaceMessage::WindowCopyFailed));
      return true;
    }
    if (s->embedded) s->embedded->Notify("copy", CefString(InterfaceText(locale(), InterfaceMessage::WindowCopied)).ToWString());
    s->Record("page_link_copied");
    Reply(cb, snapshot); return true;
  }
  const bool extension = method == "extension.open" || method == "extension.menu";
  const bool panel = method == "panel.open";
  if (d->GetSize() != (extension || panel ? 6 : 5)) { cb->Failure(400, "Invalid page command"); return true; }
  CefRect anchor;
  if (!SidebarAnchor(*s, source, d, 480, 120, anchor)) { cb->Failure(400, "Invalid page control anchor"); return true; }
  if (panel) {
    if (!s->panel_popup) { cb->Failure(409, "Panels are unavailable"); return true; }
    s->panel_popup->Toggle(d->GetString("kind").ToString(), anchor);
  } else if (extension) {
    const auto id = d->GetType("id") == VTYPE_STRING ? d->GetString("id").ToString() : "";
    if (!ValidExtensionId(id) || s->private_window || !s->extensions || !s->extensions->Find(id)) {
      cb->Failure(400, "Invalid extension command"); return true;
    }
    const auto client = s->window->GetClientAreaBoundsInScreen();
    const CefPoint below(client.x + anchor.x, client.y + anchor.y + anchor.height + 6);
    const CefPoint popup(client.x + anchor.x + anchor.width, below.y);
    if (method == "extension.open") RunExtension(s, id, popup);
    else ShowExtensionMenu(s, id, below, popup);
  } else if (method == "menu.main") {
    ShowMainMenu(s, anchor);
  } else {
    ShowCopyMenu(s, anchor);
  }
  respond(); return true;
}
}
bool HandleSidebarAction(const std::shared_ptr<State>& s,CefRefPtr<CefBrowser> source,const std::string& method,
    CefRefPtr<CefDictionaryValue> d,bool persistent,CefRefPtr<CefMessageRouterBrowserSide::Callback> cb) {
  if (method == "workspace.sidebarHovered") {
    if (!s || !s->workspace || persistent || d->GetSize() != 1) cb->Failure(400, "Invalid sidebar hover request");
    else cb->Success(!s->workspace->WindowClosing() && PointerOverSidebar(*s, source) ? "true" : "false");
    return true;
  }
  // Hover guard (both chrome documents, hover-guard.ts): crossing from the chrome
  // into the native page (or releasing a button held over it elsewhere) can skip
  // Chromium's mouse-leave, and :hover then stays on a button or a tab's close
  // button (user, 2026-12-21). While the pointer is away from this document's
  // window, give the document the leave it missed. A held button means a drag
  // or a press owns the pointer: leave it alone. No coordinates are returned.
  if (method == "workspace.pointerGuard") {
    if (!s || !s->workspace || persistent || d->GetSize() != 1) { cb->Failure(400, "Invalid pointer guard request"); return true; }
    const bool held = ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000) != 0;
    POINT cursor{};
    const bool over = held || PointerOverDocument(*s, source, cursor);
    if (!over && source) {
      if (s->embedded && source->GetIdentifier() == s->shell_id.load()) s->embedded->ClearToolbarHint();
      CefMouseEvent away;
      away.x = -1; away.y = -1;
      source->GetHost()->SendMouseMoveEvent(away, true);
    }
    if (s->input_probe) {
      auto details = CefDictionaryValue::Create(); details->SetBool("over", over); details->SetBool("held", held);
      details->SetString("host", source && source->GetIdentifier() == s->peek_id ? "floating" : "shell");
      s->Record("pointer_guard_checked", details);
    }
    cb->Success(over ? "true" : "false");
    return true;
  }
  const bool new_tab=method=="browser.shortcut" && d->GetType("action")==VTYPE_STRING && d->GetString("action")=="newTab";
  const bool address = method == "browser.shortcut" && d->GetType("action") == VTYPE_STRING && d->GetString("action") == "address";
  const bool navigation = method == "navigation.back" || method == "navigation.forward" ||
                          method == "navigation.reload" || method == "navigation.stop";
  const bool history = method == "navigation.historyMenu" || method == "navigation.openEntry";
  const bool visibility = method == "workspace.setSidebarVisible";
  // A click on the sidebar header's address (either host): the command bar opens over it.
  const bool open_address = method == "address.open";
  if (s && !s->workspace && navigation) return false;  // Legacy native toolbar.
  // The floating sidebar's copy of the top bar's page controls (sidebar address
  // layout): its anchors are in its own document. The docked sidebar is the
  // shell itself, whose own handlers (main_win.cpp) serve the same methods.
  const bool from_peek = s && source && source->GetIdentifier() == s->peek_id;
  const bool page_chrome = from_peek && (method == "menu.main" || method == "menu.copy" || method == "navigation.copyLink" ||
      method == "navigation.resetZoom" || method == "extension.open" || method == "extension.menu" ||
      (method == "panel.open" && d->GetType("kind") == VTYPE_STRING &&
       (d->GetString("kind") == "downloads" || d->GetString("kind") == "site" || d->GetString("kind") == "translation")));
  const bool drag=method=="tab.detach" || method=="tab.dragStarted" || method=="tab.dragCancel" || method=="tab.dragEnded";
  const bool home=method=="tab.setHome";
  const bool edit_pinned=method=="tab.editPinned";
  const bool confirm_move=method=="tab.confirmMoveToSpace";
  const bool batch=home || method=="tab.copyLink" || method=="tab.archiveOthers" || method=="tab.archiveBelow" || method=="tab.clearToday" || method=="tab.moveToNewSpace";
  const bool mute=method=="tab.mute", duplicate=method=="tab.duplicate";
  const bool dismiss_meeting = method == "integration.dismissMeeting";
  const bool meeting = dismiss_meeting || method == "integration.joinMeeting";
  const bool integration=method=="integration.preview";
  const bool x_badge=method=="tab.setXBadgeHidden", keep_loaded=method=="tab.setKeepLoaded";
  const bool toggle_integration=method=="tab.setIntegration";
  const bool preload=method=="tab.preload";
  const bool library=method=="library.setOpen" || method=="library.setSection";
  const bool creating=method=="space.startCreate" || method=="space.createDraft" || method=="space.cancelDraft";
  const bool new_easel=method=="easel.new";
  const bool confirm_delete=method=="space.confirmDelete";
  const bool folder_icon=method=="folder.chooseIcon";
  const bool folder_delete=method=="folder.confirmDelete";
  if (!navigation && !history && !visibility && !page_chrome && !open_address &&
      !library && !creating && !new_easel && !confirm_delete && !folder_icon && !folder_delete && !new_tab && !address && !drag && !batch && !edit_pinned && !confirm_move && !mute && !duplicate && !meeting && !integration && !x_badge && !keep_loaded && !toggle_integration && !preload && method!="browser.restartToUpdate" && method!="settings.openProfiles")return false;
  if(!s || !s->workspace || persistent){cb->Failure(400,"Invalid sidebar action");return true;}
  if(s->workspace->WindowClosing()){cb->Failure(409,"Window is closing");return true;}
  if (from_peek && (navigation || history || visibility || page_chrome || open_address) &&
      (!s->sidebar_peek || !s->sidebar_peek->is_open() || s->sidebar_visible || s->library_open)) {
    cb->Failure(409, "Sidebar is inactive"); return true;
  }
  if (s->probe) {
    auto event=CefDictionaryValue::Create();event->SetString("method",method);
    event->SetString("surface", from_peek ? "floating" : "docked");
    s->Record("shared_sidebar_action",event);
  }
  const auto respond=[s,cb]{Reply(cb,s->workspace->Snapshot());};
  if (page_chrome) return HandlePeekPageAction(s, source, method, d, cb);
  if (open_address) {
    CefRect anchor;
    if (d->GetSize() != 5 || !s->sidebar_address || !SidebarAnchor(*s, source, d, 600, 80, anchor)) {
      cb->Failure(400, "Invalid address command"); return true;
    }
    // From the floating sidebar the bar opens over its address field and the sidebar stays
    // (Zen); SidebarPeek::HeldByPopup keeps it while the bar is open.
    if (s->command_bar) s->command_bar->Open(false, anchor);
    respond();
    return true;
  }
  if (visibility) {
    if (d->GetSize() != 2 || d->GetType("visible") != VTYPE_BOOL) {
      cb->Failure(400, "Invalid sidebar visibility command"); return true;
    }
    s->workspace->SetSidebarVisible(d->GetBool("visible"));
    FocusBrowser(s->content);
    respond();
    return true;
  }
  if (navigation) {
    if (d->GetSize() != 1) { cb->Failure(400, "Unexpected navigation fields"); return true; }
    if (const auto page = s->content) {
      if (method == "navigation.back") s->workspace->NavigateHistory(false);
      else if (method == "navigation.forward") s->workspace->NavigateHistory(true);
      else if (method == "navigation.reload") s->workspace->Reload();
      else if (!s->workspace->ControlProtectedMedia("stop")) page->StopLoad();
      ++s->revision;
      s->navigation_command = true;
    }
    respond();
    return true;
  }
  if (history) {
    const auto page = s->content;
    if (!page || s->internal_pages.contains(page->GetIdentifier())) { cb->Failure(409, "No page"); return true; }
    if (method == "navigation.openEntry" && d->GetSize() == 2 && d->GetType("offset") == VTYPE_INT &&
        (d->GetInt("offset") == -1 || d->GetInt("offset") == 1)) {
      OpenHistoryEntryInNewTab(s, page, d->GetInt("offset"));
    } else if (method == "navigation.historyMenu" && d->GetSize() == 5) {
      CefRect anchor;
      if (!SidebarAnchor(*s, source, d, 480, 120, anchor)) {
        cb->Failure(400, "Invalid history menu anchor"); return true;
      }
      ShowTabHistoryMenu(s, page, anchor);
    } else {
      cb->Failure(400, "Invalid history command"); return true;
    }
    respond();
    return true;
  }
  if (library) {
    const bool opening = method == "library.setOpen";
    if (d->GetSize() != 2 || (opening ? d->GetType("open") != VTYPE_BOOL : d->GetType("section") != VTYPE_STRING))
      cb->Failure(400, "Invalid Library action");
    else if (!(opening ? s->workspace->SetLibraryOpen(d->GetBool("open")) :
                          s->workspace->SetLibrarySection(d->GetString("section").ToString())))
      cb->Failure(409, "Library action is unavailable in this window");
    else respond();
    return true;
  }
  if (new_easel) {
    if (d->GetSize() != 1) { cb->Failure(400, "Invalid Easel command"); return true; }
    if (s->standalone_window || s->private_window) { cb->Failure(403, "Easels are unavailable in this window"); return true; }
    // A board that could not be written has already said so in a toast.
    if (OpenNewEasel(s)) respond(); else cb->Failure(500, "Could not make an Easel");
    return true;
  }
  if (confirm_delete) {
    if (d->GetSize() != 2 || d->GetType("id") != VTYPE_STRING || d->GetString("id").length() != 36) { cb->Failure(400, "Invalid Space command"); return true; }
    if (!s->panel_popup || !s->panel_popup->ConfirmSpaceDelete(d->GetString("id").ToString())) cb->Failure(409, "Delete confirmation is unavailable");
    else respond();
    return true;
  }
  if (folder_delete) {
    // A folder with contents: the window's modal asks first (an empty one is removed directly).
    const bool floating = source && source->GetIdentifier() == s->peek_id;
    if (d->GetSize() != 2 || d->GetType("id") != VTYPE_STRING || d->GetString("id").length() != 36) { cb->Failure(400, "Invalid folder command"); return true; }
    if (!s->panel_popup || (floating ? !s->sidebar_peek || !s->sidebar_peek->is_open() : !s->sidebar_visible) ||
        !s->panel_popup->ConfirmFolderDelete(d->GetString("id").ToString())) cb->Failure(409, "Delete confirmation is unavailable");
    else respond();
    return true;
  }
  if (folder_icon) {
    // The folder's glyph picker (docs/folder-icons.md), hanging from its row in this host.
    CefRect anchor;
    const bool floating = source && source->GetIdentifier() == s->peek_id;
    if (d->GetSize() != 6 || d->GetType("id") != VTYPE_STRING || d->GetString("id").length() != 36 ||
        !SidebarAnchor(*s, source, d, 480, 120, anchor)) { cb->Failure(400, "Invalid folder icon command"); return true; }
    if (!s->panel_popup || (floating ? !s->sidebar_peek || !s->sidebar_peek->is_open() : !s->sidebar_visible) ||
        !s->panel_popup->ChooseFolderIcon(d->GetString("id").ToString(), anchor)) cb->Failure(409, "Folder icon picker is unavailable");
    else respond();
    return true;
  }
  if (creating) {
    // The sidebar's Create Space form (both hosts). Its theme is previewed on the
    // window by the spaceTheme editor; Create keeps that preview as the new
    // Space's theme, Cancel reverts it.
    if (s->standalone_window) { cb->Failure(403, "Spaces are unavailable in this window"); return true; }
    const auto close_theme = [s] { if (s->panel_popup && s->panel_popup->is_open() && s->panel_popup->kind() == "spaceTheme") s->panel_popup->Hide(false); };
    if (method == "space.startCreate") {
      if (d->GetSize() != 1) { cb->Failure(400, "Invalid Space command"); return true; }
      s->workspace->RequestSidebar("newSpaceFromLibrary"); respond(); return true;
    }
    if (method == "space.cancelDraft") {
      if (d->GetSize() != 3 || d->GetType("themed") != VTYPE_BOOL || d->GetType("library") != VTYPE_BOOL) { cb->Failure(400, "Invalid Space command"); return true; }
      close_theme();
      if (d->GetBool("themed")) s->workspace->RevertThemePreview();
      // Started from Library's +: back to Library.
      if (d->GetBool("library")) s->workspace->SetLibraryOpen(true);
      respond(); return true;
    }
    const bool profile = d->HasKey("profileId");
    if (d->GetSize() != (profile ? 6U : 5U) || d->GetType("title") != VTYPE_STRING || d->GetType("icon") != VTYPE_STRING ||
        d->GetType("themed") != VTYPE_BOOL || d->GetType("library") != VTYPE_BOOL ||
        (profile && d->GetType("profileId") != VTYPE_STRING)) { cb->Failure(400, "Invalid Space command"); return true; }
    auto command = CefDictionaryValue::Create();
    command->SetString("method", "space.create"); command->SetString("title", d->GetString("title")); command->SetString("icon", d->GetString("icon"));
    if (profile) command->SetString("profileId", d->GetString("profileId"));
    command->SetDouble("expectedRevision", s->workspace->tree_revision());
    close_theme();
    const Theme theme = s->theme; const bool themed = d->GetBool("themed"), to_library = d->GetBool("library");
    const auto before = s->workspace->Snapshot()->GetString("activeSpace").ToString();
    s->workspace->Handle(command, [weak = std::weak_ptr<State>(s), cb, theme, themed, to_library, before](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
      const auto state = weak.lock(); if (!state || !state->workspace) return;
      if (code) { cb->Failure(code, error); return; }
      const auto created = state->workspace->Snapshot()->GetString("activeSpace").ToString();
      if (created.empty() || created == before) { cb->Failure(500, "The new space did not open"); return; }
      // Started from Library's +: back to Library, where the new column now is.
      const auto finish = [weak, cb, to_library] {
        const auto state = weak.lock(); if (!state || !state->workspace) return;
        if (to_library) state->workspace->SetLibraryOpen(true);
        Reply(cb, state->workspace->Snapshot());
      };
      if (!themed) { finish(); return; }
      state->workspace->SetTheme(theme, true, [cb, finish](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
        if (code) cb->Failure(code, error); else finish();
      }, created);
    });
    return true;
  }
  if (preload) {
    // A hint, not a command: no snapshot in reply, and anything not eligible is ignored.
    if (d->GetSize()!=2 || d->GetType("id")!=VTYPE_STRING || d->GetString("id").length()!=36) { cb->Failure(400,"Invalid preload"); return true; }
    s->workspace->PreloadSaved(d->GetString("id").ToString());
    cb->Success("{}"); return true;
  }
  if (meeting) {
    if (s->private_window || s->standalone_window || d->GetSize() != 4 || d->GetType("id") != VTYPE_STRING ||
        d->GetString("id").length() != 36 || d->GetType("revision") != VTYPE_INT || d->GetType("index") != VTYPE_INT ||
        d->GetInt("index") < 0 || d->GetInt("index") >= 8) {
      cb->Failure(400, "Invalid meeting selection"); return true;
    }
    const auto id = d->GetString("id").ToString();
    const auto node = s->workspace->DetachedSeed(id);
    const auto target = s->workspace->SavedPreview(id);
    const auto cache = s->workspace->integration_previews();
    const auto value = target && target->starts_with("https://calendar.google.com/") && cache ? cache->Cached(*target) : nullptr;
    const auto items = value ? value->GetList("items") : nullptr;
    const auto index = static_cast<size_t>(d->GetInt("index"));
    const auto item = items && index < items->GetSize() ? items->GetDictionary(index) : nullptr;
    const auto now = static_cast<double>(std::time(nullptr)) * 1000;
    if (!node || !node->favorite || !item || !s->workspace->ProfileForNode(id) ||
        s->workspace->ProfileForNode(id) != s->workspace->ProfileForNode("") ||
        value->GetInt("revision") != d->GetInt("revision") || value->GetDouble("expiresAt") <= now ||
        !item->HasKey("startAt") || item->GetBool("reminderDismissed") ||
        now < item->GetDouble("startAt") - (dismiss_meeting ? 3600000 : 600000) || now >= item->GetDouble("endAt") ||
        !IntegrationJoinUrl(item->GetString("join").ToString())) {
      cb->Failure(409, "Meeting changed or expired"); return true;
    }
    if (dismiss_meeting) {
      item->SetBool("reminderDismissed", true);
      cache->SaveIndicator(*target);
      s->workspace->Refresh();
    } else {
      s->workspace->OpenLink(item->GetString("join").ToString(), true);
    }
    respond(); return true;
  }
  if (toggle_integration) {
    if (s->private_window || s->standalone_window || d->GetSize()!=4 || d->GetType("id")!=VTYPE_STRING ||
        d->GetString("id").length()!=36 || d->GetType("enabled")!=VTYPE_BOOL || d->GetType("provider")!=VTYPE_STRING ||
        !FindIntegrationSetting(d->GetString("provider").ToString())) { cb->Failure(400,"Invalid integration command"); return true; }
    const auto snapshot = s->workspace->Snapshot();
    const auto nodes = snapshot->GetList("nodes");
    for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) {
      const auto node = nodes->GetDictionary(i);
      if (node->GetString("id") != d->GetString("id") || !node->GetBool("pinned") || node->GetBool("archived") || node->GetBool("closing")) continue;
      const auto id = IntegrationForUrl(node->GetString("url").ToString());
      if (id != d->GetString("provider").ToString()) break;
      SaveIntegrationPreference(s, id, d->GetBool("enabled"), [weak = std::weak_ptr<State>(s), cb](const std::string& error) {
        if (const auto state = weak.lock(); error.empty() && state && state->workspace) Reply(cb, state->workspace->Snapshot());
        else cb->Failure(409, error.empty() ? "Workspace is unavailable" : error);
      });
      return true;
    }
    cb->Failure(404,"No integration for this pin"); return true;
  }
  if(integration) {
    const auto reject=[s,cb](int code,const char* reason){
      if(s->probe){auto event=CefDictionaryValue::Create();event->SetString("reason",reason);s->Record("integration_route_rejected",event);}
      cb->Failure(code,reason);return true;
    };
    const bool pull = d->HasKey("pull");
    if (d->GetSize() != (pull ? 7u : 6u) || d->GetType("id") != VTYPE_STRING || d->GetString("id").length() != 36 ||
        (pull && (d->GetType("pull") != VTYPE_STRING || d->GetString("pull").empty() || d->GetString("pull").length() > 512)))
      return reject(400, "Invalid integration anchor");
    for(const auto* key:{"x","y","width","height"})if(d->GetType(key)!=VTYPE_INT || d->GetInt(key)<0 || d->GetInt(key)>16384){cb->Failure(400,"Invalid integration bounds");return true;}
    const bool floating=source && source->GetIdentifier()==s->peek_id;
    if(!source || !s->window || !s->panel_popup ||
       (floating ? !s->sidebar_peek || !s->sidebar_peek->is_open() : !s->sidebar_visible)) return reject(409,"Sidebar is inactive");
    const auto handle=source->GetHost()->GetWindowHandle(); const auto root=s->window->GetWindowHandle();
    POINT origin{}, parent{}; RECT client{}; const float scale=GetDpiForWindow(root)/96.f;
    const int x=d->GetInt("x"),y=d->GetInt("y"),w=d->GetInt("width"),h=d->GetInt("height");
    if(!handle || !GetClientRect(handle,&client) || !ClientToScreen(handle,&origin) || !ClientToScreen(root,&parent) ||
       w<1 || h<1 || w>480 || h>200 || (x+w)*scale>client.right+2 || (y+h)*scale>client.bottom+2) return reject(400,"Integration anchor is outside sidebar");
    const CefRect anchor(x+static_cast<int>((origin.x-parent.x)/scale),y+static_cast<int>((origin.y-parent.y)/scale),w,h);
    if(!s->panel_popup->PreviewIntegration(d->GetString("id"),anchor,handle,pull ? d->GetString("pull").ToString() : std::string{}))return reject(409,"Integration is unavailable");
    respond();return true;
  }
  if(method=="browser.restartToUpdate") {
    if(d->GetSize()!=1){cb->Failure(400,"Invalid update command");return true;}
    if(!RequestUpdateRestart(s)){cb->Failure(409,"No update is ready");return true;}
    respond();return true;
  }
  if(method=="settings.openProfiles") {
    if(d->GetSize()!=1){cb->Failure(400,"Invalid profile settings command");return true;}
    ShowProfileSettings(s,true);respond();return true;
  }
  if(new_tab || address) {
    if(d->GetSize()!=2){cb->Failure(400,"Invalid shortcut command");return true;}
    ExecuteShortcut(s, address ? Shortcut::Address : Shortcut::NewTab);respond();
    if(source && source->GetIdentifier()==s->peek_id && s->sidebar_peek)s->sidebar_peek->Hide();
    return true;
  }
  if(drag) {
    s->workspace->HandleTabDrag(d,[cb](int code,const std::string& error,CefRefPtr<CefDictionaryValue> snapshot){
      if(code)cb->Failure(code,error);else Reply(cb,snapshot);
    });return true;
  }
  if(confirm_move) {
    // Moving live pages to a Space of another profile: the window's modal asks first.
    if(d->GetSize()!=3 || d->GetType("id")!=VTYPE_STRING || d->GetString("id").length()!=36 ||
       d->GetType("space")!=VTYPE_STRING || d->GetString("space").length()!=36) { cb->Failure(400,"Invalid move command");return true; }
    const bool floating = source && source->GetIdentifier() == s->peek_id;
    if (!source || !s->panel_popup || (floating ? !s->sidebar_peek || !s->sidebar_peek->is_open() : !s->sidebar_visible) ||
        !s->panel_popup->ConfirmProfileMove(d->GetString("id").ToString(),d->GetString("space").ToString()))
      cb->Failure(409,"Move confirmation is unavailable");
    else respond();
    return true;
  }
  if(x_badge) {
    if(d->GetSize()!=3 || d->GetType("id")!=VTYPE_STRING || d->GetString("id").length()!=36 || d->GetType("hidden")!=VTYPE_BOOL) {
      cb->Failure(400,"Invalid X badge command");return true;
    }
    s->workspace->SetXBadgeHidden(d->GetString("id"),d->GetBool("hidden"),[cb](int code,const std::string& error,CefRefPtr<CefDictionaryValue> snapshot) {
      if(code)cb->Failure(code,error);else Reply(cb,snapshot);
    });return true;
  }
  if (keep_loaded) {
    if (d->GetSize() != 3 || d->GetType("id") != VTYPE_STRING || d->GetString("id").length() != 36 || d->GetType("keep") != VTYPE_BOOL) {
      cb->Failure(400, "Invalid keep loaded command"); return true;
    }
    s->workspace->SetKeepLoaded(d->GetString("id"), d->GetBool("keep"), [cb](int code, const std::string& error, CefRefPtr<CefDictionaryValue> snapshot) {
      if (code) cb->Failure(code, error); else Reply(cb, snapshot);
    });
    return true;
  }
  if(d->GetSize()!=(mute?3u:2u) || d->GetType("id")!=VTYPE_STRING || d->GetString("id").length()!=36 || (mute && d->GetType("muted")!=VTYPE_BOOL)){
    cb->Failure(400,"Invalid tab command");return true;
  }
  std::string error;const auto id=d->GetString("id").ToString();
  if (edit_pinned) {
    const bool floating = source && source->GetIdentifier() == s->peek_id;
    if (!source || !s->panel_popup || (floating ? !s->sidebar_peek || !s->sidebar_peek->is_open() : !s->sidebar_visible) ||
        !s->panel_popup->EditPinnedPage(id)) cb->Failure(409, "Pinned page editor is unavailable");
    else respond();
    return true;
  }
  const int code=method=="tab.copyLink" ? s->workspace->CopyTabLink(id,error)
      : home ? s->workspace->SetPinnedPage(id,"","",error)
      : method=="tab.moveToNewSpace" ? s->workspace->MoveToNewSpace(id,error)
      : mute ? s->workspace->SetMuted(id,d->GetBool("muted"),error)
      : duplicate ? s->workspace->Duplicate(id,error)
      : s->workspace->ArchiveTodayTabs(id,method=="tab.archiveBelow",error,method=="tab.clearToday");
  if(code)cb->Failure(code,error);else respond();return true;
}
}
