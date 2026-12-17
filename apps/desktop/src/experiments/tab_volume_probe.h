#pragma once
#include "app/state.h"
namespace red {
// --probe-tab-volume: the page /tone (scripts/tab_volume_smoke.py) plays a quiet
// 19 kHz tone through Web Audio. The probe starts it with a user gesture, then
// steps the tab's volume (engine patch red_22): 1, 0.5, 0, 2, muted at 2, unmuted,
// a navigation in the same tab (the volume stays), and back to 1. Each step is
// recorded ("tab_volume_step" with the volume the engine reports and the tab's
// audible state); the smoke measures the actual output level per step from the
// Windows audio session of the test build.
void OnTabVolumeProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url);
}
