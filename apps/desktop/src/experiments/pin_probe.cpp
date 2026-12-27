#include "experiments/pin_probe.h"
#include <filesystem>
#include "app/session.h"
#include "extensions/extension_catalog.h"
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"
#include "windows/extension_popup.h"
#include "windows/main_menu.h"
#include "windows/panel_popup.h"
#include "workspace/controller.h"
namespace red {
namespace {
CefRefPtr<CefDictionaryValue> PinnedRow(const std::shared_ptr<State>& state) {
  // Keep the snapshot alive: a child list is only valid while its parent is.
  const auto snapshot = state->workspace->Snapshot();
  const auto list = snapshot->GetList("pinnedExtensions");
  return list && list->GetSize() ? list->GetDictionary(0)->Copy(false) : nullptr;
}
using Step = void (*)(const std::shared_ptr<State>&);
void After(const std::shared_ptr<State>& state, int ms, Step step) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, Step run) {
    if (const auto state = weak.lock()) run(state);
  }, std::weak_ptr<State>(state), step), ms);
}
void ClickPinned(const std::shared_ptr<State>& state) {
  const auto shell = state->browsers.find(state->shell_id);
  if (shell != state->browsers.end())
    shell->second->GetMainFrame()->ExecuteJavaScript("document.querySelector('.toolbar-extensions .extension-button')?.click()", "sol://ui/index.html", 0);
}
void RecordBounds(const std::shared_ptr<State>& state, const char* event) {
  auto data = CefDictionaryValue::Create();
  const auto popup = state->extension_popup;
  const auto bounds = popup ? popup->ProbeBounds() : CefRect();
  data->SetBool("open", popup && popup->is_open());
  data->SetInt("width", bounds.width); data->SetInt("height", bounds.height);
  data->SetBool("manual", popup && popup->manual_size());
  state->Record(event, data);
}
// --probe-pin=size: the popup's edges and grip (Windows hit tests), a resize as the
// user's drag would do it, the scale of a fixed-width popup, the size kept for the
// next opening, and back to the default size.
void SizeSteps(const std::shared_ptr<State>& state) {
  After(state, 1400, [](const std::shared_ptr<State>& s) {
    if (!s->extension_popup) return;
    s->extension_popup->ProbeReport();
    s->Record("ext_popup_hits_auto", s->extension_popup->ProbeHitTests());
    RecordBounds(s, "ext_popup_bounds_auto");
  });
  After(state, 2600, [](const std::shared_ptr<State>& s) { if (s->extension_popup) s->extension_popup->ProbeUserResize(CefSize(720, 640)); });
  After(state, 3800, [](const std::shared_ptr<State>& s) {
    if (!s->extension_popup) return;
    s->extension_popup->ProbeReport();
    RecordBounds(s, "ext_popup_bounds_user");
  });
  After(state, 4300, [](const std::shared_ptr<State>& s) {
    if (!s->extension_popup) return;
    s->Record("ext_popup_hits_keep", s->extension_popup->ProbeHitTests());
    RecordBounds(s, "ext_popup_bounds_keep");
    // A kept-open popup survives losing activation.
    if (s->window) s->window->Activate();
  });
  After(state, 5300, [](const std::shared_ptr<State>& s) {
    RecordBounds(s, "ext_popup_bounds_after_deactivate");
    if (s->extension_popup) s->extension_popup->Close();
  });
  After(state, 6000, [](const std::shared_ptr<State>& s) { ClickPinned(s); });
  After(state, 6250, [](const std::shared_ptr<State>& s) { if (s->extension_popup && !s->extension_popup->keep_open()) s->extension_popup->ToggleKeepOpen(); });
  After(state, 8000, [](const std::shared_ptr<State>& s) {
    if (!s->extension_popup) return;
    s->extension_popup->ProbeReport();
    RecordBounds(s, "ext_popup_bounds_reopened");
    s->extension_popup->ResetSize();
  });
  After(state, 10500, [](const std::shared_ptr<State>& s) {
    RecordBounds(s, "ext_popup_bounds_reset");
    if (s->extension_popup) s->extension_popup->ProbeReport();
  });
  After(state, 11000, [](const std::shared_ptr<State>& s) {
    if (s->extension_popup) s->extension_popup->Close();
    PinExtension(s, s->pin_id, false);
    s->Record("pin_probe_result", s->pin_result); s->pin_done = true;
  });
}
void ShellClick(const std::shared_ptr<State>& state, const std::string& selector) {
  const auto shell = state->browsers.find(state->shell_id);
  if (shell != state->browsers.end())
    shell->second->GetMainFrame()->ExecuteJavaScript("document.querySelector('" + selector + "')?.click()", "sol://ui/index.html", 0);
}
void RequestPageWhenOpen(const std::shared_ptr<State>& state, int tries) {
  if (state->extension_popup && state->extension_popup->is_open()) {
    // What Chrome does to the page as it takes focus (browser_client.cpp, PageWindowMessage).
    if (state->content) SetWindowPos(state->content->GetHost()->GetWindowHandle(), HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
  } else if (tries > 0) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, int tries) {
      if (const auto s = weak.lock()) RequestPageWhenOpen(s, tries);
    }, std::weak_ptr<State>(state), tries - 1), 10);
  }
}
// --probe-pin=panel: the popup opened while the site popover is open. "bar": the pinned button gets its
// click with the popover still active; "press": the window takes activation first, as on a mouse press;
// "row": the extension's row in the popover itself. Each popup must still be open 1.5 s later.
void PanelSteps(const std::shared_ptr<State>& state) {
  constexpr int kRound = 3700;
  // "mouse-N": activation, a real button-down in the shell at once, the release N ms later.
  static constexpr const char* kRounds[] = {"bar", "press", "mouse-0", "mouse-90", "stolen", "row"};
  static constexpr int kHold[] = {-1, -1, 0, 90, 90, -1};
  constexpr int kCount = static_cast<int>(std::size(kRounds));
  static CefPoint button;  // The pinned button's centre in the shell, learned from the first popup's anchor.
  for (int round = 0; round < kCount; ++round) {
    const int at = round * kRound;
    const auto later = [&](int ms, auto run) {
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, int round, decltype(run) run) {
        if (const auto s = weak.lock()) run(s, round);
      }, std::weak_ptr<State>(state), round, run), at + ms);
    };
    later(0, [](const std::shared_ptr<State>& s, int) { if (s->window) s->window->Activate(); });
    later(200, [](const std::shared_ptr<State>& s, int) { ShellClick(s, "[data-action=site]"); });
    later(1500, [](const std::shared_ptr<State>& s, int round) {
      auto data = CefDictionaryValue::Create(); data->SetString("round", kRounds[round]);
      data->SetBool("panel", s->panel_popup && s->panel_popup->is_open()); s->Record("pin_panel_opened", data);
      if (round >= 1 && round < kCount - 1 && s->window) s->window->Activate();
      if (round == kCount - 1 && s->panel_popup) s->panel_popup->ProbeClickSelector(".site-extension:not(:disabled)");
      if (kHold[round] < 0) return;
      const auto shell = s->browsers.find(s->shell_id); if (shell == s->browsers.end()) return;
      CefMouseEvent mouse; mouse.x = button.x; mouse.y = button.y; mouse.modifiers = EVENTFLAG_LEFT_MOUSE_BUTTON;
      shell->second->GetHost()->SendMouseMoveEvent(mouse, false);
      shell->second->GetHost()->SendMouseClickEvent(mouse, MBT_LEFT, false, 1);
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> browser, CefMouseEvent mouse) {
        mouse.modifiers = 0; browser->GetHost()->SendMouseClickEvent(mouse, MBT_LEFT, true, 1);
      }, shell->second, mouse), kHold[round]);
    });
    later(1600, [](const std::shared_ptr<State>& s, int round) { if (round < 2) ClickPinned(s); });
    // "stolen": the page's own activation request reaches the workspace just after the popup opened; the
    // popup stays. "late": the window itself is activated, as by a switch back to it; the popup closes.
    if (round == kCount - 2) {
      later(1700, [](const std::shared_ptr<State>& s, int) { RequestPageWhenOpen(s, 60); });
      later(3050, [](const std::shared_ptr<State>& s, int) {
        auto data = CefDictionaryValue::Create(); data->SetString("round", "stolen");
        data->SetBool("popup", s->extension_popup && s->extension_popup->is_open()); s->Record("pin_panel_result", data);
        if (s->window) s->window->Activate();
      });
      later(3300, [](const std::shared_ptr<State>& s, int) {
        auto data = CefDictionaryValue::Create(); data->SetString("round", "late");
        data->SetBool("popup", !(s->extension_popup && s->extension_popup->is_open())); s->Record("pin_panel_result", data);
      });
      continue;
    }
    later(3300, [](const std::shared_ptr<State>& s, int round) {
      auto data = CefDictionaryValue::Create(); data->SetString("round", kRounds[round]);
      data->SetBool("popup", s->extension_popup && s->extension_popup->is_open());
      data->SetBool("panel", s->panel_popup && s->panel_popup->is_open()); s->Record("pin_panel_result", data);
      if (s->extension_popup && s->window && round == 0) {
        const auto client = s->window->GetClientAreaBoundsInScreen(); const auto anchor = s->extension_popup->ProbeAnchor();
        button = CefPoint(anchor.x - client.x - 14, anchor.y - client.y - 20);
      }
      if (s->extension_popup) s->extension_popup->Close();
      if (round < kCount - 1) return;
      PinExtension(s, s->pin_id, false); s->Record("pin_probe_result", s->pin_result); s->pin_done = true;
    });
  }
}
// --probe-pin=pointer: opens the site popover and the popup once to tell the test where their buttons
// are (screen pixels); the test then uses the real pointer (scripts/pin_pointer_experiment.py).
void PointerTargets(const std::shared_ptr<State>& state) {
  if (state->window) state->window->Activate();
  ShellClick(state, "[data-action=site]");
  After(state, 1200, [](const std::shared_ptr<State>& s) { ClickPinned(s); });
  After(state, 2200, [](const std::shared_ptr<State>& s) {
    if (!s->window || !s->panel_popup || !s->extension_popup) return;
    const HWND root = s->window->GetWindowHandle(); const double scale = GetDpiForWindow(root) / 96.0;
    POINT origin{}; ClientToScreen(root, &origin);
    const auto client = s->window->GetClientAreaBoundsInScreen(); const auto site = s->panel_popup->ProbeAnchor(); const auto popup = s->extension_popup->ProbeAnchor();
    auto data = CefDictionaryValue::Create();
    data->SetInt("site_x", static_cast<int>(origin.x + (site.x + site.width / 2) * scale)); data->SetInt("site_y", static_cast<int>(origin.y + (site.y + site.height / 2) * scale));
    data->SetInt("pin_x", static_cast<int>(origin.x + (popup.x - client.x - 14) * scale)); data->SetInt("pin_y", static_cast<int>(origin.y + (popup.y - client.y - 20) * scale));
    s->extension_popup->Close(); s->Record("pin_pointer_targets", data);
  });
}
}  // namespace
void OnPinProbeLoad(const std::shared_ptr<State>& state, const std::string& url) {
  if (!state->pin_probe || state->pin_started || !url.starts_with("http")) return;
  state->pin_started = true;
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
    const auto state = weak.lock(); if (!state || !state->extensions || !state->workspace) return;
    std::string id;
    for (const auto& item : state->extensions->List(CefRequestContext::GetGlobalContext())) if (!item.popup.empty()) { id = item.id; break; }
    auto result = CefDictionaryValue::Create(); result->SetBool("found", !id.empty());
    if (id.empty()) { state->Record("pin_probe_result", result); state->pin_done = true; return; }
    PinExtension(state, id, true);
    const auto row = PinnedRow(state);
    result->SetBool("pinned_shown", row && row->GetString("id") == id);
    result->SetBool("icon", row && row->GetString("icon").ToString().starts_with("data:image/png"));
    state->pin_result = result; state->pin_id = id;
    // The button exists once React rendered the snapshot; click it as a person would.
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
      const auto state = weak.lock(); if (!state) return;
      if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-pin") == "size") {
        state->pin_result->SetBool("popup_opened", true);
        ClickPinned(state); SizeSteps(state);
        // Kept open right away: with another app in front, Windows does not give the
        // popup activation and it would close at once.
        After(state, 250, [](const std::shared_ptr<State>& s) { if (s->extension_popup && !s->extension_popup->keep_open()) s->extension_popup->ToggleKeepOpen(); });
        return;
      }
      if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-pin") == "panel") { PanelSteps(state); return; }
      if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-pin") == "pointer") { PointerTargets(state); return; }
      const auto shell = state->browsers.find(state->shell_id);
      if (shell != state->browsers.end())
        shell->second->GetMainFrame()->ExecuteJavaScript("document.querySelector('.toolbar-extensions .extension-button')?.click()", "sol://ui/index.html", 0);
      // How the extension sees its popup, just before the probe closes it.
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
        if (const auto state = weak.lock(); state && state->extension_popup) state->extension_popup->ProbeReport();
      }, weak), 2000);
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
        const auto state = weak.lock(); if (!state) return;
        state->pin_result->SetBool("popup_opened", state->extension_popup && state->extension_popup->is_open() && state->extension_popup->id() == state->pin_id);
        if (state->extension_popup) state->extension_popup->Close();
        PinExtension(state, state->pin_id, false);
        state->pin_result->SetBool("unpinned_hidden", PinnedRow(state) == nullptr);
        state->pin_result->SetBool("file", std::filesystem::exists(state->profile / "BrowserData" / "pinned_extensions.json"));
        state->Record("pin_probe_result", state->pin_result); state->pin_done = true;
      }, weak), 2500);
    }, std::weak_ptr<State>(state)), 1200);
  }, std::weak_ptr<State>(state)), 1500);
}
}  // namespace red
