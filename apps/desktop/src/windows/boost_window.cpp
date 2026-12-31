#include "windows/boost_window.h"
#include <dwmapi.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include "app/session.h"
#include "interface_strings.h"
#include "include/cef_parser.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "site/site_settings.h"
#include "trust_policy.h"
#include "windows/boosts.h"
#include "windows/boost_library.h"
#include "windows/branding.h"
#include "windows/devtools.h"
#include "windows/embedded_content.h"
#include "windows/focus.h"
#include "windows/ui_context_menu.h"
#include "windows/window_close.h"
#include "workspace/controller.h"

namespace red {
namespace {
constexpr int kWidth = 264, kHeight = 740, kCodeWidth = 450;
const cef_color_t kBackground = CefColorSetARGB(255, 28, 26, 32);

class BoostFileChosen final : public CefRunFileDialogCallback {
 public:
  explicit BoostFileChosen(std::function<void(const std::vector<CefString>&)> done) : done_(std::move(done)) {}
  void OnFileDialogDismissed(const std::vector<CefString>& paths) override { done_(paths); }
 private:
  std::function<void(const std::vector<CefString>&)> done_;
  IMPLEMENT_REFCOUNTING(BoostFileChosen);
};

class BoostClient final : public CefClient, public CefLifeSpanHandler, public CefRequestHandler,
    public CefMessageRouterBrowserSide::Handler {
 public:
  explicit BoostClient(std::weak_ptr<BoostWindow> owner) : owner_(owner) {
    router_ = CefMessageRouterBrowserSide::Create(CefMessageRouterConfig()); router_->AddHandler(this, false);
  }
  ~BoostClient() override { router_->RemoveHandler(this); }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return new UiContextMenu(std::weak_ptr<State>()); }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override { if (auto owner = owner_.lock()) owner->BrowserCreated(browser); }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    router_->OnBeforeClose(browser); if (auto owner = owner_.lock()) owner->BrowserClosed(browser->GetIdentifier());
  }
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request, bool, bool) override {
    router_->OnBeforeBrowse(browser, frame); return !frame->IsMain() || request->GetURL().ToString() != kBoostUrl;
  }
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&, const CefString&,
      cef_window_open_disposition_t, bool, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&,
      CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override { return true; }
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus, int, const CefString&) override {
    router_->OnRenderProcessTerminated(browser); if (auto owner = owner_.lock()) owner->Close();
  }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefProcessId source,
      CefRefPtr<CefProcessMessage> message) override { return router_->OnProcessMessageReceived(browser, frame, source, message); }
  bool OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int64_t, const CefString& request,
      bool persistent, CefRefPtr<Callback> callback) override {
    if (auto owner = owner_.lock()) return owner->Query(browser, frame, request, persistent, callback);
    callback->Failure(410, "Boost editor closed"); return true;
  }
 private:
  std::weak_ptr<BoostWindow> owner_;
  CefRefPtr<CefMessageRouterBrowserSide> router_;
  IMPLEMENT_REFCOUNTING(BoostClient);
};
class BoostView final : public CefBrowserViewDelegate {
 public: cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
 private: IMPLEMENT_REFCOUNTING(BoostView);
};
class BoostDelegate final : public CefWindowDelegate {
 public:
  BoostDelegate(std::weak_ptr<BoostWindow> owner, CefRefPtr<CefBrowserView> view) : owner_(owner), view_(view) {}
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
  CefSize GetPreferredSize(CefRefPtr<CefView>) override { return CefSize(kWidth, kHeight); }
  CefSize GetMinimumSize(CefRefPtr<CefView>) override { return CefSize(240, 320); }
  bool CanMaximize(CefRefPtr<CefWindow>) override { return false; }
  bool CanMinimize(CefRefPtr<CefWindow>) override { return false; }
  CefRefPtr<CefWindow> GetParentWindow(CefRefPtr<CefWindow>, bool* is_menu, bool*) override {
    *is_menu = false;  // Owned: stays above the browser window, moves freely.
    if (const auto owner = owner_.lock()) return owner->parent();
    return nullptr;
  }
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window->SetBackgroundColor(kBackground);
    const auto icon = RedWindowIcon(); window->SetWindowIcon(icon); window->SetWindowAppIcon(icon);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(window->GetWindowHandle(), DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    const COLORREF caption = RGB(28, 26, 32);
    DwmSetWindowAttribute(window->GetWindowHandle(), DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    window->SetToFillLayout(); window->AddChildView(view_);
    if (auto owner = owner_.lock()) owner->Created(window);
  }
  bool CanClose(CefRefPtr<CefWindow>) override {
    const auto browser = view_ ? view_->GetBrowser() : nullptr;
    return !browser || browser->GetHost()->TryCloseBrowser();
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow>) override { view_ = nullptr; if (auto owner = owner_.lock()) owner->Destroyed(); }
 private:
  std::weak_ptr<BoostWindow> owner_; CefRefPtr<CefBrowserView> view_;
  IMPLEMENT_REFCOUNTING(BoostDelegate);
};
}  // namespace

void ShowBoostEditor(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& id) {
  if (!state->boost_window) state->boost_window = std::make_shared<BoostWindow>(state);
  state->boost_window->Show(page, id);
}

namespace {
// |count| numbers from the list |name| of |pick| (JSON numbers arrive as int or double).
bool Numbers(CefRefPtr<CefDictionaryValue> pick, const char* name, double* out, size_t count) {
  const auto list = pick->GetType(name) == VTYPE_LIST ? pick->GetList(name) : nullptr;
  if (!list || list->GetSize() != count) return false;
  for (size_t i = 0; i < count; ++i) {
    if (list->GetType(i) == VTYPE_INT) out[i] = list->GetInt(i);
    else if (list->GetType(i) == VTYPE_DOUBLE) out[i] = list->GetDouble(i);
    else return false;
  }
  return true;
}
double Real(CefRefPtr<CefDictionaryValue> d, const char* name, double fallback) {
  if (d->GetType(name) == VTYPE_INT) return d->GetInt(name);
  if (d->GetType(name) == VTYPE_DOUBLE) return d->GetDouble(name);
  if (d->GetType(name) == VTYPE_STRING) {  // Zen keeps sliders as strings.
    const auto text = d->GetString(name).ToString(); char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end && end != text.c_str()) return value;
  }
  return fallback;
}
int Clamp(double value, int low, int high) { return std::isfinite(value) ? std::clamp(static_cast<int>(std::lround(value)), low, high) : 0; }
std::vector<std::string> Strings(CefRefPtr<CefDictionaryValue> d, const char* name) {
  std::vector<std::string> out;
  const auto list = d->GetType(name) == VTYPE_LIST ? d->GetList(name) : nullptr;
  for (size_t i = 0; list && i < list->GetSize() && out.size() < kMaxBoostZaps; ++i)
    if (list->GetType(i) == VTYPE_STRING && ValidBoostSelector(list->GetString(i))) out.push_back(list->GetString(i));
  return out;
}
// A Boost exported by Zen (its editor's boostData, docs/boosts.md): mapped onto Sol's controls as far as
// they match. Selectors Sol's picker could not have made (quotes, braces) are dropped.
bool FromZenBoost(CefRefPtr<CefDictionaryValue> z, BoostEntry& entry) {
  if (!z || (!z->HasKey("customCSS") && !z->HasKey("zapSelectors") && !z->HasKey("dotAngleDeg"))) return false;
  auto& boost = entry.boost; auto& l = boost.look;
  entry.name = z->GetString("boostName");
  boost.css = SanitizeImportedCss(z->GetString("customCSS"));
  boost.zaps = Strings(z, "zapSelectors"); boost.focus = Strings(z, "focusSelectors");
  boost.color = z->GetType("enableColorBoost") == VTYPE_BOOL && z->GetBool("enableColorBoost");
  l.dark = z->GetType("smartInvert") == VTYPE_BOOL && z->GetBool("smartInvert") ? 1 : 0;
  // The pad: Zen's angle is the hue, its distance the strength; the second dot sits a delta away.
  const double angle = Real(z, "dotAngleDeg", 0), distance = Real(z, "dotDistance", 0);
  l.hue = (Clamp(angle, -100000, 100000) % 360 + 360) % 360; l.tint = Clamp(distance * 100, 0, 100);
  l.hue2 = (l.hue + Clamp(Real(z, "secondaryDotAngleDegDelta", 180), -100000, 100000) % 360 + 360) % 360; l.tint2 = l.tint ? std::max(30, l.tint * 7 / 10) : 0;
  // Zen's sliders are 0..1 with 0.5 (0.75 for contrast) as "unchanged".
  l.brightness = Clamp((Real(z, "brightness", .5) - .5) * 100, -50, 50);
  l.saturation = Clamp((Real(z, "saturation", .5) - .5) * 100, -50, 50);
  l.contrast = Clamp((Real(z, "contrast", .75) - .75) * 200, -50, 50);
  const auto text = z->GetString("textCaseOverride").ToString();
  l.caps = text == "uppercase" ? 1 : text == "lowercase" ? 2 : text == "capitalize" ? 3 : 0;
  l.size = Clamp((Real(z, "sizeOverride", 1) - 1) * 100, -30, 50);
  const auto font = z->GetString("fontFamily").ToString();
  for (int slot = 1; slot < kBoostFontCount && !font.empty(); ++slot)
    if (BoostFontStack(slot).find(font) != std::string::npos) { l.font = slot; break; }
  return true;
}
}  // namespace

void BoostWindow::Show(CefRefPtr<CefBrowser> page, const std::string& id) {
  const auto state = state_.lock();
  if (!state || !page || !state->window || !state->ui_context || !state->workspace || state->workspace->WindowClosing() ||
      !state->session || !state->session->boosts) return;
  const auto key = BoostKeyFromOrigin(SiteOrigin(page));
  if (key.empty()) return;
  auto& store = *state->session->boosts;
  // Zen: opening a Boost makes it the site's active one; a new Boost is kept only once it changes something.
  const auto* entry = id.empty() ? nullptr : store.Find(key, id);
  const auto next = entry ? entry->id : store.NewId();
  if (entry && store.Site(key)->active != next) {
    store.SetActive(key, next); SaveBoosts(*state->session); RefreshBoosts(*state->session);
  }
  const bool retarget = !page_ || !page_->IsSame(page) || key != key_ || next != id_;
  if (retarget) { StopPick(); page_ = page; key_ = key; id_ = next; name_ = entry ? entry->name : kDefaultBoostName; draft_ = entry ? entry->boost : Boost{}; }
  if (window_) {
    window_->SetTitle(CefString("Boost — " + key_));
    // The document asks for its new target itself.
    if (retarget && browser_) browser_->GetMainFrame()->ExecuteJavaScript("dispatchEvent(new Event('red-boost-target'))", kBoostUrl.data(), 0);
    Present(); return;
  }
  if (creating_) return;
  creating_ = true;
  CefBrowserSettings settings; settings.background_color = kBackground;
  auto extra = CefDictionaryValue::Create(); extra->SetBool("trusted_ui", true);
  auto view = CefBrowserView::CreateBrowserView(new BoostClient(weak_from_this()), std::string(kBoostUrl),
      settings, extra, state->ui_context, new BoostView());
  view->SetBackgroundColor(settings.background_color);
  CefWindow::CreateTopLevelWindow(new BoostDelegate(weak_from_this(), view));
}

CefRefPtr<CefWindow> BoostWindow::parent() const {
  const auto state = state_.lock(); return state ? state->window : nullptr;
}

void BoostWindow::Created(CefRefPtr<CefWindow> window) {
  window_ = window;
  window->SetTitle(CefString("Boost — " + key_));
  // Zen's place: straddling the browser window's right edge, centred on it; inside the edge when the
  // screen ends there.
  if (const auto owner = parent()) {
    const auto area = owner->GetBounds();
    const auto work = CefDisplay::GetDisplayMatchingBounds(area, false)->GetWorkArea();
    const int height = std::max(360, std::min(kHeight, work.height - 40));
    int left = area.x + area.width - kWidth / 2;
    if (left + kWidth > work.x + work.width || left < work.x) left = area.x + area.width - kWidth - 20;
    const int top = std::clamp(area.y + area.height / 2 - height / 2, work.y, std::max(work.y, work.y + work.height - height));
    window->SetBounds(CefRect(left, top, kWidth, height));
  } else window->CenterWindow(CefSize(kWidth, kHeight));
}

void BoostWindow::Present() {
  if (!window_ || !ready_) return;
  window_->Show(); window_->Activate();
  if (browser_) browser_->GetHost()->SetFocus(true);
}

void BoostWindow::BrowserCreated(CefRefPtr<CefBrowser> browser) {
  browser_ = browser; creating_ = false;
  if (const auto state = state_.lock()) {
    state->boost_id = browser->GetIdentifier(); RegisterSessionUi(state, browser->GetIdentifier());
    state->browsers[browser->GetIdentifier()] = browser; state->Record("boost_editor_created");
    if (!state->window || (state->workspace && state->workspace->WindowClosing())) browser->GetHost()->CloseBrowser(true);
  }
}

void BoostWindow::BrowserClosed(int id) {
  StopPick();
  browser_ = nullptr; ready_ = creating_ = code_ = false;
  if (const auto state = state_.lock()) {
    UnregisterSessionUi(state, id); state->browsers.erase(id); state->boost_id = -1;
    if (state->window_close) state->window_close->OnClosed(id);
    if (!state->window && state->browsers.empty()) QuitIfLastWindow(state);
  }
}

void BoostWindow::Close() { StopPick(); if (window_) window_->Close(); }

// Zen closes the editor when its tab is left or the page goes elsewhere.
void BoostWindow::ContentActivated(CefRefPtr<CefBrowser> browser) {
  if (window_ && page_ && browser && !page_->IsSame(browser)) Close();
}
void BoostWindow::PageNavigated(CefRefPtr<CefBrowser> browser, const std::string& url) {
  if (window_ && page_ && browser && page_->IsSame(browser) && BoostKeyFromOrigin(url) != key_) Close();
}

void BoostWindow::StopPick() {
  const auto state = state_.lock();
  if (!picking_.empty() && page_ && state && state->session) StopBoostPick(*state->session, page_->GetIdentifier());
  picking_.clear();
  Resolve();
}

void BoostWindow::Resolve(const std::string& picked) {
  if (const auto pending = pending_pick_) { pending_pick_ = nullptr; pending->Success(Response(picked)); }
}

void BoostWindow::PickItems() {
  const auto state = state_.lock();
  if (!state || !state->session || !page_ || (picking_ != "zap" && picking_ != "focus")) return;
  if (picking_ == "zap") SetBoostPickItems(*state->session, page_->GetIdentifier(), draft_.zaps, draft_.zap_labels);
  else SetBoostPickItems(*state->session, page_->GetIdentifier(), draft_.focus, draft_.focus_labels);
}

int BoostWindow::Save(Boost boost, std::string& error) {
  const auto state = state_.lock();
  if (!state || !state->session || !state->session->boosts || key_.empty()) { error = "Boosts are not available"; return 409; }
  BoostEntry entry{id_, name_, boost};
  if (const int rejected = state->session->boosts->Put(key_, entry, true, error)) return rejected;
  const auto* saved = state->session->boosts->Find(key_, id_);
  draft_ = saved ? saved->boost : Boost{};
  if (saved) name_ = saved->name;
  error = SaveBoosts(*state->session);
  if (!error.empty()) return 500;
  PickItems();
  RefreshBoosts(*state->session);
  state->Record("boost_saved");
  return 0;
}

void BoostWindow::Picked(CefRefPtr<CefDictionaryValue> pick) {
  const auto state = state_.lock();
  if (!state || !state->session || !state->session->boosts) return;
  if (pick->GetBool("cancel")) { StopPick(); return; }
  const auto selector = pick->GetString("selector").ToString();
  if (!ValidBoostSelector(selector)) return;
  // A number in the picker's bar: that pick goes back.
  if (pick->HasKey("unpick")) {
    if (!pick->GetBool("unpick") || (picking_ != "zap" && picking_ != "focus")) return;
    Boost next = draft_;
    auto& list = picking_ == "focus" ? next.focus : next.zaps;
    auto& labels = picking_ == "focus" ? next.focus_labels : next.zap_labels;
    const auto item = std::find(list.begin(), list.end(), selector);
    if (item == list.end()) return;
    labels.resize(list.size());
    labels.erase(labels.begin() + (item - list.begin()));
    list.erase(item);
    std::string error; Save(std::move(next), error); Resolve();
    return;
  }
  // The code editor's picker: the selector goes to the editor, nothing is saved.
  if (picking_ == "css") { const auto pending = pending_pick_; StopBoostPick(*state->session, page_->GetIdentifier()); picking_.clear(); pending_pick_ = pending; Resolve(selector); return; }
  // The page's own words for the element (its text, aria-label...): shown in the editor's list only.
  const auto label = pick->GetType("label") == VTYPE_STRING ? CleanBoostLabel(pick->GetString("label").ToString().substr(0, 4 * kMaxBoostLabel)) : std::string();
  const auto mode = picking_;
  // A Zap with the element's box gets its scatter: the picture is taken before the Zap is saved (its CSS
  // hides the element), then both go to the page with one registration.
  BoostScatter scatter; double view[2] = {};
  if (mode == "zap" && page_ && Numbers(pick, "rect", scatter.box, 4) && Numbers(pick, "view", view, 2) &&
      BoostScatterCrop(scatter.box, view[0], view[1], scatter.crop)) {
    scatter.url = page_->GetMainFrame()->GetURL().ToString(); scatter.selector = selector;
    const int page = page_->GetIdentifier();
    CaptureBoostArea(*state->session, page, scatter.crop, view[0], view[1],
        [weak = weak_from_this(), key = key_ + "/" + id_, label, scatter, page](std::string image) mutable {
          const auto self = weak.lock();
          if (!self) return;
          scatter.image = std::move(image);
          self->AddPick(key, "zap", scatter.selector, label, page, &scatter);
        });
    return;
  }
  AddPick(key_ + "/" + id_, mode, selector, label, page_ ? page_->GetIdentifier() : -1, nullptr);
}

void BoostWindow::AddPick(const std::string& key, const std::string& mode, const std::string& selector, const std::string& label,
                          int page, BoostScatter* scatter) {
  const auto state = state_.lock();
  if (!state || !state->session || !state->session->boosts || key != key_ + "/" + id_) return;  // The editor moved to another Boost meanwhile.
  Boost next = draft_;
  auto& list = mode == "zap" ? next.zaps : next.focus;
  auto& labels = mode == "zap" ? next.zap_labels : next.focus_labels;
  labels.resize(list.size());
  if (std::find(list.begin(), list.end(), selector) == list.end() && list.size() < kMaxBoostZaps) { list.push_back(selector); labels.push_back(label); }
  bool scattered = false;
  if (scatter && !scatter->image.empty()) {
    scatter->stamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    scatter->filter = next.color ? BoostInverseFilter(next.look) : ""; scatter->zoom = (100 + next.look.size) / 100.0; scatter->dark = next.color && next.look.dark != 0;
    auto script = BoostScatterScript(*scatter);
    scattered = !script.empty();
    if (scattered) PlayBoostScatter(*state->session, page, std::move(script));
  }
  std::string error;
  Save(std::move(next), error);
  auto details = CefDictionaryValue::Create(); details->SetString("mode", mode); details->SetString("error", error);
  details->SetBool("scatter", scattered);
  state->Record("boost_picked", details);
  Resolve();  // Zap and Focus keep picking until Escape or Done, as in Zen; the bar lists the picks.
}

std::string BoostWindow::Response(const std::string& picked) const {
  const auto state = state_.lock();
  auto response = CefDictionaryValue::Create();
  const auto* stored = state && state->session && state->session->boosts ? state->session->boosts->Find(key_, id_) : nullptr;
  response->SetString("host", key_); response->SetString("id", id_); response->SetString("name", name_);
  response->SetBool("saved", stored != nullptr);
  response->SetDictionary("boost", WriteBoost(draft_));
  response->SetString("picking", picking_);
  if (!picked.empty()) response->SetString("picked", picked);
  response->SetBool("page", page_ && state && state->session && state->session->boost_slots.contains(page_->GetIdentifier()));
  response->SetBool("code", code_);
  auto value = CefValue::Create(); value->SetDictionary(response);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT);
}

void BoostWindow::Code(bool open) {
  if (!window_ || open == code_) return;
  code_ = open;
  // Zen widens the window for the code editor, growing to the left when it sits right of the browser.
  const auto bounds = window_->GetBounds(), owner = parent() ? parent()->GetBounds() : bounds;
  const int width = open ? kCodeWidth : kWidth;
  const bool right = bounds.x > owner.x + owner.width / 2;
  window_->SetBounds(CefRect(right ? bounds.x + bounds.width - width : bounds.x, bounds.y, width, bounds.height));
  if (!open && picking_ == "css") StopPick();
}

void BoostWindow::Export(CefRefPtr<CefMessageRouterBrowserSide::Callback> callback) {
  const auto state = state_.lock();
  const auto* entry = state && state->session && state->session->boosts ? state->session->boosts->Find(key_, id_) : nullptr;
  if (!entry) { callback->Failure(409, "Change something before saving this Boost"); return; }
  // The dialog belongs to the page's browser: the editor's own (Alloy-style) browser shows none.
  SaveBoostFile(page_, key_, *entry, [weak = weak_from_this(), callback](bool saved, std::string error) {
    const auto self = weak.lock();
    if (!self) return;
    if (!error.empty()) { callback->Failure(500, error); return; }
    if (saved) self->Toast(true);
    callback->Success(self->Response());
  });
}

void BoostWindow::Import(CefRefPtr<CefMessageRouterBrowserSide::Callback> callback) {
  const auto dialog = page_ ? page_ : browser_;
  if (!dialog) { callback->Failure(409, "Boost editor closed"); return; }
  dialog->GetHost()->RunFileDialog(FILE_DIALOG_OPEN, "Load Boost", CefString(), {".json"},
      new BoostFileChosen([weak = weak_from_this(), callback, key = key_ + "/" + id_](const std::vector<CefString>& paths) {
        const auto self = weak.lock();
        if (!self) return;
        if (paths.size() != 1) { callback->Success(self->Response()); return; }
        if (key != self->key_ + "/" + self->id_) { callback->Failure(409, "The editor moved to another site"); return; }
        std::ifstream in(std::filesystem::path(paths[0].ToWString()), std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto value = text.size() <= 2 * 1024 * 1024 ? CefParseJSON(text, JSON_PARSER_RFC) : nullptr;
        const auto root = value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
        BoostEntry entry;
        bool read = false;
        if (root && root->GetString("format") == "sol-boost") {
          read = ReadBoost(root->GetType("boost") == VTYPE_DICTIONARY ? root->GetDictionary("boost") : nullptr, entry.boost);
          entry.name = root->GetString("name"); entry.boost.css = SanitizeImportedCss(entry.boost.css);
        } else read = FromZenBoost(root, entry);
        if (!read) { callback->Failure(400, "This file is not a Boost"); return; }
        // A Boost made by someone else: it replaces what this one holds, under its own name (as in Zen).
        self->name_ = CleanBoostName(entry.name);
        std::string error;
        if (const int failed = self->Save(entry.boost, error)) { callback->Failure(failed, error); return; }
        self->Toast(false);
        callback->Success(self->Response());
      }));
}

void BoostWindow::Toast(bool saved) { BoostToast(state_.lock(), saved); }

bool BoostWindow::Query(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString& raw,
    bool persistent, CefRefPtr<CefMessageRouterBrowserSide::Callback> callback) {
  const auto state = state_.lock();
  if (!state || !IsBoostUi(browser->GetIdentifier(), state->boost_id, frame->IsMain(), frame->GetURL().ToString())) {
    callback->Failure(403, "Untrusted Boost document"); return true;
  }
  // A Boost carries its CSS (JSON-escaped) and up to kMaxBoostZaps selectors with their labels, for Zap and Focus.
  if (persistent || raw.length() > 2 * kMaxBoostCss + 4 * kMaxBoostZaps * (kMaxBoostSelector + kMaxBoostLabel) + 8192) { callback->Failure(400, "Invalid Boost request"); return true; }
  const auto value = CefParseJSON(raw, JSON_PARSER_RFC);
  if (!value || value->GetType() != VTYPE_DICTIONARY || value->GetDictionary()->GetType("method") != VTYPE_STRING) {
    callback->Failure(400, "Invalid Boost request"); return true;
  }
  const auto data = value->GetDictionary(); const auto method = data->GetString("method").ToString();
  if (HandleUiFocus(state, browser, method, data->GetSize(), persistent, callback)) return true;
  if (!state->workspace || state->workspace->WindowClosing()) { callback->Failure(409, "Browser is closing"); return true; }
  // Every change names the Boost it was made for: an edit sent just before a retarget never lands elsewhere.
  const auto same = [&] { return data->GetString("host") == key_ && data->GetString("id") == id_; };
  if (method == "boost.ready" && data->GetSize() == 1 && window_) {
    ready_ = true; callback->Success(Response()); Present(); return true;
  }
  if (method == "boost.get" && data->GetSize() == 1) { callback->Success(Response()); return true; }
  if (method == "boost.set" && data->GetSize() == 5 && data->GetType("host") == VTYPE_STRING && data->GetType("id") == VTYPE_STRING &&
      data->GetType("name") == VTYPE_STRING && data->GetType("boost") == VTYPE_DICTIONARY) {
    if (!same()) { callback->Failure(409, "The editor moved to another Boost"); return true; }
    Boost boost; std::string error;
    if (!ReadBoost(data->GetDictionary("boost"), boost)) { callback->Failure(400, "Invalid Boost"); return true; }
    name_ = CleanBoostName(data->GetString("name").ToString().substr(0, 4 * kMaxBoostName));
    if (const int failed = Save(std::move(boost), error)) { callback->Failure(failed, error); return true; }
    callback->Success(Response()); return true;
  }
  if (method == "boost.delete" && data->GetSize() == 3) {
    if (!same()) { callback->Failure(409, "The editor moved to another Boost"); return true; }
    if (state->session && state->session->boosts) {
      state->session->boosts->Remove(key_, id_); SaveBoosts(*state->session); RefreshBoosts(*state->session);
    }
    draft_ = Boost{}; callback->Success(Response()); Close(); return true;
  }
  if (method == "boost.close" && data->GetSize() == 1) { callback->Success(Response()); Close(); return true; }
  if (method == "boost.code" && data->GetSize() == 2 && data->GetType("open") == VTYPE_BOOL) { Code(data->GetBool("open")); callback->Success(Response()); return true; }
  if (method == "boost.inspect" && data->GetSize() == 1) {
    if (!page_ || !ShowPageDevTools(state, page_)) { callback->Failure(409, "The page is no longer open"); return true; }
    callback->Success(Response()); return true;
  }
  if (method == "boost.export" && data->GetSize() == 3) { if (!same()) { callback->Failure(409, "The editor moved to another Boost"); return true; } Export(callback); return true; }
  if (method == "boost.import" && data->GetSize() == 3) { if (!same()) { callback->Failure(409, "The editor moved to another Boost"); return true; } Import(callback); return true; }
  // {mode, text?}: text is the editor's localized bar (add, remove, done, unpick), shown on the page as text.
  if (method == "boost.pick" && data->GetType("mode") == VTYPE_STRING &&
      (data->GetSize() == 2 || (data->GetSize() == 3 && data->GetType("text") == VTYPE_LIST))) {
    const auto mode = data->GetString("mode").ToString();
    std::vector<std::string> text;
    if (const auto list = data->GetSize() == 3 ? data->GetList("text") : nullptr) {
      for (size_t i = 0; i < list->GetSize() && i < 4; ++i) text.push_back(list->GetType(i) == VTYPE_STRING ? list->GetString(i).ToString().substr(0, 200) : "");
      text.resize(4);
    }
    if (mode != "zap" && mode != "focus" && mode != "css") { callback->Failure(400, "Invalid pick"); return true; }
    if (picking_ != mode) {
      // One picker at a time: starting Focus while zapping (or the reverse) replaces it on the page.
      picking_ = mode; PickItems();
      if (!state->session || !page_ || !StartBoostPick(*state->session, page_->GetIdentifier(), mode,
              [weak = weak_from_this()](CefRefPtr<CefDictionaryValue> pick) { if (auto self = weak.lock()) self->Picked(pick); }, text)) {
        picking_.clear(); callback->Failure(409, "The page is no longer open"); return true;
      }
      state->Record("boost_pick_started");
    }
    // After the switch, so a request still waiting for the other mode learns it ended.
    Resolve();
    pending_pick_ = callback;  // Answered on the next pick, on Escape or when picking stops.
    return true;
  }
  if (method == "boost.stopPick" && data->GetSize() == 1) { StopPick(); callback->Success(Response()); return true; }
  callback->Failure(400, "Unsupported Boost command"); return true;
}
}  // namespace red
