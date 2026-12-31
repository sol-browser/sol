#include "experiments/devtools_probe.h"
#include "experiments/focus_probe.h"
#include "windows/devtools.h"
#include "windows/devtools_dock.h"
#include "windows/devtools_window.h"
#include "windows/capture_window.h"
#include "windows/developer_mode.h"
#include "windows/embedded_content.h"
#include "windows/menu_popup.h"
#include "windows/panel_popup.h"
#include "include/cef_id_mappers.h"
#include "experiments/shell_capture.h"
#include "trust_policy.h"
#include "workspace/controller.h"
#include "windows/focus.h"
#include "history/favicon_cache.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
namespace red {
namespace {
class Observer final : public CefDevToolsMessageObserver {
 public:
  explicit Observer(std::weak_ptr<State> state) : state_(std::move(state)) {}
  void OnDevToolsEvent(CefRefPtr<CefBrowser>, const CefString& method, const void* data, size_t size) override {
    if (method != "Network.requestWillBeSent" || size > 65536 || count_ >= 256) return;
    const auto parsed = CefParseJSON(static_cast<const char*>(data), size, JSON_PARSER_RFC);
    const auto state = state_.lock(); if (!state || !parsed || parsed->GetType() != VTYPE_DICTIONARY) return;
    const auto request = parsed->GetDictionary()->GetDictionary("request"); if (!request) return;
    const auto url = request->GetString("url").ToString();
    const auto slash = url.find('/', url.find("://") + 3);
    const auto path = slash == std::string::npos ? "" : url.substr(slash);
    if (!path.starts_with("/icon") && !path.starts_with("/source")) return;
    ++count_; auto out = CefDictionaryValue::Create(); out->SetString("path", path);
    state->Record("devtools_probe_request", out);
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int, bool ok, const void* data, size_t size) override {
    if (size > 16384) return;
    if (!ok) { if(auto s=state_.lock()){auto d=CefDictionaryValue::Create();d->SetString("error",std::string(static_cast<const char*>(data),size));s->Record("devtools_probe_protocol_error",d);}return; }
    const auto parsed = CefParseJSON(static_cast<const char*>(data), size, JSON_PARSER_RFC);
    if (!parsed || parsed->GetType() != VTYPE_DICTIONARY) return;
    const auto result = parsed->GetDictionary()->GetDictionary("result");
    const auto value = result ? result->GetDictionary("value") : nullptr;
    if (value && value->GetBool("red_devtools_probe")) if (auto state = state_.lock()) {
      const auto kind = value->GetString("kind");
      state->Record(kind == "shell" ? "devtools_probe_shell" : kind == "frontend" ? "devtools_probe_frontend" :
                    kind == "window" ? "devtools_probe_window" : "devtools_probe_page", value->Copy(false));
    }
  }
 private:
  int count_ = 0;
  std::weak_ptr<State> state_;
  IMPLEMENT_REFCOUNTING(Observer);
};
void Evaluate(CefRefPtr<CefBrowser> page, const std::string& expression, bool await_promise = false) {
  if (!page || !page->IsValid()) return;
  auto p = CefDictionaryValue::Create(); p->SetString("expression", expression);
  p->SetBool("returnByValue", true); p->SetBool("userGesture", true); p->SetBool("awaitPromise", await_promise);
  page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", p);
}
void SaveProbePortrait(std::weak_ptr<State> weak, int attempts) {
  const auto state = weak.lock();
  if (!state || !state->window) return;
  const auto browser = state->capture_window ? state->capture_window->browser() : nullptr;
  const auto frame = browser && browser->IsValid() ? browser->GetMainFrame() : nullptr;
  if (!frame || frame->GetURL().ToString() != kCaptureUrl) {
    if (attempts > 0)
      CefPostDelayedTask(TID_UI, base::BindOnce(&SaveProbePortrait, weak, attempts - 1), 50);
    return;
  }
  Evaluate(browser, R"JS((async () => {
    for (let attempt = 0; attempt < 50; ++attempt) {
      const preview = document.querySelector('.portrait section img');
      const button = document.querySelector('.portrait footer button:last-child');
      if (preview?.naturalWidth && button && !button.disabled) {
        button.click();
        return;
      }
      await new Promise(resolve => setTimeout(resolve, 40));
    }
  })())JS", true);
}
CefRefPtr<CefBrowser> Shell(const std::shared_ptr<State>& s) {
  const auto it=s->browsers.find(s->shell_id);
  return it==s->browsers.end() ? nullptr : it->second;
}
void Mouse(CefRefPtr<CefBrowser> shell,const char* type,double x,double y,bool held=false) {
  if (!shell) return;
  auto p=CefDictionaryValue::Create();p->SetString("type",type);p->SetDouble("x",x);p->SetDouble("y",y);
  p->SetString("button",std::string(type)=="mouseMoved" && !held ? "none" : "left");
  p->SetInt("buttons",std::string(type)=="mousePressed" || held ? 1 : 0);p->SetInt("clickCount",1);
  shell->GetHost()->ExecuteDevToolsMethod(0,"Input.dispatchMouseEvent",p);
}
void ResizeRoot(const std::shared_ptr<State>& state, int width, int height) {
  auto bounds = state->window->GetBounds();
  bounds.width = width; bounds.height = height;
  state->window->SetBounds(bounds);
}
void TestDockInput(const std::shared_ptr<State>& state, std::string phase) {
  const auto dock = state->devtools_dock->Describe();
  if (!dock) return;
  const int id = dock->GetInt("id");
  const auto found = state->browsers.find(id);
  if (found == state->browsers.end()) return;
  const auto frontend = found->second;
  const HWND root = state->window->GetWindowHandle();
  const auto url = state->content ? state->content->GetMainFrame()->GetURL().ToString() : std::string{};
  if (GetForegroundWindow() != root && url.starts_with("http://127.0.0.1:") &&
      !(GetWindowLongPtrW(root, GWL_EXSTYLE) & WS_EX_TOPMOST) &&
      SetWindowPos(root, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE)) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, HWND root) {
      if (const auto s = weak.lock(); s && s->window && s->window->GetWindowHandle() == root)
        SetWindowPos(root, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
    }, std::weak_ptr<State>(state), root), 300);
  }
  const HWND handle = frontend->GetHost()->GetWindowHandle();
  RECT rect{};
  if (!GetWindowRect(handle, &rect)) return;
  const POINT point{(rect.left + rect.right) / 2, rect.top + (rect.bottom - rect.top) / 3};
  const auto hit = WindowFromPoint(point);
  const bool same_root = GetAncestor(hit, GA_ROOT) == root;
  auto details = CefDictionaryValue::Create();
  details->SetString("phase", phase);
  details->SetInt("frontend", id);
  details->SetBool("frontend_hit", hit == handle || IsChild(handle, hit));
  details->SetBool("inside_root", same_root);
  details->SetBool("enabled", IsWindowEnabled(handle));
  if (same_root) {
    wchar_t name[128]{};
    GetClassNameW(hit, name, 128);
    details->SetString("hit_class", name);
  }
  state->Record("devtools_probe_hit", details);
  const auto observer = frontend->GetHost()->AddDevToolsMessageObserver(new Observer(state));
  Evaluate(frontend, R"JS((() => {
    const seen = window.solTestPointer = { moves: 0, clicks: 0 };
    addEventListener('pointermove', e => { if (e.isTrusted) ++seen.moves; }, { capture: true, once: true });
    addEventListener('pointerdown', e => { if (e.isTrusted) ++seen.clicks; }, { capture: true, once: true });
  })())JS");
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> frontend,
      CefRefPtr<CefRegistration> observer, HWND root, POINT point, std::string phase) {
    const auto state = weak.lock();
    if (!state || !state->window || GetAncestor(WindowFromPoint(point), GA_ROOT) != root ||
        (GetAsyncKeyState(VK_LBUTTON) & 0x8000)) return;
    POINT previous{};
    if (!GetCursorPos(&previous) || !SetCursorPos(point.x, point.y)) return;
    state->window->SendMouseEvents(MBT_LEFT, true, true);
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> frontend, CefRefPtr<CefRegistration> observer,
        POINT point, POINT previous, std::string phase) {
      Evaluate(frontend, "({red_devtools_probe:true,kind:'frontend',phase:'" + phase + "',...window.solTestPointer})");
      POINT cursor{};
      if (GetCursorPos(&cursor) && cursor.x == point.x && cursor.y == point.y) SetCursorPos(previous.x, previous.y);
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefRegistration>) {}, observer), 350);
    }, frontend, observer, point, previous, std::move(phase)), 130);
  }, std::weak_ptr<State>(state), frontend, observer, root, point, std::move(phase)), 80);
}
void Sample(const std::shared_ptr<State>& s, CefRefPtr<CefBrowser> page, const std::string& phase) {
  auto out = CefDictionaryValue::Create(); out->SetString("phase", phase);
  if (s->favicons)
    if (const auto url = s->favicons->PageUrl(page->GetIdentifier())) out->SetString("favicon", *url);
  if (s->devtools_dock) {
    if (auto dock = s->devtools_dock->Describe()) out->SetDictionary("dock", dock);
    if (auto device = s->devtools_dock->DescribeDevice()) out->SetDictionary("device", device);
  }
  const auto own = s->devtools_dock ? s->devtools_dock->SeparateWindow(page->GetIdentifier()) : nullptr;
  if (own) { out->SetBool("own_window", true); out->SetBool("window_visible", own->hwnd() && IsWindowVisible(own->hwnd())); }
  for (const auto& [id, target] : s->devtools_targets) if (target == page->GetIdentifier()) {
    out->SetInt("frontend", id);
    if (const auto at = s->browsers.find(id); at != s->browsers.end()) {
      const HWND parent = GetParent(at->second->GetHost()->GetWindowHandle());
      out->SetBool("child", parent == s->window->GetWindowHandle());
      if (own) out->SetBool("in_own_window", parent == own->hwnd());
    }
  }
  s->Record("devtools_probe_step", out);
  if (phase=="device" || phase=="detached" || phase=="rotated") {
    auto capture=CaptureShell(Shell(s),s->evidence_directory/("devtools-"+phase+".png"));
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<CefRegistration>) {},capture),700);
  }
  Evaluate(page, "({red_devtools_probe:true,phase:'" + phase + "',width:innerWidth,height:innerHeight,dpr:devicePixelRatio,touch:navigator.maxTouchPoints,mobile:navigator.userAgentData?.mobile,token:window.pageToken})");
  Evaluate(page, "fetch('/mark?phase=" + phase + "')");
}
}
CefRefPtr<CefRegistration> TraceDevToolsProbe(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  auto registration = page->GetHost()->AddDevToolsMessageObserver(new Observer(state));
  page->GetHost()->ExecuteDevToolsMethod(0, "Network.enable", nullptr);
  auto p = CefDictionaryValue::Create(); p->SetBool("cacheDisabled", true);
  page->GetHost()->ExecuteDevToolsMethod(0, "Network.setCacheDisabled", p);
  return registration;
}
static bool ClickLocalProbePage(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  if (!page || (GetAsyncKeyState(VK_LBUTTON) & 0x8000)) return false;
  const auto url = page->GetMainFrame()->GetURL().ToString();
  if (!url.starts_with("http://127.0.0.1:") && !url.starts_with("http://localhost:")) return false;
  const HWND root = state->window->GetWindowHandle();
  constexpr UINT stack_only = SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE;
  // Windows may leave another Sol window in front of a background runner.
  // Raise only this loopback fixture and still check the exact recipient.
  const bool raise = GetForegroundWindow() != root && !(GetWindowLongPtrW(root, GWL_EXSTYLE) & WS_EX_TOPMOST);
  if (raise && !SetWindowPos(root, HWND_TOPMOST, 0, 0, 0, 0, stack_only)) return false;
  const HWND child = page->GetHost()->GetWindowHandle();
  RECT bounds{};
  if (!GetWindowRect(child, &bounds)) {
    if (raise) SetWindowPos(root, HWND_NOTOPMOST, 0, 0, 0, 0, stack_only);
    return false;
  }
  POINT center{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2}, previous{};
  const HWND hit = WindowFromPoint(center);
  if ((hit != child && !IsChild(child, hit)) || !GetCursorPos(&previous) || !SetCursorPos(center.x, center.y)) {
    if (raise) SetWindowPos(root, HWND_NOTOPMOST, 0, 0, 0, 0, stack_only);
    return false;
  }
  state->window->SendMouseEvents(MBT_LEFT, true, true);
  CefPostDelayedTask(TID_UI, base::BindOnce([](POINT center, POINT previous, HWND root, bool raise) {
    if (raise) SetWindowPos(root, HWND_NOTOPMOST, 0, 0, 0, 0, stack_only);
    POINT cursor{};
    if (GetCursorPos(&cursor) && cursor.x == center.x && cursor.y == center.y) SetCursorPos(previous.x, previous.y);
  }, center, previous, root, raise), 100);
  return true;
}
void StartDevToolsProbe(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  using Step=std::function<void(std::shared_ptr<State>,CefRefPtr<CefBrowser>)>;
  auto at = [&](int ms, Step fn) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](Step fn, std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page) {
      if (auto s = weak.lock(); s && s->window && page->IsValid()) fn(s, page);
    }, std::move(fn), std::weak_ptr<State>(state), page), ms);
  };
  const auto shell_registration=Shell(state)->GetHost()->AddDevToolsMessageObserver(new Observer(state));
  at(25000,[shell_registration](auto,auto) {});
  if (state->probe && state->workspace && state->workspace->DevelopmentPage(page->GetMainFrame()->GetURL().ToString())) {
    // scripts/developer_toolbar_smoke.py. Exercise the real shell, its
    // authenticated commands, the capture host and DevTools frontend.
    const auto mode = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-developer-mode").ToString();
    const bool clicks = mode == "clicks";
    if (mode == "dock-clicks") {
      at(900, [](auto s, auto page) {
        SetWindowPos(s->window->GetWindowHandle(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
        if (GetForegroundWindow() != s->window->GetWindowHandle()) ClickLocalProbePage(s, page);
        ShowPageDevTools(s, page);
        Evaluate(page, "window.solProbeClicks=0;addEventListener('click',e=>{if(e.isTrusted)++window.solProbeClicks})");
      });
      at(3500, [](auto s, auto page) {
        Evaluate(page, "window.solProbeClicks=0");
        s->Record("dock_clicks_start");
      });
      for (int index = 0; index < 10; ++index) {
        at(3600 + index * 150, [](auto s, auto page) {
          if (ClickLocalProbePage(s, page)) s->Record("dock_page_click");
        });
        for (int frame = 0; frame < 6; ++frame) {
          at(3605 + index * 150 + frame * 17, [](auto s, auto page) {
            if (GetForegroundWindow() != s->window->GetWindowHandle()) return;
            const auto dock = s->devtools_dock->Describe();
            if (!dock || !s->browsers.contains(dock->GetInt("id"))) return;
            const HWND content = page->GetHost()->GetWindowHandle();
            const HWND inspector = s->browsers.at(dock->GetInt("id"))->GetHost()->GetWindowHandle();
            const auto hit_center = [](HWND child) {
              RECT rect{};
              GetWindowRect(child, &rect);
              POINT point{(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
              const HWND hit = WindowFromPoint(point);
              return hit == child || IsChild(child, hit);
            };
            s->Record(hit_center(content) && hit_center(inspector) ? "dock_windows_visible" : "dock_windows_obscured");
          });
        }
      }
      at(5500, [](auto s, auto page) {
        s->Record("dock_clicks_end");
        Evaluate(page, "({red_devtools_probe:true,phase:'dockClicks',clicks:window.solProbeClicks})");
        ClosePageDevTools(s, page->GetIdentifier());
        SetWindowPos(s->window->GetWindowHandle(), HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
        s->link_headers_done = true;
      });
      return;
    }
    if (mode == "page-menu") {
      // scripts/page_menu_smoke.py: the menu of the page, an image, a link and a field, one after another.
      for (int i = 0; i < 4; ++i) {
        at(1500 + i * 1200, [i](auto, auto page) {
          CefMouseEvent event; event.x = 100; event.y = 50 + i * 100;
          page->GetHost()->SendMouseClickEvent(event, MBT_RIGHT, false, 1);
          page->GetHost()->SendMouseClickEvent(event, MBT_RIGHT, true, 1);
        });
        at(2200 + i * 1200, [](auto s, auto) { if (s->menu_popup) s->menu_popup->Close(false); });
      }
      at(6500, [](auto s, auto) { s->link_headers_done = true; });
      return;
    }
    if (mode.starts_with("page-menu:")) {
      // page-menu:<place>:<Chrome's command>: chooses one item (place 0 is the page, 1 an image, 2 a link, 3 a field).
      const int place = mode.size() > 12 ? std::clamp(mode[10] - '0', 0, 3) : 0;
      const bool copy = mode.ends_with(":copy");  // The QR code's Copy, which replaces the clipboard, instead of Save.
      const std::string command = mode.size() > 12 ? mode.substr(12, mode.size() - 12 - (copy ? 5 : 0)) : "";
      at(1500, [place](auto, auto page) {
        CefMouseEvent event; event.x = 100; event.y = 50 + place * 100;
        page->GetHost()->SendMouseClickEvent(event, MBT_RIGHT, false, 1);
        page->GetHost()->SendMouseClickEvent(event, MBT_RIGHT, true, 1);
      });
      at(2400, [command](auto s, auto) {
        const int id = cef_id_for_command_id_name(command.c_str());
        auto details = CefDictionaryValue::Create();
        details->SetBool("chosen", id >= 0 && s->menu_popup && s->menu_popup->ProbeChoose(0, std::to_string(id)));
        s->Record("page_menu_chosen", details);
      });
      if (command == "IDC_CONTENT_CONTEXT_GENERATE_QR_CODE") {
        static CefRefPtr<CefRegistration> capture;
        at(4400, [](auto s, auto) {
          if (const auto panel = s->browsers.find(s->panel_id.load()); panel != s->browsers.end())
            capture = CaptureShell(panel->second, s->evidence_directory / "qr-panel.png");
        });
        at(5400, [copy](auto s, auto) {
          capture = nullptr;
          if (s->panel_popup) s->panel_popup->ProbeClickSelector(copy ? "[data-action=qr-copy]" : "[data-action=qr-save]");
        });
      }
      at(7000, [](auto s, auto) { s->link_headers_done = true; });
      return;
    }
    if (mode == "leave") {
      // User report 2026-12-24: leaving a local tab flickered and landed on it
      // again. Go to an ordinary page several times; some rounds repeat Chrome's
      // native activation of the page just left, at different moments.
      const auto activate = [](const std::shared_ptr<State>& s, const std::string& id) {
        auto request = CefDictionaryValue::Create();
        request->SetString("method", "tree.activate"); request->SetString("id", id);
        request->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
        s->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
      };
      struct Tabs { std::string local, other; };
      const auto tabs = std::make_shared<Tabs>();
      at(1200, [tabs](auto s, auto page) {
        tabs->local = s->workspace->ActiveNode();
        auto other = page->GetMainFrame()->GetURL().ToString();
        other.replace(other.find("127.0.0.1"), 9, "localhost");
        SetDeveloperSite(s, other, false);
        s->workspace->OpenLink(other, true);
      });
      at(3400, [tabs](auto s, auto) { tabs->other = s->workspace->ActiveNode(); });
      constexpr int kRound = 1500;
      const std::vector<int> late{-1, -1, 0, 30, 100, 200, 500};  // Milliseconds after the switch; -1: none. The last one is a real request.
      for (int round = 0; round < static_cast<int>(late.size()); ++round) {
        const int start = 3500 + round * kRound;
        at(start, [tabs, activate](auto s, auto) { activate(s, tabs->local); });
        at(start + 800, [tabs, activate, round, delay = late[round]](auto s, auto page) {
          auto data = CefDictionaryValue::Create();
          data->SetInt("round", round); data->SetInt("late_ms", delay);
          data->SetBool("from_local", s->content && s->content->IsSame(page) && s->embedded->HasDeveloperBar(page->GetIdentifier()));
          s->Record("developer_leave_start", data);
          activate(s, tabs->other);
          if (delay >= 0) CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page) {
            if (page->IsValid()) SetWindowPos(page->GetHost()->GetWindowHandle(), HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
          }, page), delay);
        });
        at(start + 1450, [tabs, round](auto s, auto page) {
          auto data = CefDictionaryValue::Create();
          data->SetInt("round", round);
          data->SetBool("left", tabs->local != tabs->other && s->workspace->ActiveNode() == tabs->other && s->content &&
              !s->content->IsSame(page) && IsWindowVisible(s->content->GetHost()->GetWindowHandle()) && !IsWindowVisible(page->GetHost()->GetWindowHandle()));
          data->SetBool("placed", s->embedded->ActiveMatchesBounds());
          data->SetBool("foreground", BrowserIsForeground(s->content));
          data->SetBool("keyboard", BrowserOwnsKeyboard(s, s->content));
          s->Record("developer_leave_end", data);
        });
      }
      at(3500 + static_cast<int>(late.size()) * kRound, [](auto s, auto) { s->link_headers_done = true; });
      return;
    }
    if (mode == "address-focus") {
      at(1400, [](auto s, auto page) {
        SetWindowPos(s->window->GetWindowHandle(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
        if (GetForegroundWindow() != s->window->GetWindowHandle()) ClickLocalProbePage(s, page);
      });
      at(2000, [](auto s, auto) {
        s->window->Activate();
        FocusProbeWindow(s->window->GetWindowHandle());
        Evaluate(Shell(s), R"JS((async()=>{
          const field=document.querySelector('.developer-toolbar input');
          if(!field)return;
          field.focus();field.setSelectionRange(0,0);field.click();
          await new Promise(requestAnimationFrame);
          Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value').set.call(field,'unsaved draft');
          field.dispatchEvent(new Event('input',{bubbles:true}));
          await new Promise(requestAnimationFrame);
          field.select();
          const style=getComputedStyle(field);
          return {red_devtools_probe:true,kind:'shell',phase:'addressEditing',
            editing:document.hasFocus()&&document.activeElement===field&&!field.readOnly&&field.value==='unsaved draft',
            singleRing:style.outlineWidth==='1px'&&style.outlineOffset==='-1px'&&style.boxShadow==='none'};
        })())JS", true);
      });
      at(2850, [](auto s, auto page) {
        if (ClickLocalProbePage(s, page)) s->Record("developer_address_page_click");
      });
      at(3500, [](auto s, auto) {
        Evaluate(Shell(s), R"JS((()=>{
          const field=document.querySelector('.developer-toolbar input');
          return {red_devtools_probe:true,kind:'shell',phase:'addressReleased',
            released:!!field&&document.activeElement!==field&&field.readOnly&&field.selectionStart===field.selectionEnd,
            selectionHidden:!!field&&getComputedStyle(field,'::selection').backgroundColor==='rgba(0, 0, 0, 0)',
            url:field?.value};
        })())JS");
        SetWindowPos(s->window->GetWindowHandle(), HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
        s->link_headers_done = true;
      });
      return;
    }
    const auto sample = [](auto s, auto page, std::string phase) {
      auto data = CefDictionaryValue::Create();
      data->SetString("phase", phase);
      data->SetBool("bounds", s->embedded->ActiveMatchesBounds());
      data->SetInt("top", s->embedded->ExpectedPageBounds(page->GetIdentifier()).y);
      s->Record("developer_geometry", data);
      Evaluate(Shell(s), "(() => {const bar=document.querySelector('.developer-toolbar'),field=bar?.querySelector('input');"
          "const address=document.querySelector('.address-trigger');"
          "return {red_devtools_probe:true,kind:'shell',phase:'" + phase + "',url:field?.value,label:document.querySelector('.developer-tab-label small')?.textContent,"
          "addressTooltip:field?.closest('[title]')?.title ?? '',"
          "toolTitles:!!document.querySelector('.developer-toolbar [data-tool][title]'),"
          "compact:address?.textContent.trim(),duplicates:!!document.querySelector('.address-dev,[data-action=devtools],.address-trigger[data-development]'),"
          "height:bar?.offsetHeight,bottom:bar?.getBoundingClientRect().bottom*devicePixelRatio,"
          "tools:[...document.querySelectorAll('[data-tool]')].map(b=>b.dataset.tool)}})()");
    };
    at(1100, [sample](auto s, auto page) {
      sample(s, page, "initial");
      auto image = CaptureShell(Shell(s), s->evidence_directory / "developer.png");
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefRegistration>) {}, image), 700);
      Evaluate(page, "history.pushState({},'', '/tools?q=1#hello')");
    });
    at(1900, [sample](auto s, auto page) {
      sample(s, page, "history");
      Evaluate(Shell(s), R"JS((async()=>{
        const input=document.querySelector('.developer-toolbar input');
        if (!input) return;
        input.focus();input.setSelectionRange(0,0);input.click();
        await new Promise(r=>setTimeout(r,50));
        const url=new URL(input.value);url.pathname='/edited';
        Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value').set.call(input,url.href);
        input.dispatchEvent(new Event('input',{bubbles:true}));
        await new Promise(r=>setTimeout(r,50));
        input.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true}));
      })())JS", true);
    });
    at(3200, [sample](auto s, auto page) {
      sample(s, page, "edited");
      Evaluate(Shell(s), "document.querySelector('[data-tool=portrait]')?.click()");
      SaveProbePortrait(s, 24);
    });
    for (const auto& [delay, panel] : std::map<int,std::string>{{6900,"console"}, {10100,"network"}, {12000,"inspect"}}) {
      at(delay, [panel](auto s, auto) { Evaluate(Shell(s), "document.querySelector('[data-tool=" + panel + "]')?.click()"); });
      at(delay + (panel == "console" ? 2700 : 1400), [panel](auto s, auto page) {
        for (const auto& [id,target] : s->devtools_targets) if (target == page->GetIdentifier() && s->browsers.contains(id)) {
          const auto frontend = s->browsers.at(id);
          auto registration = frontend->GetHost()->AddDevToolsMessageObserver(new Observer(s));
          Evaluate(frontend, "(() => { const tabs=[]; const walk=root=>{for(const e of root.querySelectorAll('*')){"
              "if(e.matches('[role=tab][aria-selected=true],.tabbed-pane-header-tab.selected')) tabs.push(e.id||e.textContent);"
              "if(e.shadowRoot)walk(e.shadowRoot)}};walk(document);return {red_devtools_probe:true,kind:'frontend',phase:'" + panel + "',tabs:tabs.slice(0,12)}})()");
          CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefRegistration>) {}, registration), 450);
        }
      });
    }
    at(14300, [](auto s, auto page) {
      ClosePageDevTools(s,page->GetIdentifier());
      const auto url = page->GetMainFrame()->GetURL().ToString();
      auto private_state = std::make_shared<State>();
      private_state->session = s->session;
      private_state->content = page;
      private_state->private_window = true;
      if (!SetDeveloperSite(private_state, url, false) && !ToggleDeveloperSite(private_state))
        s->Record("developer_private_write_rejected");
      SetDeveloperSite(s, url, false);
    });
    at(15900, [sample](auto s, auto page) {
      sample(s,page,"disabled");
      auto choices = CefDictionaryValue::Create();
      const auto url = page->GetMainFrame()->GetURL().ToString();
      choices->SetBool("disabled", !s->workspace->DevelopmentPage(url));
      choices->SetBool("other_port", s->workspace->DevelopmentPage("http://127.0.0.1:1/"));
      choices->SetBool("other_scheme", s->workspace->DevelopmentPage("https" + url.substr(4)));
      s->Record("developer_choices", choices);
    });
    at(16400, [](auto s, auto) {
      Evaluate(Shell(s), R"JS((async()=>{
        const q=request=>new Promise((resolve,reject)=>cefQuery({request:JSON.stringify(request),persistent:false,
          onSuccess:raw=>resolve(JSON.parse(raw)),onFailure:(code,error)=>reject(Error(code+': '+error))}));
        const snap=()=>q({method:'browser.getSnapshot'});
        const mutate=async request=>q({...request,expectedRevision:(await snap()).treeRevision});
        const result={red_devtools_probe:true,kind:'shell',phase:'split'};
        try {
          const {activeId:id,url}=await snap(), other=new URL(url);
          other.hostname='localhost'; other.pathname='/second';
          const {createdId:otherId}=await mutate({method:'tree.createTab',parentId:'',title:'Second',url:other.href});
          await mutate({method:'split.create',id,otherId,vertical:false});
          for (let i=0;i<50 && !document.querySelector('.split-pane .developer-toolbar');i++)
            await new Promise(resolve=>setTimeout(resolve,50));
          const bars=[...document.querySelectorAll('.split-pane .developer-toolbar')];
          result.single=bars.length===1 && bars[0].dataset.tabId===otherId && bars[0].querySelector('input').value===other.href;
          try {await q({method:'developer.action',id,action:'network'})} catch {result.disabledRejected=true}
        } catch(e) { result.error=String(e); }
        return result;
      })())JS",true);
    });
    at(18100, [](auto s, auto) {
      const auto snapshot = s->workspace->Snapshot();
      if (snapshot->HasKey("splitView")) {
        const auto panes = snapshot->GetDictionary("splitView")->GetList("panes");
        for (size_t i=0;i<panes->GetSize();++i) {
          const auto pane=panes->GetDictionary(i);
          const auto browser=s->workspace->LiveBrowser(pane->GetString("id").ToString());
          if (!browser) continue;
          const auto bounds=pane->GetDictionary("bounds");
          const auto scale=s->window->GetDisplay()->GetDeviceScaleFactor();
          RECT rect{}; GetWindowRect(browser->GetHost()->GetWindowHandle(),&rect);
          POINT point{rect.left,rect.top}; ScreenToClient(s->window->GetWindowHandle(),&point);
          auto result=CefDictionaryValue::Create();
          result->SetDouble("inset",point.y / static_cast<double>(scale) - bounds->GetDouble("y"));
          s->Record("developer_split",result);
        }
        for (size_t i = 0; i < panes->GetSize(); ++i) {
          const auto target = s->workspace->LiveBrowser(panes->GetDictionary(i)->GetString("id").ToString());
          if (target) ShowPageDevTools(s, target);
        }
      }
    });
    if (clicks) at(19500, [](auto s, auto) {
      s->window->Activate();
      FocusProbeWindow(s->window->GetWindowHandle());
    });
    at(20200, [](auto s, auto) { s->Record("split_focus_start"); });
    for (int pass = 0; pass < 6; ++pass) {
      at(20300 + pass * 500, [pass, clicks](auto s, auto) {
        const auto snapshot = s->workspace->Snapshot();
        if (!snapshot->HasKey("splitView")) return;
        const auto panes = snapshot->GetDictionary("splitView")->GetList("panes");
        if (panes->GetSize() != 2) return;
        const auto id = panes->GetDictionary(pass % 2)->GetString("id").ToString();
        if (clicks) {
          const auto browser = s->workspace->LiveBrowser(id);
          s->Record(ClickLocalProbePage(s, browser) ? "split_native_click" : "split_click_unavailable");
        } else if (pass % 4 < 2) {
          const auto browser = s->workspace->LiveBrowser(id);
          if (browser) { FocusBrowser(browser); s->workspace->OnPageFocused(browser); }
        } else {
          auto request = CefDictionaryValue::Create();
          request->SetString("id", id); request->SetString("method", "split.focus");
          s->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
        }
      });
      // Sample the solid local fixtures during the first frames after a
      // real click. Never read a covered window or save desktop pixels.
      if (clicks) for (int frame = 0; frame < 10; ++frame) {
        at(20305 + pass * 500 + frame * 17, [](auto s, auto) {
          if (GetForegroundWindow() != s->window->GetWindowHandle()) return;
          int sampled = 0;
          for (const auto& [id, target] : s->devtools_targets) {
            if (!s->browsers.contains(target)) continue;
            const HWND page = s->browsers.at(target)->GetHost()->GetWindowHandle();
            RECT rect{}; GetWindowRect(page, &rect);
            const POINT point{(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
            const HWND hit = WindowFromPoint(point);
            if (hit != page && !IsChild(page, hit)) continue;
            const HDC dc = GetDC(nullptr);
            const auto color = GetPixel(dc, point.x, point.y);
            ReleaseDC(nullptr, dc);
            if (color == RGB(0x43, 0x68, 0x76)) ++sampled;
          }
          s->Record(sampled == 2 ? "split_pixels_stable" : "split_pixels_changed");
        });
      }
      at(20600 + pass * 500, [pass](auto s, auto) {
        const auto snapshot = s->workspace->Snapshot();
        if (!snapshot->HasKey("splitView")) return;
        const auto panes = snapshot->GetDictionary("splitView")->GetList("panes");
        auto data = CefDictionaryValue::Create();
        data->SetBool("focused", panes->GetDictionary(pass % 2)->GetString("id") == s->workspace->ActiveNode());
        int visible = 0, placed = 0;
        for (const auto& [id, target] : s->devtools_targets) {
          if (!s->browsers.contains(id) || !s->browsers.contains(target)) continue;
          const auto hwnd = s->browsers.at(id)->GetHost()->GetWindowHandle();
          if (IsWindowVisible(hwnd)) ++visible;
          RECT tool{}, page{};
          GetWindowRect(hwnd, &tool); GetWindowRect(s->browsers.at(target)->GetHost()->GetWindowHandle(), &page);
          if (tool.left > page.right && tool.left - page.right < 20 && std::abs(tool.bottom - page.bottom) <= 1) ++placed;
        }
        data->SetInt("visible", visible); data->SetInt("placed", placed);
        s->Record("split_focus_step", data);
        Evaluate(Shell(s), "({red_devtools_probe:true,kind:'shell',phase:'focus" + std::to_string(pass) +
          "',headers:document.querySelectorAll('.devtools-header').length})");
      });
    }
    at(23300, [](auto s, auto) {
      s->Record("split_focus_end");
      const auto snapshot = s->workspace->Snapshot();
      if (!snapshot->HasKey("splitView")) return;
      // A background pane's controls must act on its own target.
      for (const auto& [id, target] : s->devtools_targets) {
        if (!s->content || target == s->content->GetIdentifier()) continue;
        const auto dock = s->devtools_dock;
        const auto current = dock->Describe();
        if (current && dock->Control(id, "bottom") && dock->Resize(id, 184)) {
          const auto changed = dock->Describe(target), focused = dock->Describe();
          if (changed && focused && changed->GetString("side") == "bottom" &&
              std::abs(changed->GetInt("extent") - 184) <= 1 &&
              focused->GetString("side") == current->GetString("side") && focused->GetInt("id") == current->GetInt("id"))
            s->Record("split_independent_control");
        }
        break;
      }
    });
    at(23700, [](auto s, auto) {
      const auto snapshot = s->workspace->Snapshot();
      if (!snapshot->HasKey("splitView")) return;
      const auto panes = snapshot->GetDictionary("splitView")->GetList("panes");
      for (size_t i = 0; i < panes->GetSize(); ++i) {
        const auto target = s->workspace->LiveBrowser(panes->GetDictionary(i)->GetString("id").ToString());
        if (target) ClosePageDevTools(s, target->GetIdentifier());
      }
    });
    at(24300, [](auto s, auto) {
      if (s->embedded->HasSplit()) {
        // Restore single-tab presentation for the common probe's final
        // layout and native input checks.
        Evaluate(Shell(s), R"JS((async()=>{
          const q=request=>new Promise((resolve,reject)=>cefQuery({request:JSON.stringify(request),
            persistent:false,onSuccess:raw=>resolve(JSON.parse(raw)),onFailure:reject}));
          const {treeRevision,splitView}=await q({method:'browser.getSnapshot'});
          await q({method:'split.remove',id:splitView.anchor,expectedRevision:treeRevision});
          return {red_devtools_probe:true,kind:'shell',phase:'restored',single:!(await q({method:'browser.getSnapshot'})).splitView};
        })())JS",true);
      }
    });
    at(26500, [](auto s, auto) { s->link_headers_done=true; });
    return;
  }
  at(100, [](auto s, auto page) { ShowPageDevTools(s, page); });
  at(1450, [](auto s, auto) { TestDockInput(s, "initial"); });
  at(1600, [](auto s, auto page) { Sample(s, page, "before_resize"); });
  for (int i = 0; i < 8; ++i) at(1800 + i * 100, [i](auto s, auto page) {
    ResizeRoot(s,1120+(i%2)*60,800+(i%2)*20);
    const auto url=page->GetMainFrame()->GetURL().ToString();
    s->workspace->OnFaviconChanged(page,{url.substr(0,url.rfind('/'))+"/icon.svg"});
  });
  at(3100, [](auto s, auto page) { Sample(s,page,"after_resize"); TestDockInput(s,"resized"); });
  at(3400, [](auto, auto page) { Evaluate(page,"document.querySelector('link[rel=icon]').href='/icon-b.svg'"); });
  at(3510, [](auto s, auto) { s->window->Minimize(); });
  at(3690, [](auto s, auto) {
    auto details = CefDictionaryValue::Create(); details->SetBool("minimized", s->window->IsMinimized());
    s->Record("devtools_probe_minimize", details);
    s->window->Restore(); s->window->Activate();
  });
  at(3940, [](auto s, auto) { TestDockInput(s,"restored"); });
  at(4450, [](auto s, auto page) { Sample(s,page,"icon_changed"); s->devtools_dock->SetSide(page->GetIdentifier(),DevToolsSide::Window); });
  at(5600, [](auto s, auto page) {
    Sample(s,page,"detached");
    // Sol's own DevTools window carries the controls; the browser window has none.
    Evaluate(Shell(s),"({red_devtools_probe:true,kind:'shell',phase:'detached_shell',header:!!document.querySelector('.devtools-header')})");
    const auto own = s->devtools_dock ? s->devtools_dock->SeparateWindow(page->GetIdentifier()) : nullptr;
    if (const auto header = own ? own->header() : nullptr) {
      static CefRefPtr<CefRegistration> window_observer;
      window_observer = header->GetHost()->AddDevToolsMessageObserver(new Observer(s));
      Evaluate(header,"({red_devtools_probe:true,kind:'window',phase:'detached',"
        "buttons:[...document.querySelectorAll('.devtools-window-header button')].map(b=>b.dataset.action).filter(Boolean),"
        "dockEnabled:document.querySelector('[data-action=\"right\"]')?.disabled===false,"
        "height:Math.round(document.querySelector('.devtools-window-header')?.getBoundingClientRect().height||0),"
        "href:location.href,ready:document.readyState,body:(document.body?.innerHTML||'').slice(0,300)})");
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> header) {
        Evaluate(header,"document.querySelector('[data-action=\"right\"]')?.click()");
      }, header), 250);
    }
  });
  at(6900, [](auto s, auto page) { Sample(s,page,"reattach_button");
    // Continue testing emulation even when the baseline has no button.
    s->devtools_dock->SetSide(page->GetIdentifier(),DevToolsSide::Right);
  });
  at(8000, [](auto s, auto page) { s->devtools_dock->ToggleDevice(page->GetIdentifier()); });
  at(9300, [](auto s, auto page) { Sample(s,page,"device"); });
  for (int i=0;i<6;++i) at(9600+i*120,[i](auto s,auto) { ResizeRoot(s,1100+(i%2)*100,780+(i%2)*40); });
  at(11400, [](auto s,auto page) { Sample(s,page,"device_resized"); });
  at(12000, [](auto s,auto page) {
    Evaluate(Shell(s),"document.querySelector('[data-action=\"rotate-device\"]')?.click()");
  });
  at(13600, [](auto s,auto page) { Sample(s,page,"rotated"); });
  at(13900, [](auto s,auto) {
    s->window->Activate();FocusShell(s);
    Evaluate(Shell(s),"window.devtoolsEvents=[];['pointerdown','pointermove','pointerup','gotpointercapture','lostpointercapture','blur','focus','error'].forEach(t=>window.addEventListener(t,e=>window.devtoolsEvents.push({type:e.type,x:e.clientX,y:e.clientY,button:e.button,buttons:e.buttons,target:e.target?.getAttribute?.('aria-label'),message:e.message}),true))");
  });
  auto pointer=std::make_shared<std::pair<double,double>>();
  at(14100, [pointer](auto s,auto) {
    const auto d=s->devtools_dock->DescribeDevice();if(!d)return;
    const auto v=d->GetDictionary("viewport");
    pointer->first=v->GetDouble("x")+v->GetDouble("width")+4;
    pointer->second=v->GetDouble("y")+v->GetDouble("height")/2;
    Evaluate(Shell(s),R"JS((() => {
      const handles = [...document.querySelectorAll('.device-resizer')];
      return {red_devtools_probe:true,kind:'shell',phase:'resize_handles',
        accessible:handles.length === 4 && handles.every(handle => handle.tabIndex === 0 && handle.getAttribute('aria-label')),
        tooltips:handles.filter(handle => handle.closest('[title]')).length};
    })())JS");
    Evaluate(Shell(s),"({red_devtools_probe:true,kind:'shell',phase:'pointer',hit:document.elementFromPoint("+std::to_string(pointer->first)+","+std::to_string(pointer->second)+")?.outerHTML,handle:document.querySelector('[aria-label=\"Resize viewport width\"]')?.getBoundingClientRect().toJSON(),size:[innerWidth,innerHeight],errors:document.querySelector('[role=alert]')?.textContent})");
    Mouse(Shell(s),"mouseMoved",pointer->first,pointer->second);
    Mouse(Shell(s),"mousePressed",pointer->first,pointer->second);
  });
  at(14300, [pointer](auto s,auto) { Mouse(Shell(s),"mouseMoved",pointer->first+16,pointer->second,true); });
  at(14500, [pointer](auto s,auto) { Mouse(Shell(s),"mouseReleased",pointer->first+16,pointer->second); });
  at(15100, [](auto s,auto) { Evaluate(Shell(s),"({red_devtools_probe:true,kind:'shell',phase:'events',events:window.devtoolsEvents,dragging:document.querySelector('[aria-label=\"Resize viewport width\"]')?.dataset.dragging})"); });
  at(15900, [](auto s,auto page) { Sample(s,page,"dragged"); });
  at(16200, [](auto s,auto) { Evaluate(Shell(s),"{let e=document.querySelector('[data-action=\"preview-scale\"]');e.value='0.25';e.dispatchEvent(new Event('change',{bubbles:true}))}"); });
  at(17300, [](auto s,auto page) { Sample(s,page,"scaled"); });
  at(17600, [](auto s,auto) { Evaluate(Shell(s),"{let e=document.querySelector('[data-action=\"device-pixel-ratio\"]');e.value='2';e.dispatchEvent(new Event('change',{bubbles:true}))}"); });
  at(18900, [](auto s,auto page) { Sample(s,page,"dpr_changed"); });
  at(19500, [](auto s,auto page) { s->devtools_dock->ToggleDevice(page->GetIdentifier()); });
  at(20800, [](auto s,auto page) { Sample(s,page,"desktop"); });
  // Divider drag cost: Shell round trip per pointer move, full snapshot path
  // (devtools.resize) vs the live path (devtools.resizeLive), 30 moves each.
  at(21100, [](auto s,auto) {
    const auto dock=s->devtools_dock->Describe(); if(!dock) return;
    const auto id=std::to_string(dock->GetInt("id"));
    Evaluate(Shell(s),"(async()=>{const q=(m,e)=>new Promise((r,j)=>cefQuery({request:JSON.stringify({method:m,id:"+id+",extent:e}),persistent:false,onSuccess:r,onFailure:(c,x)=>j(new Error(c+': '+x))}));"
      "const t=async m=>{try{const s=performance.now();let bytes=0;for(let i=0;i<30;i++)bytes+=(await q(m,400+(i%2)*80)).length;return {ms:(performance.now()-s)/30,bytes:bytes/30}}catch(e){return {error:String(e)}}};"
      "const full=await t('devtools.resize'),live=await t('devtools.resizeLive');await q('devtools.resize',420).catch(()=>{});"
      "return {red_devtools_probe:true,kind:'shell',phase:'resize_cost',full,live}})()",true);
  });
  at(23400, [](auto s,auto page) { ClosePageDevTools(s,page->GetIdentifier()); });
  at(24800, [](auto s,auto page) { Sample(s,page,"closed"); s->link_headers_done=true; });
}
}
