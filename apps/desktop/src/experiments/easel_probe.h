#pragma once
#include "app/state.h"
namespace red {
// Experiment (--probe-easel): can an Easel card's page be drawn by a windowless browser?
// The visible page (--probe-url, the fixture of scripts/easel_experiment.py) is scrolled and its
// navigation state is given to a windowless browser in the same web profile. Recorded: whether the
// scroll position came back, the pixels of a known region, clicks and typing sent to it, frames per
// second, the picture's size after a zoom, whether a hidden card stops drawing, whether the
// foreground window changed, and time and memory for ten cards refreshed one after another.
// docs/easels.md has the results.
void OnEaselProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url);
// Private memory of Sol and its child processes, MiB.
double ProbePrivateMiB();
}
