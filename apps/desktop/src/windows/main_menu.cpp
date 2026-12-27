#include "app/browsing_profiles.h"
#include "windows/main_menu.h"
#include "app/session.h"
#include "easels/easel_commands.h"
#include "interface_strings.h"
#include "navigation/shortcut_settings.h"
#include <windows.h>
#include "include/cef_request_context.h"
#include "extensions/extension_catalog.h"
#include "navigation/shortcuts.h"
#include "windows/default_browser.h"
#include "windows/extension_popup.h"
#include "windows/extensions_window.h"
#include "windows/menu_popup.h"
#include "windows/panel_popup.h"
#include "windows/settings_window.h"
#include "windows/passwords_window.h"
#include "trust_policy.h"
#include "include/cef_id_mappers.h"
#include "workspace/controller.h"
#include "windows/update_window.h"
#include "windows/developer_mode.h"

namespace red {
namespace {
// The first chord of an action ("Ctrl + T / Ctrl + N" -> "Ctrl+T"), as a menu shows it.
std::string Chord(CefRefPtr<CefDictionaryValue> labels, const char* action) {
  auto label = labels->GetString(action).ToString();
  if (const auto more = label.find(" / "); more != std::string::npos) label.resize(more);
  for (size_t at; (at = label.find(" + ")) != std::string::npos;) label.replace(at, 3, "+");
  return label;
}
void Workspace(const std::shared_ptr<State>& state, CefRefPtr<CefDictionaryValue> request) {
  if (state->workspace) state->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
}
}  // namespace

void PinExtension(const std::shared_ptr<State>& state, const std::string& id, bool pinned) {
  const auto pins = ActiveProfilePins(state);
  if (!pins || !state->extensions || (pinned && !state->extensions->Find(id))) return;
  if (!pins->Set(id, pinned)) { if (state->workspace && pinned) state->workspace->Notify("Could not pin the extension."); return; }
  for (const auto& window : state->session->Windows()) if (window->workspace) window->workspace->Refresh();
  auto details = CefDictionaryValue::Create(); details->SetBool("pinned", pinned); state->Record("extension_pinned", details);
}

void ShowExtensionMenu(const std::shared_ptr<State>& state, const std::string& id, const CefPoint& at, const CefPoint& popup,
                       CefRefPtr<CefWindow> return_to, std::function<void()> chosen, std::function<void()> dismissed) {
  const auto* item = state->extensions ? state->extensions->Find(id) : nullptr;
  if (!item || !state->window) return;
  if (!state->menu_popup) state->menu_popup = std::make_shared<MenuPopup>(state);
  const std::weak_ptr<State> weak = state;
  const auto pins = ActiveProfilePins(state);
  const bool pinned = pins && pins->Contains(id);
  const auto locale = state->session ? state->session->interface_locale : "en";
  const auto label = [locale](InterfaceMessage id) { return InterfaceText(locale, id); };
  MenuPopup::Builder menu;
  const auto first = [chosen] { if (chosen) chosen(); };
  // Opening the extension replaces the popover it was asked from, as a click on the extension does.
  menu.Add(InterfaceTextWithName(locale, InterfaceMessage::MenuOpenExtension, item->name), "puzzle", [weak, id, popup, first] {
    first(); const auto s = weak.lock(); if (!s) return;
    if (s->panel_popup) s->panel_popup->Hide(false);
    RunExtension(s, id, popup);
  }, "", true, false, item->icon, "", MenuPopup::Selection::OpenPopup);
  menu.Add(pinned ? label(InterfaceMessage::MenuUnpinTopBar) : label(InterfaceMessage::MenuPinTopBar), pinned ? "pinOff" : "pin",
           [weak, id, pinned, first] { first(); if (const auto s = weak.lock()) PinExtension(s, id, !pinned); }, "", pins != nullptr && !state->private_window);
#if RED_CEF_EXTENSION_INCOGNITO
  // Chrome's "Allow in Incognito" (engine API; the extension reloads). Set on the
  // profile the extension is installed in: the default one for a private window.
  if (const auto context = state->WebContext(); context) {
    const bool allowed = context->IsExtensionAllowedInIncognito(id);
    menu.Add(label(InterfaceMessage::MenuAllowPrivate), "private", [weak, id, allowed, first] {
      first(); const auto s = weak.lock(); if (!s) return;
      const auto target = s->WebContext();
      const bool done = target && target->SetExtensionAllowedInIncognito(id, !allowed);
      auto data = CefDictionaryValue::Create(); data->SetBool("allowed", !allowed); data->SetBool("done", done);
      s->Record("extension_private_changed", data);
      if (s->panel_popup && s->panel_popup->is_open()) s->panel_popup->Publish();
    }, "", true, allowed);
  }
#endif
  menu.Separator();
  menu.Add(label(InterfaceMessage::MenuManageExtensions), "settings", [weak, first] {
    first(); const auto s = weak.lock(); if (!s) return;
    if (s->panel_popup) s->panel_popup->Hide(false);
    if (!s->extensions_window) s->extensions_window = std::make_shared<ExtensionsWindow>(s);
    s->extensions_window->Show();
  });
  static unsigned openings = 0;
  state->menu_popup->Open(menu, at, "extension:" + std::to_string(++openings), std::move(dismissed), return_to);
}

void ShowCopyMenu(const std::shared_ptr<State>& state, const CefRect& anchor) {
  if (!state->window || !state->workspace) return;
  if (!state->menu_popup) state->menu_popup = std::make_shared<MenuPopup>(state);
  const std::weak_ptr<State> weak = state;
  const auto run = [weak](std::function<void(const std::shared_ptr<State>&)> body) {
    return [weak, body = std::move(body)] { if (const auto s = weak.lock(); s && s->window && s->workspace && !s->workspace->WindowClosing()) body(s); };
  };
  const auto prefs = state->session && state->session->preferences ? state->session->preferences->Get() : Preferences{};
  const auto labels = ShortcutLabels(prefs);
  const auto origin = state->window->GetClientAreaBoundsInScreen();
  const CefPoint below(origin.x + anchor.x, origin.y + anchor.y + anchor.height + 6);
  const auto locale = state->session ? state->session->interface_locale : "en";
  const auto label = [locale](InterfaceMessage id) { return InterfaceText(locale, id); };
  MenuPopup::Builder menu;
  menu.Add(label(InterfaceMessage::MenuCopyLink), "copy", run([](const std::shared_ptr<State>& s) { s->workspace->CopyActiveLink(); }));
  menu.Add(label(InterfaceMessage::MenuSuperCopy), "link", run([](const std::shared_ptr<State>& s) { s->workspace->CopyActiveLink(LinkFormat::Clean); }), Chord(labels, "copyUrl"), true, false, "", "superCopy");
  menu.Add(label(InterfaceMessage::MenuCopyMarkdown), "hash", run([](const std::shared_ptr<State>& s) { s->workspace->CopyActiveLink(LinkFormat::Markdown); }), Chord(labels, "copyMarkdown"), true, false, "", "copyMarkdown");
  menu.Add(label(InterfaceMessage::MenuCopyRichLink), "text", run([](const std::shared_ptr<State>& s) { s->workspace->CopyActiveLink(LinkFormat::Rich); }), Chord(labels, "copyRichLink"), true, false, "", "copyRichLink");
  state->menu_popup->Open(menu, below, "copy");
  state->Record("copy_menu_shown");
}

void ShowLittleSpaces(const std::shared_ptr<State>& state, const CefRect& anchor) {
  if (!state->little_window || !state->window || !state->workspace || !state->session) return;
  const auto& spaces = state->session->workspace->tree.spaces;
  if (spaces.empty()) return;
  if (!state->menu_popup) state->menu_popup = std::make_shared<MenuPopup>(state);
  const auto origin = state->window->GetClientAreaBoundsInScreen();
  const auto locale = state->session ? state->session->interface_locale : "en";
  MenuPopup::Builder menu;
  for (const auto& space : spaces) {
    const auto name = InterfaceSpaceName(locale, space.name, space.position);
    const auto title = space.profile == state->active_profile ? name :
        InterfaceTextWithName(locale, InterfaceMessage::MenuAnotherProfile, name);
    menu.Add(title, "externalLink", [weak = std::weak_ptr<WorkspaceController>(state->workspace), id = space.id] {
      if (const auto workspace = weak.lock()) workspace->SendLittlePage(id, [weak](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
        if (code) if (const auto source = weak.lock()) source->Notify(error);
      });
    });
  }
  state->menu_popup->Open(menu, CefPoint(origin.x + anchor.x, origin.y + anchor.y + anchor.height + 6), "little-spaces");
}

void ShowMainMenu(const std::shared_ptr<State>& state, const CefRect& anchor) {
  if (!state->window || !state->workspace) return;
  if (!state->menu_popup) state->menu_popup = std::make_shared<MenuPopup>(state);
  const std::weak_ptr<State> weak = state;
  // Every action looks the window up again: the menu may outlive a closing window.
  const auto run = [weak](std::function<void(const std::shared_ptr<State>&)> body) {
    return [weak, body = std::move(body)] { if (const auto s = weak.lock(); s && s->window && s->workspace && !s->workspace->WindowClosing()) body(s); };
  };
  const auto shortcut = [run](Shortcut action) { return run([action](const std::shared_ptr<State>& s) { ExecuteShortcut(s, action); }); };
  const auto prefs = state->session && state->session->preferences ? state->session->preferences->Get() : Preferences{};
  const auto labels = ShortcutLabels(prefs);
  const auto snapshot = state->workspace->Snapshot();
  const bool standalone = state->standalone_window, sidebar = state->sidebar_visible && !standalone;
  const auto origin = state->window->GetClientAreaBoundsInScreen();
  const CefPoint below(origin.x + anchor.x, origin.y + anchor.y + anchor.height + 6);

  const auto locale = state->session ? state->session->interface_locale : "en";
  const auto label = [locale](InterfaceMessage id) { return InterfaceText(locale, id); };
  MenuPopup::Builder menu;
  const auto status = DefaultBrowserStatus();
  if (status->GetType("isDefault") == VTYPE_BOOL && !status->GetBool("isDefault"))
    menu.Add(label(InterfaceMessage::MenuSetDefault), "heart", run([](const std::shared_ptr<State>& s) {
      std::string error; OpenDefaultBrowserSettings(s->window->GetWindowHandle(), error);
    }));
  menu.Add(label(InterfaceMessage::MenuCheckUpdates), "reload", run([](const std::shared_ptr<State>& s) { ShowUpdateWindow(s); }), "", true, false, "", "checkUpdates");
  menu.Separator();
  menu.Add(label(InterfaceMessage::MenuNewTab), "plus", shortcut(Shortcut::NewTab), Chord(labels, "newTab"));
  menu.Add(label(InterfaceMessage::MenuNewWindow), "window", shortcut(Shortcut::NewWindow), Chord(labels, "newWindow"));
  menu.Add(label(InterfaceMessage::MenuNewPrivate), "private", shortcut(Shortcut::NewPrivateWindow), Chord(labels, "newPrivateWindow"));
  menu.Separator();

  // Spaces: create/rename run the sidebar's own flows; the list switches like Ctrl+1…9.
  auto& spaces = menu.Submenu(label(InterfaceMessage::MenuSpaces), "spaces", !standalone);
  spaces.Add(label(InterfaceMessage::MenuNewSpace), "plus", run([](const std::shared_ptr<State>& s) { s->workspace->RequestSidebar("newSpace"); }), "", sidebar);
  spaces.Add(label(InterfaceMessage::MenuRenameSpace), "pencil", run([](const std::shared_ptr<State>& s) { s->workspace->RequestSidebar("editSpace"); }), "", sidebar);
  spaces.Separator();
  const auto list = snapshot->GetList("spaces");
  const auto active = snapshot->GetString("activeSpace").ToString();
  const size_t count = list ? list->GetSize() : 0;
  size_t current = 0;
  for (size_t i = 0; i < count; ++i) if (list->GetDictionary(i)->GetString("id") == active) current = i;
  const auto switch_to = [run](const std::string& id) {
    return run([id](const std::shared_ptr<State>& s) {
      auto request = CefDictionaryValue::Create(); request->SetString("method", "space.switch"); request->SetString("id", id); Workspace(s, request);
    });
  };
  if (count > 1) {
    spaces.Add(label(InterfaceMessage::MenuNextSpace), "arrowRight", switch_to(list->GetDictionary((current + 1) % count)->GetString("id")));
    spaces.Add(label(InterfaceMessage::MenuPreviousSpace), "arrowLeft", switch_to(list->GetDictionary((current + count - 1) % count)->GetString("id")));
    spaces.Separator();
  }
  for (size_t i = 0; i < count; ++i) {
    const auto space = list->GetDictionary(i);
    const auto name = InterfaceSpaceName(locale, space->GetString("name").ToString(), space->GetInt("position"));
    const std::string key = "space" + std::to_string(i + 1);
    spaces.Add(name, "", switch_to(space->GetString("id")),
               i < 9 ? Chord(labels, key.c_str()) : "", true, space->GetString("id") == active);
  }

  auto& tabs = menu.Submenu(label(InterfaceMessage::MenuTabs), "tabs", true, "tabs");
  tabs.Add(label(InterfaceMessage::MenuCommandBar), "search", shortcut(Shortcut::Address), Chord(labels, "address"));
  tabs.Add(label(InterfaceMessage::MenuNewTab), "plus", shortcut(Shortcut::NewTab), Chord(labels, "newTab"));
  tabs.Add(label(InterfaceMessage::MenuPinTab), "pin", shortcut(Shortcut::Pin), Chord(labels, "pin"), state->content != nullptr && !standalone);
  tabs.Add(label(InterfaceMessage::MenuNewFolder), "folder", run([](const std::shared_ptr<State>& s) { s->workspace->RequestSidebar("newFolder"); }), "", sidebar);
  if (!standalone) {
    tabs.Add(label(InterfaceMessage::MenuNewEasel), "easel", run([](const std::shared_ptr<State>& s) { OpenNewEasel(s); }), "", !state->private_window);
    tabs.Add(label(InterfaceMessage::MenuEasels), "easel", run([](const std::shared_ptr<State>& s) { s->workspace->OpenEasels(); }), "", !state->private_window);
  }
  tabs.Separator();
  tabs.Add(label(InterfaceMessage::MenuRecentTab), "history", shortcut(Shortcut::RecentTab), Chord(labels, "recentTab"));
  tabs.Add(label(InterfaceMessage::MenuNextTab), "arrowDown", shortcut(Shortcut::NextTab), Chord(labels, "nextTab"), true, false, "", "nextTab");
  tabs.Add(label(InterfaceMessage::MenuPreviousTab), "arrowUp", shortcut(Shortcut::PreviousTab), Chord(labels, "previousTab"));
  tabs.Separator();
  tabs.Add(label(InterfaceMessage::MenuReopen), "undo", shortcut(Shortcut::ReopenClosed), Chord(labels, "reopenClosed"));
  if (!standalone) tabs.Add(label(InterfaceMessage::MenuArchive), "archive", run([anchor](const std::shared_ptr<State>& s) { if (s->panel_popup) s->panel_popup->Toggle("archive", anchor); }));

  // Extensions: the web profile's installed list, each opened as from a toolbar button.
  auto& extensions = menu.Submenu(label(InterfaceMessage::MenuExtensions), "puzzle", true, "extensions");
  extensions.Add(label(InterfaceMessage::MenuAddExtension), "plus", run([](const std::shared_ptr<State>& s) { s->workspace->OpenLink(kChromeWebStoreUrl, true); }));
  extensions.Add(label(InterfaceMessage::MenuManageExtensions), "settings", run([](const std::shared_ptr<State>& s) {
    if (!s->extensions_window) s->extensions_window = std::make_shared<ExtensionsWindow>(s);
    s->extensions_window->Show();
  }));
  if (state->extensions && !state->private_window && !state->workspace->ActiveProtectedMedia()) {
    const auto installed = state->extensions->List(state->WebContext());
    const auto pins = ActiveProfilePins(state);
    bool first = true;
    for (const auto& item : installed) {
      if (!item.action && item.popup.empty() && item.options.empty()) continue;
      if (first) { extensions.Separator(); first = false; }
      const std::string id = item.id;
      extensions.Add(item.name, "puzzle", run([id, below](const std::shared_ptr<State>& s) {
        RunExtension(s, id, below, ExtensionPopupSide::Left);
      }), "", true, false, item.icon, "", MenuPopup::Selection::OpenPopup);
    }
    // Pins: a checked row is on the top bar; choosing it toggles.
    if (pins && !first) {
      extensions.Separator();
      auto& pin = extensions.Submenu(label(InterfaceMessage::MenuPinTopBar), "pin");
      for (const auto& item : installed) {
        if (!item.action && item.popup.empty() && item.options.empty()) continue;
        const std::string id = item.id; const bool pinned = pins->Contains(id);
        pin.Add(item.name, "", run([id, pinned](const std::shared_ptr<State>& s) { PinExtension(s, id, !pinned); }), "", true, pinned);
      }
    }
  }

  auto& developer = menu.Submenu(label(InterfaceMessage::MenuDeveloper), "code");
  // DevTools, its Console, Network and Inspect, and developer mode for this site (windows/developer_mode.h).
  AddDeveloperItems(developer, state);
  developer.Separator();
  developer.Add(label(InterfaceMessage::MenuReloadBypass), "reload", shortcut(Shortcut::ReloadBypass), Chord(labels, "reloadBypass"), state->content != nullptr);
  menu.Separator();

  menu.Add(label(InterfaceMessage::MenuHistory), "history", shortcut(Shortcut::History), Chord(labels, "history"));
  menu.Add(label(InterfaceMessage::MenuDownloads), "download", shortcut(Shortcut::Downloads), Chord(labels, "downloads"));
  auto& passwords = menu.Submenu(label(InterfaceMessage::MenuPasswords), "lock", true, "passwords");
  // Not Chrome's IDC_MANAGE_PASSWORDS_FOR_PAGE: its bubble hits NOTREACHED (a
  // browser crash) when the page has no password state (Chromium 156
  // PasswordBubbleViewBase::CreateBubble), and Chrome only offers it from the
  // key icon Sol has no omnibox for. Sol's password manager, searched for the
  // page's site, in the page's own browsing profile.
  const auto page_search = state->content ? PasswordSearchForUrl(state->content->GetMainFrame()->GetURL().ToString()) : std::string();
  passwords.Add(label(InterfaceMessage::MenuPagePasswords), "lock", run([](const std::shared_ptr<State>& s) {
    if (!s->content) return;
    const auto search = PasswordSearchForUrl(s->content->GetMainFrame()->GetURL().ToString());
    const auto profile = ProfileForBrowser(s, s->content);
    if (!search.empty() && profile) ShowPasswords(s, profile->id, false, search);
  }), "", !page_search.empty() && !state->private_window && !standalone, false, "", "pagePasswords");
  passwords.Add(label(InterfaceMessage::MenuManagePasswords), "settings", run([](const std::shared_ptr<State>& s) {
    ShowPasswords(s, s->active_profile);
  }), "", !state->private_window && !standalone);
  menu.Separator();
  if (!standalone) menu.Add(label(InterfaceMessage::MenuTheme), "palette", run([anchor](const std::shared_ptr<State>& s) { if (s->panel_popup) s->panel_popup->Toggle("theme", anchor); }));
  menu.Add(label(InterfaceMessage::SettingsTitle), "settings",
      run([](const std::shared_ptr<State>& s) { ShowSettings(s); }), Chord(labels, "settings"), true, false, "", "settings");
  menu.Add(label(InterfaceMessage::MenuPrint), "print", shortcut(Shortcut::Print), Chord(labels, "print"), state->content != nullptr);
  menu.Add(label(InterfaceMessage::MenuCleanCopy), "link", shortcut(Shortcut::CopyUrl), Chord(labels, "copyUrl"), state->content != nullptr);
  auto& capture = menu.Submenu(label(InterfaceMessage::MenuScreenshot), "image", state->content != nullptr);
  capture.Add(label(InterfaceMessage::MenuSelectArea), "image", shortcut(Shortcut::Capture), Chord(labels, "capture"));
  capture.Add(label(InterfaceMessage::MenuVisibleArea), "image", shortcut(Shortcut::Screenshot), Chord(labels, "screenshot"));
  capture.Add(label(InterfaceMessage::MenuFullPage), "image", shortcut(Shortcut::FullPageScreenshot), Chord(labels, "fullPageScreenshot"));
  menu.Separator();
  menu.Add(label(InterfaceMessage::MenuCloseWindow), "close", run([](const std::shared_ptr<State>& s) { s->window->Close(); }), Chord(labels, "closeWindow"));

  state->menu_popup->Open(menu, below, "main");
  state->Record("main_menu_shown");
}
}  // namespace red
