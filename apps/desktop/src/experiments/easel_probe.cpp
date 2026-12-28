#include "experiments/easel_probe.h"
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <vector>
#include "app/session.h"
#include "include/base/cef_callback.h"
#include "include/cef_client.h"
#include "include/wrapper/cef_closure_task.h"
#include "windows/window_close.h"

namespace red {
namespace {
using Clock = std::chrono::steady_clock;
constexpr int kWidth = 1100, kHeight = 700;  // The card's page, CSS pixels.
constexpr int kScroll = 1400;                // Where the fixture's coloured region starts.
constexpr int kCards = 10;

double Ms(Clock::time_point since) { return std::chrono::duration<double, std::milli>(Clock::now() - since).count(); }

// Private memory of this process and its direct children (all of Chromium's processes), MiB.
double PrivateMiB() {
  const DWORD self = GetCurrentProcessId();
  std::vector<DWORD> ids{self};
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot != INVALID_HANDLE_VALUE) {
    PROCESSENTRY32W entry{sizeof(entry)};
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
      if (entry.th32ParentProcessID == self) ids.push_back(entry.th32ProcessID);
    CloseHandle(snapshot);
  }
  double total = 0;
  for (const DWORD id : ids) {
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, id);
    if (!process) continue;
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
      total += static_cast<double>(counters.PrivateUsage) / (1024 * 1024);
    CloseHandle(process);
  }
  return total;
}

class Card;
// UI thread. Dropped when the probe ends: no browser reference may outlive CefShutdown.
struct Run {
  std::weak_ptr<State> state;
  CefRefPtr<CefBinaryValue> saved;
  std::string url;
  CefRefPtr<Card> card;
  HWND foreground = nullptr;
  int refreshed = 0;
  double before_mib = 0, visible_scale = 0;
  std::vector<double> card_mib;
  int right_region = 0;
  Clock::time_point started;
  std::vector<double> times;
};
std::shared_ptr<Run> run;

// A windowless page: no window, no sound, no popups, no prompts. Keeps its last frame.
class Card final : public CefClient, public CefRenderHandler, public CefLifeSpanHandler, public CefLoadHandler,
                   public CefDisplayHandler, public CefPermissionHandler {
 public:
  Card(std::weak_ptr<State> state, float scale, std::function<void()> loaded, std::function<void()> closed)
      : state_(std::move(state)), scale_(scale), loaded_(std::move(loaded)), closed_(std::move(closed)) {}
  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }

  void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override { rect = CefRect(0, 0, kWidth, kHeight); }
  bool GetScreenInfo(CefRefPtr<CefBrowser>, CefScreenInfo& info) override {
    info.device_scale_factor = scale_;
    info.rect = info.available_rect = CefRect(0, 0, kWidth, kHeight);
    return true;
  }
  void OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList&, const void* buffer, int width, int height) override {
    if (type != PET_VIEW) return;
    ++paints;
    const auto* bytes = static_cast<const uint8_t*>(buffer);
    frame.assign(bytes, bytes + static_cast<size_t>(width) * height * 4);
    frame_width = width; frame_height = height;
  }
  void OnAfterCreated(CefRefPtr<CefBrowser> created) override {
    browser = created;
    created->GetHost()->SetAudioMuted(true);
    if (const auto state = state_.lock()) state->browsers[created->GetIdentifier()] = created;
  }
  void OnLoadEnd(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame_loaded, int) override {
    if (frame_loaded->IsMain() && loaded_) std::exchange(loaded_, nullptr)();
  }
  void OnTitleChange(CefRefPtr<CefBrowser>, const CefString& value) override { title = value.ToString(); }
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&, const CefString&,
      cef_window_open_disposition_t, bool, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&,
      CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override { return true; }
  bool OnShowPermissionPrompt(CefRefPtr<CefBrowser>, uint64_t, const CefString&, uint32_t,
      CefRefPtr<CefPermissionPromptCallback> callback) override { callback->Continue(CEF_PERMISSION_RESULT_DENY); return true; }
  void OnBeforeClose(CefRefPtr<CefBrowser> closing) override {
    browser = nullptr;
    if (const auto state = state_.lock()) {
      state->browsers.erase(closing->GetIdentifier());
      if (state->window_close) state->window_close->OnClosed(closing->GetIdentifier());
      if (!state->window && state->browsers.empty()) QuitIfLastWindow(state);
    }
    if (closed_) CefPostTask(TID_UI, base::BindOnce([](std::function<void()> done) { done(); }, std::exchange(closed_, nullptr)));
  }
  void Scale(float scale) {
    scale_ = scale;
    if (browser) { browser->GetHost()->NotifyScreenInfoChanged(); browser->GetHost()->WasResized(); }
  }
  // The colour at a CSS pixel of the page's viewport, as #rrggbb.
  std::string Pixel(int x, int y) const {
    const int px = static_cast<int>(std::lround(x * scale_)), py = static_cast<int>(std::lround(y * scale_));
    if (frame.empty() || px >= frame_width || py >= frame_height) return "";
    const auto* p = frame.data() + (static_cast<size_t>(py) * frame_width + px) * 4;
    char text[8];
    snprintf(text, sizeof(text), "#%02x%02x%02x", p[2], p[1], p[0]);
    return text;
  }
  void Save(const std::filesystem::path& path) const {
    if (frame.empty()) return;
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{sizeof(info), frame_width, -frame_height, 1, 32, BI_RGB};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = static_cast<DWORD>(file.bfOffBits + frame.size());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    out.write(reinterpret_cast<const char*>(frame.data()), static_cast<std::streamsize>(frame.size()));
  }

  CefRefPtr<CefBrowser> browser;
  int paints = 0, frame_width = 0, frame_height = 0;
  std::vector<uint8_t> frame;
  std::string title;

 private:
  std::weak_ptr<State> state_;
  float scale_;
  std::function<void()> loaded_, closed_;
  IMPLEMENT_REFCOUNTING(Card);
};

void Later(int ms, std::function<void(const std::shared_ptr<State>&)> work) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void(const std::shared_ptr<State>&)> work) {
    const auto state = run ? run->state.lock() : nullptr;
    if (state && !state->easel_done && state->window) work(state);
  }, std::move(work)), ms);
}
// The saved place, in CSS pixels, whatever the display's scale was when the card was made.
void ScrollCard() {
  run->card->browser->GetMainFrame()->ExecuteJavaScript("scrollTo({top:" + std::to_string(kScroll) + ",behavior:'instant'})", "", 0);
}
CefRefPtr<CefListValue> Numbers(const std::vector<double>& values) {
  auto list = CefListValue::Create();
  for (size_t i = 0; i < values.size(); ++i) list->SetDouble(i, values[i]);
  return list;
}
CefRefPtr<CefDictionaryValue> Frame() {
  auto data = CefDictionaryValue::Create();
  data->SetInt("width", run->card->frame_width); data->SetInt("height", run->card->frame_height);
  data->SetInt("paints", run->card->paints); data->SetString("title", run->card->title);
  data->SetBool("foreground_kept", GetForegroundWindow() == run->foreground);
  return data;
}
// |restore|: give it the visible page's navigation state; otherwise it loads the address afresh.
bool Open(const std::shared_ptr<State>& state, bool restore, int fps, std::function<void()> loaded, std::function<void()> closed) {
  run->card = new Card(state, 1.5f, std::move(loaded), std::move(closed));
  CefWindowInfo window;
  window.SetAsWindowless(nullptr);
  window.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
  CefBrowserSettings settings;
  settings.windowless_frame_rate = fps;
  const auto browser = CefBrowserHost::CreateBrowserSync(window, run->card, restore ? "" : run->url, settings, nullptr,
      state->content->GetHost()->GetRequestContext());
  if (!browser) return false;
#if RED_CEF_NAVIGATION_STATE
  if (restore && !browser->GetHost()->RestoreNavigationState(run->saved)) return false;
#endif
  return true;
}
void Finish(const std::shared_ptr<State>& state) {
  state->easel_done = true;
  state->Record("easel_probe_done");
  run.reset();
}
void Fail(const std::shared_ptr<State>& state, const char* step) {
  auto data = CefDictionaryValue::Create(); data->SetString("step", step);
  state->Record("easel_probe_error", data);
  if (run && run->card && run->card->browser) run->card->browser->GetHost()->CloseBrowser(true);
  run.reset();
}

// Ten sleeping cards brought up to date one at a time, as the open board does it.
void Refresh(const std::shared_ptr<State>& state) {
  if (run->refreshed == kCards) {
    auto data = CefDictionaryValue::Create();
    data->SetList("ms", Numbers(run->times));
    data->SetList("card_mib", Numbers(run->card_mib));
    data->SetDouble("before_mib", run->before_mib);
    data->SetInt("right_region", run->right_region);
    run->card = nullptr;
    Later(6000, [data](const std::shared_ptr<State>& s) {
      data->SetDouble("after_mib", PrivateMiB());
      data->SetBool("foreground_kept", GetForegroundWindow() == run->foreground);
      s->Record("easel_refresh", data);
      Finish(s);
    });
    return;
  }
  run->started = Clock::now();
  const auto loaded = [] {
    // The page has loaded: go to the saved place, then one more moment for its last frame.
    ScrollCard();
    Later(400, [](const std::shared_ptr<State>& s) {
      if (run->card->frame.empty()) { Fail(s, "refresh frame"); return; }
      run->times.push_back(Ms(run->started));
      run->card_mib.push_back(PrivateMiB());
      if (run->card->Pixel(300, 50) == "#ff0000" && run->card->Pixel(300, 250) == "#0000ff") ++run->right_region;
      ++run->refreshed;
      run->card->browser->GetHost()->CloseBrowser(true);
    });
  };
  if (!Open(state, false, 5, loaded, [] { Later(1, Refresh); })) Fail(state, "refresh open");
}

void Live(const std::shared_ptr<State>& state) {
  auto data = Frame();
  data->SetDouble("ms", Ms(run->started));
  data->SetDouble("visible_scale", run->visible_scale);
  state->Record("easel_restored", data);
  ScrollCard();
  const auto host = run->card->browser->GetHost();
  host->SetFocus(true);
  // The fixture's fixed button (20..180, 400..440), then its text field (20..220, 460..490).
  const auto click = [host](int x, int y) {
    CefMouseEvent event; event.x = x; event.y = y;
    host->SendMouseMoveEvent(event, false);
    host->SendMouseClickEvent(event, MBT_LEFT, false, 1);
    host->SendMouseClickEvent(event, MBT_LEFT, true, 1);
  };
  click(100, 420);
  Later(500, [click](const std::shared_ptr<State>& s) {
    auto region = Frame();
    // The fixture: red, green and blue bands of 100 px from kScroll down.
    region->SetString("top", run->card->Pixel(300, 50)); region->SetString("middle", run->card->Pixel(300, 150));
    region->SetString("bottom", run->card->Pixel(300, 250));
    s->Record("easel_clicked", region);
    run->card->Save(s->evidence_directory / "easel-region.bmp");
    click(100, 475);
  });
  Later(900, [host](const std::shared_ptr<State>&) {
    for (const char16_t letter : std::u16string(u"sol")) {
      CefKeyEvent key;
      key.type = KEYEVENT_CHAR; key.windows_key_code = letter; key.character = key.unmodified_character = letter;
      host->SendKeyEvent(key);
    }
  });
  Later(1500, [host](const std::shared_ptr<State>& s) {
    s->Record("easel_typed", Frame());
    CefMouseEvent event; event.x = 600; event.y = 300;
    host->SendMouseWheelEvent(event, 0, -100);
  });
  Later(2300, [](const std::shared_ptr<State>& s) {
    s->Record("easel_wheel", Frame());
    run->card->paints = 0; run->started = Clock::now();
  });
  Later(4300, [](const std::shared_ptr<State>& s) {
    auto frames = Frame(); frames->SetDouble("fps", run->card->paints * 1000.0 / Ms(run->started));
    s->Record("easel_fps", frames);
    run->card->Scale(3.f);  // The board zoomed to 200% on a 150% display.
  });
  Later(5300, [host](const std::shared_ptr<State>& s) {
    s->Record("easel_zoomed", Frame());
    run->card->Save(s->evidence_directory / "easel-zoomed.bmp");
    host->WasHidden(true);
  });
  Later(5800, [](const std::shared_ptr<State>&) { run->card->paints = 0; });
  Later(7300, [host](const std::shared_ptr<State>& s) {
    s->Record("easel_hidden", Frame());
    host->CloseBrowser(true);
  });
}
}  // namespace

double ProbePrivateMiB() { return PrivateMiB(); }

void OnEaselProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  if (!state->easel_probe || state->easel_done || run || !url.starts_with("http")) return;
#if RED_CEF_NAVIGATION_STATE
  run = std::make_shared<Run>();
  run->state = state; run->url = url;
  Later(1000, [page](const std::shared_ptr<State>&) {
    page->GetMainFrame()->ExecuteJavaScript("scrollTo(0," + std::to_string(kScroll) + ")", "", 0);
  });
  // The page stores its scroll position with its history entry a moment after scrolling ends.
  Later(3000, [page](const std::shared_ptr<State>& s) {
    run->saved = page->GetHost()->GetNavigationState();
    if (!run->saved) { Fail(s, "navigation state"); return; }
    run->visible_scale = s->window->GetDisplay()->GetDeviceScaleFactor();
    run->foreground = GetForegroundWindow();
    run->started = Clock::now();
    if (!Open(s, true, 30, [] { Later(600, Live); }, [] {
          Later(8000, [](const std::shared_ptr<State>& state) { run->before_mib = PrivateMiB(); Refresh(state); });
        })) Fail(s, "open");
  });
#else
  (void)page;
  state->Record("easel_probe_error");
#endif
}
}  // namespace red
