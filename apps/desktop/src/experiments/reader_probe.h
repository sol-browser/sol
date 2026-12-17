#pragma once
#include "app/state.h"
namespace red {
// Experiment (--probe-reader=<file of URLs, one per line>; the first one is --probe-url): for each
// page, 2.5 s after it loads, create an isolated world through the DevTools protocol, run
// ui/reader/extract.js there (Readability + DOMPurify, built by apps/browser-ui/scripts/build-reader.mjs)
// and record the article, its timings and whether the page's main world can see any of it.
// Each article is written to the evidence directory as reader-<n>.html with scripts blocked by CSP.
// scripts/reader_experiment.py drives it; docs/reader-mode.md has the results.
void OnReaderProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url);
}
