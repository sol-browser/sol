#include "reader/reader_mode.h"
#include "web_url.h"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include "app/preferences.h"
#include "app/theme.h"
#include "app/session.h"
#include "interface_strings.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_stream_resource_handler.h"
#include "windows/embedded_content.h"
#include "windows/panel_popup.h"

namespace red {
namespace {
namespace fs = std::filesystem;
// Text needed for a reader page. Readability returns its best attempt even on a page that does not
// look like an article (a list of links), so such a page needs much more text to count.
constexpr int kArticleLength = 250, kOtherPageLength = 1000;

const std::string& ExtractScript() {
  static const std::string script = [] {
    wchar_t executable[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, executable, MAX_PATH);
    std::ifstream in(fs::path(executable).parent_path() / "ui" / "reader" / "extract.js", std::ios::binary);
    std::ostringstream text; text << in.rdbuf();
    return text.str();
  }();
  return script;
}
std::string NewToken() {
  std::random_device random;  // rand_s on Windows: the system's cryptographic generator.
  static constexpr char kHex[] = "0123456789abcdef";
  std::string token;
  for (int i = 0; i < 4; ++i) {  // 128 bits: 32 hex digits (ReaderToken).
    const auto value = random();
    for (int shift = 0; shift < 32; shift += 8) {
      token += kHex[(value >> (shift + 4)) & 15];
      token += kHex[(value >> shift) & 15];
    }
  }
  return token;
}

class Extraction;
// The tab's DevTools observer, kept until the tab closes: removing it while the tab commits the
// reader page (a new renderer) broke that navigation in CEF 160 (an ObserverList reentrancy
// check, then no load). One extraction at a time uses it.
class Channel final : public CefDevToolsMessageObserver {
 public:
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int message_id, bool success, const void* bytes, size_t size) override;
  CefRefPtr<CefRegistration> registration;
  CefRefPtr<Extraction> job;
  IMPLEMENT_REFCOUNTING(Channel);
};
std::map<int, CefRefPtr<Channel>>& Channels() { static std::map<int, CefRefPtr<Channel>> channels; return channels; }

// One extraction: frame tree, isolated world, Readability in it. |done| gets the parsed fields or null.
class Extraction final : public CefBaseRefCounted {
 public:
  using Done = std::function<void(CefRefPtr<CefDictionaryValue>)>;
  static void Start(CefRefPtr<CefBrowser> page, Done done) {
    if (ExtractScript().empty()) { done(nullptr); return; }
    auto& channel = Channels()[page->GetIdentifier()];
    if (!channel) {
      channel = new Channel();
      channel->registration = page->GetHost()->AddDevToolsMessageObserver(channel);
    }
    CefRefPtr<Extraction> job = new Extraction(page, std::move(done));
    channel->job = job;
    job->Send("Page.getFrameTree", nullptr);
    // A page that never answers (a hung renderer) does not keep the job forever.
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<Extraction> job) { job->Finish(nullptr); }, job), 15000);
  }
  static bool Busy(int browser) {
    const auto found = Channels().find(browser);
    return found != Channels().end() && found->second->job;
  }

  void OnResult(int message_id, bool success, const void* bytes, size_t size) {
    if (finished_ || message_id != pending_) return;
    const auto parsed = success ? CefParseJSON(std::string(static_cast<const char*>(bytes), size), JSON_PARSER_RFC) : nullptr;
    const auto result = parsed ? parsed->GetDictionary() : nullptr;
    if (!result) { Finish(nullptr); return; }
    switch (step_) {
      case 1: {
        const auto tree = result->GetDictionary("frameTree");
        const auto frame = tree ? tree->GetDictionary("frame") : nullptr;
        if (!frame) { Finish(nullptr); return; }
        auto params = CefDictionaryValue::Create();
        params->SetString("frameId", frame->GetString("id"));
        params->SetString("worldName", "sol-reader");
        params->SetBool("grantUniveralAccess", false);
        Send("Page.createIsolatedWorld", params);
        return;
      }
      case 2: {
        if (result->GetType("executionContextId") != VTYPE_INT) { Finish(nullptr); return; }
        auto params = CefDictionaryValue::Create();
        params->SetString("expression", ExtractScript() + "\n;solReader.extract(true)");
        params->SetInt("contextId", result->GetInt("executionContextId"));
        params->SetBool("returnByValue", true);
        Send("Runtime.evaluate", params);
        return;
      }
      default: {
        const auto value = result->GetDictionary("result");
        if (result->HasKey("exceptionDetails") || !value || value->GetType("value") != VTYPE_STRING) { Finish(nullptr); return; }
        const auto article = CefParseJSON(value->GetString("value"), JSON_PARSER_RFC);
        Finish(article ? article->GetDictionary() : nullptr);
      }
    }
  }

 private:
  Extraction(CefRefPtr<CefBrowser> page, Done done) : page_(page), done_(std::move(done)) {}
  void Send(const char* method, CefRefPtr<CefDictionaryValue> params) {
    ++step_;
    pending_ = page_->GetHost()->ExecuteDevToolsMethod(0, method, params);
    if (!pending_) Finish(nullptr);
  }
  void Finish(CefRefPtr<CefDictionaryValue> article) {
    if (finished_) return;
    finished_ = true;
    if (const auto found = Channels().find(page_->GetIdentifier()); found != Channels().end() && found->second->job.get() == this)
      found->second->job = nullptr;
    if (done_) std::exchange(done_, nullptr)(article);
  }
  CefRefPtr<CefBrowser> page_;
  Done done_;
  int step_ = 0, pending_ = 0;
  bool finished_ = false;
  IMPLEMENT_REFCOUNTING(Extraction);
};

void Channel::OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int message_id, bool success, const void* bytes, size_t size) {
  if (const CefRefPtr<Extraction> current = job) current->OnResult(message_id, success, bytes, size);
}

void NoArticle(const std::shared_ptr<State>& state) {
  if (!state->embedded) return;
  const auto locale = state->session ? state->session->interface_locale : std::string("en");
  state->embedded->Notify("reader", CefString(InterfaceText(locale, InterfaceMessage::WindowReaderNoArticle)).ToWString());
}

class ReaderRequest final : public CefResourceRequestHandler {
 public:
  explicit ReaderRequest(std::string html) : html_(std::move(html)) {}
  CefRefPtr<CefResourceHandler> GetResourceHandler(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                                                   CefRefPtr<CefRequest> request) override {
    if (!frame || !frame->IsMain() || request->GetMethod() != "GET") return nullptr;
    auto body = std::make_shared<std::string>(html_);
    CefResponse::HeaderMap headers;
    headers.emplace("Content-Security-Policy", kReaderCsp);
    headers.emplace("X-Content-Type-Options", "nosniff");
    headers.emplace("Referrer-Policy", "no-referrer");
    headers.emplace("Cache-Control", "no-store");
    return new Page(body, headers);
  }
 private:
  // Keeps the bytes alive as long as the stream reads them.
  class Page final : public CefStreamResourceHandler {
   public:
    Page(std::shared_ptr<std::string> body, const CefResponse::HeaderMap& headers)
        : CefStreamResourceHandler(200, "OK", "text/html", headers, CefStreamReader::CreateForData(body->data(), body->size())),
          body_(std::move(body)) {}
   private:
    std::shared_ptr<std::string> body_;
  };
  std::string html_;
  IMPLEMENT_REFCOUNTING(ReaderRequest);
};
}  // namespace

ReaderStore& Readers() {
  static ReaderStore store;
  return store;
}

// Browsers whose base background is transparent now (their reader page).
std::set<int>& TransparentPages() { static std::set<int> pages; return pages; }

void UpdateReaderBackground(CefRefPtr<CefBrowser> browser, const std::string& url) {
  CEF_REQUIRE_UI_THREAD();
  const int id = browser->GetIdentifier();
  const bool reader = Readers().Allowed(url, id);
  if (reader == TransparentPages().contains(id)) return;
  // Chrome children are already translucent (red-translucent-child-windows); websites get opaque white
  // from CefBrowserSettings. The override lasts for the tab's DevTools session, so it is cleared again
  // as soon as the tab shows anything else.
  auto params = CefDictionaryValue::Create();
  if (reader) {
    auto color = CefDictionaryValue::Create();
    color->SetInt("r", 0); color->SetInt("g", 0); color->SetInt("b", 0); color->SetDouble("a", 0);
    params->SetDictionary("color", color);
    TransparentPages().insert(id);
  } else {
    TransparentPages().erase(id);
  }
  browser->GetHost()->ExecuteDevToolsMethod(0, "Emulation.setDefaultBackgroundColorOverride", params);
}

void ForgetReaderBrowser(int browser) {
  TransparentPages().erase(browser);
  Readers().ForgetBrowser(browser);
  if (const auto found = Channels().find(browser); found != Channels().end()) {
    found->second->job = nullptr;
    found->second->registration = nullptr;
    Channels().erase(found);
  }
}

std::optional<std::string> ReaderSourceUrl(CefRefPtr<CefBrowser> browser) {
  if (!browser) return std::nullopt;
  const auto article = Readers().Get(browser->GetMainFrame()->GetURL().ToString(), browser->GetIdentifier());
  return article ? std::optional(article->source) : std::nullopt;
}

std::string PageAddress(CefRefPtr<CefBrowser> browser) {
  const auto frame = browser ? browser->GetMainFrame() : nullptr;
  auto url = frame ? frame->GetURL().ToString() : std::string();
  return IsReaderUrl(url) ? ReaderSourceUrl(browser).value_or("") : url;
}

CefRefPtr<CefResourceRequestHandler> ReaderResource(CefRefPtr<CefBrowser> browser, const std::string& url) {
  if (!browser || !IsReaderUrl(url)) return nullptr;
  const auto article = Readers().Get(url, browser->GetIdentifier());
  return article ? new ReaderRequest(ReaderPageHtml(*article, Readers().Settings())) : nullptr;
}

void ApplyReaderSettings(const std::shared_ptr<State>& state, const ReaderSettings& settings) {
  CEF_REQUIRE_UI_THREAD();
  Readers().SetSettings(settings);
  const auto page = state->content;
  const auto script = ReaderSettingsScript(settings);
  if (!page || script.empty() || !Readers().Allowed(page->GetMainFrame()->GetURL().ToString(), page->GetIdentifier())) return;
  auto params = CefDictionaryValue::Create();
  params->SetString("expression", script);
  page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", params);
}

void OpenReaderSettings(const std::shared_ptr<State>& state, int browser) {
  CEF_REQUIRE_UI_THREAD();
  const auto page = state->content;
  if (!page || page->GetIdentifier() != browser || !state->panel_popup || !state->embedded || !state->window ||
      !Readers().Allowed(page->GetMainFrame()->GetURL().ToString(), browser)) return;
  // The gear sits 14 px from the page's top right corner and is 36 px wide (reader_page.h).
  const auto bounds = state->embedded->ExpectedPageBounds(browser);
  const double scale = state->window->GetDisplay()->GetDeviceScaleFactor();
  const int right = static_cast<int>((bounds.x + bounds.width) / scale), top = static_cast<int>(bounds.y / scale);
  state->panel_popup->Toggle("reader", CefRect(right - 14 - 36, top + 14, 36, 36));
  state->Record("reader_settings_opened");
}

void ChangeReaderSettings(const std::shared_ptr<State>& state, const ReaderSettings& settings,
                          std::function<void(const std::string&)> done) {
  if (!state->session || !state->session->preferences) { done("Preferences are not available"); return; }
  ApplyReaderSettings(state, settings);
  auto next = state->session->preferences->Get();
  next.reader = settings;
  state->session->preferences->Save(next, std::move(done));
}

void ToggleReaderMode(const std::shared_ptr<State>& state) {
  CEF_REQUIRE_UI_THREAD();
  const auto page = state->content;
  if (!page) return;
  const auto url = page->GetMainFrame()->GetURL().ToString();
  if (IsReaderUrl(url)) {
    // Back to the page it was made from: the previous entry, else its address.
    const auto source = ReaderSourceUrl(page);
    if (page->CanGoBack()) page->GoBack();
    else if (source) page->GetMainFrame()->LoadURL(*source);
    state->Record("reader_left");
    return;
  }
  if (!HasWebScheme(url)) { NoArticle(state); return; }
  if (Extraction::Busy(page->GetIdentifier())) return;
  state->Record("reader_extract_started");
  Extraction::Start(page, [weak = std::weak_ptr<State>(state), page, url](CefRefPtr<CefDictionaryValue> fields) {
    const auto state = weak.lock();
    if (!state) return;
    const int length = fields ? (fields->GetType("length") == VTYPE_INT ? fields->GetInt("length") : static_cast<int>(fields->GetDouble("length"))) : 0;
    auto details = CefDictionaryValue::Create();
    const bool readerable = fields && fields->GetBool("readerable");
    details->SetBool("article", fields && fields->GetBool("article"));
    details->SetBool("readerable", readerable);
    details->SetInt("length", length);
    state->Record("reader_extracted", details);
    // The person may have moved on while the page was read.
    if (!page->IsValid() || page->GetMainFrame()->GetURL().ToString() != url) return;
    if (!fields || !fields->GetBool("article") || length < (readerable ? kArticleLength : kOtherPageLength) ||
        fields->GetString("content").empty()) { NoArticle(state); return; }
    ReaderArticle article;
    article.browser = page->GetIdentifier();
    article.source = url;
    article.title = fields->GetString("title").ToString();
    article.byline = fields->GetString("byline").ToString();
    article.site = fields->GetString("siteName").ToString();
    article.lang = fields->GetString("lang").ToString();
    article.dir = fields->GetString("dir").ToString();
    article.content = fields->GetString("content").ToString();
    article.length = length;
    if (article.title.empty()) article.title = page->GetMainFrame()->GetURL().ToString();
    const auto packed = state->theme_packed.load();
    article.hue = static_cast<int>(packed & 511);
    article.chroma = ThemeChromaScale(static_cast<int>(packed >> 9 & 255));
    article.dark = (packed >> 24 & 1) != 0;
    const auto locale = state->session ? state->session->interface_locale : std::string("en");
    article.settings_label = InterfaceText(locale, InterfaceMessage::WindowReaderSettings);
    article.reading = InterfaceTextWithName(locale, InterfaceMessage::WindowReaderMinutes, std::to_string(ReadingMinutes(length)));
    const auto token = NewToken();
    if (state->session && state->session->preferences) Readers().SetSettings(state->session->preferences->Get().reader);
    Readers().Put(token, std::move(article));
    page->GetMainFrame()->LoadURL(std::string(kReaderPrefix) + token);
    state->Record("reader_entered");
  });
}
}  // namespace red
