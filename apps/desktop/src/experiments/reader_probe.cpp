#include "experiments/reader_probe.h"
#include <windows.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "app/preferences.h"
#include "app/session.h"
#include "reader/reader_mode.h"
#include "windows/panel_popup.h"
#include "workspace/controller.h"
namespace red {
namespace {
namespace fs = std::filesystem;
enum Step { kFrameTree = 1, kWorld, kExtract, kIsolation, kPageCheck, kShot, kStyleCheck };
constexpr char kIsolationCheck[] =
    "[typeof solReader, typeof DOMPurify, typeof Readability, typeof isProbablyReaderable].join(',')";

std::string ReadText(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text; text << in.rdbuf();
  return text.str();
}
fs::path ScriptPath() {
  wchar_t executable[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, executable, MAX_PATH);
  return fs::path(executable).parent_path() / "ui" / "reader" / "extract.js";
}
CefRefPtr<CefDictionaryValue> Details(const std::shared_ptr<State>& state) {
  auto data = CefDictionaryValue::Create();
  data->SetInt("index", state->reader_index);
  data->SetString("url", state->reader_urls[state->reader_index]);
  return data;
}
void Send(const std::shared_ptr<State>& state, const char* method, CefRefPtr<CefDictionaryValue> params, Step step) {
  if (!state->reader_page) return;
  const int id = state->reader_page->GetHost()->ExecuteDevToolsMethod(0, method, params);
  if (id) { state->reader_calls[id] = step; state->reader_sent = std::chrono::steady_clock::now(); }
}
void Next(const std::shared_ptr<State>& state);
void Watch(const std::shared_ptr<State>& state) {
  const int generation = ++state->reader_generation;
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, int generation) {
    const auto state = weak.lock();
    if (!state || state->reader_done || state->reader_generation != generation) return;
    auto data = Details(state); data->SetString("error", "timeout");
    state->Record("reader_probe_page", data);
    Next(state);
  }, std::weak_ptr<State>(state), generation), 30000);
}
void Fail(const std::shared_ptr<State>& state, const std::string& error) {
  if (state->reader_urls.empty()) {  // The toggle scenario: report and go on.
    auto data = CefDictionaryValue::Create(); data->SetString("error", error.substr(0, 300));
    state->Record("reader_probe_error", data);
    return;
  }
  auto data = Details(state); data->SetString("error", error.substr(0, 300));
  state->Record("reader_probe_page", data);
  Next(state);
}
void Next(const std::shared_ptr<State>& state) {
  state->reader_calls.clear();
  state->reader_busy = false;
  if (++state->reader_index >= static_cast<int>(state->reader_urls.size())) {
    ++state->reader_generation;
    state->reader_done = true;
    state->Record("reader_probe_done");
    return;
  }
  Watch(state);
  state->reader_page->GetMainFrame()->LoadURL(state->reader_urls[state->reader_index]);
}
// The article as a local file to look at, with every script blocked.
void Save(const std::shared_ptr<State>& state, CefRefPtr<CefDictionaryValue> article) {
  if (state->evidence_directory.empty()) return;
  std::ofstream out(state->evidence_directory / ("reader-" + std::to_string(state->reader_index) + ".html"), std::ios::binary);
  out << "<!doctype html><meta charset=utf-8><meta http-equiv=Content-Security-Policy content=\"script-src 'none'; object-src 'none'\">"
         "<style>body{max-width:42em;margin:2em auto;font:18px/1.6 Georgia,serif;padding:0 1em}img{max-width:100%;height:auto}</style>"
      << article->GetString("content").ToString();
}
class Observer final : public CefDevToolsMessageObserver {
 public:
  explicit Observer(std::weak_ptr<State> state) : state_(std::move(state)) {}
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int message_id, bool success, const void* bytes, size_t size) override {
    const auto state = state_.lock();
    if (!state || state->reader_done) return;
    const auto call = state->reader_calls.find(message_id);
    if (call == state->reader_calls.end()) return;
    const auto step = call->second;
    state->reader_calls.erase(call);
    const std::string reply(static_cast<const char*>(bytes), size);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state->reader_sent).count();
    if (!success) { Fail(state, "step " + std::to_string(step) + ": " + reply); return; }
    const auto parsed = CefParseJSON(reply, JSON_PARSER_RFC);
    const auto result = parsed ? parsed->GetDictionary() : nullptr;
    if (!result) { Fail(state, "unparsed reply"); return; }
    switch (step) {
      case kFrameTree: {
        const auto tree = result->GetDictionary("frameTree");
        const auto frame = tree ? tree->GetDictionary("frame") : nullptr;
        if (!frame) { Fail(state, "no frame tree"); return; }
        auto params = CefDictionaryValue::Create();
        params->SetString("frameId", frame->GetString("id"));
        params->SetString("worldName", "sol-reader");
        params->SetBool("grantUniveralAccess", false);
        Send(state, "Page.createIsolatedWorld", params, kWorld);
        return;
      }
      case kWorld: {
        if (!result->HasKey("executionContextId")) { Fail(state, "no isolated world"); return; }
        auto params = CefDictionaryValue::Create();
        params->SetString("expression", state->reader_script + "\n;solReader.extract(true)");
        params->SetInt("contextId", result->GetInt("executionContextId"));
        params->SetBool("returnByValue", true);
        Send(state, "Runtime.evaluate", params, kExtract);
        return;
      }
      case kExtract: {
        const auto value = result->GetDictionary("result");
        if (result->HasKey("exceptionDetails") || !value || value->GetType("value") != VTYPE_STRING) {
          Fail(state, "extract threw: " + reply); return;
        }
        const auto json = value->GetString("value").ToString();
        const auto article = CefParseJSON(json, JSON_PARSER_RFC);
        const auto fields = article ? article->GetDictionary() : nullptr;
        if (!fields) { Fail(state, "extract returned no JSON"); return; }
        auto data = Details(state);
        data->SetDouble("evaluateMs", ms);
        data->SetInt("replyBytes", static_cast<int>(size));
        for (const char* key : {"readerable", "article"}) data->SetBool(key, fields->GetBool(key));
        for (const char* key : {"title", "byline", "siteName", "lang", "dir", "excerpt", "publishedTime"})
          data->SetString(key, fields->GetString(key).ToString().substr(0, 200));
        for (const char* key : {"length", "checkMs", "parseMs", "sanitizeMs"})
          data->SetDouble(key, fields->GetType(key) == VTYPE_INT ? fields->GetInt(key) : fields->GetDouble(key));
        const auto content = fields->GetString("content").ToString();
        data->SetInt("contentBytes", static_cast<int>(content.size()));
        for (const char* needle : {"<script", "onerror", "onclick", "javascript:", "<iframe", "<form", "<style", "<svg"})
          if (content.find(needle) != std::string::npos) data->SetBool(std::string("contains:") + needle, true);
        if (fields->GetBool("article")) Save(state, fields);
        state->reader_last = data;
        Send(state, "Runtime.evaluate", [] { auto p = CefDictionaryValue::Create(); p->SetString("expression", kIsolationCheck);
                                               p->SetBool("returnByValue", true); return p; }(), kIsolation);
        return;
      }
      case kPageCheck: {
        const auto value = result->GetDictionary("result");
        auto data = CefDictionaryValue::Create();
        data->SetString("dom", value && value->GetType("value") == VTYPE_STRING ? value->GetString("value") : CefString(reply.substr(0, 300)));
        state->Record("reader_probe_page_dom", data);
        return;
      }
      case kStyleCheck: {
        const auto value = result->GetDictionary("result");
        auto data = CefDictionaryValue::Create();
        data->SetString("style", value && value->GetType("value") == VTYPE_STRING ? value->GetString("value") : CefString(reply.substr(0, 300)));
        const auto saved = state->session && state->session->preferences ? state->session->preferences->Get().reader : ReaderSettings{};
        data->SetBool("saved", saved == ReaderSettings{"sans", 24, "wide", "loose", "sepia"});
        state->Record("reader_probe_style", data);
        return;
      }
      case kShot: {
        const auto png = CefBase64Decode(result->GetString("data"));
        if (png && !state->evidence_directory.empty()) {
          std::string image(png->GetSize(), '\0');
          png->GetData(image.data(), image.size(), 0);
          std::ofstream(state->evidence_directory / "reader-page.png", std::ios::binary) << image;
          state->Record("reader_probe_screenshot");
        }
        return;
      }
      case kIsolation: {
        const auto value = result->GetDictionary("result");
        auto data = state->reader_last ? state->reader_last : Details(state);
        data->SetString("mainWorld", value ? value->GetString("value") : CefString("?"));
        state->Record("reader_probe_page", data);
        state->reader_last = nullptr;
        Next(state);
        return;
      }
    }
  }
 private:
  std::weak_ptr<State> state_;
  IMPLEMENT_REFCOUNTING(Observer);
};

// --probe-reader=toggle: the real reader mode on the fixture article (--probe-url): enter, check the
// reader page, leave, then the fixture index page, which must stay as it is.
constexpr char kStyleScript[] =
    "JSON.stringify({theme: document.documentElement.dataset.theme, font: getComputedStyle(document.body).fontFamily, "
    "size: getComputedStyle(document.body).fontSize, leading: getComputedStyle(document.body).lineHeight, "
    "width: getComputedStyle(document.querySelector('main')).maxWidth, background: getComputedStyle(document.documentElement).backgroundColor})";
constexpr char kPageCheckScript[] =
    "JSON.stringify({scripts: document.scripts.length, handlers: [...document.querySelectorAll('*')].filter(e => [...e.attributes]"
    ".some(a => a.name.startsWith('on'))).length, frames: document.querySelectorAll('iframe,frame,object,embed').length, "
    "forms: document.querySelectorAll('form,input,button').length, svg: document.querySelectorAll('svg').length, "
    "jsLinks: [...document.links].filter(a => !/^https?:/.test(a.href)).length, title: document.title, "
    "h1: document.querySelector('h1')?.textContent, meta: document.querySelector('.meta')?.textContent, "
    "site: document.querySelector('.site')?.textContent, text: document.body.innerText.length, "
    "background: getComputedStyle(document.documentElement).backgroundColor})";
void Later(const std::shared_ptr<State>& state, int ms, void (*work)(const std::shared_ptr<State>&)) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, void (*work)(const std::shared_ptr<State>&)) {
    if (const auto state = weak.lock(); state && !state->reader_done) work(state);
  }, std::weak_ptr<State>(state), work), ms);
}
CefRefPtr<CefDictionaryValue> AddressBar(const std::shared_ptr<State>& state) {
  auto data = CefDictionaryValue::Create();
  const auto snapshot = state->workspace ? state->workspace->Snapshot() : nullptr;
  data->SetString("pageUrl", state->reader_page->GetMainFrame()->GetURL().ToString().substr(0, 120));
  data->SetString("addressBar", snapshot ? snapshot->GetString("url") : CefString());
  data->SetBool("reader", snapshot && snapshot->GetBool("reader"));
  data->SetBool("canGoBack", state->reader_page->CanGoBack());
  return data;
}
void OnToggleLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  if (state->reader_index < 0) {
    if (!url.ends_with("/article")) return;
    state->reader_page = page;
    state->reader_observer = page->GetHost()->AddDevToolsMessageObserver(new Observer(state));
    state->reader_index = 0;
    Later(state, 2500, [](const std::shared_ptr<State>& s) { s->Record("reader_probe_enter"); ToggleReaderMode(s); });
    Later(state, 40000, [](const std::shared_ptr<State>& s) { s->Record("reader_probe_timeout"); s->reader_done = true; });
    return;
  }
  if (page->GetIdentifier() != state->reader_page->GetIdentifier()) return;
  if (state->reader_index == 0 && IsReaderUrl(url)) {
    state->reader_index = 1;
    Later(state, 1200, [](const std::shared_ptr<State>& s) {
      s->Record("reader_probe_reader", AddressBar(s));
      auto check = CefDictionaryValue::Create(); check->SetString("expression", kPageCheckScript); check->SetBool("returnByValue", true);
      Send(s, "Runtime.evaluate", check, kPageCheck);
      // scripts/reader_experiment.py captures the window now: the default Sol theme, transparent.
      auto capture = CefDictionaryValue::Create(); capture->SetString("theme", "sol"); s->Record("reader_probe_capture", capture);
    });
    Later(state, 3000, [](const std::shared_ptr<State>& s) {
      // Reader settings, as the gear's popover changes them: the open page follows, and they are saved.
      ChangeReaderSettings(s, ReaderSettings{"sans", 24, "wide", "loose", "sepia"}, [weak = std::weak_ptr<State>(s)](const std::string& failure) {
        if (const auto state = weak.lock(); state && !failure.empty()) {
          auto data = CefDictionaryValue::Create(); data->SetString("error", failure); state->Record("reader_probe_error", data);
        }
      });
    });
    Later(state, 4000, [](const std::shared_ptr<State>& s) {
      auto capture = CefDictionaryValue::Create(); capture->SetString("theme", "sepia"); s->Record("reader_probe_capture", capture);
      auto style = CefDictionaryValue::Create(); style->SetString("expression", kStyleScript); style->SetBool("returnByValue", true);
      Send(s, "Runtime.evaluate", style, kStyleCheck);
      auto shot = CefDictionaryValue::Create(); shot->SetString("format", "png");
      Send(s, "Page.captureScreenshot", shot, kShot);
    });
    // The gear on the page: its link opens the reader settings popover, the page stays.
    Later(state, 5600, [](const std::shared_ptr<State>& s) {
      auto click = CefDictionaryValue::Create();
      click->SetString("expression", "document.querySelector('a.gear').click()"); click->SetBool("userGesture", true);
      s->reader_page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", click);
    });
    Later(state, 6800, [](const std::shared_ptr<State>& s) {
      auto data = AddressBar(s);
      data->SetBool("panelOpen", s->panel_popup && s->panel_popup->is_open());
      data->SetString("panelKind", s->panel_popup ? s->panel_popup->kind() : std::string());
      s->Record("reader_probe_gear", data);
      if (s->panel_popup) s->panel_popup->Hide(false);
    });
    Later(state, 7600, [](const std::shared_ptr<State>& s) { s->Record("reader_probe_leave"); ToggleReaderMode(s); });
  } else if (state->reader_index == 1 && url.ends_with("/article")) {
    state->reader_index = 2;
    Later(state, 1200, [](const std::shared_ptr<State>& s) {
      s->Record("reader_probe_back", AddressBar(s));
      // The article again: a website without its own background must be opaque white, not transparent.
      auto capture = CefDictionaryValue::Create(); capture->SetString("theme", "back"); s->Record("reader_probe_capture", capture);
      auto index = s->reader_page->GetMainFrame()->GetURL().ToString();
      index.replace(index.rfind("/article"), 8, "/index");
      s->reader_page->GetMainFrame()->LoadURL(index);
    });
  } else if (state->reader_index == 2 && url.ends_with("/index")) {
    state->reader_index = 3;
    Later(state, 2500, [](const std::shared_ptr<State>& s) { s->Record("reader_probe_enter_index"); ToggleReaderMode(s); });
    Later(state, 6000, [](const std::shared_ptr<State>& s) {
      s->Record("reader_probe_index_after", AddressBar(s));
      s->reader_done = true;
      s->Record("reader_probe_done");
    });
  }
}
}  // namespace

void OnReaderProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  if (!state->reader_probe || state->reader_done) return;
  if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-reader") == "toggle") { OnToggleLoad(state, page, url); return; }
  if (state->reader_busy || !url.starts_with("http")) return;
  if (state->reader_index < 0) {
    const auto list = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-reader").ToWString();
    std::istringstream lines(ReadText(fs::path(list)));
    for (std::string line; std::getline(lines, line);) {
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
      if (!line.empty()) state->reader_urls.push_back(line);
    }
    state->reader_script = ReadText(ScriptPath());
    auto data = CefDictionaryValue::Create();
    data->SetInt("pages", static_cast<int>(state->reader_urls.size()));
    data->SetInt("scriptBytes", static_cast<int>(state->reader_script.size()));
    state->Record("reader_probe_started", data);
    if (state->reader_urls.empty() || state->reader_script.empty()) { state->reader_done = true; state->exit_code = 2; return; }
    state->reader_page = page;
    state->reader_observer = page->GetHost()->AddDevToolsMessageObserver(new Observer(state));
    state->reader_index = 0;
    Watch(state);
  }
  if (page->GetIdentifier() != state->reader_page->GetIdentifier()) return;
  state->reader_busy = true;
  // Let late content (client-side rendering, lazy text) arrive first.
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, int generation) {
    const auto state = weak.lock();
    if (!state || state->reader_done || state->reader_generation != generation) return;
    Send(state, "Page.getFrameTree", nullptr, kFrameTree);
  }, std::weak_ptr<State>(state), state->reader_generation), 2500);
}
}  // namespace red
