#include "app/background_start.h"

#include <windows.h>
#include <filesystem>
#include <system_error>

#include "app/session.h"
#include "app/state.h"
#include "include/base/cef_callback.h"
#include "include/cef_app.h"
#include "include/cef_command_line.h"
#include "include/cef_task.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_closure_task.h"
#include "navigation/external_launch.h"
#include "translation/translator_host.h"
#include "windows/background_host.h"
#include "windows/command_bar.h"
#include "windows/start_with_windows.h"
#include "workspace/controller.h"

namespace red::main_detail {
namespace fs = std::filesystem;

// A window that can be the source of a new window (its profile and Space): never a private one.
bool CanSourceWindows(const std::shared_ptr<State>& window) {
  return window && !window->private_window && window->window && window->workspace && !window->workspace->WindowClosing();
}
// A window that takes tabs from other apps: an ordinary workspace window.
bool TakesTabs(const std::shared_ptr<State>& window) {
  return CanSourceWindows(window) && !window->little_window && !window->standalone_window;
}
// The active matching window, else any; null when none. |root| is the first window's state,
// alive for the whole run even after its window closed.
std::shared_ptr<State> FindWindow(const std::shared_ptr<State>& root, bool (*accepts)(const std::shared_ptr<State>&)) {
  if (!root->session) return accepts(root) ? root : nullptr;
  if (auto active = root->session->active_window.lock(); accepts(active)) return active;
  for (const auto& window : root->session->Windows()) if (accepts(window)) return window;
  return nullptr;
}
// The source for a new window: a live window, else |root| (Sol in the background has none).
std::shared_ptr<State> WindowSource(const std::shared_ptr<State>& root) {
  if (auto window = FindWindow(root, CanSourceWindows)) return window;
  return root;
}
std::vector<std::string> TakeLittleSolLaunchUrls(const red::AppSession& session, std::vector<std::string>& urls) {
  std::vector<std::string> little;
  std::erase_if(urls, [&](const std::string& url) {
    if (red::ResolveExternalLink(session, url) != red::kLinkLittleSol) return false;
    little.push_back(url);
    return true;
  });
  return little;
}
void BringForward(const std::shared_ptr<State>& state) {
  if (!state || !state->window) return;
  // Restore also unmaximizes a visible window: only a minimized one is restored.
  if (state->window->IsMinimized()) state->window->Restore();
  state->window->Show(); state->window->Activate();
}
// "Open Sol": the workspace window to the front, or a new one.
void OpenSol(const std::shared_ptr<State>& root) {
  if (auto window = FindWindow(root, TakesTabs)) { BringForward(window); return; }
  if (root->session && root->session->new_window) root->session->new_window(WindowSource(root), "");
}

namespace {
// Ctrl+Alt+N: the command bar of a new Little Sol (docs/little-sol.md).
bool OpenLittleSolLauncher(const std::shared_ptr<State>& root) {
  if (!root->session || !root->session->new_little_sol_launcher) return false;
  // Pressed again while its bar is still up: that bar comes back to the front.
  for (const auto& window : root->session->Windows())
    if (window->little_launcher) {
      if (window->command_bar) window->command_bar->Activate();
      return true;
    }
  if (root->session->new_little_sol_launcher(WindowSource(root))) return true;
  root->Record("little_sol_launcher_failed");
  return false;
}
// sol-tray.exe holds the tray icon and Ctrl+Alt+N while Sol is not running (src/tray/sol_tray.cpp).
bool StartTrayHelper(const std::shared_ptr<State>& root) {
  if (root->session && root->session->preferences && root->session->preferences->busy()) {
    // The helper must inherit the committed binding even if Settings closes during the save.
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
      if (const auto owner = weak.lock()) red::QuitIfLastWindow(owner);
    }, std::weak_ptr<State>(root)), 50);
    return false;
  }
  wchar_t path[MAX_PATH]{};
  const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (!length || length >= MAX_PATH) return false;
  const fs::path helper = fs::path(path).parent_path() / L"sol-tray.exe";
  std::error_code error;
  if (!fs::is_regular_file(helper, error)) return false;
  const auto prefs = root->session && root->session->preferences ? &root->session->preferences->Get() : nullptr;
  const auto command = CefCommandLine::GetGlobalCommandLine();
  auto line = red::StartWithWindowsCommand(helper, prefs ? prefs->search_engine : "google",
      prefs && prefs->search_suggestions, command->GetSwitchValue("profile-dir").ToWString(),
      prefs ? prefs->little_sol_binding : red::kDefaultLittleSolHotkey);
  if (line.empty()) return false;
  // Ctrl+Alt+N goes to the helper now; Sol's own icon leaves with this process.
  if (root->session && root->session->background) root->session->background->SetEnabled(false);
  STARTUPINFOW startup{sizeof(startup)};
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(helper.c_str(), line.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr,
                      helper.parent_path().c_str(), &startup, &process)) {
    if (root->session && root->session->background) root->session->background->SetEnabled(true);
    return false;
  }
  CloseHandle(process.hThread); CloseHandle(process.hProcess);
  root->Record("tray_helper_started");
  return true;
}
}  // namespace

// A start from the notification area (sol-tray.exe's command bar, or a link while it ran): the
// first window stays hidden and closes once the Little Sol it was started for is there.
void FinishBackgroundStart(const std::shared_ptr<State>& root, int attempts) {
  if (!root->window || !root->workspace || root->workspace->WindowClosing()) return;
  const auto little = [&] {
    for (const auto& window : root->session->Windows()) if (window->little_window && window->window) return true;
    return false;
  };
  const bool ready = root->workspace->Snapshot()->GetBool("ready");
  if (ready && little()) {
    root->background_start = State::BackgroundStart::None;
    red::CloseTrayHelper();  // Its bar stayed up until this Little Sol was there.
    root->window->Close(); return;
  }
  if (attempts <= 0) {
    // Nothing came: show Sol rather than leave it running unseen.
    root->background_start = State::BackgroundStart::None;
    red::CloseTrayHelper();
    root->window->Show(); root->window->Activate(); return;
  }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, int attempts) {
    if (const auto root = weak.lock()) FinishBackgroundStart(root, attempts - 1);
  }, std::weak_ptr<State>(root), attempts), 50);
}
// Sol in the notification area with Ctrl+Alt+N (docs/little-sol.md); follows Settings > Links.
void StartBackground(const std::shared_ptr<State>& root) {
  const auto session = root->session;
  if (!session || session->background) return;
  const std::weak_ptr<State> weak = root;
  session->hand_to_tray = [weak] { const auto root = weak.lock(); return root && StartTrayHelper(root); };
  session->background = std::make_shared<red::BackgroundHost>(red::BackgroundHost::Actions{
    [weak] { if (const auto root = weak.lock()) OpenLittleSolLauncher(root); },
    [weak] { if (const auto root = weak.lock()) OpenSol(root); },
    [weak] {
      const auto root = weak.lock(); if (!root || !root->session) return;
      root->session->quitting = true;
      bool open = false;
      for (const auto& window : root->session->Windows()) if (window->window) { open = true; window->window->Close(); }
      if (!open) { red::CloseTranslator(); CefQuitMessageLoop(); }
    }}, session->interface_locale,
    session->preferences ? session->preferences->Get().little_sol_binding : red::kDefaultLittleSolHotkey);
  session->apply_background = [weak] {
    const auto root = weak.lock(); if (!root || !root->session || !root->session->background) return;
    const auto& session = root->session;
    session->background->SetEnabled(!session->preferences || session->preferences->Get().little_sol_hotkey);
    // Start with Windows follows Ctrl+Alt+N: only sol-tray.exe starts (installed Sol only).
    if (session->preferences) {
      const auto& prefs = session->preferences->Get();
      const auto command = CefCommandLine::GetGlobalCommandLine();
      const std::wstring profile = command->HasSwitch("profile-dir") ? command->GetSwitchValue("profile-dir").ToWString() : std::wstring();
      red::ApplyStartWithWindows(prefs.little_sol_hotkey, prefs.search_engine, prefs.search_suggestions, profile,
                                prefs.little_sol_binding);
    }
    // Only while the icon is there: without it, nothing could quit Sol.
    session->keep_running = session->background->enabled() && session->background->icon_visible();
    if (!session->keep_running && !session->HasOpenWindows()) { red::CloseTranslator(); CefQuitMessageLoop(); }
  };
  session->apply_background();
}
}  // namespace red::main_detail
