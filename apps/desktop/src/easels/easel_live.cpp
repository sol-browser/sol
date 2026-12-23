#include "easels/easel_live.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

#include "app/browsing_profiles.h"
#include "app/session.h"
#include "easels/easel_quiet_page.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "windows/image_scale.h"
#include "site/site_settings.h"
#include "windows/window_close.h"
#include "workspace/controller.h"
#include "workspace/session_position.h"

namespace red {
namespace {
constexpr int kFps = 30;
constexpr ULONGLONG kUnseenMs = 2000;  // Nobody asked for a frame this long: the page stops painting.
constexpr double kLeastPlace = 5;  // Seconds from either end of the media: not a place to go back to.
constexpr std::string_view kFramePath = "/easel-frame/";

// What the board's page reads. Shared with the IO thread.
struct Frame {
  explicit Frame(int owner) : board(owner) {}
  const int board;
  std::mutex mutex;
  std::string pixels;  // RGBA.
  int width = 0, height = 0;
  unsigned seq = 0;
  std::string cursor = "default", title, artist;
  bool session = false, playing = false, previous = false, next = false, audible = false, ended = false;
  std::atomic<ULONGLONG> asked{GetTickCount64()};
};
std::mutex frames_mutex;
std::map<int, std::shared_ptr<Frame>>& Frames() { static auto* frames = new std::map<int, std::shared_ptr<Frame>>; return *frames; }

const char* CursorName(cef_cursor_type_t type) {
  switch (type) {
    case CT_HAND: return "pointer";
    case CT_IBEAM: return "text";
    case CT_CROSS: return "crosshair";
    case CT_WAIT: return "wait";
    case CT_PROGRESS: return "progress";
    case CT_GRAB: return "grab";
    case CT_GRABBING: return "grabbing";
    case CT_NOTALLOWED: return "not-allowed";
    case CT_COLUMNRESIZE: case CT_EASTWESTRESIZE: return "ew-resize";
    case CT_ROWRESIZE: case CT_NORTHSOUTHRESIZE: return "ns-resize";
    case CT_NONE: return "none";
    default: return "default";
  }
}
double Number(CefRefPtr<CefDictionaryValue> data, const char* key) {
  const auto type = data->GetType(key);
  const double value = type == VTYPE_INT ? data->GetInt(key) : type == VTYPE_DOUBLE ? data->GetDouble(key) : 0;
  return std::isfinite(value) ? std::clamp(value, -1e5, 1e5) : 0;
}
std::string Text(CefRefPtr<CefDictionaryValue> data, const char* key) {
  return data->GetType(key) == VTYPE_STRING ? data->GetString(key).ToString() : std::string{};
}

class LivePage final : public EaselQuietPage {
 public:
  LivePage(std::weak_ptr<State> state, int live, EaselRegion region, EaselMediaPlace media, float scale, std::shared_ptr<Frame> frame)
      : state_(std::move(state)), live_(live), region_(std::move(region)), resume_(media), scale_(scale), frame_(std::move(frame)) {}
  int board() const { return frame_->board; }

  void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override {
    rect = CefRect(0, 0, static_cast<int>(std::lround(region_.view_width * zoom_)), static_cast<int>(std::lround(region_.view_height * zoom_)));
  }
  bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& info) override {
    CefRect rect; GetViewRect(browser, rect);
    info.device_scale_factor = scale_; info.rect = info.available_rect = rect;
    return true;
  }
  // The page's own lists (<select>) are painted apart from it.
  void OnPopupShow(CefRefPtr<CefBrowser> browser, bool show) override {
    popup_open_ = show; popup_.clear();
    if (!show) browser->GetHost()->Invalidate(PET_VIEW);
  }
  void OnPopupSize(CefRefPtr<CefBrowser>, const CefRect& rect) override { popup_rect_ = rect; }
  void OnPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirty, const void* buffer, int width, int height) override {
    if (type == PET_POPUP) {
      popup_.assign(static_cast<const char*>(buffer), static_cast<size_t>(width) * height * 4); popup_width_ = width; popup_height_ = height;
      browser->GetHost()->Invalidate(PET_VIEW);
      return;
    }
    const double css = zoom_ * scale_;
    const int x = static_cast<int>(std::lround(region_.x * css)), y = static_cast<int>(std::lround(region_.y * css));
    const int w = std::min(static_cast<int>(std::lround(region_.width * css)), width - x), h = std::min(static_cast<int>(std::lround(region_.height * css)), height - y);
    if (w < 1 || h < 1) return;
    // Something moving elsewhere on the page is not a new frame of the card.
    if (!popup_open_ && std::ranges::none_of(dirty, [&](const CefRect& r) { return r.x < x + w && r.x + r.width > x && r.y < y + h && r.y + r.height > y; })) return;
    std::string pixels(static_cast<size_t>(w) * h * 4, '\0');
    const auto copy = [&](const char* source, int source_width, int source_height, int left, int top) {
      // |left, top|: where the source's corner is in the region.
      for (int row = std::max(0, top); row < std::min(h, top + source_height); ++row) {
        const int from = std::max(0, left), to = std::min(w, left + source_width);
        const char* in = source + (static_cast<size_t>(row - top) * source_width + (from - left)) * 4;
        char* out = pixels.data() + (static_cast<size_t>(row) * w + from) * 4;
        for (int column = from; column < to; ++column, in += 4, out += 4) { out[0] = in[2]; out[1] = in[1]; out[2] = in[0]; out[3] = static_cast<char>(0xff); }
      }
    };
    copy(static_cast<const char*>(buffer), width, height, -x, -y);
    if (popup_open_ && !popup_.empty())
      copy(popup_.data(), popup_width_, popup_height_, static_cast<int>(std::lround(popup_rect_.x * scale_)) - x, static_cast<int>(std::lround(popup_rect_.y * scale_)) - y);
    const std::lock_guard lock(frame_->mutex);
    ++painted_;
    if (placed_ && frame_->seq && frame_->width == w && frame_->height == h && frame_->pixels == pixels) { ++same_; return; }
    frame_->pixels = std::move(pixels); frame_->width = w; frame_->height = h;
    if (placed_) ++frame_->seq;  // Not before the page is at its place: the card would show the top of the page first.
  }

  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    browser_ = browser;
    if (const auto s = state_.lock()) s->browsers[browser->GetIdentifier()] = browser;
    if (stopping_) { Close(); return; }
    Later(6000, [](LivePage& self) { self.Place(); });  // A page that never stops loading.
    Tick();
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;
  void OnLoadingStateChange(CefRefPtr<CefBrowser>, bool loading, bool, bool) override { if (!loading) Place(); }
  void Place() {
    if (placing_) return;
    placing_ = true;
    zoom_ = std::pow(1.2, browser_->GetHost()->GetZoomLevel());
    browser_->GetHost()->WasResized();
    Scroll();
    Later(500, [](LivePage& self) {
      self.Scroll();  // Again once what loaded late has its height.
      self.placed_ = true; self.browser_->GetHost()->Invalidate(PET_VIEW);
    });
  }
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus, int, const CefString&) override { End(); }
  bool OnCursorChange(CefRefPtr<CefBrowser>, CefCursorHandle, cef_cursor_type_t type, const CefCursorInfo&) override {
    const std::lock_guard lock(frame_->mutex); frame_->cursor = CursorName(type); return true;
  }
  // A link for a new tab or window is a tab of Sol; only when the person clicked it.
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString& url, const CefString&,
      cef_window_open_disposition_t, bool user_gesture, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&,
      CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override { OpenTab(url, user_gesture); return true; }
  bool OnOpenURLFromTab(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString& url, cef_window_open_disposition_t, bool user_gesture) override {
    OpenTab(url, user_gesture); return true;
  }
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
  void OnAudibleStateChange(CefRefPtr<CefBrowser>, bool audible) override {
    { const std::lock_guard lock(frame_->mutex); frame_->audible = audible; }
    Audible(audible);
  }
  void OnMediaSessionChanged(CefRefPtr<CefBrowser>, CefRefPtr<CefDictionaryValue> info) override {
    position_ = ReadSessionPosition(info);
    GoOn(info && info->GetSize() && info->GetBool("playing"));
    const std::lock_guard lock(frame_->mutex);
    frame_->session = info && info->GetSize() > 0;
    frame_->playing = frame_->session && info->GetBool("playing");
    frame_->title = frame_->session ? info->GetString("title").ToString().substr(0, 240) : "";
    frame_->artist = frame_->session ? info->GetString("artist").ToString().substr(0, 240) : "";
    frame_->previous = frame_->next = false;
    const auto actions = frame_->session ? info->GetList("actions") : nullptr;
    for (size_t i = 0; actions && i < actions->GetSize(); ++i) {
      frame_->previous |= actions->GetString(i) == "previoustrack"; frame_->next |= actions->GetString(i) == "nexttrack";
    }
  }
#endif

  void Event(CefRefPtr<CefDictionaryValue> data) {
    if (!browser_ || stopping_) return;
    const auto host = browser_->GetHost();
    const auto kind = Text(data, "k");
    const int held = static_cast<int>(Number(data, "m"));
    const uint32_t keys = ((held & 1) ? EVENTFLAG_SHIFT_DOWN : 0) | ((held & 2) ? EVENTFLAG_CONTROL_DOWN : 0) | ((held & 4) ? EVENTFLAG_ALT_DOWN : 0);
    if (kind == "focus") { host->SetFocus(data->GetBool("on")); return; }
    if (kind == "text") {
      const auto text = Text(data, "s");
      if (!text.empty() && text.size() <= 4096) host->ImeCommitText(text, CefRange::InvalidRange(), 0);
      return;
    }
    if (kind == "key") {
      CefKeyEvent key;
      key.modifiers = keys;
      const int code = std::clamp(static_cast<int>(Number(data, "code")), 0, 255);
      const auto name = data->GetType("key") == VTYPE_STRING ? data->GetString("key").ToString16() : std::u16string{};
      const bool down = data->GetBool("down");
      key.windows_key_code = code;
      key.native_key_code = static_cast<int>((MapVirtualKeyW(static_cast<UINT>(code), MAPVK_VK_TO_VSC) << 16) | 1);
      key.type = down ? KEYEVENT_RAWKEYDOWN : KEYEVENT_KEYUP;
      host->SendKeyEvent(key);
      const char16_t letter = name.size() == 1 ? name[0] : code == VK_RETURN ? u'\r' : u'\0';
      // Ctrl or Alt alone make a shortcut; both together are AltGr, which types.
      if (down && letter && ((keys & EVENTFLAG_CONTROL_DOWN) != 0) == ((keys & EVENTFLAG_ALT_DOWN) != 0)) {
        key.type = KEYEVENT_CHAR; key.modifiers = keys & EVENTFLAG_SHIFT_DOWN;
        key.windows_key_code = letter; key.character = key.unmodified_character = letter;
        host->SendKeyEvent(key);
      }
      return;
    }
    CefMouseEvent mouse;
    mouse.x = static_cast<int>(std::lround((region_.x + Number(data, "x")) * zoom_)); mouse.y = static_cast<int>(std::lround((region_.y + Number(data, "y")) * zoom_));
    const int button = std::clamp(static_cast<int>(Number(data, "b")), 0, 2), buttons = static_cast<int>(Number(data, "h"));
    mouse.modifiers = keys | ((buttons & 1) ? EVENTFLAG_LEFT_MOUSE_BUTTON : 0) | ((buttons & 2) ? EVENTFLAG_RIGHT_MOUSE_BUTTON : 0) |
                      ((buttons & 4) ? EVENTFLAG_MIDDLE_MOUSE_BUTTON : 0);
    if (kind == "wheel") host->SendMouseWheelEvent(mouse, static_cast<int>(-Number(data, "dx")), static_cast<int>(-Number(data, "dy")));
    else if (kind == "move" || kind == "leave") host->SendMouseMoveEvent(mouse, kind == "leave");
    else if ((kind == "down" || kind == "up") && button != 2) {  // No page menu: there is no window to show it in.
      host->SendMouseClickEvent(mouse, button == 1 ? MBT_MIDDLE : MBT_LEFT, kind == "up", std::clamp(static_cast<int>(Number(data, "c")), 1, 3));
    }
  }
  void Media(const std::string& action) {
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
    if (!browser_ || stopping_) return;
    browser_->GetHost()->MediaSessionAction(action);
    if (action != "play" && action != "pause") return;
    // The engine only runs the page's own handler for it; a page without one gets it from its players (docs/cef-patches.md).
    wanted_ = action == "play";
    Later(400, [](LivePage& self) {
      { const std::lock_guard lock(self.frame_->mutex); if (self.frame_->playing == self.wanted_) return; }
      std::vector<CefString> frames;
      self.browser_->GetFrameIdentifiers(frames);
      for (const auto& id : frames) if (const auto frame = self.browser_->GetFrameByIdentifier(id)) frame->ExecuteJavaScript(self.wanted_ ?
          "[...document.querySelectorAll('audio,video')].find(e=>e.paused&&!e.ended&&e.currentTime>0)?.play().catch(()=>{})" :
          "document.querySelectorAll('audio,video').forEach(e=>e.pause())", "", 0);
    });
#endif
  }
  // The last frame, BGRA as PixelsPng takes it; empty before the page was at its place.
  std::string LastFrame(int& width, int& height) const {
    const std::lock_guard lock(frame_->mutex);
    if (!frame_->seq) return {};
    width = frame_->width; height = frame_->height;
    std::string pixels = frame_->pixels;
    for (size_t i = 0; i + 3 < pixels.size(); i += 4) std::swap(pixels[i], pixels[i + 2]);
    return pixels;
  }
  void Report(const EaselMediaPlace& media) const {
    const auto state = state_.lock();
    if (!state || !state->probe) return;
    auto data = CefDictionaryValue::Create();
    data->SetInt("painted", painted_); data->SetInt("same", same_);
    data->SetDouble("at", media.at); data->SetDouble("duration", media.duration);
    state->Record("easel_live_ended", data);
  }
  EaselMediaPlace MediaPlace() const {
    if (resume_.at > 0) return resume_;  // It was not played this time.
    if (!position_.known || position_.duration <= 0) return {};
    bool playing;
    { const std::lock_guard lock(frame_->mutex); playing = frame_->playing; }
    const double at = SessionPositionAt(position_, playing, SessionNow()).time;
    return at < kLeastPlace || at > position_.duration - kLeastPlace ? EaselMediaPlace{} : EaselMediaPlace{at, position_.duration};
  }
  std::string Title() const {
    const auto entry = browser_ ? browser_->GetHost()->GetVisibleNavigationEntry() : nullptr;
    return entry ? entry->GetTitle().ToString() : std::string{};
  }
  void Stop() {
    if (stopping_) return;
    stopping_ = true;
    Close();
  }

 private:
  void Close() {
    // Never from inside one of the page's own events (easel_page.cpp).
    if (browser_) CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page) { page->GetHost()->CloseBrowser(true); }, browser_));
  }
  void End() {
    { const std::lock_guard lock(frame_->mutex); frame_->ended = true; }
    Stop();
  }
  void Scroll() {
    browser_->GetMainFrame()->ExecuteJavaScript("scrollTo({left:" + std::to_string(region_.scroll_x) + ",top:" + std::to_string(region_.scroll_y) +
                                                ",behavior:'instant'})", "", 0);
  }
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
  // Back to where the player was, once it plays the same thing: an ad before it has another length.
  void GoOn(bool playing) {
    if (!(resume_.at > 0) || !playing || !position_.known || std::abs(position_.duration - resume_.duration) > 1) return;
    const double at = std::exchange(resume_, {}).at;
    if (std::abs(position_.position - at) > 3) browser_->GetHost()->MediaSessionSeekTo(at);
  }
#endif
  void OpenTab(const CefString& url, bool user_gesture) {
    const auto state = state_.lock();
    if (state && state->workspace && user_gesture && HasWebScheme(url.ToString())) state->workspace->OpenLink(url.ToString(), true);
  }
  // The board's tab shows that it plays.
  void Audible(bool audible) {
    if (const auto state = state_.lock()) SetFrameAudible(state, frame_->board, "easel-" + std::to_string(live_), audible);
  }
  void Later(int ms, void (*work)(LivePage&)) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<LivePage> self, void (*work)(LivePage&)) {
      if (self->browser_ && !self->stopping_) work(*self);
    }, CefRefPtr<LivePage>(this), work), ms);
  }
  // A board that is not on screen asks for no frames: its pages stop painting; their sound goes on.
  void Tick() {
    const bool unseen = GetTickCount64() - frame_->asked > kUnseenMs;
    if (unseen != hidden_ && placed_) { hidden_ = unseen; browser_->GetHost()->WasHidden(hidden_); }
    Later(hidden_ ? 100 : 500, [](LivePage& self) { self.Tick(); });
  }

  std::weak_ptr<State> state_;
  const int live_;
  EaselRegion region_;
  EaselMediaPlace resume_;
  SessionPosition position_;
  float scale_;
  std::shared_ptr<Frame> frame_;
  CefRefPtr<CefBrowser> browser_;
  double zoom_ = 1;
  int painted_ = 0, same_ = 0;
  bool placing_ = false, placed_ = false, hidden_ = false, stopping_ = false, popup_open_ = false, wanted_ = false;
  CefRect popup_rect_;
  std::string popup_;
  int popup_width_ = 0, popup_height_ = 0;
  IMPLEMENT_REFCOUNTING(LivePage);
};

std::map<int, CefRefPtr<LivePage>>& Pages() { static auto* pages = new std::map<int, CefRefPtr<LivePage>>; return *pages; }

void LivePage::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  browser_ = nullptr;
  Audible(false);
  { const std::lock_guard lock(frame_->mutex); frame_->ended = true; frame_->pixels.clear(); }
  const CefRefPtr<LivePage> self(this);  // The list may hold the last reference.
  Pages().erase(live_);
  if (const auto s = state_.lock()) {
    s->browsers.erase(browser->GetIdentifier());
    if (s->window_close) s->window_close->OnClosed(browser->GetIdentifier());
    if (!s->window && s->browsers.empty()) QuitIfLastWindow(s);
  }
}

CefRefPtr<LivePage> Page(int board, int live) {
  const auto found = Pages().find(live);
  return found != Pages().end() && found->second->board() == board ? found->second : nullptr;
}
}  // namespace

int StartLiveEasel(const std::shared_ptr<State>& state, int board, const EaselRegion& region, EaselMediaPlace media, int& code) {
  static int last = 0;
  if (Pages().size() >= kMaxLiveEasels) { code = 429; return 0; }
  const auto profile = state->session && state->session->profiles ? state->session->profiles->Get(state, region.profile) : nullptr;
  if (!profile || !profile->context) { code = 404; return 0; }
  const int live = ++last;
  const auto frame = std::make_shared<Frame>(board);
  const float scale = state->window ? std::clamp(state->window->GetDisplay()->GetDeviceScaleFactor(), 1.f, 2.f) : 1.f;
  Pages()[live] = new LivePage(state, live, region, media, scale, frame);
  { const std::lock_guard lock(frames_mutex); Frames()[live] = frame; }
  profile->WhenReady([weak = std::weak_ptr<State>(state), live, url = region.url, context = profile->context] {
    const auto state = weak.lock();
    const auto found = Pages().find(live);
    if (found == Pages().end()) return;  // Stopped before the profile was ready.
    CefWindowInfo window;
    window.SetAsWindowless(nullptr);
    window.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
    CefBrowserSettings settings;
    settings.windowless_frame_rate = kFps;
    settings.background_color = CefColorSetARGB(255, 255, 255, 255);
    if (!state || !state->window || !CefBrowserHost::CreateBrowser(window, found->second, url, settings, nullptr, context)) {
      const std::lock_guard lock(frames_mutex);
      if (const auto frame = Frames().find(live); frame != Frames().end()) { const std::lock_guard inner(frame->second->mutex); frame->second->ended = true; }
      Pages().erase(live);
    }
  });
  code = 0;
  return live;
}

bool SendLiveEasel(int board, int live, CefRefPtr<CefListValue> events) {
  const auto page = Page(board, live);
  if (!page) return false;
  for (size_t i = 0; i < events->GetSize(); ++i) if (events->GetType(i) == VTYPE_DICTIONARY) page->Event(events->GetDictionary(i));
  return true;
}
bool LiveEaselMedia(int board, int live, const std::string& action) {
  const auto page = Page(board, live);
  if (!page || (action != "play" && action != "pause" && action != "previoustrack" && action != "nexttrack")) return false;
  page->Media(action);
  return true;
}
bool StopLiveEasel(int board, int live, std::function<void(EaselRegionPicture)> done) {
  const auto page = Page(board, live);
  if (!page) return false;
  int width = 0, height = 0;
  auto pixels = page->LastFrame(width, height);
  const auto title = page->Title();
  const auto media = page->MediaPlace();
  page->Report(media);
  page->Stop();
  { const std::lock_guard lock(frames_mutex); Frames().erase(live); }
  CefPostTask(TID_FILE_USER_BLOCKING, base::BindOnce([](std::string pixels, int width, int height, std::string title, EaselMediaPlace media, std::function<void(EaselRegionPicture)> done) {
    auto png = pixels.empty() ? std::nullopt : PixelsPng(std::move(pixels), static_cast<unsigned>(width), static_cast<unsigned>(height));
    EaselRegionPicture result{png ? 0 : 504, png ? std::move(*png) : std::string{}, std::move(title), media};
    CefPostTask(TID_UI, base::BindOnce([](std::function<void(EaselRegionPicture)> done, EaselRegionPicture result) { done(std::move(result)); },
                                       std::move(done), std::move(result)));
  }, std::move(pixels), width, height, title, media, std::move(done)));
  return true;
}
void StopLiveEasels(int board) {
  std::vector<int> ended;
  for (const auto& [live, page] : Pages()) if (page->board() == board) ended.push_back(live);
  for (const int live : ended) if (const auto page = Page(board, live)) page->Stop();
  const std::lock_guard lock(frames_mutex);
  std::erase_if(Frames(), [board](const auto& entry) { return entry.second->board == board; });
}

std::shared_ptr<const std::string> EaselLiveFrame(int board, const std::string& path) {
  if (!path.starts_with(kFramePath)) return nullptr;
  const char* at = path.data() + kFramePath.size();
  const char* const end = path.data() + path.size();
  int live = 0; unsigned seen = 0;
  const auto first = std::from_chars(at, end, live);
  if (first.ec != std::errc{} || first.ptr == end || *first.ptr != '/') return nullptr;
  const auto second = std::from_chars(first.ptr + 1, end, seen);
  if (second.ec != std::errc{} || second.ptr != end) return nullptr;
  std::shared_ptr<Frame> frame;
  {
    const std::lock_guard lock(frames_mutex);
    const auto found = Frames().find(live);
    if (found == Frames().end() || found->second->board != board) return nullptr;
    frame = found->second;
  }
  frame->asked = GetTickCount64();
  const std::lock_guard lock(frame->mutex);
  auto state = CefDictionaryValue::Create();
  state->SetInt("seq", static_cast<int>(frame->seq)); state->SetInt("width", frame->width); state->SetInt("height", frame->height);
  state->SetString("cursor", frame->cursor); state->SetString("title", frame->title); state->SetString("artist", frame->artist);
  state->SetBool("session", frame->session); state->SetBool("playing", frame->playing); state->SetBool("previous", frame->previous);
  state->SetBool("next", frame->next); state->SetBool("audible", frame->audible); state->SetBool("ended", frame->ended);
  auto value = CefValue::Create(); value->SetDictionary(state);
  const auto json = CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  auto body = std::make_shared<std::string>();
  const bool fresh = frame->seq != seen && !frame->pixels.empty();
  body->reserve(4 + json.size() + (fresh ? frame->pixels.size() : 0));
  for (int shift = 0; shift < 32; shift += 8) body->push_back(static_cast<char>((json.size() >> shift) & 0xff));
  body->append(json);
  if (fresh) body->append(frame->pixels);
  return body;
}
}  // namespace red
