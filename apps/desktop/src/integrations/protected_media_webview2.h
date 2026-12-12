#pragma once

// Private to the WebView2 implementation and its CDP media adapter.
#include "integrations/protected_media_internal.h"
#include "integrations/protected_media_policy.h"
#include "integrations/protected_media_window.h"
#include <wrl.h>
#include "WebView2.h"
#include "include/cef_parser.h"

namespace red {
struct ProtectedMediaHost::WebView2 {
  struct Surface {
    protected_media_detail::PlayerWindow window;
    protected_media_detail::Navigation navigation;
    protected_media_detail::SpotifySignIn spotify;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> webview;
    bool creating = false, sampling = false, audible = false, muted = false;
    bool visible = false;
    int generation = 0, context = 0, context_generation = -1;
    ULONGLONG last_sample = 0;
    RECT bounds{};
  };
  Microsoft::WRL::ComPtr<ICoreWebView2Environment> environment;
  bool creating_environment = false, polling = false;
  std::map<int, Surface> surfaces;
};

namespace protected_media_detail {
inline std::string Narrow(LPCWSTR text) { return text ? CefString(text).ToString() : std::string(); }
inline std::string Take(LPWSTR text) {
  std::string result = Narrow(text);
  if (text) CoTaskMemFree(text);
  return result;
}
inline CefRefPtr<CefDictionaryValue> Event(int id, const char* name) {
  auto event = CefDictionaryValue::Create();
  event->SetInt("id", id);
  event->SetString("event", name);
  return event;
}
inline bool OnPlayer(const ProtectedMediaService& service, const std::string& url) { return PlayerHost(service, WebHost(url)); }
}  // namespace protected_media_detail
}  // namespace red
