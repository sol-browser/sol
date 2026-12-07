// --probe-menu=motion: the menu's opening and closing as they reach the screen.
// A worker grabs the screen area under the Sol menu once per composed frame
// (DwmFlush), keeps the frames in memory and writes them as BMP files with
// their times, so the motion can be judged frame by frame
// (scripts/menu_motion_experiment.py). Probe only; nothing is sent anywhere.
#include "app/state.h"
#include "windows/command_bar.h"
#include "windows/main_menu.h"
#include "windows/menu_popup.h"
#include "workspace/controller.h"
#include <windows.h>
#include <dwmapi.h>
#include <atomic>
#include <fstream>
#include <memory>
#include <thread>
#include <vector>
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"

namespace red {
namespace {
bool CommandMotion() {
  return CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-menu") == "command-motion";
}
struct Frame { double ms; std::vector<uint32_t> pixels; };
struct Capture {
  RECT area{};
  double started = 0;
  std::vector<Frame> frames;
  std::atomic<bool> done{false};
};

double Now() {
  LARGE_INTEGER counter, frequency; QueryPerformanceCounter(&counter); QueryPerformanceFrequency(&frequency);
  return counter.QuadPart * 1000.0 / frequency.QuadPart;
}

void WriteBmp(const std::filesystem::path& path, int width, int height, const std::vector<uint32_t>& pixels) {
  BITMAPFILEHEADER file{}; BITMAPINFOHEADER info{};
  info.biSize = sizeof(info); info.biWidth = width; info.biHeight = -height; info.biPlanes = 1; info.biBitCount = 32;
  info.biCompression = BI_RGB;
  const DWORD bytes = static_cast<DWORD>(pixels.size() * 4);
  file.bfType = 0x4D42; file.bfOffBits = sizeof(file) + sizeof(info); file.bfSize = file.bfOffBits + bytes;
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(&file), sizeof(file));
  out.write(reinterpret_cast<const char*>(&info), sizeof(info));
  out.write(reinterpret_cast<const char*>(pixels.data()), bytes);
}

// Grabs |capture->area| once per composed frame for |ms| milliseconds.
void Grab(std::shared_ptr<Capture> capture, double ms) {
  const int width = capture->area.right - capture->area.left, height = capture->area.bottom - capture->area.top;
  HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
  BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(info.bmiHeader); info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height; info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
  void* bits = nullptr;
  HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  HGDIOBJ previous = SelectObject(memory, bitmap);
  while (Now() - capture->started < ms) {
    DwmFlush();
    BitBlt(memory, 0, 0, width, height, screen, capture->area.left, capture->area.top, SRCCOPY | CAPTUREBLT);
    GdiFlush();
    const auto* begin = static_cast<const uint32_t*>(bits);
    capture->frames.push_back({Now() - capture->started, std::vector<uint32_t>(begin, begin + width * height)});
  }
  SelectObject(memory, previous); DeleteObject(bitmap); DeleteDC(memory); ReleaseDC(nullptr, screen);
  capture->done = true;
}

void Save(const std::shared_ptr<State>& state, const std::shared_ptr<Capture>& capture, const std::string& name) {
  const bool command = CommandMotion();
  const auto directory = state->evidence_directory / ((command ? "command-motion-" : "menu-motion-") + name);
  std::filesystem::create_directories(directory);
  const int width = capture->area.right - capture->area.left, height = capture->area.bottom - capture->area.top;
  std::ofstream times(directory / "frames.txt");
  for (size_t i = 0; i < capture->frames.size(); ++i) {
    const auto& frame = capture->frames[i];
    WriteBmp(directory / ("frame-" + std::to_string(1000 + i).substr(1) + ".bmp"), width, height, frame.pixels);
    times << i << ' ' << frame.ms << '\n';
  }
  auto details = CefDictionaryValue::Create();
  details->SetString("name", name); details->SetInt("frames", static_cast<int>(capture->frames.size()));
  details->SetInt("x", capture->area.left); details->SetInt("y", capture->area.top);
  details->SetInt("width", width); details->SetInt("height", height);
  state->Record(command ? "command_motion_frames" : "menu_motion_frames", details);
}

void SaveWhenReady(std::weak_ptr<State> weak, std::shared_ptr<Capture> capture, std::string name) {
  const auto state = weak.lock();
  if (!state) return;
  if (capture->done) Save(state, capture, name);
  else CefPostDelayedTask(TID_UI, base::BindOnce(&SaveWhenReady, weak, capture, name), 20);
}

// Starts grabbing, then runs |action| on the UI thread; saves the frames when the grab ends.
void Film(const std::shared_ptr<State>& state, const std::string& name, double ms, void (*action)(const std::shared_ptr<State>&)) {
  const HWND root = state->window->GetWindowHandle();
  RECT client{}; GetClientRect(root, &client);
  POINT origin{0, 0}; ClientToScreen(root, &origin);
  const float scale = GetDpiForWindow(root) / 96.f;
  auto capture = std::make_shared<Capture>();
  // The Sol menu opens under the logo: 460 x 720 DIP from the window's top left covers it and its shadow.
  capture->area = {origin.x, origin.y, origin.x + static_cast<LONG>(460 * scale), origin.y + static_cast<LONG>(720 * scale)};
  if (CommandMotion()) {
    const auto width = (std::min)(client.right, static_cast<LONG>(780 * scale));
    const LONG left = origin.x + (client.right - width) / 2;
    capture->area = {left, origin.y, left + width, origin.y + client.bottom};
  }
  capture->started = Now();
  std::thread(Grab, capture, ms).detach();
  const std::weak_ptr<State> weak = state;
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, decltype(action) action) {
    if (const auto s = weak.lock()) action(s);
  }, weak, action), 35);
  CefPostDelayedTask(TID_UI, base::BindOnce(&SaveWhenReady, weak, capture, name), 50);
}
}  // namespace

void RunMenuMotionProbe(const std::shared_ptr<State>& state) {
  state->window->Activate();
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
    if (const auto s = weak.lock()) Film(s, "open", 450, [](const std::shared_ptr<State>& s) {
      if (CommandMotion()) s->workspace->FocusAddress(); else ShowMainMenu(s, kMainMenuAnchor);
    });
  }, std::weak_ptr<State>(state)), 600);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
    if (const auto s = weak.lock()) Film(s, "close", 300, [](const std::shared_ptr<State>& s) {
      if (CommandMotion()) s->command_bar->ProbeCancel(); else s->menu_popup->Close(true);
    });
  }, std::weak_ptr<State>(state)), 2200);
  // A second opening: the windows are warm (created and painted before).
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
    if (const auto s = weak.lock()) Film(s, "warm", 450, [](const std::shared_ptr<State>& s) {
      if (CommandMotion()) s->workspace->OpenNewTab(); else ShowMainMenu(s, kMainMenuAnchor);
    });
  }, std::weak_ptr<State>(state)), 3400);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
    const auto s = weak.lock(); if (!s) return;
    if (CommandMotion()) s->command_bar->ProbeCancel();
    s->menu_popup->Close(false);
    auto data = CefDictionaryValue::Create(); data->SetBool("closed", true);
    s->Record("menu_probe_result", data); s->menu_done = true;
  }, std::weak_ptr<State>(state)), 6500);
}
}  // namespace red
