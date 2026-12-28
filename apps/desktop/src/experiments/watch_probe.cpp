#include "experiments/watch_probe.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <functional>
#include <iterator>
#include <utility>
#include <vector>
#include "app/session.h"
#include "easels/easel_quiet_page.h"
#include "experiments/easel_probe.h"
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "site/boost_store.h"
#include "windows/window_close.h"

namespace red {
namespace {
using Clock = std::chrono::steady_clock;
constexpr int kPollMs = 500;
constexpr int kStablePolls = 3;  // The same text this many times in a row.

double Ms(Clock::time_point since) { return std::chrono::duration<double, std::milli>(Clock::now() - since).count(); }

struct Job { std::string name, url, selector, hint; };
class Reading;
// UI thread. Dropped when the probe ends: no browser reference may outlive CefShutdown.
struct Run {
  std::weak_ptr<State> state;
  CefRefPtr<CefBrowser> tab;
  std::vector<Job> jobs;
  std::vector<size_t> quiet;  // Jobs still to be read without a window.
  size_t next_tab = 0, open = 0;
  bool tab_done = false, use_tab = true;
  double before_mib = 0, peak_mib = 0;
  int deadline_ms = 15000;  // For one page.
  size_t quiet_at_once = 4;
  size_t peak_open = 0;
  int polls = 0, foreground = 0;  // How often this process had the foreground window.
  CefRefPtr<Reading> tab_reading;
};
std::shared_ptr<Run> run;

void Later(int ms, std::function<void()> work) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> work) { if (run && !run->state.expired()) work(); }, std::move(work)), ms);
}

// The part of the Boosts picker that names an element, as it ships.
std::string SelectorScript() {
  const auto picker = BoostPicker("css");
  const auto from = picker.find("const ident="), to = picker.find("const words=");
  return from == std::string::npos || to == std::string::npos || to < from ? "" : picker.substr(from, to - from);
}

std::string ReadScript(const Job& job) {
  return "(()=>{" + SelectorScript() + "const S=" + JsString(job.selector) + ",H=" + JsString(job.hint) + R"JS(;
const norm=s=>(s||'').replace(/\s+/g,' ').trim();
const nav=performance.getEntriesByType('navigation')[0];
let e=null,count=0,error='';
try{const all=document.querySelectorAll(S||H);count=all.length;
e=S?all[0]:[...all].find(x=>x.getClientRects().length&&norm(x.innerText))}catch(x){error=String(x)}
const text=e?norm(e.innerText):'';
return JSON.stringify({found:!!e,count,error,text:text.slice(0,600),length:text.length,shown:!!(e&&e.getClientRects().length),
selector:e&&!S?selector(e):'',url:location.href,title:document.title.slice(0,160),status:nav?nav.responseStatus:0,
origin:performance.timeOrigin,ready:document.readyState,visibility:document.visibilityState,
body:norm(document.body&&document.body.innerText).slice(0,300),bodyLength:document.body?document.body.innerText.length:0})})())JS";
}

// Reads one job from one browser until its text has settled or the time is up.
class Reading final : public CefDevToolsMessageObserver {
 public:
  Reading(Job job, std::string mode, std::function<void()> done) : job_(std::move(job)), mode_(std::move(mode)), done_(std::move(done)) {}
  void Start(CefRefPtr<CefBrowser> page, double not_before) {
    page_ = page; not_before_ = not_before; started_ = Clock::now();
    registration_ = page->GetHost()->AddDevToolsMessageObserver(this);
    Poll();
  }
  void Fail(const std::string& error) { error_ = error; Finish(); }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int message_id, bool success, const void* bytes, size_t size) override {
    if (finished_ || message_id != pending_) return;
    const auto parsed = success ? CefParseJSON(std::string(static_cast<const char*>(bytes), size), JSON_PARSER_RFC) : nullptr;
    const auto result = parsed ? parsed->GetDictionary() : nullptr;
    // The page went on to another document meanwhile: the next poll starts over.
    if (!result) { Again(); return; }
    if (step_ == 1) {
      const auto tree = result->GetDictionary("frameTree");
      const auto frame = tree ? tree->GetDictionary("frame") : nullptr;
      if (!frame) { Again(); return; }
      auto params = CefDictionaryValue::Create();
      params->SetString("frameId", frame->GetString("id")); params->SetString("worldName", "sol-watch");
      params->SetBool("grantUniveralAccess", false);
      Send("Page.createIsolatedWorld", params);
    } else if (step_ == 2) {
      if (result->GetType("executionContextId") != VTYPE_INT) { Again(); return; }
      auto params = CefDictionaryValue::Create();
      params->SetString("expression", ReadScript(job_)); params->SetInt("contextId", result->GetInt("executionContextId"));
      params->SetBool("returnByValue", true);
      Send("Runtime.evaluate", params);
    } else {
      const auto value = result->GetDictionary("result");
      const auto read = value && value->GetType("value") == VTYPE_STRING ? CefParseJSON(value->GetString("value"), JSON_PARSER_RFC) : nullptr;
      if (!read || !read->GetDictionary()) { Again(); return; }
      Take(read->GetDictionary());
    }
  }

 private:
  void Send(const char* method, CefRefPtr<CefDictionaryValue> params) {
    ++step_;
    pending_ = page_->GetHost()->ExecuteDevToolsMethod(0, method, params);
    if (!pending_) Again();
  }
  void Poll() {
    if (finished_) return;
    // The tab still shows the previous job's page until this one commits.
    step_ = 0; Send("Page.getFrameTree", nullptr);
    const int poll = ++poll_;
    // A renderer that does not answer.
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<Reading> self, int poll) { if (!self->finished_ && self->poll_ == poll) self->Again(); },
        CefRefPtr<Reading>(this), poll), 4000);
  }
  void Again() {
    pending_ = 0;
    if (!run || Ms(started_) > run->deadline_ms) { Finish(); return; }
    const int poll = ++poll_;
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<Reading> self, int poll) { if (!self->finished_ && self->poll_ == poll) self->Poll(); },
        CefRefPtr<Reading>(this), poll), kPollMs);
  }
  double Number(const CefRefPtr<CefDictionaryValue>& from, const char* key) const {
    return from->GetType(key) == VTYPE_INT ? from->GetInt(key) : from->GetType(key) == VTYPE_DOUBLE ? from->GetDouble(key) : 0;
  }
  void Take(CefRefPtr<CefDictionaryValue> read) {
    if (Number(read, "origin") < not_before_ || !read->GetString("url").ToString().starts_with("http")) { Again(); return; }
    const auto text = read->GetString("text").ToString();
    if (!text.empty() && first_ms_ < 0) first_ms_ = Ms(started_);
    if (!text.empty() && !last_.empty() && text != last_) ++changes_;  // The page rewrote it while it was loading.
    same_ = !text.empty() && text == last_ ? same_ + 1 : 1;
    last_ = text; read_ = read;
    if (!text.empty() && same_ >= kStablePolls) { Finish(); return; }
    Again();
  }
  void Finish() {
    if (finished_) return;
    finished_ = true;
    auto data = read_ ? read_->Copy(false) : CefDictionaryValue::Create();
    data->SetString("name", job_.name); data->SetString("mode", mode_); data->SetString("asked", job_.url);
    if (!error_.empty()) data->SetString("load_error", error_);
    data->SetBool("settled", !last_.empty() && same_ >= kStablePolls);
    data->SetInt("changes_while_loading", changes_);
    data->SetDouble("first_ms", first_ms_); data->SetDouble("ms", Ms(started_));
    if (const auto state = run ? run->state.lock() : nullptr) state->Record("watch_reading", data);
    // Not from inside the observer's own call.
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<Reading> self) {
      self->registration_ = nullptr; self->page_ = nullptr;
      if (self->done_) std::exchange(self->done_, nullptr)();
    }, CefRefPtr<Reading>(this)));
  }

  Job job_;
  std::string mode_, last_, error_;
  std::function<void()> done_;
  CefRefPtr<CefBrowser> page_;
  CefRefPtr<CefRegistration> registration_;
  CefRefPtr<CefDictionaryValue> read_;
  Clock::time_point started_;
  double not_before_ = 0, first_ms_ = -1;
  int step_ = 0, pending_ = 0, poll_ = 0, same_ = 0, changes_ = 0;
  bool finished_ = false;
  IMPLEMENT_REFCOUNTING(Reading);
};

class QuietReading final : public EaselQuietPage {
 public:
  QuietReading(std::weak_ptr<State> state, Job job, std::function<void()> done) : state_(std::move(state)), done_(std::move(done)) {
    reading_ = new Reading(std::move(job), "quiet", [this] { if (browser_) browser_->GetHost()->CloseBrowser(true); });
  }
  void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override { rect = CefRect(0, 0, 1280, 900); }
  void OnPaint(CefRefPtr<CefBrowser>, PaintElementType, const RectList&, const void*, int, int) override {}
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    browser_ = browser;
    browser->GetHost()->SetAudioMuted(true);
    if (const auto s = state_.lock()) s->browsers[browser->GetIdentifier()] = browser;
    reading_->Start(browser, 0);
  }
  void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, ErrorCode error, const CefString& text, const CefString&) override {
    if (frame->IsMain() && error != ERR_ABORTED) reading_->Fail(text.ToString());
  }
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus, int, const CefString&) override { reading_->Fail("renderer ended"); }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    reading_->Fail("closed");
    browser_ = nullptr;
    if (const auto s = state_.lock()) {
      s->browsers.erase(browser->GetIdentifier());
      if (s->window_close) s->window_close->OnClosed(browser->GetIdentifier());
      if (!s->window && s->browsers.empty()) QuitIfLastWindow(s);
    }
    if (done_) CefPostTask(TID_UI, base::BindOnce([](std::function<void()> done) { done(); }, std::exchange(done_, nullptr)));
  }

 private:
  std::weak_ptr<State> state_;
  std::function<void()> done_;
  CefRefPtr<Reading> reading_;
  CefRefPtr<CefBrowser> browser_;
  IMPLEMENT_REFCOUNTING(QuietReading);
};

void FinishIfDone() {
  const auto state = run ? run->state.lock() : nullptr;
  if (!state || !run->tab_done || run->open || !run->quiet.empty()) return;
  auto data = CefDictionaryValue::Create();
  data->SetDouble("before_mib", run->before_mib); data->SetDouble("peak_mib", run->peak_mib);
  data->SetInt("peak_open", static_cast<int>(run->peak_open));
  data->SetInt("samples", run->polls); data->SetInt("samples_with_our_foreground", run->foreground);
  state->Record("watch_done", data);
  state->watch_done = true;
  run.reset();
}

void OpenQuiet() {
  const auto state = run->state.lock();
  while (state && run->open < run->quiet_at_once && !run->quiet.empty()) {
    const Job job = run->jobs[run->quiet.front()];
    run->quiet.erase(run->quiet.begin());
    CefWindowInfo window;
    window.SetAsWindowless(nullptr);
    window.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
    CefBrowserSettings settings;
    settings.windowless_frame_rate = 5;  // As an Easel card.
    ++run->open;
    CefRefPtr<QuietReading> page = new QuietReading(state, job, [] { if (!run) return; --run->open; OpenQuiet(); });
    if (!CefBrowserHost::CreateBrowser(window, page, job.url, settings, nullptr, run->tab->GetHost()->GetRequestContext())) --run->open;
  }
  FinishIfDone();
}

void NextInTab() {
  run->tab_reading = nullptr;
  if (!run->use_tab || run->next_tab == run->jobs.size()) { run->tab_done = true; FinishIfDone(); return; }
  const Job job = run->jobs[run->next_tab++];
  const double now = static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
  run->tab->GetMainFrame()->LoadURL(job.url);
  run->tab_reading = new Reading(job, "tab", [] { if (run) NextInTab(); });
  run->tab_reading->Start(run->tab, now - 50);
}

void Sample() {
  run->peak_open = std::max(run->peak_open, run->open);
  run->peak_mib = std::max(run->peak_mib, ProbePrivateMiB());
  ++run->polls;
  DWORD process = 0;
  if (const HWND front = GetForegroundWindow()) GetWindowThreadProcessId(front, &process);
  if (process == GetCurrentProcessId()) ++run->foreground;
  Later(500, Sample);
}

std::vector<Job> ReadJobs(const std::filesystem::path& path, bool& tab, bool& quiet) {
  std::ifstream file(path, std::ios::binary);
  const auto parsed = CefParseJSON(std::string(std::istreambuf_iterator<char>(file), {}), JSON_PARSER_RFC);
  const auto root = parsed ? parsed->GetDictionary() : nullptr;
  const auto list = root ? root->GetList("jobs") : nullptr;
  std::vector<Job> jobs;
  if (!list) return jobs;
  if (root->GetInt("deadlineMs") > 0) run->deadline_ms = root->GetInt("deadlineMs");
  if (root->GetInt("quietAtOnce") > 0) run->quiet_at_once = static_cast<size_t>(root->GetInt("quietAtOnce"));
  tab = root->GetBool("tab"); quiet = root->GetBool("quiet");
  for (size_t i = 0; i < list->GetSize(); ++i)
    if (const auto item = list->GetDictionary(i); item && HasWebScheme(item->GetString("url").ToString()))
      jobs.push_back({item->GetString("name"), item->GetString("url"), item->GetString("selector"), item->GetString("hint")});
  return jobs;
}
}  // namespace

void OnWatchProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  if (!state->watch_probe || state->watch_done || run) return;
  run = std::make_shared<Run>();
  run->state = state; run->tab = page;
  bool tab = false, quiet = false;
  run->jobs = ReadJobs(CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-watch").ToWString(), tab, quiet);
  run->use_tab = tab;
  // Half a list apart, so that a site is not asked for both readings at once.
  if (quiet) for (size_t i = 0; i < run->jobs.size(); ++i) run->quiet.push_back((i + run->jobs.size() / 2) % run->jobs.size());
  Later(3000, [] {
    run->before_mib = run->peak_mib = ProbePrivateMiB();
    Sample(); NextInTab();
    if (run) OpenQuiet();
  });
}
}  // namespace red
