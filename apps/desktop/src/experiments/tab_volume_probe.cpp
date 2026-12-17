#include "experiments/tab_volume_probe.h"
#include <functional>
#include <string>
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "workspace/controller.h"
namespace red {
namespace {
void Later(const std::shared_ptr<State>& state, int ms, std::function<void(const std::shared_ptr<State>&)> work) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, std::function<void(const std::shared_ptr<State>&)> work) {
    if (auto state = weak.lock()) work(state);
  }, std::weak_ptr<State>(state), std::move(work)), ms);
}
void Run(CefRefPtr<CefBrowser> page, const std::string& script) {
  // userGesture: the user activation an AudioContext needs to start.
  auto evaluate = CefDictionaryValue::Create();
  evaluate->SetString("expression", script); evaluate->SetBool("userGesture", true);
  page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", evaluate);
}
bool ActiveAudible(const std::shared_ptr<State>& state) {
  if (!state->workspace) return false;
  const auto snapshot = state->workspace->Snapshot();
  const auto nodes = snapshot->GetList("nodes");
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i)
    if (nodes->GetDictionary(i)->GetString("id") == snapshot->GetString("activeId")) return nodes->GetDictionary(i)->GetBool("audible");
  return false;
}
void Step(const std::shared_ptr<State>& state, const char* name, double volume, int muted) {
  const auto page = state->tab_volume_page;
  if (!page) return;
#ifdef RED_CEF_TAB_VOLUME
  if (volume >= 0) page->GetHost()->SetAudioVolume(volume);
#endif
  if (muted >= 0) page->GetHost()->SetAudioMuted(muted != 0);
  auto data = CefDictionaryValue::Create();
  data->SetString("step", name); data->SetDouble("set", volume);
#ifdef RED_CEF_TAB_VOLUME
  data->SetDouble("engine_volume", page->GetHost()->GetAudioVolume());
#endif
  data->SetBool("muted", page->GetHost()->IsAudioMuted());
  state->Record("tab_volume_step", data);
}
void Audible(const std::shared_ptr<State>& state, const char* name) {
  auto data = CefDictionaryValue::Create();
  data->SetString("step", name); data->SetBool("audible", ActiveAudible(state));
  state->Record("tab_volume_audible", data);
}
}  // namespace
void OnTabVolumeProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  if (!state->tab_volume_probe || url.find("/tone") == std::string::npos) return;
  const auto start = "window.startTone && window.startTone()";
  if (state->tab_volume_phase == 1) {
    // The same tab after a navigation: the tone again, at the volume set before.
    state->tab_volume_phase = 2;
    Later(state, 600, [start](const std::shared_ptr<State>& s) { if (s->tab_volume_page) Run(s->tab_volume_page, start); });
    return;
  }
  if (state->tab_volume_phase != 0) return;
  state->tab_volume_phase = 1;
  state->tab_volume_page = page;
#ifndef RED_CEF_TAB_VOLUME
  state->Record("tab_volume_unavailable");
#endif
  Later(state, 800, [start](const std::shared_ptr<State>& s) { if (s->tab_volume_page) Run(s->tab_volume_page, start); });
  // Each step lasts 2.5 s; the smoke reads the level in the middle of each.
  struct Entry { int ms; const char* name; double volume; int muted; };
  static constexpr Entry kSteps[] = {
      {2500, "full", 1.0, -1}, {5000, "half", 0.5, -1}, {7500, "silent", 0.0, -1}, {10000, "double", 2.0, -1},
      {12500, "muted", -1, 1}, {15000, "unmuted", -1, 0}};
  for (const auto& entry : kSteps)
    Later(state, entry.ms, [entry](const std::shared_ptr<State>& s) { Step(s, entry.name, entry.volume, entry.muted); });
  for (const auto& entry : kSteps)
    Later(state, entry.ms + 2000, [entry](const std::shared_ptr<State>& s) { Audible(s, entry.name); });
  Later(state, 17500, [](const std::shared_ptr<State>& s) {
    if (!s->tab_volume_page) return;
    Step(s, "navigated", -1, -1);
    s->tab_volume_page->GetMainFrame()->LoadURL(s->tab_volume_page->GetMainFrame()->GetURL().ToString() + "?again");
  });
  Later(state, 21000, [](const std::shared_ptr<State>& s) { Step(s, "after_navigation", -1, -1); });
  Later(state, 23500, [](const std::shared_ptr<State>& s) { Step(s, "reset", 1.0, -1); });
  Later(state, 26000, [](const std::shared_ptr<State>& s) {
    Step(s, "end", -1, -1);
    if (s->tab_volume_page) s->tab_volume_page->GetHost()->SetAudioMuted(true);
    s->tab_volume_page = nullptr;  // No browser reference may outlive CefShutdown.
    s->tab_volume_done = true;
  });
}
}  // namespace red
