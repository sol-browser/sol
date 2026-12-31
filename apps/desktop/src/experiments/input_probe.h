#pragma once
#include "app/state.h"
namespace red {
void ObserveNativeInput(std::shared_ptr<State> state);
void ProbeToolbarHints(CefRefPtr<CefBrowser> shell, const std::string& mode);
}
