#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "include/cef_app.h"

namespace red {
struct State;

namespace main_detail {
CefRefPtr<CefApp> CreateSolApp(std::shared_ptr<State> state, std::filesystem::path directory, std::string url,
                             std::string accept_languages);
void ReleaseSolAppContext(CefApp& app);
}  // namespace main_detail
}  // namespace red
