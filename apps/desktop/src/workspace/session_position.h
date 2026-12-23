#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include "include/cef_values.h"
#include "workspace/media_track.h"

namespace red {
// The "position" CefDisplayHandler::OnMediaSessionChanged reports (engine patch 09, 160+).
inline SessionPosition ReadSessionPosition(CefRefPtr<CefDictionaryValue> info) {
  const auto position = info && info->GetSize() ? info->GetDictionary("position") : nullptr;
  if (!position) return {};
  const auto number = [&](const char* key) {
    return position->GetType(key) == VTYPE_INT ? double(position->GetInt(key)) : position->GetDouble(key);
  };
  const double duration = number("duration"), at = number("position"), rate = number("rate"), taken = number("time");
  if (!std::isfinite(duration) || !std::isfinite(at) || !std::isfinite(rate) || !std::isfinite(taken) || at < 0 || duration > 1e7) return {};
  return {true, std::max(duration, -1.), std::min(at, 1e7), std::clamp(rate, 0., 16.), taken};
}
// Milliseconds since the Unix epoch, as SessionPosition::taken_ms.
inline double SessionNow() {
  return static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}
}  // namespace red
