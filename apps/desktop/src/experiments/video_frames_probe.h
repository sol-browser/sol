#pragma once
#include "app/state.h"
namespace red {
// Experiment (--probe-video-frames[=<other tab URL>]): does a playing video keep presenting
// frames, and resume at once, through Sol's own window states? The first loaded page's
// <video> plays (tab muted, page unmuted, as a YouTube viewer); the page reports currentTime,
// presented/decoded/dropped frames and visibility every 250 ms (RED_VIDEO:, recorded as
// video_frames_sample with the phase). Phases: baseline, command bar over the page, floating
// sidebar over the page, another tab active and back, a foreign-style topmost window over part
// of the window, over all of it, minimized and restored. Chromium's native window occlusion
// stays on for this probe (other probes turn it off), since it is what users run.
void OnVideoFramesProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url);
void ObserveVideoFramesProbe(const std::shared_ptr<State>& state, const std::string& message);
}
