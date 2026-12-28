#include "experiments/utility_windows_probe.h"
#include "experiments/link_headers_probe.h"
#include "experiments/platform_codecs_probe.h"
#include "experiments/devtools_probe.h"
#include "experiments/focus_probe.h"
#include "experiments/profiles_probe.h"
#include "experiments/passwords_probe.h"
#include "experiments/page_background_probe.h"
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "workspace/controller.h"
#include "windows/devtools.h"
#include "windows/command_bar.h"
#include "windows/menu_popup.h"
#include "app/preferences.h"
#include "app/session.h"
#include "app/auto_archive.h"
#include "reader/reader_mode.h"
namespace red {
namespace {
void Click(CefRefPtr<CefBrowser> page) {
  for (const char* type : {"mousePressed", "mouseReleased"}) {
    auto params = CefDictionaryValue::Create(); params->SetString("type", type);
    params->SetDouble("x", 60); params->SetDouble("y", 60); params->SetString("button", "left"); params->SetInt("clickCount", 1);
    page->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", params);
  }
  // Leave the test link after clicking: its URL status bubble obscures the
  // source's bottom-left corner and invalidates composed corner captures.
  auto move = CefDictionaryValue::Create(); move->SetString("type", "mouseMoved");
  move->SetDouble("x", 200); move->SetDouble("y", 200);
  page->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", move);
}
// Cycle mode: open Link Peek, let it settle, dismiss it, repeat. The close
// capture/return evidence comes from EmbeddedContent's link_peek_* records.
void Cycle(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page, int left) {
  auto state = weak.lock(); if (!state) return;
  // The last dismissal (1.6 s after the last click) must land before the probe ends.
  if (!left) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) { if (auto s = weak.lock()) s->link_headers_done = true; }, weak), 1200);
    return;
  }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
    if (auto state = weak.lock(); state && state->workspace) state->workspace->DismissLinkPeek();
  }, weak), state->link_headers_quick ? 300 : 1600);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page, int left) {
    if (left > 1) Click(page);
    Cycle(weak, page, left - 1);
  }, weak, page, left), 2800);
}
void Hover(CefRefPtr<CefBrowser> page, int x, int y) {
  if (!page || !page->IsValid()) return;
  auto params = CefDictionaryValue::Create(); params->SetString("type", "mouseMoved");
  params->SetInt("x", x); params->SetInt("y", y);
  page->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", params);
}
void LinkStatus(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> source) {
  const auto at = [&](int ms, auto task) { CefPostDelayedTask(TID_UI, base::BindOnce(task, weak, source), ms); };
  if (auto s = weak.lock(); s && s->workspace) s->workspace->TogglePin();
  at(800, [](std::weak_ptr<State>, CefRefPtr<CefBrowser> page) { Hover(page,60,60); });
  at(1800, [](std::weak_ptr<State>, CefRefPtr<CefBrowser> page) { Hover(page,300,250); });
  at(2300, [](std::weak_ptr<State>, CefRefPtr<CefBrowser> page) { Hover(page,60,110); });
  at(3200, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser>) { if (auto s=weak.lock(); s && s->window) s->window->Maximize(); });
  at(4100, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser>) { if (auto s=weak.lock(); s && s->window) s->window->Restore(); });
  at(4700, [](std::weak_ptr<State>, CefRefPtr<CefBrowser> page) { Hover(page,60,160); });
  at(5600, [](std::weak_ptr<State>, CefRefPtr<CefBrowser> page) { Hover(page,300,250); });
  at(6200, [](std::weak_ptr<State>, CefRefPtr<CefBrowser> page) { Click(page); });
  at(8500, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> source) {
    if (auto s=weak.lock(); s && s->content && s->content!=source) Hover(s->content,60,60);
  });
  // An empty callback from the source must not clear the preview's label.
  at(9000, [](std::weak_ptr<State>, CefRefPtr<CefBrowser> page) { Hover(page,300,250); });
  at(9500, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> source) {
    if (auto s=weak.lock(); s && s->content && s->content!=source) Hover(s->content,300,250);
  });
  at(10200, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser>) { if (auto s=weak.lock(); s && s->workspace) s->workspace->DismissLinkPeek(); });
  at(11400, [](std::weak_ptr<State>, CefRefPtr<CefBrowser> page) { Hover(page,60,60); });
  at(12400, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    Hover(page,300,250); if (auto s=weak.lock()) s->link_headers_done=true;
  });
}
// Park mode: open Link Peek, open another tab (the preview parks with its
// source), then return to the source tab (it comes back). Records whether a
// preview is shown and whether the source tab carries the preview's mark.
void Step(std::weak_ptr<State> weak, const char* name) {
  auto state = weak.lock(); if (!state || !state->workspace) return;
  bool marked = false;
  if (const auto snapshot = state->workspace->Snapshot()) if (const auto nodes = snapshot->GetList("nodes"))
    for (size_t i = 0; i < nodes->GetSize(); ++i) if (const auto node = nodes->GetDictionary(i); node && node->GetBool("peek")) marked = true;
  auto data = CefDictionaryValue::Create(); data->SetString("step", name);
  data->SetBool("shown", state->workspace->HasLinkPeek()); data->SetBool("marked", marked);
  state->Record("link_peek_park_step", data);
}
void Park(std::weak_ptr<State> weak, std::string other) {
  const auto at = [&](int ms, auto task) { CefPostDelayedTask(TID_UI, base::BindOnce(task, weak, other), ms); };
  at(1600, [](std::weak_ptr<State> weak, std::string) { Step(weak, "opened"); });
  at(1700, [](std::weak_ptr<State> weak, std::string other) { if (auto s = weak.lock(); s && s->workspace) s->workspace->OpenLink(other, true); });
  at(3200, [](std::weak_ptr<State> weak, std::string) { Step(weak, "away"); });
  at(3300, [](std::weak_ptr<State> weak, std::string) { if (auto s = weak.lock(); s && s->workspace) s->workspace->CycleTab(true); });
  at(4800, [](std::weak_ptr<State> weak, std::string) { Step(weak, "back"); });
  at(5200, [](std::weak_ptr<State> weak, std::string) { if (auto s = weak.lock()) s->link_headers_done = true; });
}
// Peek-tab mode: Ctrl+click a link inside the preview. The new background tab
// must stay off screen (Chrome shows a new child again after Sol hid it), and
// closing that tab must leave the preview open. Then closing the source tab
// still closes its preview.
void PeekTabStep(std::weak_ptr<State> weak, const char* name) {
  auto state = weak.lock(); if (!state || !state->workspace || !state->window) return;
  const HWND root = state->window->GetWindowHandle();
  RECT client{}; GetClientRect(root, &client); MapWindowPoints(root, nullptr, reinterpret_cast<POINT*>(&client), 2);
  int tabs = 0, on_screen = 0;
  for (const auto& [id, browser] : state->browsers) {
    if (browser->GetMainFrame()->GetURL().ToString().find("/other") == std::string::npos) continue;
    ++tabs;
    const HWND page = browser->GetHost()->GetWindowHandle();
    RECT rect{}, shown{}; GetWindowRect(page, &rect);
    if (IsWindowVisible(page) && IntersectRect(&shown, &rect, &client)) ++on_screen;
  }
  auto data = CefDictionaryValue::Create(); data->SetString("step", name);
  data->SetBool("peek", state->workspace->HasLinkPeek());
  data->SetBool("peek_focused", state->content && state->workspace->IsLinkPeekBrowser(state->content->GetIdentifier()));
  data->SetInt("tabs", tabs); data->SetInt("on_screen", on_screen);
  state->Record("peek_tab_step", data);
}
void CloseTab(const std::shared_ptr<State>& state, const std::string& part) {
  const auto snapshot = state->workspace->Snapshot(); const auto nodes = snapshot->GetList("nodes");
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) if (const auto node = nodes->GetDictionary(i);
      node->GetString("currentUrl").ToString().find(part) != std::string::npos || node->GetString("url").ToString().find(part) != std::string::npos) {
    auto request = CefDictionaryValue::Create(); request->SetString("method", "tree.close"); request->SetString("id", node->GetString("id"));
    request->SetDouble("expectedRevision", snapshot->GetDouble("treeRevision"));
    state->workspace->Handle(request, [weak = std::weak_ptr<State>(state)](int code, const std::string&, CefRefPtr<CefDictionaryValue>) {
      if (auto s = weak.lock()) { auto data = CefDictionaryValue::Create(); data->SetInt("code", code); s->Record("peek_tab_close", data); }
    });
    return;
  }
}
void PeekTab(std::weak_ptr<State> weak) {
  const auto at = [&](int ms, auto task) { CefPostDelayedTask(TID_UI, base::BindOnce(task, weak), ms); };
  at(3500, [](std::weak_ptr<State> weak) { PeekTabStep(weak, "opened"); });
  at(3600, [](std::weak_ptr<State> weak) {
    auto s = weak.lock(); if (!s || !s->content) return;
    for (const char* type : {"mousePressed", "mouseReleased"}) {
      auto params = CefDictionaryValue::Create(); params->SetString("type", type); params->SetInt("modifiers", 2);
      params->SetDouble("x", 60); params->SetDouble("y", 60); params->SetString("button", "left"); params->SetInt("clickCount", 1);
      s->content->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", params);
    }
  });
  at(6000, [](std::weak_ptr<State> weak) { PeekTabStep(weak, "background"); });
  at(6100, [](std::weak_ptr<State> weak) { if (auto s = weak.lock()) CloseTab(s, "/other"); });
  at(8000, [](std::weak_ptr<State> weak) { PeekTabStep(weak, "tab_closed"); });
  at(8100, [](std::weak_ptr<State> weak) { if (auto s = weak.lock(); s && s->workspace->HasLinkPeek()) CloseTab(s, "/source"); });
  at(10000, [](std::weak_ptr<State> weak) { PeekTabStep(weak, "source_closed"); });
  // Leave a page on screen for FinishProbe.
  at(10100, [](std::weak_ptr<State> weak) {
    if (auto s = weak.lock()) s->workspace->OpenLink(s->initial_url.substr(0, s->initial_url.rfind('/')) + "/finish", true); });
  at(12000, [](std::weak_ptr<State> weak) { if (auto s = weak.lock()) s->link_headers_done = true; });
}
// Minimize mode: the visible page's native size before, while and after the
// window is minimized (a page resized while minimized repaints on restore).
void PageSize(std::weak_ptr<State> weak, const char* name) {
  auto state = weak.lock(); if (!state || !state->content) return;
  RECT rect{}; GetWindowRect(state->content->GetHost()->GetWindowHandle(), &rect);
  auto data = CefDictionaryValue::Create(); data->SetString("step", name);
  data->SetInt("width", rect.right - rect.left); data->SetInt("height", rect.bottom - rect.top);
  data->SetBool("minimized", state->window && state->window->IsMinimized());
  data->SetInt("preferred_sidebar",state->sidebar_width);
  if(state->workspace)data->SetInt("snapshot_sidebar",state->workspace->Snapshot()->GetInt("sidebarWidth"));
  state->Record("link_headers_page_size", data);
  if(state->window&&!state->window->IsMinimized()&&state->workspace){
    const auto shell=state->browsers.find(state->shell_id);
    if(shell!=state->browsers.end()){
      const auto expected=state->workspace->Snapshot()->GetInt("sidebarWidth");
      const auto script="requestAnimationFrame(()=>requestAnimationFrame(()=>{const sidebar=document.querySelector('.sidebar');const width=sidebar?.getBoundingClientRect().width??-1;console.info('RED_SIDEBAR_RESTORE:'+JSON.stringify({step:'"+std::string(name)+"',width,expected:"+std::to_string(expected)+",passed:Math.abs(width-"+std::to_string(expected)+")<1}));}));";
      shell->second->GetMainFrame()->ExecuteJavaScript(script,shell->second->GetMainFrame()->GetURL(),0);
    }
  }
}
void Minimize(std::weak_ptr<State> weak) {
  const auto at = [&](int ms, auto task) { CefPostDelayedTask(TID_UI, base::BindOnce(task, weak), ms); };
  at(500, [](std::weak_ptr<State> weak) { if(auto s=weak.lock();s&&s->workspace)s->workspace->SetSidebarWidth(336,false,[](int,const std::string&,CefRefPtr<CefDictionaryValue>){}); });
  at(1000, [](std::weak_ptr<State> weak) { PageSize(weak, "before"); if (auto s = weak.lock(); s && s->window) s->window->Minimize(); });
  // A media/title update can publish while minimized. Force that race rather
  // than depending on the fixture to emit a title change at the right instant.
  at(1800, [](std::weak_ptr<State> weak) { if(auto s=weak.lock();s&&s->workspace&&s->content)s->workspace->OnPageChanged(s->content); });
  at(2200, [](std::weak_ptr<State> weak) { PageSize(weak, "minimized"); if (auto s = weak.lock(); s && s->window) s->window->Restore(); });
  at(3200, [](std::weak_ptr<State> weak) { PageSize(weak, "restored"); });
  at(3600, [](std::weak_ptr<State> weak) { if(auto s=weak.lock();s&&s->window)s->window->Maximize(); });
  at(4200, [](std::weak_ptr<State> weak) { PageSize(weak,"max_before");if(auto s=weak.lock();s&&s->window)s->window->Minimize(); });
  at(4800, [](std::weak_ptr<State> weak) { if(auto s=weak.lock();s&&s->workspace&&s->content)s->workspace->OnPageChanged(s->content); });
  at(5200, [](std::weak_ptr<State> weak) { PageSize(weak,"max_minimized");if(auto s=weak.lock();s&&s->window)s->window->Restore(); });
  at(6400, [](std::weak_ptr<State> weak) { PageSize(weak,"max_restored"); });
  at(7000, [](std::weak_ptr<State> weak) { if(auto s=weak.lock();s&&s->window)s->window->Restore(); });
  at(7500, [](std::weak_ptr<State> weak) { PageSize(weak,"repeat_before");if(auto s=weak.lock();s&&s->window)s->window->Minimize(); });
  at(8100, [](std::weak_ptr<State> weak) { if(auto s=weak.lock();s&&s->workspace&&s->content)s->workspace->OnPageChanged(s->content); });
  at(8500, [](std::weak_ptr<State> weak) { PageSize(weak,"repeat_minimized");if(auto s=weak.lock();s&&s->window)s->window->Restore(); });
  at(9500, [](std::weak_ptr<State> weak) { PageSize(weak,"repeat_restored"); });
  at(10000, [](std::weak_ptr<State> weak) { if(auto s=weak.lock())s->link_headers_done=true; });
}
// Unload mode (with --probe-unload: 3 s idle limit): the source tab goes to
// the background, must be unloaded (not live, still listed), and must load
// again when selected.
void SourceLive(std::weak_ptr<State> weak, const char* name) {
  auto state = weak.lock(); if (!state || !state->workspace) return;
  bool listed = false, live = false;
  if (const auto snapshot = state->workspace->Snapshot()) if (const auto nodes = snapshot->GetList("nodes"))
    for (size_t i = 0; i < nodes->GetSize(); ++i) if (const auto node = nodes->GetDictionary(i);
        node && node->GetString("currentUrl").ToString().find("/source") != std::string::npos) { listed = !node->GetBool("archived"); live = node->GetBool("live"); }
  auto data = CefDictionaryValue::Create(); data->SetString("step", name); data->SetBool("listed", listed); data->SetBool("live", live);
  state->Record("unload_probe_step", data);
}
// "Keep loaded" on the page that is now in the background; then off again.
void KeepOther(std::weak_ptr<State> weak, const std::string& other, bool keep) {
  const auto state = weak.lock(); if (!state || !state->workspace) return;
  const auto snapshot = state->workspace->Snapshot();
  const auto nodes = snapshot ? snapshot->GetList("nodes") : nullptr;
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) {
    const auto node = nodes->GetDictionary(i);
    if (node->GetString("url").ToString() != other) continue;
    state->workspace->SetKeepLoaded(node->GetString("id"), keep, [weak, keep](int code, const std::string&, CefRefPtr<CefDictionaryValue>) {
      if (const auto s = weak.lock()) {
        auto data = CefDictionaryValue::Create(); data->SetBool("keep", keep); data->SetInt("code", code);
        s->Record("keep_loaded_set", data);
      }
    });
    return;
  }
}
void OtherLive(std::weak_ptr<State> weak, const std::string& other, const char* name) {
  const auto state = weak.lock(); if (!state || !state->workspace) return;
  const auto snapshot = state->workspace->Snapshot();
  const auto nodes = snapshot ? snapshot->GetList("nodes") : nullptr;
  auto data = CefDictionaryValue::Create(); data->SetString("step", name);
  data->SetBool("listed", false); data->SetBool("live", false); data->SetBool("kept", false);
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) {
    const auto node = nodes->GetDictionary(i);
    if (node->GetString("url").ToString() != other) continue;
    data->SetBool("listed", !node->GetBool("archived")); data->SetBool("live", node->GetBool("live"));
    data->SetBool("kept", node->GetBool("keepLoaded"));
  }
  state->Record("keep_loaded_step", data);
}
void Unload(std::weak_ptr<State> weak, std::string other) {
  const auto at = [&](int ms, auto task) { CefPostDelayedTask(TID_UI, base::BindOnce(task, weak, other), ms); };
  at(1000, [](std::weak_ptr<State> weak, std::string) { SourceLive(weak, "start"); });
  at(1100, [](std::weak_ptr<State> weak, std::string other) { if (auto s = weak.lock(); s && s->workspace) s->workspace->OpenLink(other, true); });
  at(10000, [](std::weak_ptr<State> weak, std::string) { SourceLive(weak, "idle"); if (auto s = weak.lock(); s && s->workspace) s->workspace->CycleTab(true); });
  at(12500, [](std::weak_ptr<State> weak, std::string) { SourceLive(weak, "back"); });
  at(10600, [](std::weak_ptr<State> weak, std::string other) { KeepOther(weak, other, true); });
  at(18000, [](std::weak_ptr<State> weak, std::string other) { OtherLive(weak, other, "kept"); KeepOther(weak, other, false); });
  at(27000, [](std::weak_ptr<State> weak, std::string other) { OtherLive(weak, other, "allowed"); });
  at(27500, [](std::weak_ptr<State> weak, std::string) { if (auto s = weak.lock()) s->link_headers_done = true; });
}
void SetProbePressure(const std::shared_ptr<State>& state, bool low) {
  if (state->probe && state->session && state->session->auto_archive &&
      (state->initial_url.starts_with("http://127.0.0.1:") || state->initial_url.starts_with("http://localhost:")))
    state->session->auto_archive->SetMemoryPressureForProbe(low);
}
void PressureStep(const std::shared_ptr<State>& state, const char* step, bool select_source = false) {
  const auto snapshot = state->workspace->Snapshot();
  const auto nodes = snapshot->GetList("nodes");
  if (!nodes) return;
  auto details = CefDictionaryValue::Create();
  details->SetString("step", step);
  std::string source;
  for (size_t i = 0; i < nodes->GetSize(); ++i) {
    const auto row = nodes->GetDictionary(i);
    if (!row) continue;
    const auto url = row->GetString("currentUrl").ToString();
    const char* key = url.find("/source") != std::string::npos ? "source" :
        url.ends_with("/second") ? "second" : url.ends_with("/other") ? "other" : nullptr;
    if (!key) continue;
    const auto id = row->GetString("id").ToString();
    auto tab = CefDictionaryValue::Create();
    tab->SetBool("listed", !row->GetBool("archived") && !row->GetBool("closing"));
    tab->SetBool("live", row->GetBool("live"));
    tab->SetBool("active", snapshot->GetString("activeId") == id);
    details->SetDictionary(key, tab);
    if (url.find("/source") != std::string::npos) source = id;
  }
  state->Record("pressure_probe_step", details);
  if (select_source && !source.empty()) {
    auto request = CefDictionaryValue::Create();
    request->SetString("method", "tree.activate"); request->SetString("id", source);
    request->SetDouble("expectedRevision", snapshot->GetDouble("treeRevision"));
    state->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
  }
}
void PressureUnload(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  const bool veto = url.ends_with("?pressure-veto");
  const auto base = url.substr(0, url.find("/source"));
  const auto at = [&](int ms, auto task) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, decltype(task) task) {
      if (const auto state = weak.lock(); state && state->workspace) task(state);
    }, std::weak_ptr<State>(state), std::move(task)), ms);
  };
  if (veto) CefPostDelayedTask(TID_UI, base::BindOnce(&Click, page), 600);
  at(1100, [base](const auto& state) { state->workspace->OpenLink(base + "/second", true); });
  at(2800, [base](const auto& state) { state->workspace->OpenLink(base + "/other", true); });
  at(5800, [](const auto& state) { PressureStep(state, "normal"); SetProbePressure(state, true); });
  at(8000, [veto](const auto& state) { PressureStep(state, "first"); if (!veto) SetProbePressure(state, false); });
  at(10500, [](const auto& state) { SetProbePressure(state, false); PressureStep(state, "recovered", true); });
  at(13000, [](const auto& state) { PressureStep(state, "reopened"); state->link_headers_done = true; });
}
// Discard mode (scripts/discard_history_experiment.py, --probe-unload): the
// source tab follows a link to /source2, scrolls and fills a field, goes to the
// background, is unloaded for memory and, selected again, must come back with
// its back entry, scroll position and field value (engine navigation state).
class DiscardReport final : public CefDevToolsMessageObserver {
 public:
  explicit DiscardReport(std::weak_ptr<State> state) : state_(std::move(state)) {}
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int, bool ok, const void* data, size_t size) override {
    if (!ok || size > 8192) return;
    const auto json = CefParseJSON(data, size, JSON_PARSER_RFC);
    const auto outer = json && json->GetType() == VTYPE_DICTIONARY ? json->GetDictionary() : nullptr;
    const auto result = outer ? outer->GetDictionary("result") : nullptr;
    const auto value = result ? result->GetDictionary("value") : nullptr;
    if (!value || !value->GetBool("sol_discard_probe")) return;
    if (auto state = state_.lock()) state->Record("discard_probe_page", value->Copy(false));
  }
 private:
  std::weak_ptr<State> state_;
  IMPLEMENT_REFCOUNTING(DiscardReport);
};
std::string g_discard_source_id;
// --probe-link-headers=discard-reader: /source2 is in reader mode when it is unloaded; it must come back as the
// reader page, saved as /source2, and archived from reader mode it must reopen /source2.
bool DiscardReader() { return CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-link-headers") == "discard-reader"; }
void AskDiscardPage(std::weak_ptr<State> weak, const char* when) {
  auto state = weak.lock(); if (!state || !state->workspace) return;
  const auto browser = state->workspace->LiveBrowser(g_discard_source_id);
  auto data = CefDictionaryValue::Create(); data->SetString("step", when); data->SetBool("live", browser != nullptr);
  if (browser) {
    data->SetString("url", browser->GetMainFrame()->GetURL()); data->SetBool("loading", browser->IsLoading());
    data->SetBool("can_go_back", browser->CanGoBack());
  }
  if (DiscardReader()) if (const auto snapshot = state->workspace->Snapshot()) {
    data->SetString("address_bar", snapshot->GetString("url")); data->SetBool("reader", snapshot->GetBool("reader"));
    const auto nodes = snapshot->GetList("nodes");
    for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) if (const auto node = nodes->GetDictionary(i); node && node->GetString("id") == g_discard_source_id) {
      data->SetString("saved", node->GetString("url")); data->SetString("current", node->GetString("currentUrl"));
      data->SetString("title", node->GetString("pageTitle"));
    }
  }
  state->Record("discard_probe_step", data);
  if (!browser) return;
  // One registration per page (the restored page is a new browser).
  static std::map<int, CefRefPtr<CefRegistration>> observers;
  if (!observers.contains(browser->GetIdentifier()))
    observers[browser->GetIdentifier()] = browser->GetHost()->AddDevToolsMessageObserver(new DiscardReport(weak));
  auto args = CefDictionaryValue::Create(); args->SetBool("returnByValue", true);
  args->SetString("expression", std::string("({ sol_discard_probe: true, when: '") + when + "', path: location.pathname, "
      "history: history.length, y: Math.round(scrollY), field: document.querySelector('input')?.value ?? null, "
      "nav: performance.getEntriesByType('navigation')[0]?.type ?? '' })");
  browser->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", args);
}
void WaitDiscardLoaded(std::weak_ptr<State> weak, int tries) {
  auto s = weak.lock(); if (!s || !s->workspace) return;
  const auto browser = s->workspace->LiveBrowser(g_discard_source_id);
  if ((!browser || browser->IsLoading()) && tries > 0) {
    CefPostDelayedTask(TID_UI, base::BindOnce(&WaitDiscardLoaded, weak, tries - 1), 250); return;
  }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) { AskDiscardPage(weak, "back"); }, weak), 500);
  if (DiscardReader()) {
    const auto later = [&](int ms, void (*task)(std::weak_ptr<State>)) { CefPostDelayedTask(TID_UI, base::BindOnce(task, weak), ms); };
    later(1200, [](std::weak_ptr<State> weak) {
      if (auto s = weak.lock(); s && s->workspace) s->workspace->Close(g_discard_source_id, true, {});
    });
    later(3000, [](std::weak_ptr<State> weak) { if (auto s = weak.lock(); s && s->workspace) s->workspace->ReopenClosed(); });
    later(6000, [](std::weak_ptr<State> weak) { AskDiscardPage(weak, "reopened"); });
    later(7000, [](std::weak_ptr<State> weak) { if (auto s = weak.lock()) s->link_headers_done = true; });
    return;
  }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) { if (auto s = weak.lock()) s->link_headers_done = true; }, weak), 1500);
}
void Discard(std::weak_ptr<State> weak, std::string other) {
  if (auto s = weak.lock(); s && s->workspace) if (const auto snapshot = s->workspace->Snapshot()) if (const auto nodes = snapshot->GetList("nodes"))
    for (size_t i = 0; i < nodes->GetSize(); ++i) if (const auto node = nodes->GetDictionary(i);
        node && node->GetString("currentUrl").ToString().find("/source") != std::string::npos) g_discard_source_id = node->GetString("id");
  const auto at = [&](int ms, auto task) { CefPostDelayedTask(TID_UI, base::BindOnce(task, weak, other), ms); };
  at(800, [](std::weak_ptr<State> weak, std::string) {
    auto s = weak.lock(); if (!s || !s->workspace) return;
    if (const auto b = s->workspace->LiveBrowser(g_discard_source_id)) b->GetMainFrame()->ExecuteJavaScript("location.href = '/source2'", "", 0);
  });
  if (DiscardReader()) at(1900, [](std::weak_ptr<State> weak, std::string) { if (auto s = weak.lock()) ToggleReaderMode(s); });
  else at(2500, [](std::weak_ptr<State> weak, std::string) {
    auto s = weak.lock(); if (!s || !s->workspace) return;
    if (const auto b = s->workspace->LiveBrowser(g_discard_source_id))
      b->GetMainFrame()->ExecuteJavaScript("const f = document.querySelector('input'); f.focus(); f.value = 'kept by discard';"
          " f.dispatchEvent(new Event('input', { bubbles: true })); f.blur(); scrollTo(0, 1500);", "", 0);
  });
  at(3200, [](std::weak_ptr<State> weak, std::string) { AskDiscardPage(weak, "before"); });
  at(3600, [](std::weak_ptr<State> weak, std::string other) { if (auto s = weak.lock(); s && s->workspace) s->workspace->OpenLink(other, true); });
  at(6300, [](std::weak_ptr<State> weak, std::string) { if (const auto s = weak.lock()) SetProbePressure(s, true); });
  at(9500, [](std::weak_ptr<State> weak, std::string) {
    AskDiscardPage(weak, "idle");
    if (auto s = weak.lock(); s && s->workspace) { SetProbePressure(s, false); s->workspace->CycleTab(true); }
  });
  // The restored page is created and loaded on selection; a Dev engine can take
  // seconds. Ask once it has finished loading (form state is applied on load).
  at(11000, [](std::weak_ptr<State> weak, std::string) { WaitDiscardLoaded(weak, 36); });
}
// Asks a page where its animations are (Runtime.evaluate) and records the answer
// as preload_probe_animations: works on any site, e.g. the live sol-browser.app.
class AnimationReport final : public CefDevToolsMessageObserver {
 public:
  explicit AnimationReport(std::weak_ptr<State> state) : state_(std::move(state)) {}
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int, bool ok, const void* data, size_t size) override {
    if (!ok || size > 8192) return;
    const auto json = CefParseJSON(data, size, JSON_PARSER_RFC);
    const auto outer = json && json->GetType() == VTYPE_DICTIONARY ? json->GetDictionary() : nullptr;
    const auto result = outer ? outer->GetDictionary("result") : nullptr;
    const auto value = result ? result->GetDictionary("value") : nullptr;
    if (!value || !value->GetBool("sol_animation_probe")) return;
    if (auto state = state_.lock()) state->Record("preload_probe_animations", value->Copy(false));
  }
 private:
  std::weak_ptr<State> state_;
  IMPLEMENT_REFCOUNTING(AnimationReport);
};
std::string g_preload_source_id;  // The source node, remembered before it leaves /source.
void AskAnimations(const std::shared_ptr<State>& state, const char* when) {
  const auto browser = state->workspace ? state->workspace->LiveBrowser(g_preload_source_id) : nullptr;
  if (!browser) return;
  static CefRefPtr<CefRegistration> observer;
  if (!observer) observer = browser->GetHost()->AddDevToolsMessageObserver(new AnimationReport(state));
  auto args = CefDictionaryValue::Create(); args->SetBool("returnByValue", true); args->SetBool("awaitPromise", true);
  args->SetString("expression", std::string("(async () => { const all = document.getAnimations(); let frames = 0; const t0 = performance.now();"
      " await new Promise(done => { const f = () => { frames++; if (performance.now() - t0 < 200) requestAnimationFrame(f); else done(); };"
      " requestAnimationFrame(f); setTimeout(done, 400); });"
      " return { sol_animation_probe: true, when: '") + when +
      "', url: location.host, vis: document.visibilityState, frames_200ms: frames, count: all.length, finished: all.filter(a => a.playState === 'finished').length, "
      "times: all.slice(0, 10).map(a => Math.round(a.currentTime ?? -1)).join('_'), age_ms: Math.round(performance.now()) }; })()");
  browser->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", args);
}
// Preload mode (scripts/preload_hover_experiment.py, --probe-preload-ms): the
// source tab is pinned and unloaded in the background; a sidebar hover preload
// must load it without selecting it, and it must leave memory when the
// shortened preload lifetime ends unopened.
std::string SourceId(const std::shared_ptr<State>& state) {
  if (const auto snapshot = state->workspace->Snapshot()) if (const auto nodes = snapshot->GetList("nodes"))
    for (size_t i = 0; i < nodes->GetSize(); ++i) if (const auto node = nodes->GetDictionary(i);
        node && node->GetString("currentUrl").ToString().find("/source") != std::string::npos) return node->GetString("id");
  return {};
}
void PreloadStep(std::weak_ptr<State> weak, const char* name) {
  auto state = weak.lock(); if (!state || !state->workspace) return;
  const auto id = SourceId(state);
  const auto snapshot = state->workspace->Snapshot();
  bool pinned = false, listed_live = false;
  if (const auto nodes = snapshot->GetList("nodes"))
    for (size_t i = 0; i < nodes->GetSize(); ++i) if (const auto node = nodes->GetDictionary(i); node && node->GetString("id") == id) {
      pinned = node->GetBool("pinned"); listed_live = node->GetBool("live");
    }
  // live: a page exists; listed_live: what the sidebar shows (a preloaded page looks unloaded).
  auto data = CefDictionaryValue::Create(); data->SetString("step", name); data->SetBool("pinned", pinned);
  data->SetBool("live", !id.empty() && state->workspace->LiveBrowser(id) != nullptr); data->SetBool("listed_live", listed_live);
  data->SetBool("active", !id.empty() && snapshot->GetString("activeId") == id);
  state->Record("preload_probe_step", data);
}
void RequestFavoriteDuringSearch(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> favorite, int attempts) {
  const auto state = weak.lock();
  if (!state || !favorite || !favorite->IsValid()) return;
  if (state->content && state->content != favorite && state->content->IsLoading()) {
    // Chrome's native Activate() on the outgoing child while the search is loading.
    if (SetWindowPos(favorite->GetHost()->GetWindowHandle(), HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE))
      state->Record("favorite_activation_during_search");
  } else if (attempts > 0) {
    CefPostDelayedTask(TID_UI, base::BindOnce(RequestFavoriteDuringSearch, weak, favorite, attempts - 1), 25);
  }
}
void SearchFromFavorite(const std::shared_ptr<State>& state, const std::string& other) {
  const auto favorite = state->workspace->ActiveNode();
  const auto snapshot = state->workspace->Snapshot();
  const auto nodes = snapshot->GetList("nodes");
  bool favorite_selected = false;
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) {
    const auto node = nodes->GetDictionary(i);
    if (node && node->GetString("id") == favorite)
      favorite_selected = node->GetBool("favorite") && node->GetBool("live") && favorite == g_preload_source_id;
  }
  auto preferences = state->session->preferences->Get();
  const auto search = other.substr(0, other.rfind('/')) + "/favorite-search?q=";
  preferences.site_searches.push_back({"Fixture Search", "@fixture", search + "%s"});
  state->session->preferences->Save(std::move(preferences),
      [weak = std::weak_ptr<State>(state), favorite, favorite_selected, search](const auto& error) {
    const auto s = weak.lock();
    if (!s || !error.empty() || !s->command_bar) return;
    FocusProbeWindow(s->window->GetWindowHandle());
    s->workspace->OpenNewTab();
    s->command_bar->ProbeType("@fixture");
    const bool scoped = s->command_bar->ProbeKey(VK_TAB);
    s->command_bar->ProbeType("favorite regression");
    s->command_bar->ProbeSubmit();
    RequestFavoriteDuringSearch(weak, s->workspace->LiveBrowser(favorite), 60);
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, std::string favorite,
        bool favorite_selected, bool scoped, std::string expected) {
      const auto result = weak.lock();
      if (!result) return;
      const auto id = result->workspace->ActiveNode();
      const auto window = result->content ? result->content->GetHost()->GetWindowHandle() : nullptr;
      const bool switched = id != favorite && !id.empty() && window && result->workspace->LiveBrowser(id) == result->content &&
          result->content->GetMainFrame()->GetURL() == expected && IsWindowVisible(window) && IsWindowEnabled(window);
      auto details = CefDictionaryValue::Create();
      details->SetBool("favorite_selected", favorite_selected);
      details->SetBool("scoped", scoped);
      details->SetBool("switched", switched);
      result->Record("favorite_new_tab_search", details);
      // The same native request can still return to a background tab after the transition.
      const auto previous = result->workspace->LiveBrowser(favorite);
      if (!switched || !previous || !SetWindowPos(previous->GetHost()->GetWindowHandle(), HWND_TOP,
          0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE)) return;
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, std::string favorite) {
        if (const auto result = weak.lock()) {
          auto details = CefDictionaryValue::Create();
          details->SetBool("returned", result->workspace->ActiveNode() == favorite &&
              result->workspace->LiveBrowser(favorite) == result->content);
          result->Record("favorite_activation_after_search", details);
        }
      }, weak, favorite), 350);
    }, weak, favorite, favorite_selected, scoped, search + "favorite%20regression"), 1700);
  });
}
void Preload(std::weak_ptr<State> weak, std::string other) {
  const auto at = [&](int ms, auto task) { CefPostDelayedTask(TID_UI, base::BindOnce(task, weak, other), ms); };
  const bool favorite_search = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-link-headers") == "preload-favorite-search";
  at(1100, [](std::weak_ptr<State> weak, std::string other) { if (auto s = weak.lock(); s && s->workspace) s->workspace->OpenLink(other, true); });
  at(2500, [](std::weak_ptr<State> weak, std::string) {
    auto s = weak.lock(); if (!s || !s->workspace) return;
    auto request = CefDictionaryValue::Create(); request->SetString("id", SourceId(s));
    if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-link-headers") == "preload-favorite-search") {
      request->SetString("method", "tree.place"); request->SetString("section", "favorites");
      request->SetString("parentId", ""); request->SetInt("position", 0);
    } else {
      request->SetString("method", "tree.pin"); request->SetBool("value", true);
    }
    request->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
    s->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
  });
  at(4000, [](std::weak_ptr<State> weak, std::string) {
    auto s = weak.lock(); if (!s || !s->workspace) return;
    s->workspace->AutoArchiveUnload(SourceId(s), [](bool) {});
  });
  // Setup done (its new page and tab switches): taskbar_flash_experiment.py puts
  // another window in front from here, before the preload.
  at(4500, [](std::weak_ptr<State> weak, std::string) { PreloadStep(weak, "settled"); });
  at(6000, [](std::weak_ptr<State> weak, std::string) {
    if (auto s = weak.lock(); s && s->workspace) g_preload_source_id = SourceId(s);
    PreloadStep(weak, "unloaded");
    if (auto s = weak.lock(); s && s->workspace) {
      if (s->link_headers_preload_shown || CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-link-headers") == "preload-favorite-search")
        FocusProbeWindow(s->window->GetWindowHandle());
      s->workspace->PreloadSaved(SourceId(s));
    }
  });
  at(7000, [](std::weak_ptr<State> weak, std::string) {
    // Plain preload mode: close the page on screen; the preloaded tab must not be shown instead.
    auto s = weak.lock(); if (!s || !s->workspace || s->link_headers_preload_open) return;
    const auto active = s->workspace->Snapshot()->GetString("activeId").ToString();
    if (active.empty() || active == SourceId(s)) return;
    auto request = CefDictionaryValue::Create(); request->SetString("method", "tree.close"); request->SetString("id", active);
    request->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
    s->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
  });
  at(7500, [](std::weak_ptr<State> weak, std::string) {
    // Plain preload mode: Chrome's Activate() on the preloading window (raise to the top).
    auto s = weak.lock(); if (!s || !s->workspace || s->link_headers_preload_open) return;
    if (const auto browser = s->workspace->LiveBrowser(SourceId(s)))
      SetWindowPos(browser->GetHost()->GetWindowHandle(), HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
  });
  at(8000, [](std::weak_ptr<State> weak, std::string) { PreloadStep(weak, "preloaded"); });
  // Plain preload mode: create a space (switches to it) and switch back. The space opens
  // on a page that is already loaded; the preloaded pinned tab must not count as one
  // (user report 2026-11-26: point at a pinned tab, switch spaces, and it was selected).
  at(8100, [](std::weak_ptr<State> weak, std::string) {
    auto s = weak.lock(); if (!s || !s->workspace || s->link_headers_preload_open) return;
    const auto snapshot = s->workspace->Snapshot();
    const auto home = snapshot->GetString("activeSpace").ToString();
    auto request = CefDictionaryValue::Create(); request->SetString("method", "space.create");
    request->SetString("title", "Else"); request->SetString("icon", "");
    request->SetDouble("expectedRevision", snapshot->GetDouble("treeRevision"));
    s->workspace->Handle(request, [weak, home](int code, const std::string&, CefRefPtr<CefDictionaryValue> after) {
      auto s = weak.lock(); if (!s || !s->workspace || code || !after) return;
      auto back = CefDictionaryValue::Create(); back->SetString("method", "space.switch"); back->SetString("id", home);
      back->SetDouble("expectedRevision", after->GetDouble("treeRevision"));
      s->workspace->Handle(back, [weak](int code, const std::string&, CefRefPtr<CefDictionaryValue>) {
        if (!code) PreloadStep(weak, "space_back");
      });
    });
  });
  // preload-open-fast: opened 300 ms after the preload, while the page still loads.
  const auto open = [](std::weak_ptr<State> weak, std::string) {
    auto s = weak.lock(); if (!s || !s->workspace) return;
    auto request = CefDictionaryValue::Create(); request->SetString("method", "tree.activate"); request->SetString("id", SourceId(s));
    request->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
    s->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
  };
  if (const auto s = weak.lock(); s && s->link_headers_preload_fast) at(6300, open);
  // preload-open-shown: simulate Chrome showing the preloading child inside its parent.
  for (int ms = 6400; ms < 9900; ms += 400)
    at(ms, [](std::weak_ptr<State> weak, std::string) {
      auto s = weak.lock(); if (!s || !s->workspace || !s->link_headers_preload_shown) return;
      const auto browser = s->workspace->LiveBrowser(SourceId(s));
      if (!browser) return;
      const auto window = browser->GetHost()->GetWindowHandle();
      if (IsWindowVisible(window)) return;
      const auto parent = GetParent(window);
      RECT page{}, clip{}, overlap{};
      bool clipped = parent && SetWindowPos(window, nullptr, 24, 64, 800, 600,
          SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW) && GetWindowRect(window, &page) && GetClientRect(parent, &clip);
      if (clipped) {
        MapWindowPoints(parent, nullptr, reinterpret_cast<POINT*>(&clip), 2);
        clipped = !IntersectRect(&overlap, &page, &clip);
      }
      auto details = CefDictionaryValue::Create(); details->SetBool("clipped", clipped);
      s->Record("preload_show_clipped", details);
    });
  at(10000, [](std::weak_ptr<State> weak, std::string) {
    auto s = weak.lock(); if (!s || !s->workspace || !s->link_headers_preload_open || s->link_headers_preload_fast) return;
    auto request = CefDictionaryValue::Create(); request->SetString("method", "tree.activate"); request->SetString("id", SourceId(s));
    request->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
    s->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
  });
  for (const auto& [ms, when] : {std::pair{10300, "open+300"}, std::pair{10600, "open+600"}, std::pair{11000, "open+1000"}})
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, const char* when) {
      if (auto s = weak.lock(); s && s->link_headers_preload_open) AskAnimations(s, when);
    }, weak, when), ms);
  at(11500, [](std::weak_ptr<State> weak, std::string) { PreloadStep(weak, "expired"); });
  if (favorite_search) at(11200, [](std::weak_ptr<State> weak, std::string other) {
    if (auto s = weak.lock(); s && s->workspace && s->session && s->session->preferences) SearchFromFavorite(s, other);
  });
  at(favorite_search ? 13600 : 12500, [](std::weak_ptr<State> weak, std::string) {
    if (auto s = weak.lock()) s->link_headers_done = true;
  });
}
// Print mode: window.print() with a user gesture, then the native windows
// under the root (class, size) to see what print preview shows.
void PrintWindows(std::weak_ptr<State> weak, const char* name) {
  auto state = weak.lock(); if (!state || !state->window) return;
  auto list = CefListValue::Create();
  EnumChildWindows(state->window->GetWindowHandle(), [](HWND window, LPARAM param) -> BOOL {
    auto* rows = reinterpret_cast<CefListValue*>(param); if (!IsWindowVisible(window)) return TRUE;
    wchar_t name[64] = {}; GetClassNameW(window, name, 64); RECT box{}; GetWindowRect(window, &box);
    auto row = CefDictionaryValue::Create(); row->SetString("class", CefString(name));
    row->SetInt("w", box.right - box.left); row->SetInt("h", box.bottom - box.top); rows->SetDictionary(rows->GetSize(), row);
    return TRUE;
  }, reinterpret_cast<LPARAM>(list.get()));
  auto data = CefDictionaryValue::Create(); data->SetString("step", name); data->SetList("windows", list);
  state->Record("print_probe_windows", data);
}
void Print(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    PrintWindows(weak, "before");
    auto params = CefDictionaryValue::Create(); params->SetString("expression", "setTimeout(()=>window.print(),0)"); params->SetBool("userGesture", true);
    page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", params);
  }, weak, page), 1500);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) { PrintWindows(weak, "after"); }, weak), 7000);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) { if (auto s = weak.lock()) s->link_headers_done = true; }, weak), 7500);
}
// Peek menu mode: open Link Peek, right-click inside it, record whether the
// page asked for a menu and which top-level windows of Red are visible.
void TopWindows(std::weak_ptr<State> weak, const char* name) {
  auto state = weak.lock(); if (!state) return;
  auto list = CefListValue::Create();
  EnumWindows([](HWND window, LPARAM param) -> BOOL {
    auto* rows = reinterpret_cast<CefListValue*>(param); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
    wchar_t name[64] = {}; GetClassNameW(window, name, 64); RECT box{}; GetWindowRect(window, &box);
    auto row = CefDictionaryValue::Create(); row->SetString("class", CefString(name));
    row->SetInt("w", box.right - box.left); row->SetInt("h", box.bottom - box.top); rows->SetDictionary(rows->GetSize(), row);
    return TRUE;
  }, reinterpret_cast<LPARAM>(list.get()));
  auto data = CefDictionaryValue::Create(); data->SetString("step", name); data->SetList("windows", list);
  state->Record("peek_menu_windows", data);
}
void PeekMenu(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> source) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
    auto s = weak.lock(); if (!s || !s->content) return;
    TopWindows(weak, "before");
    for (const char* type : {"mousePressed", "mouseReleased"}) {
      auto params = CefDictionaryValue::Create(); params->SetString("type", type);
      params->SetDouble("x", 300); params->SetDouble("y", 200); params->SetString("button", "right"); params->SetInt("clickCount", 1);
      s->content->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", params);
    }
    auto data = CefDictionaryValue::Create(); data->SetBool("peek", s->workspace && s->workspace->HasLinkPeek()); s->Record("peek_menu_clicked", data);
  }, weak), 3200);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) { TopWindows(weak, "early"); }, weak), 3350);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) { TopWindows(weak, "after"); }, weak), 4200);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) { if (auto s = weak.lock()) s->link_headers_done = true; }, weak), 4800);
}
// Tab menu mode: the sidebar tab menu actions on real tabs. Opens three more
// Today tabs (/t1../t3), then: archive below the first, archive the others,
// copy a link, pin the source, replace its saved address with the current
// one, edit address and title, and move it to a new space. Each step records
// the tree (Today titles, archived count, pinned url/title, spaces).
void TabMenuStep(std::weak_ptr<State> weak, const char* name, int code = 0) {
  auto s = weak.lock(); if (!s || !s->workspace) return;
  auto data = CefDictionaryValue::Create(); data->SetString("step", name); data->SetInt("code", code);
  int today = 0, archived = 0; std::string pinned_url, pinned_title;
  const auto snapshot = s->workspace->Snapshot();
  if (const auto nodes = snapshot->GetList("nodes")) for (size_t i = 0; i < nodes->GetSize(); ++i) {
    const auto n = nodes->GetDictionary(i); if (n->GetString("kind") != "tab") continue;
    if (n->GetBool("pinned")) { pinned_url = n->GetString("url"); pinned_title = n->GetString("title"); }
    else if (!n->GetBool("favorite") && !n->GetBool("closing")) ++today;
  }
  archived = s->workspace->ArchivedCount();  // Archived tabs are outside the snapshot.
  data->SetInt("today", today); data->SetInt("archived", archived); data->SetString("pinned_url", pinned_url); data->SetString("pinned_title", pinned_title);
  data->SetInt("spaces", snapshot->GetList("spaces") ? static_cast<int>(snapshot->GetList("spaces")->GetSize()) : 0);
  s->Record("tab_menu_step", data);
}
std::string NodeWithUrl(const std::shared_ptr<State>& s, const std::string& part) {
  const auto snapshot = s->workspace->Snapshot();  // Keeps the list alive.
  const auto nodes = snapshot->GetList("nodes");
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) if (const auto n = nodes->GetDictionary(i);
      !n->GetBool("archived") && n->GetString("currentUrl").ToString().find(part) != std::string::npos) return n->GetString("id");
  return "";
}
void OpenTabMenu(const std::shared_ptr<State>& s, const std::string& url) {
  const auto id = NodeWithUrl(s, url);
  const auto shell = s->browsers.find(s->shell_id);
  if (id.empty() || shell == s->browsers.end()) return;
  const auto quoted = CefValue::Create();
  quoted->SetString(id);
  const auto frame = shell->second->GetMainFrame();
  frame->ExecuteJavaScript("(id=>{const row=document.querySelector('[data-node-id=\"'+CSS.escape(id)+'\"] .tree-row');"
      "if(!row)return;const r=row.getBoundingClientRect();row.dispatchEvent(new MouseEvent('contextmenu',"
      "{bubbles:true,cancelable:true,button:2,clientX:r.x+12,clientY:r.y+r.height/2}));})(" +
      CefWriteJSON(quoted, JSON_WRITER_DEFAULT).ToString() + ")", frame->GetURL(), 0);
}
void TabMenu(std::weak_ptr<State> weak, std::string base) {
  const auto at = [&](int ms, auto task) { CefPostDelayedTask(TID_UI, base::BindOnce(task, weak, base), ms); };
  at(800, [](std::weak_ptr<State> weak, std::string base) { if (auto s = weak.lock()) for (const char* t : {"/t1", "/t2", "/t3"}) s->workspace->OpenLink(base + t, false); });
  at(4000, [](std::weak_ptr<State> weak, std::string) { TabMenuStep(weak, "opened"); });
  at(4100, [](std::weak_ptr<State> weak, std::string) { if (auto s = weak.lock()) OpenTabMenu(s, "/t1"); });
  at(4600, [](std::weak_ptr<State> weak, std::string) {
    if (auto s = weak.lock()) TabMenuStep(weak, "below_call", s->menu_popup && s->menu_popup->ProbeChoose(0, "archiveBelow") ? 0 : 409); });
  at(9000, [](std::weak_ptr<State> weak, std::string) { TabMenuStep(weak, "below"); if (auto s = weak.lock()) OpenTabMenu(s, "/t1"); });
  at(9500, [](std::weak_ptr<State> weak, std::string) {
    if (auto s = weak.lock(); s && s->menu_popup) s->menu_popup->ProbeChoose(0, "archiveOthers"); });
  at(11000, [](std::weak_ptr<State> weak, std::string) { TabMenuStep(weak, "others"); auto s = weak.lock(); std::string e;
    TabMenuStep(weak, "copy", s->workspace->CopyTabLink(NodeWithUrl(s, "/t1"), e)); s->workspace->TogglePin(); });
  at(12000, [](std::weak_ptr<State> weak, std::string base) { auto s = weak.lock(); std::string e;
    TabMenuStep(weak, "pinned"); if (auto page = s->content) page->GetMainFrame()->LoadURL(base + "/source?moved"); });
  at(13500, [](std::weak_ptr<State> weak, std::string) { auto s = weak.lock(); std::string e;
    TabMenuStep(weak, "home_call", s->workspace->SetPinnedPage(NodeWithUrl(s, "/source"), "", "", e)); });
  at(14500, [](std::weak_ptr<State> weak, std::string base) { auto s = weak.lock(); std::string e; TabMenuStep(weak, "home");
    TabMenuStep(weak, "edit_call", s->workspace->SetPinnedPage(NodeWithUrl(s, "/source"), base + "/edited", "Edited title", e)); });
  at(15500, [](std::weak_ptr<State> weak, std::string) { auto s = weak.lock(); std::string e; TabMenuStep(weak, "edit");
    TabMenuStep(weak, "space_call", s->workspace->MoveToNewSpace(NodeWithUrl(s, "/source"), e)); });
  at(17000, [](std::weak_ptr<State> weak, std::string) { TabMenuStep(weak, "space"); });
  at(17200, [](std::weak_ptr<State> weak, std::string base) {
    // The pinned tab moved to another Space. Leave a page in the current viewport for FinishProbe.
    if (auto s = weak.lock()) s->workspace->OpenLink(base + "/finish", true);
  });
  at(17500, [](std::weak_ptr<State> weak, std::string) { if (auto s = weak.lock()) s->link_headers_done = true; });
}
// Inspect mode: docked DevTools whose frontend goes away on its own (its
// renderer crashes, then it closes itself) must not close the browser window.
CefRefPtr<CefBrowser> Frontend(const std::shared_ptr<State>& s, int page) {
  for (const auto& [id, target] : s->devtools_targets)
    if (target == page) if (auto at = s->browsers.find(id); at != s->browsers.end()) return at->second;
  return nullptr;
}
void InspectStep(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page, std::string step) {
  auto s = weak.lock(); if (!s) return;
  auto data = CefDictionaryValue::Create(); data->SetString("step", step);
  data->SetBool("window", s->window != nullptr); data->SetBool("devtools", page->IsValid() && page->GetHost()->HasDevTools());
  data->SetBool("frontend", Frontend(s, page->GetIdentifier()) != nullptr); s->Record("inspect_step", data);
}
void Inspect(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
  auto at = [&](int ms, void (*step)(std::weak_ptr<State>, CefRefPtr<CefBrowser>)) {
    CefPostDelayedTask(TID_UI, base::BindOnce(step, weak, page), ms);
  };
  at(3000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    if (auto s = weak.lock()) ShowPageDevTools(s, page); InspectStep(weak, page, "open_call"); });
  at(7000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    InspectStep(weak, page, "opened");
    if (auto s = weak.lock()) if (auto tools = Frontend(s, page->GetIdentifier())) tools->GetMainFrame()->LoadURL("chrome://crash"); });
  at(11000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    InspectStep(weak, page, "crashed");
    if (auto s = weak.lock()) ShowPageDevTools(s, page); });
  at(15000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    InspectStep(weak, page, "reopened");
    // The frontend closing from its own side, as its Ctrl+W does.
    if (auto s = weak.lock()) ClosePageDevTools(s, page->GetIdentifier()); });
  at(19000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    InspectStep(weak, page, "closed");
    if (auto s = weak.lock()) s->link_headers_done = true; });
}
// Zoom mode: Ctrl+wheel on the page zooms it and shows the level (toast and
// the address bar's badge); on the sidebar it must not zoom Red's UI. Chrome's
// zoom keys go through Sol's keyboard handler. Engine 158 no longer asks Sol
// before Chrome zooms (cef-patches.md #18): Sol watches Ctrl+wheel messages on
// its UI thread, so each wheel step first posts a Ctrl WM_MOUSEWHEEL without
// movement to the page's window (the hook's input), then the CEF wheel event.
void CtrlWheel(CefRefPtr<CefBrowser> browser, int x, int y) {
  CefMouseEvent event; event.x = x; event.y = y; event.modifiers = EVENTFLAG_CONTROL_DOWN;
  browser->GetHost()->SendMouseMoveEvent(event, false);
  browser->GetHost()->SendMouseWheelEvent(event, 0, 120);
}
void CtrlWheelMessage(CefRefPtr<CefBrowser> browser) {
  const HWND window = browser->GetHost()->GetWindowHandle();
  RECT r{}; GetWindowRect(window, &r);
  PostMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, 0), MAKELPARAM((r.left + r.right) / 2, (r.top + r.bottom) / 2));
}
void PageWheelStep(std::weak_ptr<State>, CefRefPtr<CefBrowser> page) {
  CtrlWheelMessage(page);
  CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page) { CtrlWheel(page, 300, 300); }, page), 40);
}
void CtrlKey(CefRefPtr<CefBrowser> browser, int key) {
  CefKeyEvent event; event.windows_key_code = key; event.modifiers = EVENTFLAG_CONTROL_DOWN;
  event.type = KEYEVENT_RAWKEYDOWN; browser->GetHost()->SendKeyEvent(event);
  event.type = KEYEVENT_KEYUP; browser->GetHost()->SendKeyEvent(event);
}
void ZoomStep(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page, std::string step) {
  auto s = weak.lock(); if (!s) return;
  auto data = CefDictionaryValue::Create(); data->SetString("step", step);
  data->SetDouble("page", page->GetHost()->GetZoomLevel());
  if (auto shell = s->browsers.find(s->shell_id); shell != s->browsers.end()) data->SetDouble("shell", shell->second->GetHost()->GetZoomLevel());
  // The address bar's badge as the top bar receives it (0: none).
  if (s->workspace) if (const auto snapshot = s->workspace->Snapshot())
    data->SetInt("badge", snapshot->GetType("zoom") == VTYPE_INT ? snapshot->GetInt("zoom") : 0);
  s->Record("zoom_step", data);
}
void Zoom(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
  auto at = [&](int ms, void (*step)(std::weak_ptr<State>, CefRefPtr<CefBrowser>)) {
    CefPostDelayedTask(TID_UI, base::BindOnce(step, weak, page), ms);
  };
  at(2000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) { ZoomStep(weak, page, "start"); PageWheelStep(weak, page); });
  at(2900, PageWheelStep);
  at(4000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    ZoomStep(weak, page, "page_wheel");
    if (auto s = weak.lock()) if (auto shell = s->browsers.find(s->shell_id); shell != s->browsers.end()) {
      CtrlWheel(shell->second, 100, 300); CtrlWheel(shell->second, 100, 320);
    } });
  at(6000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    ZoomStep(weak, page, "shell_wheel");
    CtrlKey(page, 0xBB); });  // Ctrl+=
  at(7000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    ZoomStep(weak, page, "key_in");
    CtrlKey(page, 0xBD); });  // Ctrl+-
  at(8000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    ZoomStep(weak, page, "key_out");
    CtrlKey(page, '0'); });
  at(9000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    ZoomStep(weak, page, "reset");
    if (auto s = weak.lock()) s->link_headers_done = true; });
}
// Transfer mode: the tab's page changes its address in place (replaceState,
// no request) and scrolls, then moves to a new window. The server's request
// count (no second /source) and the browser ID prove it moved live.
void TreeRequest(const std::shared_ptr<State>& s, CefRefPtr<CefDictionaryValue> request) {
  request->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
  s->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
}
void TransferStep(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page, std::string step) {
  auto s = weak.lock(); if (!s || !s->session) return;
  auto data = CefDictionaryValue::Create(); data->SetString("step", step);
  data->SetInt("browser_id", page->GetIdentifier()); data->SetBool("valid", page->IsValid());
  data->SetString("url", page->IsValid() ? page->GetMainFrame()->GetURL().ToString() : "");
  int windows = 0, holder = -1, index = 0;
  for (const auto& window : s->session->Windows()) {
    if (!window->window) continue;
    if (window->browsers.contains(page->GetIdentifier())) {
      holder = index;
      const HWND handle = page->GetHost()->GetWindowHandle(); RECT r{};
      GetWindowRect(handle, &r);
      data->SetBool("active", window->content && window->content->IsSame(page)); data->SetBool("page_visible", IsWindowVisible(handle) != FALSE);
      // A disabled page window still paints and runs scripts, but takes no mouse or keyboard input.
      data->SetBool("page_enabled", IsWindowEnabled(handle) != FALSE);
      data->SetBool("window_visible", IsWindowVisible(window->window->GetWindowHandle()) != FALSE);
      data->SetBool("shown", window->content && window->content->IsSame(page) && IsWindowVisible(handle) && IsWindowVisible(window->window->GetWindowHandle()));
      data->SetInt("left", r.left); data->SetInt("top", r.top);
      data->SetBool("parented", GetAncestor(handle, GA_ROOT) == window->window->GetWindowHandle());
      data->SetInt("width", r.right - r.left); data->SetInt("height", r.bottom - r.top);
    }
    ++windows; ++index;
  }
  data->SetInt("windows", windows); data->SetInt("holder", holder);
  data->SetBool("source_peek", s->workspace->HasLinkPeek());
  index = 0;
  for (const auto& window : s->session->Windows()) {
    if (!window->window) continue;
    if (index == holder && window->workspace) data->SetBool("holder_peek", window->workspace->HasLinkPeek());
    ++index;
  }
  data->SetBool("in_source", s->browsers.contains(page->GetIdentifier()));
  data->SetBool("source_entry", !NodeWithUrl(s, "/source").empty());
  data->SetBool("other_entry", !NodeWithUrl(s, "/other").empty());
  data->SetBool("source_content", s->content && s->content->IsSame(page));
  s->Record("transfer_step", data);
}
void Transfer(std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
  auto at = [&](int ms, void (*step)(std::weak_ptr<State>, CefRefPtr<CefBrowser>)) {
    CefPostDelayedTask(TID_UI, base::BindOnce(step, weak, page), ms);
  };
  at(1500, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    // A second tab so the source window keeps a page after the move.
    if (auto s = weak.lock()) {
      const auto url = page->GetMainFrame()->GetURL().ToString();
      auto open = CefDictionaryValue::Create(); open->SetString("method", "tree.createTab"); open->SetString("parentId", "");
      open->SetString("title", "Other"); open->SetString("url", url.substr(0, url.find("/source")) + "/other");
      TreeRequest(s, open);
    }
    page->GetMainFrame()->ExecuteJavaScript("history.replaceState(null,'','/source?token=red42');scrollTo(0,300)", "", 0); });
  at(4000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    TransferStep(weak, page, "before");
    if (auto s = weak.lock()) {
      auto activate = CefDictionaryValue::Create(); activate->SetString("method", "tree.activate"); activate->SetString("id", NodeWithUrl(s, "/source"));
      TreeRequest(s, activate);
    } });
  at(4800, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    // A Link Peek open over the tab moves with it (/source?plain moves the tab alone).
    if (auto s = weak.lock(); s && !s->initial_url.ends_with("/source?plain")) {
      const auto url = page->GetMainFrame()->GetURL().ToString();
      auto d = CefDictionaryValue::Create(); d->SetBool("ok", s->workspace->RouteLinkPeek(page, url.substr(0, url.find("/source")) + "/peek", true));
      s->Record("transfer_peek_call", d);
    } });
  at(7000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    TransferStep(weak, page, "peeked");
    if (auto s = weak.lock()) { auto d = CefDictionaryValue::Create(); d->SetBool("ok", s->workspace->MoveToNewWindow(NodeWithUrl(s, "/source"))); s->Record("transfer_call", d); } });
  at(11000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    TransferStep(weak, page, "after");
    // The page still runs its script in the new window.
    if (page->IsValid()) page->GetMainFrame()->ExecuteJavaScript("fetch('/alive?y='+scrollY)", "", 0); });
  at(13000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    TransferStep(weak, page, "alive");
    if (auto s = weak.lock()) for (const auto& window : s->session->Windows())
      if (window != s && window->window) window->window->Close(); });
  at(16000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    TransferStep(weak, page, "closed");
    // Next: an ordinary second window (shared tabs, as Ctrl+N) receives the
    // other tab live; its entry stays listed in both windows.
    if (auto s = weak.lock(); s && s->session->new_window) s->session->new_window(s, ""); });
  at(21000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser>) {
    auto s = weak.lock(); if (!s) return;
    const auto id = NodeWithUrl(s, "/other");
    const auto other = s->workspace->LiveBrowser(id);
    std::shared_ptr<State> target;
    for (const auto& window : s->session->Windows()) if (window != s && window->window && window->workspace) target = window;
    auto d = CefDictionaryValue::Create(); d->SetBool("target", target != nullptr); d->SetInt("browser_id", other ? other->GetIdentifier() : -1);
    d->SetBool("ok", target && other && s->session->transfer_page(s, target, id, id, false));
    s->Record("shared_transfer_call", d);
    if (other) CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> other) {
      TransferStep(weak, other, "shared");
      if (auto s = weak.lock()) for (const auto& window : s->session->Windows()) if (window != s && window->window) window->window->Close();
    }, weak, other), 2500); });
  at(27000, [](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
    if (auto s = weak.lock()) s->link_headers_done = true; });
}
}  // namespace
// Clicks the fixture's fixed link (at 60,60) with a real input gesture. What
// the target server receives is the evidence; nothing is read from the page.
void OnLinkHeadersProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  // The password-change fixture reuses one persistent profile. Session restore
  // may first open its previous login page; explicitly navigate that disposable
  // tab to this launch's requested stage before starting the input sequence.
  if (state->probe && state->passwords_probe && state->link_headers_phase == 0 &&
      state->initial_url.starts_with("http://127.0.0.1:") &&
      (state->initial_url.ends_with("/source?passwords-update") || state->initial_url.ends_with("/source?passwords-updated")) &&
      url != state->initial_url) {
    page->GetMainFrame()->LoadURL(state->initial_url); return;
  }
  if (state->link_headers_probe && state->link_headers_inspect && state->link_headers_phase == 0 && url.find("/source") != std::string::npos) {
    state->link_headers_phase = 1; Inspect(std::weak_ptr<State>(state), page); return;
  }
  if (!state->link_headers_probe || state->link_headers_phase != 0 || url.find("/source") == std::string::npos) return;
  state->link_headers_phase = 1;
  if (url.ends_with("/source?utility-windows")) { StartUtilityWindowsProbe(state); return; }
  if (url.ends_with("/source?passwords-update") || url.ends_with("/source?passwords-updated") || url.ends_with("/source?passwords-move") || url.ends_with("/source?passwords-link") || url.ends_with("/source?passwords-dismiss") || url.ends_with("/source?passwords-save") || url.ends_with("/source?passwords-check")) { StartPasswordsProbe(state, page, url); return; }
  if (url.ends_with("/source?profiles")) { StartProfilesProbe(state, url); return; }
  if (state->devtools_regression) { StartDevToolsProbe(state, page); return; }
  if (state->platform_codecs_probe) { StartPlatformCodecs(state, page); return; }
  if (url.ends_with("/source?status")) { LinkStatus(std::weak_ptr<State>(state),page); return; }
  if (url.ends_with("/source?motion")) { ProbePageContainerMotion(state,page); return; }
  if (url.ends_with("/source?background")) { ProbePageBackground(state, page); return; }
  if (url.ends_with("/source?peek-tab") && state->workspace) {
    state->workspace->TogglePin(); CefPostDelayedTask(TID_UI, base::BindOnce(&Click, page), 1200);
    PeekTab(std::weak_ptr<State>(state)); return;
  }
  if (state->link_headers_minimize) { Minimize(std::weak_ptr<State>(state)); return; }
  if (state->link_headers_print) { Print(std::weak_ptr<State>(state), page); return; }
  if (state->link_headers_zoom) { Zoom(std::weak_ptr<State>(state), page); return; }
  if (state->link_headers_transfer) { Transfer(std::weak_ptr<State>(state), page); return; }
  if (state->link_headers_tabmenu) { TabMenu(std::weak_ptr<State>(state), url.substr(0, url.find("/source"))); return; }
  if (state->link_headers_discard) { Discard(std::weak_ptr<State>(state), url.substr(0, url.find("/source")) + "/other"); return; }
  if (state->link_headers_unload) {
    if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-unload") == "pressure") PressureUnload(state, page, url);
    else Unload(std::weak_ptr<State>(state), url.substr(0, url.find("/source")) + "/other");
    return;
  }
  if (state->link_headers_preload) { Preload(std::weak_ptr<State>(state), url.substr(0, url.find("/source")) + "/other"); return; }
  // Link Peek mode: links from a pinned tab to another site open the preview.
  if (url.ends_with("/source?peek") && state->workspace) state->workspace->TogglePin();
  if (state->link_headers_menu) { CefPostDelayedTask(TID_UI, base::BindOnce(&Click, page), 1200); PeekMenu(std::weak_ptr<State>(state), page); return; }
  CefPostDelayedTask(TID_UI, base::BindOnce(&Click, page), 1200);
  if (state->link_headers_park) {
    const auto end = url.find("/source"); Park(std::weak_ptr<State>(state), url.substr(0, end) + "/other"); return;
  }
  if (state->link_headers_cycles) {
    CefPostDelayedTask(TID_UI, base::BindOnce(&Cycle, std::weak_ptr<State>(state), page, state->link_headers_cycles), 1200);
    return;
  }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
    auto state = weak.lock(); if (!state) return;
    auto data = CefDictionaryValue::Create(); data->SetBool("link_peek", state->workspace && state->workspace->HasLinkPeek());
    state->Record("link_headers_opened", data);
  }, std::weak_ptr<State>(state)), 4000);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
    if (auto state = weak.lock()) state->link_headers_done = true;
  }, std::weak_ptr<State>(state)), 6000);
}
}  // namespace red
