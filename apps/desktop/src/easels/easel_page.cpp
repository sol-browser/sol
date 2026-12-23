#include "easels/easel_page.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include "app/browsing_profiles.h"
#include "app/session.h"
#include "easels/easel_commands.h"
#include "easels/easel_quiet_page.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "trust_policy.h"
#include "windows/image_scale.h"
#include "windows/window_close.h"

namespace red {
namespace {
constexpr int kLoadMs = 12000;    // Sites that never finish loading are taken as they are by then.
constexpr int kSettleMs = 800;    // After loading, before scrolling to the place.
constexpr int kArrivedMs = 1200;  // After scrolling: pictures that load only when they come into view.
constexpr int kPaintMs = 3000;    // For the last frame.
constexpr double kMaxView = 4000;
constexpr DWORDLONG kLeastMemory = 700ull * 1024 * 1024;
constexpr double kHeaderRoom = 80;  // Above an area the page is scrolled to: a header that stays on top covers this.

bool busy = false;  // UI thread: a page is open or still closing.

std::string HostOf(const std::string& url) {
  CefURLParts parts;
  if (!CefParseURL(url, parts)) return {};
  auto host = CefString(&parts.host).ToString();
  return host.starts_with("www.") ? host.substr(4) : host;
}

class RegionPage final : public EaselQuietPage {
 public:
  RegionPage(std::weak_ptr<State> state, EaselRegion region, float scale, std::function<void(EaselRegionPicture)> done)
      : state_(std::move(state)), region_(std::move(region)), scale_(scale), done_(std::move(done)) {}
  // The site's zoom applies here as in a tab: the view grows with it, so the page keeps its width in CSS pixels.
  void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override {
    rect = CefRect(0, 0, static_cast<int>(std::lround(region_.view_width * zoom_)), static_cast<int>(std::lround(region_.view_height * zoom_)));
  }
  bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& info) override {
    CefRect rect; GetViewRect(browser, rect);
    info.device_scale_factor = scale_;
    info.rect = info.available_rect = rect;
    return true;
  }
  void OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList&, const void* buffer, int width, int height) override {
    if (type != PET_VIEW || !want_ || finished_) return;
    want_ = false;
    // A page that became shorter cannot scroll as far as before: follow the region down.
    const double css = zoom_ * scale_;
    const double left = (region_.x + region_.scroll_x - std::min(region_.scroll_x, scrolled_x_)) * css;
    const double top = (region_.y + region_.scroll_y - std::min(region_.scroll_y, scrolled_y_)) * css;
    const int x = std::max(0, static_cast<int>(std::lround(left))), y = std::max(0, static_cast<int>(std::lround(top)));
    const int w = std::min(static_cast<int>(std::lround(region_.width * css)), width - x);
    const int h = std::min(static_cast<int>(std::lround(region_.height * css)), height - y);
    if (w < 1 || h < 1) { Finish(409); return; }
    std::string pixels(static_cast<size_t>(w) * h * 4, '\0');
    for (int row = 0; row < h; ++row)
      std::copy_n(static_cast<const char*>(buffer) + (static_cast<size_t>(y + row) * width + x) * 4, static_cast<size_t>(w) * 4,
                  pixels.data() + static_cast<size_t>(row) * w * 4);
    CefPostTask(TID_FILE_USER_BLOCKING, base::BindOnce([](CefRefPtr<RegionPage> self, std::string pixels, int w, int h) {
      auto png = PixelsPng(std::move(pixels), static_cast<unsigned>(w), static_cast<unsigned>(h));
      CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<RegionPage> self, std::optional<std::string> png) {
        if (png) self->picture_ = std::move(*png);
        self->Finish(png ? 0 : 504);
      }, self, std::move(png)));
    }, CefRefPtr<RegionPage>(this), std::move(pixels), w, h));
  }
  void OnScrollOffsetChanged(CefRefPtr<CefBrowser>, double x, double y) override { scrolled_x_ = x; scrolled_y_ = y; }

  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    browser_ = browser;
    browser->GetHost()->SetAudioMuted(true);
    if (const auto s = state_.lock()) s->browsers[browser->GetIdentifier()] = browser;
    Later(kLoadMs, [](RegionPage& self) { self.Loaded(); });
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    browser_ = nullptr;
    busy = false;
    if (const auto s = state_.lock()) {
      s->browsers.erase(browser->GetIdentifier());
      if (s->window_close) s->window_close->OnClosed(browser->GetIdentifier());
      if (!s->window && s->browsers.empty()) QuitIfLastWindow(s);
    }
    Finish(502);  // Closed from outside (the window is closing); nothing when it already answered.
  }
  void OnLoadStart(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, TransitionType) override { if (frame->IsMain()) started_ = true; }
  void OnLoadEnd(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, int status) override {
    if (frame->IsMain() && status >= 400) Finish(502);
  }
  void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, ErrorCode error, const CefString&, const CefString&) override {
    if (frame->IsMain() && error != ERR_ABORTED) Finish(502);
  }
  void OnLoadingStateChange(CefRefPtr<CefBrowser>, bool loading, bool, bool) override {
    if (!loading && started_) Loaded();
  }
  void OnTitleChange(CefRefPtr<CefBrowser>, const CefString& title) override { title_ = title.ToString(); }

  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus, int, const CefString&) override { Finish(502); }

 private:
  void Later(int ms, void (*work)(RegionPage&)) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<RegionPage> self, void (*work)(RegionPage&)) {
      if (self->browser_ && !self->finished_) work(*self);
    }, CefRefPtr<RegionPage>(this), work), ms);
  }
  void Loaded() {
    if (loaded_) return;
    loaded_ = true;
    if (!started_) { Finish(504); return; }
    Later(kSettleMs, [](RegionPage& self) { self.Place(); });
  }
  void Place() {
    const auto host = browser_->GetHost();
    zoom_ = std::pow(1.2, host->GetZoomLevel());
    host->WasResized();
    browser_->GetMainFrame()->ExecuteJavaScript("scrollTo({left:" + std::to_string(region_.scroll_x) + ",top:" + std::to_string(region_.scroll_y) +
                                                ",behavior:'instant'})", "", 0);
    Later(kArrivedMs, [](RegionPage& self) {
      // A site that asks to sign in again, or that sends elsewhere: the picture there is keeps its place.
      if (HostOf(self.browser_->GetMainFrame()->GetURL()) != HostOf(self.region_.url)) { self.Finish(409); return; }
      self.want_ = true;
      self.browser_->GetHost()->Invalidate(PET_VIEW);
      self.Later(kPaintMs, [](RegionPage& late) { if (late.want_) late.Finish(504); });
    });
  }
  void Finish(int code) {
    if (finished_) return;
    finished_ = true; want_ = false;
    CefPostTask(TID_UI, base::BindOnce([](std::function<void(EaselRegionPicture)> done, EaselRegionPicture result) { done(std::move(result)); },
                                       std::exchange(done_, nullptr), EaselRegionPicture{code, std::move(picture_), title_}));
    // Not from here: this may run inside one of the page's own load events, and closing it there crashes.
    if (browser_) CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page) { page->GetHost()->CloseBrowser(true); }, browser_));
  }

  std::weak_ptr<State> state_;
  EaselRegion region_;
  float scale_;
  std::function<void(EaselRegionPicture)> done_;
  CefRefPtr<CefBrowser> browser_;
  std::string title_, picture_;
  double zoom_ = 1, scrolled_x_ = 0, scrolled_y_ = 0;
  bool started_ = false, loaded_ = false, want_ = false, finished_ = false;
  IMPLEMENT_REFCOUNTING(RegionPage);
};

void Open(const std::shared_ptr<State>& state, const EaselRegion& region, CefRefPtr<CefRequestContext> context,
          std::function<void(EaselRegionPicture)> done) {
  CefWindowInfo window;
  window.SetAsWindowless(nullptr);
  window.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
  CefBrowserSettings settings;
  settings.windowless_frame_rate = 5;
  settings.background_color = CefColorSetARGB(255, 255, 255, 255);
  const float scale = state->window ? std::clamp(state->window->GetDisplay()->GetDeviceScaleFactor(), 1.f, 2.f) : 1.f;
  CefRefPtr<RegionPage> page = new RegionPage(state, region, scale, done);
  if (!CefBrowserHost::CreateBrowser(window, page, region.url, settings, nullptr, context)) { busy = false; done({502, {}, {}}); }
}
}  // namespace

bool ValidEaselRegion(const EaselRegion& r) {
  const auto within = [](double value, double low, double high) { return std::isfinite(value) && value >= low && value <= high; };
  return r.url.size() <= 4096 && HasWebScheme(r.url) && !r.profile.empty() && r.profile.size() <= 64 && within(r.view_width, 100, kMaxView) &&
         within(r.view_height, 100, kMaxView) && within(r.scroll_x, 0, 1e6) && within(r.scroll_y, 0, 1e6) && within(r.x, 0, kMaxView) &&
         within(r.y, 0, kMaxView) && within(r.width, 1, r.view_width + 1 - r.x) && within(r.height, 1, r.view_height + 1 - r.y);
}

EaselRegion EaselRegionForArea(EaselRegion page, double page_height, bool scrolled_to, double x, double y, double width, double height) {
  page.view_width = std::min(page.view_width, kMaxView); page.view_height = std::min(page.view_height, kMaxView);
  if (!scrolled_to) {
    // An area taller than the window gets a taller view.
    page.view_height = std::clamp(height + kHeaderRoom, page.view_height, kMaxView);
    page.scroll_y = std::clamp(y - kHeaderRoom, 0.0, std::max(0.0, page_height - page.view_height));
  }
  page.x = std::clamp(x - page.scroll_x, 0.0, page.view_width - 1); page.y = std::clamp(y - page.scroll_y, 0.0, page.view_height - 1);
  page.width = std::min(width, page.view_width - page.x); page.height = std::min(height, page.view_height - page.y);
  return page;
}

void TakeEaselRegion(const std::shared_ptr<State>& state, const EaselRegion& region, std::function<void(EaselRegionPicture)> done) {
  const auto refuse = [&done](int code) {
    CefPostTask(TID_UI, base::BindOnce([](std::function<void(EaselRegionPicture)> done, int code) { done({code, {}, {}}); }, std::move(done), code));
  };
  if (busy) { refuse(429); return; }
  MEMORYSTATUSEX memory{sizeof(memory)};
  if (GlobalMemoryStatusEx(&memory) && memory.ullAvailPhys < kLeastMemory) { refuse(503); return; }
  const auto profile = state->session && state->session->profiles ? state->session->profiles->Get(state, region.profile) : nullptr;
  if (!profile || !profile->context) { refuse(404); return; }
  busy = true;
  profile->WhenReady([weak = std::weak_ptr<State>(state), region, context = profile->context, done = std::move(done)] {
    const auto state = weak.lock();
    if (!state || !state->window) { busy = false; done({502, {}, {}}); return; }
    Open(state, region, context, done);
  });
}

bool AddEaselCard(const std::shared_ptr<State>& state, const std::string& board, const EaselRegion& region, const std::string& title, const std::string& png) {
  const auto store = EaselStoreOf(*state);
  int code = 0;
  const auto picture = store.AddPicture(board, png, code);
  if (code) return false;
  const auto box = [](std::initializer_list<std::pair<const char*, double>> values) {
    auto out = CefDictionaryValue::Create();
    for (const auto& [name, value] : values) out->SetDouble(name, value);
    return out;
  };
  auto card = CefDictionaryValue::Create();
  card->SetString("url", region.url); card->SetString("title", title); card->SetString("profile", region.profile); card->SetString("picture", picture);
  card->SetDouble("capturedAt", static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count()));
  card->SetDictionary("view", box({{"w", region.view_width}, {"h", region.view_height}}));
  card->SetDictionary("scroll", box({{"x", region.scroll_x}, {"y", region.scroll_y}}));
  card->SetDictionary("region", box({{"x", region.x}, {"y", region.y}, {"w", region.width}, {"h", region.height}}));
  auto value = CefValue::Create(); value->SetDictionary(card);
  if (!store.AddCard(board, picture, CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString())) return false;
  // The board's own page, if it is open: it asks for its new cards (native code sends it nothing).
  const auto address = EaselUrl(board);
  for (const auto& [id, browser] : state->browsers)
    if (state->internal_pages.contains(id) && browser->GetMainFrame() && browser->GetMainFrame()->GetURL() == address)
      browser->GetMainFrame()->ExecuteJavaScript("window.dispatchEvent(new Event('sol-easel-cards'))", address, 0);
  return true;
}
}  // namespace red
