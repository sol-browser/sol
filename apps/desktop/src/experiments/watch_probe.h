#pragma once
#include <string>
#include "app/state.h"
namespace red {
// Experiment (--probe-watch=<jobs.json>, scripts/watch_experiment.py): can Sol follow the text of one
// element of a real page from a page without a window? Every job is read twice, in the visible tab and in
// a quiet windowless page of the same web profile (easels/easel_quiet_page.h), by the same script in an
// isolated world. A job with a "hint" and no "selector" also reports the selector Boosts would store for
// that element. Each reading is a "watch_reading" record; nothing is saved in the profile.
void OnWatchProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page);
}
