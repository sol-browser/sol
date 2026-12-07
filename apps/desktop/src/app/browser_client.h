#pragma once

#include <memory>
#include <string>
#include <utility>

#include "include/cef_client.h"

namespace red {
struct State;

namespace main_detail {
CefRefPtr<CefClient> CreateBrowserClient(std::shared_ptr<State> state, bool shell, std::string node_id = "", bool popup = false,
                                        std::pair<int, int> reservation = {-1, -1}, bool foreign = false, bool internal_page = false);
bool HasPageClient(int browser_id);
void RetargetPageClient(int browser_id, std::shared_ptr<State> state, std::string node_id);
}  // namespace main_detail
}  // namespace red
