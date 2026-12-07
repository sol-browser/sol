#pragma once

#include <filesystem>
#include <memory>

#include "include/cef_scheme.h"

namespace red {
struct State;

namespace main_detail {
CefRefPtr<CefSchemeHandlerFactory> CreateUiResources(std::shared_ptr<State> state, std::filesystem::path directory);
}  // namespace main_detail
}  // namespace red
