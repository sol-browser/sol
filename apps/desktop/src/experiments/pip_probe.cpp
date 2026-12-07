#include "experiments/pip_probe.h"
#include <windows.h>
#include <timeapi.h>
#include <algorithm>
#include <cmath>
#include <string_view>
#include <atomic>
#include <fstream>
#include <thread>
#include <vector>
#include "windows/embedded_content.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "workspace/controller.h"
#include "app/preferences.h"
#include "site/site_settings.h"
#include "app/session.h"
#include "navigation/shortcuts.h"
#include "windows/auto_pip.h"
#pragma comment(lib, "winmm.lib")
namespace red {
namespace {
constexpr char kRequest[] =
    "(()=>{const v=document.querySelector('video');const label='%s';"
    "if(!v){console.info('RED_PIP:'+JSON.stringify({label,error:'no video'}));return;}"
    "v.requestPictureInPicture().then(()=>console.info('RED_PIP:'+JSON.stringify({label,entered:true,hidden:document.hidden})))"
    ".catch(e=>console.info('RED_PIP:'+JSON.stringify({label,error:String(e&&e.message||e),hidden:document.hidden,"
    "activation:navigator.userActivation.isActive})));})()";
constexpr char kExit[] = "document.pictureInPictureElement&&document.exitPictureInPicture()";

void Evaluate(CefRefPtr<CefBrowser> page, const std::string& script, bool gesture) {
  auto evaluate = CefDictionaryValue::Create();
  evaluate->SetString("expression", script); evaluate->SetBool("userGesture", gesture);
  page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", evaluate);
}
void Mouse(CefRefPtr<CefBrowser> page, const char* type, double x, double y) {
  auto params = CefDictionaryValue::Create(); params->SetString("type", type); params->SetDouble("x", x); params->SetDouble("y", y);
  if (std::string(type) != "mouseMoved") { params->SetString("button", "left"); params->SetInt("clickCount", 1); }
  page->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", params);
}
std::string Script(const char* label) {
  std::string s(kRequest); s.replace(s.find("%s"), 2, label); return s;
}
HWND VideoPipWindow(HWND root) {
  struct Search { HWND root; HWND pip = nullptr; } search{root};
  EnumWindows([](HWND window, LPARAM param) -> BOOL {
    auto& search = *reinterpret_cast<Search*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId() || window == search.root || !IsWindowVisible(window) ||
        !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST)) return TRUE;
    wchar_t type[64]{};
    GetClassNameW(window, type, 64);
    if (!std::wstring_view(type).starts_with(L"Chrome_WidgetWin_")) return TRUE;
    search.pip = window;
    return FALSE;
  }, reinterpret_cast<LPARAM>(&search));
  return search.pip;
}

enum class PipButton { Close, BackToTab };
void ClickPipButton(const std::shared_ptr<State>& state, PipButton button) {
  const HWND root = state->window->GetWindowHandle();
  const HWND pip = VideoPipWindow(root);
  if (!pip) return;
  MONITORINFO monitor{sizeof(monitor)};
  if (!GetMonitorInfoW(MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST), &monitor) ||
      !SetWindowPos(pip, nullptr, monitor.rcWork.left + 80, monitor.rcWork.top + 80, 0, 0,
                    SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOZORDER)) return;
  // The pinned overlay uses 24 DIP buttons, 5 DIP from the top and
  // 4 (Close) or 28 (Back to tab) DIP from the right.
  RECT bounds{};
  GetClientRect(pip, &bounds);
  const auto dpi = GetDpiForWindow(pip);
  POINT point{bounds.right - MulDiv(button == PipButton::Close ? 16 : 40, dpi, 96), MulDiv(17, dpi, 96)};
  POINT previous{};
  if (!ClientToScreen(pip, &point) || !GetCursorPos(&previous) || !SetCursorPos(point.x, point.y)) return;

  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, PipButton button, HWND pip, POINT point, POINT previous) {
    auto state = weak.lock();
    if (!state || !state->pip_page) return;
    POINT cursor{}, restore = previous;
    bool hits_pip = GetAncestor(WindowFromPoint(point), GA_ROOT) == pip && GetCursorPos(&cursor);
    if (hits_pip && (cursor.x != point.x || cursor.y != point.y)) {
      restore = cursor;
      hits_pip = SetCursorPos(point.x, point.y);
    }
    INPUT click[2]{};
    click[0].type = click[1].type = INPUT_MOUSE;
    click[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    click[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    auto data = CefDictionaryValue::Create();
    data->SetBool("other_tab_active", state->content && state->content->GetMainFrame()->GetURL().ToString().ends_with("/other"));
    data->SetBool("clicked", hits_pip && SendInput(2, click, sizeof(INPUT)) == 2);
    state->Record(button == PipButton::Close ? "pip_close_clicked" : "pip_return_clicked", data);
    if (hits_pip) CefPostDelayedTask(TID_UI, base::BindOnce([](POINT point, POINT previous) {
      POINT current{};
      if (GetCursorPos(&current) && current.x == point.x && current.y == point.y) SetCursorPos(previous.x, previous.y);
    }, point, restore), 150);
  }, std::weak_ptr<State>(state), button, pip, point, previous), 300);
}

void RecordPipReturn(const std::shared_ptr<State>& state) {
  auto data = CefDictionaryValue::Create();
  data->SetBool("opener_active", state->content && state->content->IsSame(state->pip_page));
  data->SetBool("opener_visible", IsWindowVisible(state->pip_page->GetHost()->GetWindowHandle()));
  data->SetBool("pip_closed", !VideoPipWindow(state->window->GetWindowHandle()));
  data->SetBool("browser_foreground", GetForegroundWindow() == state->window->GetWindowHandle());
  data->SetBool("split", state->workspace->Snapshot()->HasKey("splitView"));
  state->Record("pip_return_result", data);
}

void FocusOtherSplitPane(const std::shared_ptr<State>& state) {
  if (!state->content || !state->content->IsSame(state->pip_page)) return;
  const auto snapshot = state->workspace->Snapshot();
  const auto nodes = snapshot->GetList("nodes");
  std::string other;
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) {
    const auto node = nodes->GetDictionary(i);
    if (node->GetString("url").ToString().ends_with("/other")) { other = node->GetString("id").ToString(); break; }
  }
  if (other.empty()) return;
  auto split = CefDictionaryValue::Create();
  split->SetString("method", "split.create");
  split->SetString("id", state->workspace->ActiveNode());
  split->SetString("otherId", other);
  split->SetBool("vertical", false);
  split->SetDouble("expectedRevision", snapshot->GetDouble("treeRevision"));
  state->workspace->Handle(split, [weak = std::weak_ptr<State>(state), other](int code, const std::string&, CefRefPtr<CefDictionaryValue>) {
    const auto state = weak.lock();
    if (code || !state) return;
    auto focus = CefDictionaryValue::Create();
    focus->SetString("method", "split.focus");
    focus->SetString("id", other);
    state->workspace->Handle(focus, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
  });
}
// Visible top-level windows of this process except the root (titles).
void RecordWindows(const std::shared_ptr<State>& state, const char* phase) {
  struct Search { DWORD pid; HWND root; CefRefPtr<CefListValue> list; } search{GetCurrentProcessId(),
      state->window ? state->window->GetWindowHandle() : nullptr, CefListValue::Create()};
  EnumWindows([](HWND window, LPARAM param) -> BOOL {
    auto* s = reinterpret_cast<Search*>(param); DWORD pid = 0; GetWindowThreadProcessId(window, &pid);
    if (pid != s->pid || window == s->root || !IsWindowVisible(window)) return TRUE;
    wchar_t title[200] = {}; GetWindowTextW(window, title, 200);
    RECT box; GetWindowRect(window, &box);
    auto row = CefDictionaryValue::Create(); row->SetString("title", CefString(title));
    row->SetInt("w", box.right - box.left); row->SetInt("h", box.bottom - box.top);
    s->list->SetDictionary(s->list->GetSize(), row);
    return TRUE;
  }, reinterpret_cast<LPARAM>(&search));
  auto data = CefDictionaryValue::Create(); data->SetString("phase", phase); data->SetList("windows", search.list);
  data->SetBool("video_pip", VideoPipWindow(search.root) != nullptr);
  state->Record("pip_windows", data);
}
using Step = void (*)(const std::shared_ptr<State>&);
void Later(const std::shared_ptr<State>& state, int delay, Step step) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, Step step) {
    if (auto state = weak.lock()) step(state);
  }, std::weak_ptr<State>(state), step), delay);
}
}  // namespace

// Automatic PiP (--probe-pip on /autopip): an audible video starts with a
// gesture (the tab is muted), another tab opens (the video must pop out), then
// the first tab returns (Red's PiP must close).
void AutoPip(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  state->pip_page = page; page->GetHost()->SetAudioMuted(true);
  Later(state, 1500, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, "start()", true); });
  // Off by default: leaving the tab must not pop the video out.
  Later(state, 3500, [](const std::shared_ptr<State>& s) {
    auto data = CefDictionaryValue::Create(); data->SetBool("audible", s->audible_frames.contains(s->pip_page->GetIdentifier()));
    s->Record("auto_pip_audible", data);
    const auto url = s->pip_page->GetMainFrame()->GetURL().ToString();
    s->workspace->OpenLink(url.substr(0, url.rfind('/')) + "/other", true);
  });
  Later(state, 5300, [](const std::shared_ptr<State>& s) { RecordWindows(s, "away_default"); s->workspace->CycleTab(true); });
  // The site's own switch turns it on (as the site controls do).
  Later(state, 6500, [](const std::shared_ptr<State>& s) {
    auto next = s->session->preferences->Get(); next.auto_pip_sites[SiteOrigin(s->pip_page)] = true;
    s->session->preferences->Save(next, [](const std::string&) {});
  });
  Later(state, 7000, [](const std::shared_ptr<State>& s) { s->workspace->CycleTab(false); });
  Later(state, 8800, [](const std::shared_ptr<State>& s) { RecordWindows(s, "away"); s->workspace->CycleTab(true); });
  // Built-in Alt+P on the visible page: pops the video out, then back in.
  Later(state, 10800, [](const std::shared_ptr<State>& s) { RecordWindows(s, "back"); ExecuteShortcut(s, Shortcut::PictureInPicture); });
  Later(state, 12300, [](const std::shared_ptr<State>& s) { RecordWindows(s, "shortcut_on"); ExecuteShortcut(s, Shortcut::PictureInPicture); });
  // The button over the video (isolated world): hover the 640x360 video at
  // the page origin, then click where the button appears (right edge, middle).
  Later(state, 13800, [](const std::shared_ptr<State>& s) { RecordWindows(s, "shortcut_off"); Mouse(s->pip_page, "mouseMoved", 320, 180); });
  Later(state, 14400, [](const std::shared_ptr<State>& s) { Mouse(s->pip_page, "mousePressed", 612, 180); Mouse(s->pip_page, "mouseReleased", 612, 180); });
  Later(state, 15900, [](const std::shared_ptr<State>& s) { RecordWindows(s, "button_on"); Evaluate(s->pip_page, kExit, false); });
  Later(state, 16400, [](const std::shared_ptr<State>& s) { s->pip_done = true; s->pip_page = nullptr; });
}
// Sidebar player (--probe-pip on /media): sound with Media Session metadata
// plays, another tab opens; the snapshot must describe it; pause, seek and
// dismiss go through the same media.control command the sidebar sends.
void MediaStep(const std::shared_ptr<State>& s, const char* step) {
  const auto snapshot = s->workspace->Snapshot(); const auto list = snapshot ? snapshot->GetList("media") : nullptr;
  const auto media = list && list->GetSize() ? list->GetDictionary(0) : nullptr;
  auto data = media ? media->Copy(false) : CefDictionaryValue::Create();
  data->SetInt("players", list ? static_cast<int>(list->GetSize()) : 0);
  data->SetString("step", step); data->SetBool("present", media != nullptr); s->Record("media_probe_step", data);
}
void MediaControl(const std::shared_ptr<State>& s, const char* action, double value = -1) {
  const auto snapshot = s->workspace->Snapshot(); const auto list = snapshot ? snapshot->GetList("media") : nullptr;
  const auto media = list && list->GetSize() ? list->GetDictionary(0) : nullptr;
  if (!media) return;
  auto request = CefDictionaryValue::Create(); request->SetString("method", "media.control");
  request->SetString("id", media->GetString("id")); request->SetString("action", action);
  if (value >= 0) request->SetDouble("value", value);
  s->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
}
// Muted stream (--probe-pip on /autopip-muted, Twitch-like fixture): with the
// site's switch on, a small muted preview and a YouTube-style preview with
// sound must not pop out when the tab is left (nor become the sidebar player); the muted main player (MSE in a worker, MediaSourceHandle, nested
// containers) must, and its PiP must close on return.
constexpr char kMutedCheck[] =
    "(()=>{const v=document.querySelector('.video-ref video');console.info('RED_PIPCHECK:'+JSON.stringify({%s:{"
    "paused:v.paused,ready:v.readyState,width:v.videoWidth,muted:v.muted,handle:v.srcObject instanceof MediaSourceHandle,"
    "box:Math.round(v.getBoundingClientRect().width),viewport:innerWidth,hidden:document.hidden}}));})()";
std::string MutedCheck(const char* label) { std::string s(kMutedCheck); s.replace(s.find("%s"), 2, label); return s; }
void MutedAutoPip(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  state->pip_page = page; page->GetHost()->SetAudioMuted(true);
  auto next = state->session->preferences->Get(); next.auto_pip_sites[SiteOrigin(page)] = true;
  state->session->preferences->Save(next, [](const std::string&) {});
  Later(state, 1500, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, "startPreview()", true); });
  Later(state, 3500, [](const std::shared_ptr<State>& s) {
    auto data = CefDictionaryValue::Create(); data->SetBool("audible", s->audible_frames.contains(s->pip_page->GetIdentifier()));
    s->Record("auto_pip_audible", data);
    const auto url = s->pip_page->GetMainFrame()->GetURL().ToString();
    s->workspace->OpenLink(url.substr(0, url.rfind('/')) + "/other", true);
  });
  // The audible YouTube-style preview must not become the sidebar player.
  Later(state, 5300, [](const std::shared_ptr<State>& s) {
    RecordWindows(s, "away_preview"); MediaStep(s, "away_preview"); s->workspace->CycleTab(true);
  });
  Later(state, 5800, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, "startMain()", true); });
  Later(state, 9800, [](const std::shared_ptr<State>& s) {
    Evaluate(s->pip_page, MutedCheck("main"), false);
    auto data = CefDictionaryValue::Create(); data->SetBool("audible", s->audible_frames.contains(s->pip_page->GetIdentifier()));
    s->Record("auto_pip_audible", data);
    s->workspace->CycleTab(false);
  });
  Later(state, 11600, [](const std::shared_ptr<State>& s) {
    RecordWindows(s, "away_main"); Evaluate(s->pip_page, MutedCheck("away"), false); s->workspace->CycleTab(true);
  });
  Later(state, 13400, [](const std::shared_ptr<State>& s) { RecordWindows(s, "back_main"); });
  Later(state, 13900, [](const std::shared_ptr<State>& s) { s->pip_done = true; s->pip_page = nullptr; });
}
void Media(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  state->pip_page = page;  // Not muted: the fixture's tone is inaudible (19 kHz).
  Later(state, 1500, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, "start()", true); });
  // A second playing tab (/media?b starts itself on load), then another tab:
  // two players, the newest first.
  Later(state, 2500, [](const std::shared_ptr<State>& s) {
    const auto url = s->pip_page->GetMainFrame()->GetURL().ToString();
    s->workspace->OpenLink(url.substr(0, url.rfind('/')) + "/media?b", true);
  });
  Later(state, 5500, [](const std::shared_ptr<State>& s) {
    const auto url = s->pip_page->GetMainFrame()->GetURL().ToString();
    s->workspace->OpenLink(url.substr(0, url.rfind('/')) + "/other", true);
  });
  // Previous/next come from the page's Media Session (engine patch 09); "next" runs
  // the page's own nexttrack handler, which retitles the track.
  Later(state, 8000, [](const std::shared_ptr<State>& s) { MediaStep(s, "away"); MediaControl(s, "next"); });
  Later(state, 9300, [](const std::shared_ptr<State>& s) { MediaStep(s, "nexted"); MediaControl(s, "toggle"); });
  Later(state, 10000, [](const std::shared_ptr<State>& s) { MediaStep(s, "paused"); MediaControl(s, "seek", 3); });
  Later(state, 12000, [](const std::shared_ptr<State>& s) { MediaStep(s, "seeked"); MediaControl(s, "dismiss"); });
  // One dismiss closes a player that is still playing (it stays audible for a
  // moment, which must not bring it back).
  Later(state, 13500, [](const std::shared_ptr<State>& s) { MediaStep(s, "dismissed"); MediaControl(s, "dismiss"); });
  Later(state, 15500, [](const std::shared_ptr<State>& s) { MediaStep(s, "dismissed_playing"); });
  Later(state, 16000, [](const std::shared_ptr<State>& s) { s->pip_done = true; s->pip_page = nullptr; });
}
// Sidebar resize lag (--probe-pip on /resize-lag; shares this probe's page
// harness): a heavy local page while the docked sidebar width is dragged
// natively (LagTick, paced like the Shell's divider), then left at rest, then
// released. Records the UI-thread time of each live step, whether
// the page has its exact bounds after resting and after release, and the
// page's own counts (resize events, frame gaps, long animation frames).
// Screen row sampler: a thread copies one composed screen row through the page
// (DWM output, as the user sees it) every ~3 ms during the drag, so the page
// content's real edges can be compared with where the page should be.
struct RowSampler {
  std::thread thread; std::atomic<bool> stop{false};
  int x = 0, y = 0, width = 0;
  std::vector<long long> times; std::vector<uint32_t> pixels;
  void Start() {
    thread = std::thread([this] {
      timeBeginPeriod(1);
      HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
      BITMAPINFO info{}; info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -1, 1, 32, BI_RGB};
      void* bits = nullptr;
      HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
      const auto old = SelectObject(memory, bitmap);
      while (!stop && times.size() < 4000) {
        BitBlt(memory, 0, 0, width, 1, screen, x, y, SRCCOPY); GdiFlush();
        LARGE_INTEGER now; QueryPerformanceCounter(&now); times.push_back(now.QuadPart);
        const auto* row = static_cast<const uint32_t*>(bits); pixels.insert(pixels.end(), row, row + width);
        Sleep(2);
      }
      SelectObject(memory, old); DeleteObject(bitmap); DeleteDC(memory); ReleaseDC(nullptr, screen);
      timeEndPeriod(1);
    });
  }
};
struct LagStepMark { long long t; int target_x, target_width, window_x, window_width; };
struct ResizeLagRun {
  int start_width = 256, step = 0, last_width = 0; bool in_flight = false; long long begin = 0;
  std::vector<double> step_ms; std::vector<LagStepMark> marks;
  std::unique_ptr<RowSampler> sampler; int client_x = 0;
};
ResizeLagRun& LagRun() { static ResizeLagRun run; return run; }
void LagMark(const std::shared_ptr<State>& s) {
  auto& run = LagRun();
  if (!s->content || !s->embedded) return;
  const auto target = s->embedded->ExpectedPageBounds(s->content->GetIdentifier());
  RECT actual{}; GetWindowRect(s->content->GetHost()->GetWindowHandle(), &actual);
  LARGE_INTEGER now; QueryPerformanceCounter(&now);
  run.marks.push_back({now.QuadPart, target.x, target.width, static_cast<int>(actual.left) - run.client_x,
                       static_cast<int>(actual.right - actual.left)});
}
void LagStartSampler(const std::shared_ptr<State>& s) {
  auto& run = LagRun();
  if (!s->content || !s->embedded || !s->window) return;
  POINT origin{0, 0}; ClientToScreen(s->window->GetWindowHandle(), &origin);
  RECT client{}; GetClientRect(s->window->GetWindowHandle(), &client);
  const auto target = s->embedded->ExpectedPageBounds(s->content->GetIdentifier());
  run.client_x = origin.x;
  run.sampler = std::make_unique<RowSampler>();
  run.sampler->x = origin.x; run.sampler->y = origin.y + target.y + target.height / 2; run.sampler->width = client.right;
  LagMark(s);
  run.sampler->Start();
}
void LagStopSampler(const std::shared_ptr<State>& s) {
  auto& run = LagRun();
  if (!run.sampler) return;
  run.sampler->stop = true; run.sampler->thread.join();
  const auto& sampler = *run.sampler;
  LARGE_INTEGER frequency; QueryPerformanceFrequency(&frequency);
  std::ofstream rows(s->evidence_directory / "resize_rows.bin", std::ios::binary);
  rows.write(reinterpret_cast<const char*>(sampler.pixels.data()), static_cast<std::streamsize>(sampler.pixels.size() * 4));
  std::ofstream meta(s->evidence_directory / "resize_rows.json");
  meta << "{\"width\":" << sampler.width << ",\"frequency\":" << frequency.QuadPart << ",\"times\":[";
  for (size_t i = 0; i < sampler.times.size(); ++i) meta << (i ? "," : "") << sampler.times[i];
  meta << "],\"marks\":[";
  for (size_t i = 0; i < run.marks.size(); ++i) {
    const auto& m = run.marks[i];
    meta << (i ? "," : "") << "[" << m.t << "," << m.target_x << "," << m.target_width << "," << m.window_x << "," << m.window_width << "]";
  }
  meta << "]}";
  run.sampler.reset();
}
// The pointer follows a sine over kLagDragMs (256 -> 400 -> 240 DIP). Like the
// Shell's SidebarResizer, one live request is in flight; the next one takes the
// pointer's current width as soon as the previous reply (AfterPageFrame, as in
// the workspace.setSidebarWidth route) arrives.
constexpr int kLagDragMs = 1440;
void LagTick(const std::shared_ptr<State>& s) {
  auto& run = LagRun();
  LARGE_INTEGER frequency, now; QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&now);
  const double elapsed = static_cast<double>(now.QuadPart - run.begin) * 1000.0 / frequency.QuadPart;
  if (elapsed >= kLagDragMs) return;
  const int width = static_cast<int>(std::lround(240 + 160 * std::sin(elapsed * 3.14159265 / kLagDragMs)));
  if (!run.in_flight && width != run.last_width) {
    run.in_flight = true; run.last_width = width; ++run.step;
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    s->workspace->SetSidebarWidth(width, false, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
    QueryPerformanceCounter(&t1);
    run.step_ms.push_back(static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / frequency.QuadPart);
    LagMark(s);
    s->embedded->AfterPageFrame([] { LagRun().in_flight = false; });
  }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
    if (const auto state = weak.lock()) LagTick(state);
  }, std::weak_ptr<State>(s)), 4);
}
void LagRecord(const std::shared_ptr<State>& s, const char* phase) {
  auto data = CefDictionaryValue::Create(); data->SetString("phase", phase);
  data->SetBool("page_matches", s->embedded && s->embedded->ActiveMatchesBounds());
  s->Record("resize_lag_bounds", data);
}
void ResizeLag(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  state->pip_page = page;
  auto& run = LagRun();
  run.start_width = state->sidebar_width; run.step = 0; run.last_width = 0; run.in_flight = false;
  run.step_ms.clear(); run.marks.clear();
  Later(state, 2500, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, "reset()", false); LagStartSampler(s); });
  Later(state, 2600, [](const std::shared_ptr<State>& s) {
    LARGE_INTEGER now; QueryPerformanceCounter(&now); LagRun().begin = now.QuadPart; LagTick(s);
  });
  constexpr int kEnd = 2600 + kLagDragMs + 150;
  Later(state, kEnd + 20, [](const std::shared_ptr<State>& s) {
    auto times = LagRun().step_ms; std::sort(times.begin(), times.end());
    double total = 0; for (const double t : times) total += t;
    auto data = CefDictionaryValue::Create(); data->SetInt("steps", static_cast<int>(times.size()));
    data->SetDouble("total_ms", total);
    data->SetDouble("p95_ms", times.empty() ? 0 : times[times.size() * 95 / 100]);
    data->SetDouble("max_ms", times.empty() ? 0 : times.back());
    s->Record("resize_lag_native", data);
    LagRecord(s, "moving");
  });
  // The pointer rests (no live step) longer than the settle delay.
  Later(state, kEnd + 450, [](const std::shared_ptr<State>& s) { LagRecord(s, "rested"); });
  Later(state, kEnd + 500, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, "report('drag')", false); });
  Later(state, kEnd + 600, [](const std::shared_ptr<State>& s) {
    s->workspace->SetSidebarWidth(LagRun().start_width, true, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
  });
  Later(state, kEnd + 1100, [](const std::shared_ptr<State>& s) { LagRecord(s, "released"); LagMark(s); LagStopSampler(s); });
  Later(state, kEnd + 1300, [](const std::shared_ptr<State>& s) { s->pip_done = true; s->pip_page = nullptr; });
}
// Live Twitch diagnosis (--probe-pip on https://www.twitch.tv/, run by hand, never in the
// regression): picks the first live channel on the home page, mutes it in Twitch's own player
// (the tab is muted too), leaves the tab and logs the video every 500 ms while auto-PiP runs.
constexpr char kTwitchPick[] =
    "(()=>{const h=[...document.querySelectorAll('a[data-a-target=\"preview-card-image-link\"],a[data-a-target=\"preview-card-channel-link\"]')]"
    ".map(a=>a.getAttribute('href')).find(h=>/^[/][A-Za-z0-9_]+$/.test(h||''));"
    "console.info('RED_PIPCHECK:'+JSON.stringify({channel:h||null}));if(h)location.href=h;})()";
constexpr char kTwitchSampler[] =
    "(()=>{const v=document.querySelector('video');if(!v){console.info('RED_PIPCHECK:'+JSON.stringify({live:'no video'}));return;}"
    "if(!v.muted)document.querySelector('[data-a-target=\"player-mute-unmute-button\"]')?.click();"
    "const t0=performance.now(),q=()=>v.getVideoPlaybackQuality?v.getVideoPlaybackQuality().totalVideoFrames:0,"
    "log=e=>console.info('RED_PIPCHECK:'+JSON.stringify({t:Math.round(performance.now()-t0),e,paused:v.paused,"
    "time:+v.currentTime.toFixed(2),ready:v.readyState,buf:v.buffered.length?+v.buffered.end(v.buffered.length-1).toFixed(2):0,"
    "muted:v.muted,vol:v.volume,pip:document.pictureInPictureElement===v,hidden:document.hidden,frames:q()}));"
    "for(const e of ['pause','play','playing','waiting','stalled','emptied','enterpictureinpicture','leavepictureinpicture'])"
    "v.addEventListener(e,()=>log(e));setInterval(()=>log('tick'),500);log('start');})()";
void TwitchLive(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  const bool home = url.find("twitch.tv/") != std::string::npos && url.substr(url.find("twitch.tv/") + 10).empty();
  if (home) {
    if (state->pip_phase != 0) return;
    state->pip_phase = 1; state->pip_page = page; page->GetHost()->SetAudioMuted(true);
    Later(state, 8000, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, kTwitchPick, false); });
    Later(state, 120000, [](const std::shared_ptr<State>& s) { s->pip_done = true; s->pip_page = nullptr; });
    return;
  }
  if (state->pip_phase > 1) return;
  state->pip_phase = 2; state->pip_page = page; page->GetHost()->SetAudioMuted(true);
  auto next = state->session->preferences->Get(); next.auto_pip_sites[SiteOrigin(page)] = true;
  state->session->preferences->Save(next, [](const std::string&) {});
  Later(state, 3000, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, kTwitchSampler, true); });
  Later(state, 5000, [](const std::shared_ptr<State>& s) { s->workspace->OpenLink("https://example.com/", true); });
  Later(state, 11000, [](const std::shared_ptr<State>& s) { RecordWindows(s, "away_live"); s->workspace->CycleTab(true); });
  Later(state, 14000, [](const std::shared_ptr<State>& s) { RecordWindows(s, "back_live"); s->pip_done = true; s->pip_page = nullptr; });
}
// Live YouTube Music diagnosis (--probe-pip on music.youtube.com, run by hand, never in the
// regression): the sidebar player across gapless track changes. From a search page it opens the
// first album, plays it, leaves the tab (the player shows only then) and seeks each track to its
// last seconds through the player's own media.control route. Every second it records the page's
// element (source, time, duration, Media Session title) and what the player shows.
constexpr char kMusicAlbum[] =
    "(()=>{const a=[...document.querySelectorAll('a[href]')].map(a=>a.getAttribute('href')).find(h=>/^browse[/]MPREb/.test(h||''));"
    "console.info('RED_PIPCHECK:'+JSON.stringify({album:a||null}));if(a)location.href='/'+a;})()";
constexpr char kMusicPlay[] =
    "(()=>{const b=document.querySelector('ytmusic-responsive-header-renderer ytmusic-play-button-renderer')||"
    "document.querySelector('ytmusic-play-button-renderer');console.info('RED_PIPCHECK:'+JSON.stringify({play:!!b}));b&&b.click();})()";
constexpr char kMusicSample[] =
    "(()=>{const v=document.querySelector('video'),d=navigator.mediaSession&&navigator.mediaSession.metadata,"
    "t=document.querySelector('.time-info');"
    "console.info('RED_PIPCHECK:'+JSON.stringify({src:v&&v.currentSrc.slice(-12),dur:v&&+v.duration.toFixed(2),time:v&&+v.currentTime.toFixed(2),"
    "paused:v&&v.paused,muted:v&&v.muted,vol:v&&v.volume,title:d&&d.title,text:t&&t.textContent.trim(),videos:document.querySelectorAll('video,audio').length}));})()";
void MusicSampleShown(const std::shared_ptr<State>& s) {
  const auto snapshot = s->workspace ? s->workspace->Snapshot() : nullptr;
  const auto media = snapshot ? snapshot->GetList("media") : nullptr;
  auto shown = CefDictionaryValue::Create();
  shown->SetInt("players", media ? static_cast<int>(media->GetSize()) : 0);
  if (media && media->GetSize()) {
    const auto first = media->GetDictionary(0);
    shown->SetString("title", first->GetString("title"));
    shown->SetDouble("time", first->GetDouble("time")); shown->SetDouble("duration", first->GetDouble("duration"));
    shown->SetBool("playing", first->GetBool("playing"));
  }
  s->Record("music_shown", shown);
}
void MusicSeekNearEnd(const std::shared_ptr<State>& s) {
  const auto snapshot = s->workspace ? s->workspace->Snapshot() : nullptr;
  const auto media = snapshot ? snapshot->GetList("media") : nullptr;
  if (!media || !media->GetSize()) { s->Record("music_seek", nullptr); return; }
  const auto first = media->GetDictionary(0);
  const double duration = first->GetDouble("duration");
  if (duration < 20 || duration - first->GetDouble("time") < 12) return;
  auto request = CefDictionaryValue::Create();
  request->SetString("method", "media.control"); request->SetString("id", first->GetString("id"));
  request->SetString("action", "seek"); request->SetDouble("value", duration - 6);
  auto evidence = CefDictionaryValue::Create(); evidence->SetDouble("to", duration - 6); s->Record("music_seek", evidence);
  s->workspace->Handle(request, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
}
void MusicLive(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  if (state->pip_phase != 0) return;
  state->pip_phase = 1; state->pip_page = page; page->GetHost()->SetAudioMuted(true);
  Later(state, 3000, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, kMusicAlbum, false); });
  Later(state, 9000, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, kMusicPlay, true); });
  Later(state, 14000, [](const std::shared_ptr<State>& s) { s->workspace->OpenLink("https://example.com/", true); });
  // Sol's own probe deadline is 120 s for this page (main_window.cpp).
  for (int at = 18000; at <= 100000; at += 14000)
    Later(state, at, [](const std::shared_ptr<State>& s) { MusicSeekNearEnd(s); });
  for (int at = 10000; at <= 108000; at += 1000)
    Later(state, at, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, kMusicSample, false); MusicSampleShown(s); });
  Later(state, 109000, [](const std::shared_ptr<State>& s) { s->pip_done = true; s->pip_page = nullptr; });
}
void OnPipProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  if (state->pip_probe && url.find("://music.youtube.com/search") != std::string::npos) { MusicLive(state, page); return; }
  // Real-site check of the button over videos (whether its host element exists).
  if (state->pip_probe && state->pip_phase == 0 && url.find("youtube.com/watch") != std::string::npos) {
    state->pip_phase = 1; state->pip_page = page;
    Later(state, 7000, [](const std::shared_ptr<State>& s) {
      Evaluate(s->pip_page, "console.info('RED_PIPCHECK:'+JSON.stringify({host:!!document.querySelector('red-pip-button'),videos:document.querySelectorAll('video').length}))", false);
    });
    Later(state, 8000, [](const std::shared_ptr<State>& s) { s->pip_done = true; s->pip_page = nullptr; });
    return;
  }
  if (state->pip_probe && url.find("://www.twitch.tv/") != std::string::npos) { TwitchLive(state, page, url); return; }
  if (state->pip_probe && state->pip_phase == 0 && url.ends_with("/media")) { state->pip_phase = 1; Media(state, page); return; }
  if (state->pip_probe && url.ends_with("/media?b")) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page) { Evaluate(page, "start('B song')", true); }, page), 800);
    return;
  }
  if (state->pip_probe && state->pip_phase == 0 && url.ends_with("/autopip")) { state->pip_phase = 1; AutoPip(state, page); return; }
  if (state->pip_probe && state->pip_phase == 0 && url.ends_with("/resize-lag")) { state->pip_phase = 1; ResizeLag(state, page); return; }
  if (state->pip_probe && state->pip_phase == 0 && url.ends_with("/autopip-muted")) { state->pip_phase = 1; MutedAutoPip(state, page); return; }
  if (!state->pip_probe || state->pip_phase != 0 || !url.ends_with("/pip")) return;
  state->pip_phase = 1; state->pip_page = page;
  // 1. Visible page, host-initiated with a DevTools user gesture.
  Later(state, 2000, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, Script("visible"), true); });
  Later(state, 3500, [](const std::shared_ptr<State>& s) { RecordWindows(s, "after_visible"); });
  // 2. After switching tabs, Close must close PiP without selecting its opener.
  Later(state, 5000, [](const std::shared_ptr<State>& s) {
    const auto url = s->pip_page->GetMainFrame()->GetURL().ToString();
    s->workspace->OpenLink(url.substr(0, url.rfind('/')) + "/other", true);
  });
  Later(state, 6500, [](const std::shared_ptr<State>& s) { ClickPipButton(s, PipButton::Close); });
  Later(state, 7500, [](const std::shared_ptr<State>& s) {
    auto data = CefDictionaryValue::Create();
    data->SetBool("other_tab_active", s->content && s->content->GetMainFrame()->GetURL().ToString().ends_with("/other"));
    data->SetBool("pip_closed", !VideoPipWindow(s->window->GetWindowHandle()));
    s->Record("pip_close_result", data);
    Evaluate(s->pip_page, Script("hidden"), true);
  });
  // 3. Back to tab from the reopened PiP must select and show its opener.
  Later(state, 9000, [](const std::shared_ptr<State>& s) { RecordWindows(s, "after_hidden"); ClickPipButton(s, PipButton::BackToTab); });
  Later(state, 10800, [](const std::shared_ptr<State>& s) { RecordPipReturn(s); FocusOtherSplitPane(s); });
  // 4. In a split, the anchor is the opener, even after the other pane was focused.
  Later(state, 12400, [](const std::shared_ptr<State>& s) { Evaluate(s->pip_page, Script("split"), true); });
  Later(state, 13900, [](const std::shared_ptr<State>& s) { ClickPipButton(s, PipButton::BackToTab); });
  Later(state, 15400, [](const std::shared_ptr<State>& s) {
    RecordPipReturn(s);
    const auto snapshot = s->workspace->Snapshot();
    if (const auto split = snapshot->GetDictionary("splitView")) {
      // Restore the single-page layout that the shared CEF smoke checks on exit.
      auto remove = CefDictionaryValue::Create();
      remove->SetString("method", "split.remove");
      remove->SetString("id", split->GetString("anchor"));
      remove->SetDouble("expectedRevision", snapshot->GetDouble("treeRevision"));
      s->workspace->Handle(remove, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
    }
    s->pip_done = true;
    s->pip_page = nullptr;
  });
}
void ObservePipProbe(const std::shared_ptr<State>& state, const std::string& message) {
  if (state->pip_probe && message == "RED_AUTO_PIP:entered") { state->Record("auto_pip_entered"); return; }
  if (state->pip_probe && message.starts_with("RED_RESIZE:")) {
    auto data = CefDictionaryValue::Create(); data->SetString("result", message.substr(11, 600)); state->Record("resize_lag_page", data); return;
  }
  if (state->pip_probe && message.starts_with("RED_PIPCHECK:")) {
    auto data = CefDictionaryValue::Create(); data->SetString("result", message.substr(13, 600)); state->Record("pip_check", data); return;
  }
  if (!state->pip_probe || !message.starts_with("RED_PIP:")) return;
  auto data = CefDictionaryValue::Create(); data->SetString("result", message.substr(8, 600));
  state->Record("pip_result", data);
}
}  // namespace red
