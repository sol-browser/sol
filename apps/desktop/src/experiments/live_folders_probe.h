#pragma once
#include "app/state.h"
namespace red {
// --probe-live-folders (scripts/live_folders_smoke.py): GitHub Live Folder rows from owned
// search answers (State::live_github_fixture), never github.com.
void OnLiveFolderRowBounds(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> shell,
                           CefRefPtr<CefDictionaryValue> bounds);
void OnLiveFoldersProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> browser);
}
