#include "experiments/pin_probe.h"
#include <filesystem>
#include "app/session.h"
#include "extensions/extension_catalog.h"
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"
#include "windows/extension_popup.h"
#include "windows/main_menu.h"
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
