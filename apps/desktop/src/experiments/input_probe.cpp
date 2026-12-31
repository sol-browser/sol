#include "experiments/input_probe.h"
#include "experiments/focus_probe.h"
#include <windows.h>
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/views/cef_browser_view.h"
#include "windows/embedded_content.h"
namespace red {
void RunNativePopupProbe(const std::shared_ptr<State>& state);
namespace {
CefRefPtr<CefDictionaryValue> Describe(HWND handle) {
  auto info = CefDictionaryValue::Create();
  info->SetString("handle", std::to_string(reinterpret_cast<uintptr_t>(handle)));
  wchar_t name[256]{}; GetClassNameW(handle, name, 256); info->SetString("class", name);
  info->SetBool("visible", IsWindowVisible(handle) != FALSE);
  info->SetBool("enabled", IsWindowEnabled(handle) != FALSE);
  RECT rect{}; GetWindowRect(handle, &rect);
  info->SetInt("x", rect.left); info->SetInt("y", rect.top);
  info->SetInt("width", rect.right - rect.left); info->SetInt("height", rect.bottom - rect.top);
  info->SetString("parent", std::to_string(reinterpret_cast<uintptr_t>(GetParent(handle))));
  return info;
}
}
// Report only button geometry. The Windows probe moves the real pointer and
// checks the final composed pixels, which a screenshot of the shell cannot see.
void ProbeToolbarHints(CefRefPtr<CefBrowser> shell, const std::string& mode) {
  if (mode != "toolbar-hints" && mode != "toolbar-hints-split" && mode != "toolbar-hints-hidden") return;
  FocusProbeWindow(shell->GetHost()->GetWindowHandle());
  const auto frame = shell->GetMainFrame();
  if (!frame) return;
  const std::string script = R"JS((async mode => {
    const q = request => new Promise((ok, fail) => cefQuery({request:JSON.stringify(request), persistent:false,
      onSuccess:raw=>ok(JSON.parse(raw)), onFailure:(_,error)=>fail(Error(error))}));
    const snap = () => q({method:'browser.getSnapshot'});
    const mutate = async request => q({...request,expectedRevision:(await snap()).treeRevision});
    const wait = () => new Promise(r=>setTimeout(r,100));
    const center = selector => {
      const r = document.querySelector(selector)?.getBoundingClientRect();
      return r?.width ? [r.left+r.width/2,r.top+r.height/2] : null;
    };
    try {
      // Exercise stale hide and the real native validator even without pointer access.
      const hint = request => q({method:'toolbar.hint',...request});
      const old = await hint({action:'arm'}), token = await hint({action:'arm'});
      if (!Number.isSafeInteger(token) || token <= 0 || token === old) throw Error('Invalid token');
      await hint({action:'hide',token:old});
      const invalid = {action:'show',token,kind:'button',text:'Copy',x:-1,y:1,width:24,height:24};
      if (await hint(invalid).then(()=>true,()=>false)) throw Error('Stale hide or invalid anchor accepted');
      await hint({action:'hide',token});
      if (mode === 'toolbar-hints-hidden') await q({method:'workspace.setSidebarVisible',visible:false});
      if (mode === 'toolbar-hints-split') {
        const {activeId:id,url} = await snap();
        const {createdId:otherId} = await mutate({method:'tree.createTab',parentId:'',title:'Second',url});
        await mutate({method:'split.create',id,otherId,vertical:false});
        for (let i=0;i<20;i++) {
          await wait();
          const divider = center('.split-divider'), split = (await snap()).splitView;
          if (!divider || !split) continue;
          // Split View normally replaces this group with per-pane controls.
          // Expose the real topbar button in this fixture only to test corner ordering.
          document.querySelector('.topbar .page-toolbar').style.display = 'flex';
          const delta = center('.topbar .copy-link')[0] - divider[0];
          if (Math.abs(delta)<15) break;
          await q({method:'split.nudge',id:split.anchor,path:[],index:0,delta:Math.sign(delta)});
        }
      }
      await wait();
      console.info('RED_HINT:'+JSON.stringify({copy:center('.topbar .copy-link'),close:center('.topbar .window-close'),
        menu:center('.topbar .brand-button'),developer:center('.developer-toolbar [data-tool=copy]'),
        badge:center('.topbar .private-badge'),address:center('.address-trigger'),back:center('.topbar [data-nav=back]'),
        divider:center('.split-divider'),scale:devicePixelRatio}));
    } catch(e) { console.info('RED_HINT:'+JSON.stringify({error:String(e)})); }
  })(')JS" + mode + "')";
  frame->ExecuteJavaScript(script, frame->GetURL(), 0);
}

void ObserveNativeInput(std::shared_ptr<State> state) {
  if (!state->input_probe || !state->window) return;
  auto data = CefDictionaryValue::Create();
  const bool native_input_area = state->embedded && state->embedded->ActiveOwnsInputArea();
  data->SetBool("native_input_area", native_input_area);
  static bool popup_probe_started = false;
  if (state->probe && native_input_area && !popup_probe_started &&
      CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-input") == "native-popup" &&
      GetForegroundWindow() == state->window->GetWindowHandle()) {
    popup_probe_started = true;
    RunNativePopupProbe(state);
  }
  POINT pointer{}; GetCursorPos(&pointer);
  HWND hit = WindowFromPoint(pointer); DWORD process = 0; GetWindowThreadProcessId(hit, &process);
  // Never inspect other apps: only record handles belonging to this process.
  if (process == GetCurrentProcessId()) data->SetDictionary("hit", Describe(hit));
  GUITHREADINFO gui{}; gui.cbSize = sizeof(gui);
  if (GetGUIThreadInfo(GetCurrentThreadId(), &gui)) {
    data->SetDictionary("focus", Describe(gui.hwndFocus));
    data->SetDictionary("capture", Describe(gui.hwndCapture));
  }
  data->SetDictionary("root", Describe(state->window->GetWindowHandle()));
  auto browsers = CefListValue::Create(); size_t index = 0;
  for (const auto& [id, browser] : state->browsers) {
    auto row = Describe(browser->GetHost()->GetWindowHandle()); row->SetInt("browser_id", id);
    const auto view = CefBrowserView::GetForBrowser(browser);
    if (view) { row->SetBool("view_focus", view->HasFocus()); row->SetBool("view_enabled", view->IsEnabled()); }
    browsers->SetDictionary(index++, row);
  }
  data->SetList("browsers", browsers); state->Record("native_input_observation", data);
  CefPostDelayedTask(TID_UI, base::BindOnce(&ObserveNativeInput, state), 1000);
}
}
