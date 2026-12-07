#include "windows/page_zoom.h"

#include <windows.h>
#include <vector>

#include "app/session.h"
#include "app/state.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "navigation/page_zoom.h"
#include "windows/embedded_content.h"
#include "workspace/controller.h"

namespace red::main_detail {
namespace {

red::PageZoomWatch& PageZoomWatch() { static red::PageZoomWatch watch; return watch; }
// The first window's state: its session lists every window (the Ctrl+wheel hook).
std::weak_ptr<State>& PageZoomWindows() { static std::weak_ptr<State> state; return state; }
// Shows |page|'s zoom level as a toast over that page (in a split, the pane that
// zoomed) and refreshes the top bar, whose address shows the badge.
void ShowPageZoom(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const char* source) {
  if (!page->IsValid()) return;
  const double level = page->GetHost()->GetZoomLevel();
  const int percent = red::PageZoomPercent(level);
  PageZoomWatch().Shown(page->GetIdentifier(), level);
  // Just the level ("110%").
  if (state->embedded) state->embedded->Notify("zoom", std::to_wstring(percent) + L"%", {}, L"", 2500, page->GetIdentifier());
  if (state->workspace) state->workspace->Refresh();
  auto d = CefDictionaryValue::Create(); d->SetInt("percent", percent); d->SetString("source", source);
  if (state->workspace) if (const auto snapshot = state->workspace->Snapshot())
    d->SetInt("badge", snapshot->GetType("zoom") == VTYPE_INT ? snapshot->GetInt("zoom") : 0);
  state->Record("page_zoom", d);
}
}  // namespace

// Zooms |page| (Chrome's zoom keys, the address bar's zoom badge) and shows the level.
void ZoomPage(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, cef_zoom_command_t command, const char* source) {
  page->GetHost()->Zoom(command);
  CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page, const char* source) {
    if (const auto state = weak.lock()) ShowPageZoom(state, page, source);
  }, std::weak_ptr<State>(state), page, source));
}

namespace {
// Ctrl+wheel over |page|: Chrome zooms it (through Sol's OnChromeCommand while
// UseActionsForBrowserCommands is off, cef-patches.md #18), unless the page uses
// the wheel (maps, editors). Fallback: show the level once it changed, a quick
// check and a later one for a busy page.
void WatchPageZoom(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  PageZoomWatch().Begin(page->GetIdentifier(), page->GetHost()->GetZoomLevel());
  for (const int delay : {120, 600})
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page, bool last) {
      const int id = page->GetIdentifier();
      const auto state = weak.lock();
      if (state && page->IsValid() && PageZoomWatch().Changed(id, page->GetHost()->GetZoomLevel())) ShowPageZoom(state, page, "wheel");
      if (last) PageZoomWatch().End(id);
    }, std::weak_ptr<State>(state), page, delay == 600), delay);
}
// Website pages a Ctrl+wheel at |hwnd| / |point| can zoom. Sol's own UI never
// zooms (its pages cancel Ctrl+wheel); website popups keep Chrome's behaviour.
std::vector<std::pair<std::shared_ptr<State>, CefRefPtr<CefBrowser>>> ZoomablePagesAt(HWND hwnd, POINT point) {
  std::vector<std::pair<std::shared_ptr<State>, CefRefPtr<CefBrowser>>> pages;
  const HWND under = WindowFromPoint(point);
  const auto main = PageZoomWindows().lock();
  const auto windows = main && main->session ? main->session->Windows() : main ? std::vector{main} : std::vector<std::shared_ptr<State>>{};
  for (const auto& state : windows) {
    if (!state->workspace) continue;
    for (const auto& [id, browser] : state->browsers) {
      if (id == state->shell_id || state->internal_pages.contains(id) || state->popup_browsers.contains(id) || !browser->IsValid()) continue;
      const HWND host = browser->GetHost()->GetWindowHandle();
      const auto inside = [host](HWND target) { return target && (target == host || IsChild(host, target)); };
      if (host && (inside(hwnd) || inside(under))) pages.emplace_back(state, browser);
    }
  }
  return pages;
}
LRESULT CALLBACK WatchCtrlWheel(int code, WPARAM removed, LPARAM data) {
  if (code == HC_ACTION && removed == PM_REMOVE) {
    const auto* message = reinterpret_cast<const MSG*>(data);
    if (message->message == WM_MOUSEWHEEL && (GET_KEYSTATE_WPARAM(message->wParam) & MK_CONTROL))
      for (const auto& [state, page] : ZoomablePagesAt(message->hwnd, POINT{static_cast<short>(LOWORD(message->lParam)), static_cast<short>(HIWORD(message->lParam))}))
        WatchPageZoom(state, page);
  }
  return CallNextHookEx(nullptr, code, removed, data);
}
}  // namespace

// On the UI thread, which pumps the pages' windows (CefRunMessageLoop).
void InstallPageZoomWatch(const std::shared_ptr<State>& state) {
  static HHOOK hook = nullptr;
  PageZoomWindows() = state;
  if (!hook) hook = SetWindowsHookExW(WH_GETMESSAGE, WatchCtrlWheel, nullptr, GetCurrentThreadId());
}
}  // namespace red::main_detail

namespace red {
using main_detail::ZoomPage;
void ResetPageZoom(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  ZoomPage(state, page, CEF_ZOOM_COMMAND_RESET, "badge");
}
}  // namespace red
