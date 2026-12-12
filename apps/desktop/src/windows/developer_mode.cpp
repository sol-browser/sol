#include "windows/developer_mode.h"

#include "app/session.h"
#include "interface_strings.h"
#include "navigation/development_page.h"
#include "navigation/shortcut_settings.h"
#include "windows/devtools.h"
#include "windows/clipboard.h"
#include "windows/embedded_content.h"
#include "windows/page_capture.h"
#include "windows/panel_popup.h"
#include "include/views/cef_display.h"
#include "workspace/controller.h"
#include "include/cef_parser.h"

namespace red {
namespace {
// What the frontend's embedder API runs for a panel (Chromium's devtools_compatibility.js:
// DevToolsAPI.showPanel and enterInspectElementMode, as Chrome's own DevToolsWindow calls them).
std::string PanelScript(const std::string& panel) {
  std::string command;
  if (panel == "inspect") command = "DevToolsAPI.showPanel('elements');DevToolsAPI.enterInspectElementMode();";
  else if (panel == "console" || panel == "network") command = "DevToolsAPI.showPanel('" + panel + "');";
  else return {};
  // Chromium 158 installs InspectorView's ShowPanel listener asynchronously,
  // after the document loads. Wait for MainImpl's readiness promise. A later
  // click supersedes one still waiting for startup in this frontend.
  return R"JS((async()=>{
    const request = window.solPanelRequest = Symbol();
    for (let i = 0; i < 100 && !window.Main?.Main?.instanceForTest; ++i)
      await new Promise(resolve => setTimeout(resolve, 30));
    await window.Main?.Main?.instanceForTest?.readyForTest?.();
    if (request !== window.solPanelRequest || !window.InspectorFrontendAPI) return;
  )JS" + command + "})()";
}
CefRefPtr<CefBrowser> LoadedFrontend(const std::shared_ptr<State>& state, int target) {
  if (state->devtools_panel_requests.contains(target)) return nullptr;
  for (const auto& [id, source] : state->devtools_targets) {
    if (source != target) continue;
    const auto browser = state->browsers.find(id);
    if (browser != state->browsers.end() && !browser->second->IsLoading() &&
        browser->second->GetMainFrame()->GetURL().ToString().starts_with("devtools://devtools/")) return browser->second;
  }
  return nullptr;
}
}  // namespace

namespace {
struct DeveloperSite { std::string host, origin; };
DeveloperSite ParseDeveloperSite(const std::string& url) {
  CefURLParts parts;
  if (url.size() > 4096 || !CefParseURL(url, parts) || parts.username.length || parts.password.length) return {};
  const auto scheme = CefString(&parts.scheme).ToString();
  if (scheme != "http" && scheme != "https") return {};
  const auto host = CefString(&parts.host).ToString(), port = CefString(&parts.port).ToString();
  if (host.empty() || host.size() > 255) return {};
  return {host, scheme + "://" + host + (port.empty() ? "" : ":" + port)};
}
}  // namespace

std::string DeveloperHost(const std::string& url) { return ParseDeveloperSite(url).host; }

bool DeveloperSiteEnabled(const Preferences& prefs, const std::string& url) {
  const auto site = ParseDeveloperSite(url);
  return !site.host.empty() && DevelopmentEnabled(prefs.developer_sites, site.host, site.origin);
}

bool SetDeveloperSite(const std::shared_ptr<State>& state, const std::string& url, bool enabled,
                      std::function<void(const std::string&)> done) {
  if (state->private_window) return false;
  const auto site = ParseDeveloperSite(url);
  if (site.host.empty() || !state->session || !state->session->preferences || !state->session->preferences->Get().developer_mode) return false;
  auto next = state->session->preferences->Get();
  next.developer_sites.erase(site.origin);
  if (enabled != DevelopmentEnabled(next.developer_sites, site.host, site.origin)) {
    if (next.developer_sites.size() >= 500) return false;
    next.developer_sites[site.origin] = enabled;
  }
  const std::weak_ptr<AppSession> weak = state->session;
  state->session->preferences->Save(next, [weak, done = std::move(done)](const std::string& error) {
    if (const auto session = weak.lock())
      for (const auto& window : session->Windows()) if (window->workspace) window->workspace->DeveloperModeChanged();
    if (done) done(error);
  });
  return true;
}

bool ToggleDeveloperSite(const std::shared_ptr<State>& state) {
  if (!state->content || !state->session || !state->session->preferences) return false;
  const auto url = state->content->GetMainFrame()->GetURL().ToString();
  return SetDeveloperSite(state, url, !DeveloperSiteEnabled(state->session->preferences->Get(), url));
}

bool ShowPageDevToolsPanel(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& panel) {
  if (!page || !ShowPageDevTools(state, page, CefPoint(), false)) return false;
  const auto script = PanelScript(panel);
  if (script.empty()) return true;
  const int target = page->GetIdentifier();
  auto data = CefDictionaryValue::Create();
  data->SetInt("target_id", target);
  data->SetString("panel", panel);
  if (const auto frontend = LoadedFrontend(state, target)) {
    frontend->GetMainFrame()->ExecuteJavaScript(script, frontend->GetMainFrame()->GetURL(), 0);
    data->SetBool("waiting", false);
  } else {
    state->devtools_panel_requests[target] = panel;  // A new frontend: when its document has loaded.
    data->SetBool("waiting", true);
  }
  state->Record("devtools_panel_requested", data);
  return true;
}

void RunDevToolsPanelRequest(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> frontend, int target) {
  const auto request = state->devtools_panel_requests.find(target);
  if (request == state->devtools_panel_requests.end()) return;
  const auto script = PanelScript(request->second);
  state->devtools_panel_requests.erase(request);
  const auto frame = frontend->GetMainFrame();
  if (frame && !script.empty() && frame->GetURL().ToString().starts_with("devtools://devtools/"))
    frame->ExecuteJavaScript(script, frame->GetURL(), 0);
}

// Resolve the visible pane and run the action together. Focus followed by a
// second global command could otherwise target a different tab.
void WorkspaceController::DeveloperAction(CefRefPtr<CefDictionaryValue> request, Reply done) {
  const auto state = state_.lock();
  const auto action = request->GetString("action").ToString();
  const auto id = request->GetString("id").ToString();
  const bool panel = action == "inspect" || action == "console" || action == "network";
  const bool navigate = action == "navigate";
  if (request->GetSize() != (navigate ? 4U : 3U) || request->GetType("id") != VTYPE_STRING ||
      request->GetType("action") != VTYPE_STRING || id.size() != 36 ||
      (!panel && !navigate && action != "site" && action != "copy" && action != "portrait" && action != "capture") ||
      (navigate && (request->GetType("url") != VTYPE_STRING || DeveloperHost(request->GetString("url").ToString()).empty()))) {
    done(400, "Invalid developer toolbar command", nullptr); return;
  }
  const auto* split = SelectedSplit();
  const auto page = LiveBrowser(id);
  if (!ready_ || shutting_down_ || !state || !state->window || !state->embedded || !page || !closing_.empty() ||
      closing_commits_ || HasLinkPeek() || (split ? !split->Contains(id) : tree_.active_id != id) ||
      (!expanded_split_pane_.empty() && id != expanded_split_pane_) || IsProtectedMedia(id) ||
      !state->embedded->HasDeveloperBar(page->GetIdentifier()) || crashed_.contains(page->GetIdentifier()) ||
      !DevelopmentPage(page->GetMainFrame()->GetURL().ToString())) {
    done(409, "Developer toolbar unavailable", nullptr); return;
  }
  const bool activate = id != tree_.active_id;
  if (activate) {
    if (state->panel_popup && state->panel_popup->is_open()) state->panel_popup->Hide(false);
    tree_.active_id = id; EnsureActive(); Publish();
  }
  if (state->content != page) { done(409, "Page unavailable", nullptr); return; }
  if (navigate) { Navigate(request->GetString("url").ToString(), std::move(done)); return; }
  if (panel) {
    if (!ShowPageDevToolsPanel(state, page, action)) { done(409, "DevTools unavailable", nullptr); return; }
  } else if (action == "site") {
    if (!state->panel_popup) { done(409, "Site controls unavailable", nullptr); return; }
    const auto bounds = state->embedded->ExpectedPageBounds(page->GetIdentifier());
    const double scale = state->window->GetDisplay()->GetDeviceScaleFactor();
    state->panel_popup->Toggle("site", CefRect(static_cast<int>(bounds.x / scale) + 6,
        static_cast<int>(bounds.y / scale) - 34, 28, 28));
  } else if (action == "copy") {
    const auto code = CopyLinkText(state->window->GetWindowHandle(), page->GetMainFrame()->GetURL().ToWString());
    if (code) { done(code, InterfaceText(state->session->interface_locale, InterfaceMessage::WindowCopyFailed), nullptr); return; }
    state->embedded->Notify("copy", CefString(InterfaceText(state->session->interface_locale, InterfaceMessage::WindowCopied)).ToWString());
  } else {
    StartCapturePicker(state, action == "portrait");
  }
  if (activate) {
    TreeCommand command{TreeAction::Activate}; command.id = id; Dispatch(command, std::move(done), true);
  } else done(0, "", Snapshot());
}

void AddDeveloperItems(MenuPopup::Builder& menu, const std::shared_ptr<State>& state) {
  const std::weak_ptr<State> weak = state;
  const auto locale = state->session ? state->session->interface_locale : "en";
  const auto label = [locale](InterfaceMessage id) { return InterfaceText(locale, id); };
  const auto prefs = state->session && state->session->preferences ? state->session->preferences->Get() : Preferences{};
  const auto labels = ShortcutLabels(prefs);
  auto chord = labels->GetString("devTools").ToString();
  if (const auto more = chord.find(" / "); more != std::string::npos) chord.resize(more);
  for (size_t at; (at = chord.find(" + ")) != std::string::npos;) chord.replace(at, 3, "+");
  const bool page = state->content != nullptr && state->workspace && !state->workspace->ActiveProtectedMedia();
  const auto panel = [weak](std::string name) {
    return [weak, name] { if (const auto s = weak.lock(); s && s->content) ShowPageDevToolsPanel(s, s->content, name); };
  };
  menu.Add(label(InterfaceMessage::MenuDeveloperTools), "code", panel(""), chord, page);
  menu.Add(label(InterfaceMessage::MenuDevConsole), "terminal", panel("console"), "", page);
  menu.Add(label(InterfaceMessage::MenuDevNetwork), "globe", panel("network"), "", page);
  menu.Add(label(InterfaceMessage::MenuDevInspect), "crop", panel("inspect"), "", page);
  const auto url = state->content ? state->content->GetMainFrame()->GetURL().ToString() : std::string();
  if (page && !state->private_window && prefs.developer_mode && !DeveloperHost(url).empty()) {
    menu.Separator();
    menu.Add(label(InterfaceMessage::MenuDeveloperSite), "", [weak] { if (const auto s = weak.lock()) ToggleDeveloperSite(s); },
             "", true, DeveloperSiteEnabled(prefs, url), "", "developerSite");
  }
}
}  // namespace red
