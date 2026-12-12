// WebView2 DRM probe: a bare window with the system's WebView2 (Edge's engine), to check whether
// Spotify, Netflix and Disney+ play there and at what video size, before deciding whether it could
// replace Sol's castLabs ECS helper. Not part of Sol; see docs/codecs.md.
//
//   webview2_drm_probe.exe                      window; F1 Spotify, F2 Netflix, F3 Disney+, F4 report
//   webview2_drm_probe.exe --url <https://...>  window opening that page
//   webview2_drm_probe.exe --check --out <file> no window shown: writes the EME report as JSON, exits
//   --data-dir <folder>                         profile folder (default %LOCALAPPDATA%\SolWebView2DrmProbe)
//
// The profile is its own: nothing is read from or written to Sol's or Edge's profiles.

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl.h>

#include <cstdio>
#include <filesystem>
#include <string>

#include "WebView2.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t kHost[] = L"sol-webview2-probe.example";
constexpr wchar_t kReport[] = L"https://sol-webview2-probe.example/report.html";
constexpr UINT_PTR kTitleTimer = 1;
constexpr UINT_PTR kCheckTimer = 2;
constexpr int kCheckTimeoutPolls = 240;  // 60 s at 250 ms

struct Options {
  bool check = false;
  std::wstring out, data_dir, url;
};

struct App {
  Options options;
  HWND window = nullptr;
  ComPtr<ICoreWebView2Environment> environment;
  ComPtr<ICoreWebView2Controller> controller;
  ComPtr<ICoreWebView2> webview;
  int check_polls = 0;
  bool check_written = false;
  std::wstring last_title;
};
App app;

std::wstring ExeDir() {
  wchar_t path[MAX_PATH]{};
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  return std::filesystem::path(path).parent_path().wstring();
}

std::wstring DefaultDataDir() {
  PWSTR local = nullptr;
  std::wstring dir;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
    dir = (std::filesystem::path(local) / L"SolWebView2DrmProbe").wstring();
  CoTaskMemFree(local);
  return dir;
}

Options ParseOptions() {
  Options options;
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    const bool has_value = i + 1 < argc;
    if (arg == L"--check") options.check = true;
    else if (arg == L"--out" && has_value) options.out = argv[++i];
    else if (arg == L"--data-dir" && has_value) options.data_dir = argv[++i];
    else if (arg == L"--url" && has_value) options.url = argv[++i];
  }
  LocalFree(argv);
  if (options.data_dir.empty()) options.data_dir = DefaultDataDir();
  return options;
}

void WriteUtf8(const std::wstring& path, const std::wstring& text) {
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  std::string bytes(static_cast<size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), bytes.data(), size, nullptr, nullptr);
  FILE* file = nullptr;
  if (_wfopen_s(&file, path.c_str(), L"wb") == 0 && file) {
    fwrite(bytes.data(), 1, bytes.size(), file);
    fclose(file);
  }
}

// ExecuteScript answers with JSON; the title script returns a plain string, so drop its quotes and
// the escapes JSON adds to one.
std::wstring JsonString(const std::wstring& json) {
  if (json.size() < 2 || json.front() != L'"' || json.back() != L'"') return {};
  std::wstring text;
  for (size_t i = 1; i + 1 < json.size(); ++i) {
    if (json[i] == L'\\' && i + 2 < json.size()) {
      const wchar_t next = json[++i];
      text += next == L'n' ? L' ' : next;
    } else {
      text += json[i];
    }
  }
  return text;
}

void Navigate(const std::wstring& url) {
  if (app.webview) app.webview->Navigate(url.c_str());
}

void Finish(const std::wstring& json) {
  if (app.check_written) return;
  app.check_written = true;
  if (!app.options.out.empty()) WriteUtf8(app.options.out, json);
  PostMessageW(app.window, WM_CLOSE, 0, 0);
}

// The window title: the page's host and the largest video's decoded size, as the service plays it.
constexpr wchar_t kTitleScript[] = LR"JS((() => {
  const videos = [...document.querySelectorAll('video')];
  const best = videos.sort((a, b) => b.videoWidth * b.videoHeight - a.videoWidth * a.videoHeight)[0];
  const host = location.host || location.href;
  if (!best) return host + ' - no video';
  const state = best.paused ? 'paused' : 'playing';
  const quality = best.getVideoPlaybackQuality ? best.getVideoPlaybackQuality() : null;
  const dropped = quality ? ', dropped ' + quality.droppedVideoFrames + '/' + quality.totalVideoFrames : '';
  return host + ' - video ' + best.videoWidth + 'x' + best.videoHeight + ' ' + state + dropped +
         (best.mediaKeys ? ', encrypted' : '');
})())JS";

void UpdateTitle() {
  if (!app.webview) return;
  app.webview->ExecuteScript(kTitleScript, Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
      [](HRESULT result, LPCWSTR json) -> HRESULT {
        if (FAILED(result) || !json) return S_OK;
        const std::wstring title = L"WebView2 DRM probe - " + JsonString(json);
        if (title != app.last_title) {
          app.last_title = title;
          SetWindowTextW(app.window, title.c_str());
        }
        return S_OK;
      }).Get());
}

void PollCheck() {
  if (!app.webview) return;
  if (++app.check_polls > kCheckTimeoutPolls) {
    Finish(LR"({"error":"timeout waiting for the report"})");
    return;
  }
  app.webview->ExecuteScript(L"window.__drmDone ? window.__drm : null",
      Callback<ICoreWebView2ExecuteScriptCompletedHandler>([](HRESULT result, LPCWSTR json) -> HRESULT {
        if (SUCCEEDED(result) && json && std::wstring(json) != L"null") Finish(json);
        return S_OK;
      }).Get());
}

void Resize() {
  if (!app.controller) return;
  RECT bounds{};
  GetClientRect(app.window, &bounds);
  app.controller->put_Bounds(bounds);
}

HRESULT OnController(HRESULT result, ICoreWebView2Controller* controller) {
  if (FAILED(result) || !controller) {
    if (app.options.check) Finish(L"{\"error\":\"controller creation failed\"}");
    else MessageBoxW(app.window, L"Could not create the WebView2 control.", L"WebView2 DRM probe", MB_ICONERROR);
    return S_OK;
  }
  app.controller = controller;
  app.controller->get_CoreWebView2(&app.webview);
  Resize();
  app.controller->put_IsVisible(TRUE);

  ComPtr<ICoreWebView2Settings> settings;
  if (SUCCEEDED(app.webview->get_Settings(&settings))) {
    settings->put_AreDevToolsEnabled(TRUE);
    settings->put_IsStatusBarEnabled(TRUE);
  }
  // The report needs a secure context for EME, so it is served from a mapped https host.
  ComPtr<ICoreWebView2_3> webview3;
  if (SUCCEEDED(app.webview.As(&webview3))) {
    const auto folder = (std::filesystem::path(ExeDir()) / L"probe").wstring();
    webview3->SetVirtualHostNameToFolderMapping(kHost, folder.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
  }
  // Popups (sign-in windows) stay in this window, so nothing opens outside the probe.
  app.webview->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
      [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
        args->put_NewWindow(app.webview.Get());
        args->put_Handled(TRUE);
        return S_OK;
      }).Get(), nullptr);
  app.controller->add_AcceleratorKeyPressed(Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
      [](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
        COREWEBVIEW2_KEY_EVENT_KIND kind{};
        UINT key = 0;
        args->get_KeyEventKind(&kind);
        args->get_VirtualKey(&key);
        if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN) return S_OK;
        const wchar_t* target = nullptr;
        switch (key) {
          case VK_F1: target = L"https://open.spotify.com/"; break;
          case VK_F2: target = L"https://www.netflix.com/"; break;
          case VK_F3: target = L"https://www.disneyplus.com/"; break;
          case VK_F4: target = kReport; break;
          case VK_F5: app.webview->Reload(); args->put_Handled(TRUE); return S_OK;
          default: return S_OK;
        }
        Navigate(target);
        args->put_Handled(TRUE);
        return S_OK;
      }).Get(), nullptr);

  Navigate(app.options.check || app.options.url.empty() ? kReport : app.options.url);
  if (app.options.check) SetTimer(app.window, kCheckTimer, 250, nullptr);
  else SetTimer(app.window, kTitleTimer, 1000, nullptr);
  return S_OK;
}

HRESULT OnEnvironment(HRESULT result, ICoreWebView2Environment* environment) {
  if (FAILED(result) || !environment) {
    wchar_t text[160];
    swprintf_s(text, L"WebView2 is not available (0x%08lX).", static_cast<unsigned long>(result));
    if (app.options.check) Finish(L"{\"error\":\"" + std::wstring(text) + L"\"}");
    else MessageBoxW(app.window, text, L"WebView2 DRM probe", MB_ICONERROR);
    return S_OK;
  }
  app.environment = environment;
  return environment->CreateCoreWebView2Controller(app.window,
      Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(OnController).Get());
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_SIZE: Resize(); return 0;
    case WM_TIMER:
      if (wparam == kTitleTimer) UpdateTitle();
      if (wparam == kCheckTimer) PollCheck();
      return 0;
    case WM_CLOSE:
      if (app.controller) app.controller->Close();
      app.controller.Reset();
      app.webview.Reset();
      DestroyWindow(window);
      return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
  app.options = ParseOptions();
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  WNDCLASSW window_class{};
  window_class.lpfnWndProc = WindowProc;
  window_class.hInstance = instance;
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  window_class.lpszClassName = L"SolWebView2DrmProbe";
  RegisterClassW(&window_class);
  app.window = CreateWindowExW(0, window_class.lpszClassName, L"WebView2 DRM probe", WS_OVERLAPPEDWINDOW,
                               CW_USEDEFAULT, CW_USEDEFAULT, 1280, 800, nullptr, nullptr, instance, nullptr);
  if (!app.window) return 1;
  // --check never shows its window, so it takes no focus from whoever is at the computer.
  if (!app.options.check) {
    ShowWindow(app.window, show);
    UpdateWindow(app.window);
  }

  const HRESULT started = CreateCoreWebView2EnvironmentWithOptions(nullptr, app.options.data_dir.c_str(), nullptr,
      Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(OnEnvironment).Get());
  if (FAILED(started)) OnEnvironment(started, nullptr);

  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  CoUninitialize();
  return 0;
}
