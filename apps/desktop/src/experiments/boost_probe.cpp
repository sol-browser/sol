#include "experiments/boost_probe.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/cef_devtools_message_observer.h"
#include "include/wrapper/cef_closure_task.h"
#include "app/session.h"
#include "site/boost_store.h"
#include "trust_policy.h"
#include "windows/boosts.h"
#include "windows/image_scale.h"
#include <windows.h>
#include <cstring>
#include "windows/boost_window.h"
#include <chrono>
#include <filesystem>
namespace red {
namespace {
// A constructed stylesheet needs no <style> element, so no style-src decision applies to it.
constexpr char kBoostScript[] =
    "(() => { let error = null; try { const sheet = new CSSStyleSheet(); sheet.replaceSync('h1 { color: rgb(255, 0, 0) !important }');"
    " document.adoptedStyleSheets = [...document.adoptedStyleSheets, sheet]; } catch (e) { error = String(e); }"
    " addEventListener('DOMContentLoaded', () => { const h = document.querySelector('h1');"
    " console.info('RED_BOOST:' + JSON.stringify({ path: location.pathname, top: window === top,"
    " color: h ? getComputedStyle(h).color : null, error })); }); })();";
std::string Origin(const std::string& url) {
  const auto scheme = url.find("://");
  const auto slash = scheme == std::string::npos ? std::string::npos : url.find('/', scheme + 3);
  return slash == std::string::npos ? url : url.substr(0, slash);
}
void Navigate(CefRefPtr<CefBrowser> page, const std::string& url, int delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page, std::string url) {
    page->GetMainFrame()->LoadURL(url);
  }, page, url), delay_ms);
}
// Records the outcome of the registration call (success flag, short reply).
class Observer final : public CefDevToolsMessageObserver {
 public:
  explicit Observer(std::weak_ptr<State> state) : state_(std::move(state)) {}
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int, bool success, const void* data, size_t size) override {
    if (auto state = state_.lock()) {
      auto details = CefDictionaryValue::Create(); details->SetBool("success", success);
      details->SetString("reply", std::string(static_cast<const char*>(data), std::min<size_t>(size, 200)));
      state->Record("boost_cdp_result", details);
    }
  }
 private:
  std::weak_ptr<State> state_;
  IMPLEMENT_REFCOUNTING(Observer);
};
void Read(CefRefPtr<CefBrowser> page, const char* step, int delay_ms) {
  const std::string expression = std::string("console.info('RED_BOOST:' + JSON.stringify({ path: '") + step +
      "', top: true, color: getComputedStyle(document.querySelector('h1')).color }))";
  CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page, std::string expression) {
    auto params = CefDictionaryValue::Create(); params->SetString("expression", expression);
    page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", params);
  }, page, expression), delay_ms);
}
void SetBoost(const std::shared_ptr<State>& state, bool enabled) {
  std::string error;
  // One named Boost, switched on and off as the site panel does.
  state->session->boosts->Put("localhost", BoostEntry{"0123456789abcdef", "Probe", Boost{true, "h1 { color: rgb(0, 128, 0) !important }"}}, enabled, error);
  if (!enabled) state->session->boosts->SetActive("localhost", "");
  auto data = CefDictionaryValue::Create(); data->SetString("error", SaveBoosts(*state->session));
  state->Record("boost_saved", data);
  RefreshBoosts(*state->session);
}
void Click(CefRefPtr<CefBrowser> page, int x, int y) {
  for (const char* type : {"mouseMoved", "mousePressed", "mouseReleased"}) {
    auto params = CefDictionaryValue::Create(); params->SetString("type", type); params->SetDouble("x", x); params->SetDouble("y", y);
    if (std::string(type) != "mouseMoved") { params->SetString("button", "left"); params->SetInt("clickCount", 1); }
    page->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", params);
  }
}
// Start the mode in the real editor, then click a number inside the page's closed shadow root.
void ClickPickNumber(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page,
                     std::string mode, int number, int delay) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, std::string mode) {
    const auto state = weak.lock();
    if (!state) return;
    const auto editor = state->browsers.find(state->boost_id.load());
    if (editor == state->browsers.end()) return;
    const auto frame = editor->second->GetMainFrame();
    if (frame && IsBoostUi(editor->first, state->boost_id, frame->IsMain(), frame->GetURL().ToString()))
      frame->ExecuteJavaScript("document.querySelector('button[data-mode=" + mode + "]')?.click()", frame->GetURL(), 0);
  }, std::weak_ptr<State>(state), std::move(mode)), delay);
  CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page, int number) {
    const auto view = CefBrowserView::GetForBrowser(page);
    if (view) Click(page, 27 + 36 * (number - 1), view->GetSize().height - 25);
  }, page, number), delay + 600);
}
void PickLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  if (state->boost_phase) return;
  state->boost_phase = 1;
  ShowBoostEditor(state, page);
  const bool started = StartBoostPick(*state->session, page->GetIdentifier(), "zap", [weak = std::weak_ptr<State>(state), page](CefRefPtr<CefDictionaryValue> pick) {
    const auto state = weak.lock(); if (!state || state->boost_done) return;
    const auto selector = pick->GetString("selector").ToString();
    state->boost_seen["selector"] = selector;
    // What the editor does with a pick (BoostWindow::Picked/AddPick): picture, scatter, save; then a look at the page.
    auto save = [weak, page, selector](std::string image) {
      const auto state = weak.lock(); if (!state || state->boost_done) return;
      state->boost_seen["image"] = std::to_string(image.size());
      // The picture's size from its PNG header (width and height at bytes 16..23).
      if (const auto comma = image.find(','); comma != std::string::npos) {
        if (const auto head = CefBase64Decode(image.substr(comma + 1, 44)); head && head->GetSize() >= 24) {
          unsigned char bytes[24] = {}; head->GetData(bytes, 24, 0);
          const auto at = [&](int i) { return (bytes[i] << 24) | (bytes[i + 1] << 16) | (bytes[i + 2] << 8) | bytes[i + 3]; };
          state->boost_seen["picture"] = std::to_string(at(16)) + "x" + std::to_string(at(20));
        }
      }
      if (!image.empty() && state->boost_scatter) {
        state->boost_scatter->image = std::move(image); state->boost_scatter->selector = selector;
        state->boost_scatter->url = page->GetMainFrame()->GetURL().ToString();
        state->boost_scatter->stamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        PlayBoostScatter(*state->session, page->GetIdentifier(), BoostScatterScript(*state->boost_scatter));
      }
      std::string error; red::Boost boost; boost.zaps = {selector};
      boost.focus = {"h1", selector}; boost.focus_labels = {"Heading", "Ad"};
      const auto id = state->session->boosts->NewId();
      state->boost_seen["saved"] = std::to_string(state->session->boosts->Put("localhost", BoostEntry{id, "", boost}, true, error));
      RefreshBoosts(*state->session);
      StopBoostPick(*state->session, page->GetIdentifier());
      ShowBoostEditor(state, page, id);
      // Mid-scatter: the overlay is up and the element already hidden by the Zap; after it: all gone.
      auto look = [](CefRefPtr<CefBrowser> page, const char* expression, int delay) {
        CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page, std::string expression) {
          auto params = CefDictionaryValue::Create(); params->SetString("expression", expression);
          page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", params);
        }, page, std::string(expression)), delay);
      };
      look(page, "console.info('RED_BOOST:' + JSON.stringify({ path: 'scatter', top: true, overlay: !!document.querySelector('red-boost-scatter'),"
                 " ad: getComputedStyle(document.getElementById('ad')).display, calm: matchMedia('(prefers-reduced-motion: reduce)').matches }))", 350);
      look(page, "console.info('RED_BOOST:' + (document.getElementById('ad').style.removeProperty('display'), JSON.stringify({ path: 'hidden', top: true,"
                 " display: getComputedStyle(document.getElementById('ad')).display, h1: getComputedStyle(document.querySelector('h1')).display,"
                 " overlay: !!document.querySelector('red-boost-scatter') })))", 2600);
      ClickPickNumber(state, page, "zap", 1, 2900);
      look(page, "console.info('RED_BOOST:' + JSON.stringify({ path: 'unzap', top: true,"
                 " display: getComputedStyle(document.getElementById('ad')).display }))", 4100);
      ClickPickNumber(state, page, "focus", 2, 4400);
      look(page, "console.info('RED_BOOST:' + JSON.stringify({ path: 'picked',"
                 " display: getComputedStyle(document.getElementById('ad')).display, h1: getComputedStyle(document.querySelector('h1')).display,"
                 " bar: !!document.querySelector('red-boost-picker') }))", 5600);
    };
    double box[4] = {}, view[2] = {};
    const auto numbers = [&](const char* name, double* out, size_t count) {
      const auto list = pick->GetType(name) == VTYPE_LIST ? pick->GetList(name) : nullptr;
      if (!list || list->GetSize() != count) return false;
      for (size_t i = 0; i < count; ++i) out[i] = list->GetType(i) == VTYPE_INT ? list->GetInt(i) : list->GetDouble(i);
      return true;
    };
    state->boost_scatter = std::make_shared<BoostScatter>();
    const bool boxed = numbers("rect", box, 4) && numbers("view", view, 2);
    state->boost_seen["rect"] = boxed ? "true" : "false";
    std::copy(box, box + 4, state->boost_scatter->box);
    if (boxed && BoostScatterCrop(box, view[0], view[1], state->boost_scatter->crop))
      CaptureBoostArea(*state->session, page->GetIdentifier(), state->boost_scatter->crop, view[0], view[1], save);
    else save("");
  });
  state->boost_seen["started"] = started ? "true" : "false";
  // #ad is fixed at 100,100 (200x50) in the probe page.
  CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page) { Click(page, 150, 120); }, page), 1500);
}
// --probe-boost=dark: a Boost with dark mode on a white page, then off, then a return to the page. Each step reads one pixel of
// the page's background from a screenshot (Auto Dark Mode paints, it changes no computed style).
class Shot final : public CefDevToolsMessageObserver {
 public:
  Shot(std::weak_ptr<State> state, std::string step) : state_(std::move(state)), step_(std::move(step)) {}
  int id = 0;
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int message, bool success, const void* data, size_t size) override {
    if (message != id) return;
    std::string json(success ? std::string(static_cast<const char*>(data), size) : std::string());
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, std::string step, std::string json) {
      const auto state = weak.lock(); if (!state) return;
      std::string pixel = "none";
      const auto value = json.empty() ? nullptr : CefParseJSON(json, JSON_PARSER_RFC);
      const auto binary = value && value->GetType() == VTYPE_DICTIONARY ? CefBase64Decode(value->GetDictionary()->GetString("data")) : nullptr;
      if (binary && binary->GetSize()) {
        std::string png(binary->GetSize(), '\0'); binary->GetData(png.data(), png.size(), 0);
        if (const auto dib = PackedDib(png, 64ull * 1024 * 1024); dib && dib->size() > sizeof(BITMAPINFOHEADER)) {
          BITMAPINFOHEADER header; std::memcpy(&header, dib->data(), sizeof header);
          // Bottom-up BGRA rows; a point at 90% across and 85% down is page background on the probe page.
          const int x = header.biWidth * 9 / 10, y = std::abs(header.biHeight) * 85 / 100, row = std::abs(header.biHeight) - 1 - y;
          const auto at = sizeof(BITMAPINFOHEADER) + (static_cast<size_t>(row) * header.biWidth + x) * 4;
          if (at + 3 <= dib->size()) {
            const auto* p = reinterpret_cast<const unsigned char*>(dib->data()) + at;
            pixel = std::to_string(p[2]) + "," + std::to_string(p[1]) + "," + std::to_string(p[0]);
          }
        }
      }
      state->boost_seen[step] = pixel;
    }, state_, step_, std::move(json)));
  }
 private:
  std::weak_ptr<State> state_; std::string step_;
  IMPLEMENT_REFCOUNTING(Shot);
};
void TakeShot(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& step, int delay) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, CefRefPtr<CefBrowser> page, std::string step) {
    const auto state = weak.lock(); if (!state) return;
    CefRefPtr<Shot> shot = new Shot(state, step);
    state->boost_observer = page->GetHost()->AddDevToolsMessageObserver(shot);
    auto params = CefDictionaryValue::Create(); params->SetString("format", "png");
    shot->id = page->GetHost()->ExecuteDevToolsMethod(0, "Page.captureScreenshot", params);
  }, std::weak_ptr<State>(state), page, step), delay);
}
void DarkLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  if (state->boost_phase) return;
  state->boost_phase = 1;
  TakeShot(state, page, "plain", 600);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state) {
    std::string error; Boost night; night.look.dark = 1;
    state->session->boosts->Put("localhost", BoostEntry{"0123456789abcdef", "Night", night}, true, error);
    RefreshBoosts(*state->session);
  }, state), 1400);
  TakeShot(state, page, "dark", 2600);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state) {
    state->session->boosts->SetActive("localhost", ""); RefreshBoosts(*state->session);
  }, state), 3400);
  TakeShot(state, page, "off", 4600);
  // On again, away to a site without a Boost, off while the page waits in the back/forward cache, back.
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state, CefRefPtr<CefBrowser> page) {
    state->session->boosts->SetActive("localhost", "0123456789abcdef"); RefreshBoosts(*state->session);
    auto other = page->GetMainFrame()->GetURL().ToString();
    if (const auto host = other.find("localhost"); host != std::string::npos) Navigate(page, other.replace(host, 9, "127.0.0.1"), 800);
  }, state, page), 5400);
  TakeShot(state, page, "away", 7600);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state, CefRefPtr<CefBrowser> page) {
    state->session->boosts->SetActive("localhost", ""); RefreshBoosts(*state->session); page->GoBack();
  }, state, page), 8600);
  TakeShot(state, page, "back", 10000);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state) {
    auto data = CefDictionaryValue::Create();
    for (const auto& [key, value] : state->boost_seen) data->SetString(key, value);
    state->Record("boost_result", data); state->boost_done = true;
  }, state), 11600);
}
void StoreLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  if (!state->session || !state->session->boosts) return;
  const auto origin = Origin(url);
  switch (state->boost_phase) {
    case 0: state->boost_phase = 1; Read(page, "before", 300);
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state, CefRefPtr<CefBrowser> page) {
        SetBoost(state, true); Read(page, "live", 400);
        Navigate(page, state->boost_origin + "/second", 900);
      }, state, page), 800);
      state->boost_origin = origin; break;
    case 1: state->boost_phase = 2; Read(page, "navigated", 400);
      // A different site (a subdomain of the Boost's host): a new renderer process.
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state, CefRefPtr<CefBrowser> page) {
        auto origin = state->boost_origin; origin.replace(origin.find("localhost"), 9, "foo.localhost");
        Navigate(page, origin + "/cross", 0);
      }, state, page), 900); break;
    case 2: state->boost_phase = 3; Read(page, "cross", 400);
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state, CefRefPtr<CefBrowser> page) {
        SetBoost(state, false); Read(page, "disabled", 400);
      }, state, page), 900); break;
    default: break;
  }
}
}  // namespace
void OnBoostProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  if (!state->boost_probe || state->boost_done || !url.starts_with("http://")) return;
  if (state->boost_pick) { PickLoad(state, page); return; }
  if (state->boost_dark) { DarkLoad(state, page); return; }
  if (state->boost_store) { StoreLoad(state, page, url); return; }
  const auto origin = Origin(url);
  switch (state->boost_phase) {
    case 0: {
      state->boost_observer = page->GetHost()->AddDevToolsMessageObserver(new Observer(state));
      page->GetHost()->ExecuteDevToolsMethod(0, "Page.enable", nullptr);
      auto params = CefDictionaryValue::Create(); params->SetString("source", kBoostScript); params->SetString("worldName", "red-boost");
      page->GetHost()->ExecuteDevToolsMethod(0, "Page.addScriptToEvaluateOnNewDocument", params);
      state->boost_phase = 1; Navigate(page, url, 200);  // The same address again, now with the script registered.
      break;
    }
    case 1: state->boost_phase = 2; Navigate(page, origin + "/csp", 400); break;
    case 2: state->boost_phase = 3; Navigate(page, origin + "/second", 400); break;
    case 3: {
      state->boost_phase = 4;
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::shared_ptr<State> state) {
        auto data = CefDictionaryValue::Create();
        for (const auto& [key, value] : state->boost_seen) data->SetString(key, value);
        state->Record("boost_result", data);
        state->boost_done = true;
      }, state), 500);
      break;
    }
    default: break;
  }
}
void ObserveBoostProbe(const std::shared_ptr<State>& state, const std::string& message) {
  if (!state->boost_probe || state->boost_done || !message.starts_with("RED_BOOST:")) return;
  if (state->boost_pick && message.find("\"path\":\"scatter\"") != std::string::npos) { state->boost_seen["scatter"] = message.substr(10, 300); return; }
  if (state->boost_pick && message.find("\"path\":\"picked\"") != std::string::npos) {
    state->boost_seen["picked"] = message.substr(10, 300);
    auto data = CefDictionaryValue::Create();
    for (const auto& [key, value] : state->boost_seen) data->SetString(key, value);
    data->SetBool("editor", state->boost_id.load() > 0);
    state->Record("boost_result", data); state->boost_done = true; return;
  }
  if (state->boost_store && message.find("\"path\":\"disabled\"") != std::string::npos) {
    state->boost_seen["disabled:top"] = message.substr(10, 300);
    auto data = CefDictionaryValue::Create();
    for (const auto& [key, value] : state->boost_seen) data->SetString(key, value);
    data->SetBool("file", std::filesystem::exists(state->session->boosts_path));
    state->Record("boost_result", data); state->boost_done = true; return;
  }
  const auto body = message.substr(10, 300);
  const auto at = body.find("\"path\":\"");
  if (at == std::string::npos) return;
  const auto path = body.substr(at + 8);
  const auto name = path.substr(0, path.find('"')) + (body.find("\"top\":true") != std::string::npos ? ":top" : ":sub");
  state->boost_seen[name] = body;
}
}  // namespace red
