#include "app/browsing_profiles.h"
#include "app/content_blocker_settings.h"
#include "app/session.h"
#include "interface_strings.h"
#include "windows/pointer.h"
#include "windows/panel_popup.h"
#include "windows/developer_mode.h"
#include "windows/settings_window.h"
#include "translation/page_translator.h"
#include "windows/command_actions.h"
#include "windows/command_bar.h"
#include "windows/menu_popup.h"
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include "downloads/download_manager.h"
#include "extensions/extension_catalog.h"
#include "windows/clipboard.h"
#include "windows/share_sheet.h"
#include "windows/extension_popup.h"
#include "windows/extensions_window.h"
#include "site/site_data.h"
#include "windows/embedded_content.h"
#include "site/site_settings.h"
#include "site/site_volume.h"
#include "windows/boost_window.h"
#include "windows/boosts.h"
#include "windows/page_capture.h"
#include "windows/ui_context_menu.h"
#include "windows/main_menu.h"
#include "history/history_commands.h"
#include "history/history_service.h"
#include "integrations/providers.h"
#include "integrations/live_reader.h"
#include "integrations/integration_previews.h"
#include "integrations/recent_documents.h"
#include "integrations/profile_cache.h"
#include "integrations/protected_media_host.h"
#include "integrations/protected_media_installer.h"
#include <set>
#include "include/base/cef_callback.h"
#include "include/cef_app.h"
#include "include/cef_parser.h"
#include "include/views/cef_fill_layout.h"
#include "include/wrapper/cef_closure_task.h"
#include "trust_policy.h"
#include "windows/focus.h"
#include "windows/sidebar_peek.h"
#include "windows/window_close.h"
#include "windows/workspace_layout.h"
#include "reader/reader_mode.h"
#include "windows/integration_card_bounds.h"
#include "workspace/controller.h"

namespace red {
namespace {
constexpr int kPanelWidth = 320, kHistoryWidth = 420;

// Download only a public GitHub avatar in the browsing profile. The trusted
// renderer receives a bounded, re-encoded PNG and never a remote image URL.
class PullAvatar final : public CefDownloadImageCallback {
 public:
  explicit PullAvatar(std::function<void(std::string)> publish) : publish_(std::move(publish)) {}
  void OnDownloadImageFinished(const CefString&, int status, CefRefPtr<CefImage> image) override {
    if (status != 200 || !image || image->IsEmpty()) return;
    int width = 0, height = 0;
    const auto png = image->GetAsPNG(1.0f, true, width, height);
    if (!png || width < 1 || height < 1 || width > 80 || height > 80 || png->GetSize() > 32768) return;
    std::string bytes(png->GetSize(), 0);
    if (png->GetData(bytes.data(), bytes.size(), 0) == bytes.size())
      publish_("data:image/png;base64," + CefBase64Encode(bytes.data(), bytes.size()).ToString());
  }
 private:
  std::function<void(std::string)> publish_;
  IMPLEMENT_REFCOUNTING(PullAvatar);
};

class PanelClient final : public CefClient, public CefLifeSpanHandler, public CefLoadHandler, public CefDisplayHandler,
    public CefRequestHandler, public CefKeyboardHandler, public CefMessageRouterBrowserSide::Handler {
 public:
  PanelClient(std::weak_ptr<PanelPopup> owner, std::weak_ptr<State> state) : owner_(owner), state_(state) {
    router_ = CefMessageRouterBrowserSide::Create(CefMessageRouterConfig()); router_->AddHandler(this, false);
  }
  ~PanelClient() override { router_->RemoveHandler(this); }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override {
    const auto owner = owner_;
    return new UiContextMenu(state_, {[owner] { const auto o = owner.lock(); return o ? o->window() : nullptr; },
                                      [owner] { if (const auto o = owner.lock()) o->MenuOpened(); },
                                      [owner] { if (const auto o = owner.lock()) o->MenuClosed(); }});
  }
  bool OnConsoleMessage(CefRefPtr<CefBrowser>, cef_log_severity_t, const CefString& message, const CefString&, int) override {
    // Probe evidence of what the popover actually rendered (fixed JSON from our UI).
    const auto text = message.ToString();
    if (auto s=state_.lock();s && s->probe && (s->sidebar_peek_probe || s->live_folders_probe) && text.starts_with("RED_INTEGRATION:")) {
      const auto v=CefParseJSON(text.substr(16),JSON_PARSER_RFC);
      if(v && v->GetType()==VTYPE_DICTIONARY)s->Record("integration_document",v->GetDictionary());
    }
    if (auto s = state_.lock(); s && s->sidebar_peek_probe && text.starts_with("RED_PIN_EDITOR:")) {
      const auto v = CefParseJSON(text.substr(15), JSON_PARSER_RFC);
      if (v && v->GetType() == VTYPE_DICTIONARY) s->Record("pin_editor_document", v->GetDictionary());
    }
    if (auto s = state_.lock(); s && s->probe && text.starts_with("RED_PANEL_RENDERED:")) {
      auto v = CefParseJSON(text.substr(19), JSON_PARSER_RFC);
      if (v && v->GetType() == VTYPE_DICTIONARY) s->Record("panel_rendered", v->GetDictionary());
    }
    constexpr std::string_view selection_prefix = "RED_SELECTION_TRANSLATION:";
    if (auto s = state_.lock(); s && s->probe && s->menu_translate_offer && text.starts_with(selection_prefix)) {
      const auto value = CefParseJSON(text.substr(selection_prefix.size()), JSON_PARSER_RFC);
      if (value && value->GetType() == VTYPE_DICTIONARY) s->Record("selection_translation_rendered", value->GetDictionary());
    }
    if(auto s=state_.lock();s&&s->palette_probe)for(const std::string prefix:{"RED_PALETTE_PROBE:","RED_PALETTE_REOPEN:"})if(text.starts_with(prefix)) {
      const auto value=CefParseJSON(text.substr(prefix.size()),JSON_PARSER_RFC);
      if(value&&value->GetType()==VTYPE_DICTIONARY){const auto data=value->GetDictionary();const bool reopen=prefix=="RED_PALETTE_REOPEN:";
        // Record transfers ownership of the dictionary into its JSON row.
        // Read the outcome first, while this dictionary is still valid.
        const bool passed=data->GetBool("passed");
        s->Record(reopen?"palette_editor_reopen":"palette_editor_probe",data);
        if(reopen)s->palette_checks=passed;
        else if(passed) {
          if(auto panel=owner_.lock())panel->Hide(true);
          CefPostDelayedTask(TID_UI,base::BindOnce([](std::weak_ptr<State> weak){if(auto state=weak.lock();state&&state->panel_popup)state->panel_popup->Toggle("theme",CefRect(14,3,24,24));},std::weak_ptr<State>(s)),300);
        }
      }
    }
    return false;
  }
  void OnAfterCreated(CefRefPtr<CefBrowser> b) override { if (auto o = owner_.lock()) o->Created(b); }
  void OnBeforeClose(CefRefPtr<CefBrowser> b) override { router_->OnBeforeClose(b); if (auto o = owner_.lock()) o->Closed(b->GetIdentifier()); }
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&, const CefString&,
      cef_window_open_disposition_t, bool, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&,
      CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override { return true; }
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> b, CefRefPtr<CefFrame> f, CefRefPtr<CefRequest> r, bool, bool) override {
    router_->OnBeforeBrowse(b, f); return !f->IsMain() || r->GetURL().ToString() != kPanelUrl;
  }
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> b, TerminationStatus, int, const CefString&) override {
    router_->OnRenderProcessTerminated(b);
    if (auto o = owner_.lock()) o->Shutdown();
  }
  void OnLoadEnd(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> f, int) override { if (f->IsMain()) if (auto o = owner_.lock()) o->Ready(); }
  bool OnPreKeyEvent(CefRefPtr<CefBrowser>, const CefKeyEvent& e, CefEventHandle, bool*) override {
    if (e.type == KEYEVENT_RAWKEYDOWN && e.windows_key_code == VK_F4 && (e.modifiers & EVENTFLAG_ALT_DOWN)) {
      if (auto o = owner_.lock(); o && o->modal()) { o->Hide(true); return true; }
      if (auto s = state_.lock(); s && s->window) { s->window->Close(); return true; }
    }
    return false;
  }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> b, CefRefPtr<CefFrame> f, CefProcessId p, CefRefPtr<CefProcessMessage> m) override {
    if (auto s = state_.lock(); s && s->probe && p == PID_RENDERER && f->IsMain() && m->GetName() == "red.probe.token") {
      auto d = m->GetArgumentList()->GetDictionary(0)->Copy(false); d->SetString("role", "panel"); s->Record("renderer_token", d); return true;
    }
    return router_->OnProcessMessageReceived(b, f, p, m);
  }
  bool OnQuery(CefRefPtr<CefBrowser> b, CefRefPtr<CefFrame> f, int64_t q, const CefString& r, bool p, CefRefPtr<Callback> cb) override {
    if (auto o = owner_.lock()) return o->Query(b, f, q, r, p, cb); return false;
  }
  void OnQueryCanceled(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int64_t q) override { if (auto o = owner_.lock()) o->Cancel(q); }
 private:
  std::weak_ptr<PanelPopup> owner_; std::weak_ptr<State> state_;
  CefRefPtr<CefMessageRouterBrowserSide> router_;
  IMPLEMENT_REFCOUNTING(PanelClient);
};
class PanelView final : public CefBrowserViewDelegate {
 public: cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
 private: IMPLEMENT_REFCOUNTING(PanelView);
};
class PanelWindow final : public CefWindowDelegate {
 public:
  PanelWindow(std::weak_ptr<PanelPopup> owner, CefRefPtr<CefBrowserView> view, bool passive)
      : owner_(owner), view_(view), passive_(passive) {}
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
  bool IsFrameless(CefRefPtr<CefWindow>) override { return true; }
  bool CanResize(CefRefPtr<CefWindow>) override { return false; }
  bool CanMaximize(CefRefPtr<CefWindow>) override { return false; }
  bool CanMinimize(CefRefPtr<CefWindow>) override { return false; }
  CefRefPtr<CefWindow> GetParentWindow(CefRefPtr<CefWindow>, bool* menu, bool* activate) override {
    *menu = passive_; *activate = !passive_;
    if (auto o = owner_.lock()) return o->parent(); return nullptr;
  }
  CefSize GetPreferredSize(CefRefPtr<CefView>) override { return CefSize(kPanelWidth, 120); }
  void OnWindowCreated(CefRefPtr<CefWindow> w) override {
    // Dark by default (user preference); matches the document's background.
    // Always dark; the theme only rotates its tint.
    const auto background = kPopupSurface;
    w->SetTitle("Sol — Panel"); w->SetBackgroundColor(CefColorSetARGB(255, background.r, background.g, background.b));
    const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
    DwmSetWindowAttribute(w->GetWindowHandle(), DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    const BOOL dark = TRUE;  // Dark DWM border and shadow on Windows 11.
    DwmSetWindowAttribute(w->GetWindowHandle(), DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    w->SetToFillLayout(); w->AddChildView(view_);
    if (auto o = owner_.lock()) o->Attach(w);
  }
  // Clicking anywhere else closes the popover, like Arc's.
  void OnWindowActivationChanged(CefRefPtr<CefWindow>, bool active) override {
    if (!active && !passive_) if (auto o = owner_.lock(); o && o->is_presented()) o->Deactivated();
  }
  bool CanClose(CefRefPtr<CefWindow>) override {
    if (auto o = owner_.lock(); o && !o->shutting_down()) { o->Hide(true); return false; } return true;
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow>) override { view_ = nullptr; if (auto o = owner_.lock()) o->Destroyed(); }
 private:
  std::weak_ptr<PanelPopup> owner_; CefRefPtr<CefBrowserView> view_; bool passive_;
  IMPLEMENT_REFCOUNTING(PanelWindow);
};
// Download row menu. Commands map to a fixed action list; the download ID was
// validated against the native list before the menu opened.
class DownloadMenuDelegate final : public CefMenuModelDelegate {
 public:
  DownloadMenuDelegate(const std::shared_ptr<State>& state, std::weak_ptr<PanelPopup> owner, int id)
      : state_(state), owner_(owner), id_(id), downloads_(state->downloads) {}
  void MenuClosed(CefRefPtr<CefMenuModel>) override { if (auto o = owner_.lock()) o->MenuClosed(); }
  void ExecuteCommand(CefRefPtr<CefMenuModel>, int command, cef_event_flags_t) override {
    static constexpr const char* kActions[] = {"open", "copy", "show", "remove", "recycle"};
    if (command < 28000 || command >= 28000 + 5) return;
    auto state = state_.lock(); if (!state || !downloads_) return;
    std::string error;
    if (downloads_->Control(static_cast<uint32_t>(id_), kActions[command - 28000], error) && state->workspace)
      state->workspace->Notify(error);
  }
 private:
  std::weak_ptr<State> state_; std::weak_ptr<PanelPopup> owner_; int id_;
  std::shared_ptr<DownloadManager> downloads_;
  IMPLEMENT_REFCOUNTING(DownloadMenuDelegate);
};
// Site popover "…" menu (Arc's): fixed commands for the visible page.
enum SiteMenu { kClearCache = 28100, kClearCookies, kManageExtensions, kAddExtension, kAllSiteSettings };
class SiteMenuDelegate final : public CefMenuModelDelegate {
 public:
  SiteMenuDelegate(std::weak_ptr<State> state, std::weak_ptr<PanelPopup> owner) : state_(state), owner_(owner) {}
  void MenuClosed(CefRefPtr<CefMenuModel>) override { if (auto o = owner_.lock()) o->MenuClosed(); }
  void ExecuteCommand(CefRefPtr<CefMenuModel>, int command, cef_event_flags_t) override {
    auto state = state_.lock(); auto owner = owner_.lock(); if (!state || !owner || !state->workspace) return;
    if (command == kAllSiteSettings) { owner->ShowSiteDetails(); return; }
    owner->MenuDone(); owner->Hide(command != kManageExtensions);
    if (command == kClearCache) ClearSiteCache(state);
    else if (command == kClearCookies) ClearSiteCookies(state);
    else if (command == kAddExtension) state->workspace->OpenLink(kChromeWebStoreUrl, true);
    else if (command == kManageExtensions) {
      if (!state->extensions_window) state->extensions_window = std::make_shared<ExtensionsWindow>(state);
      state->extensions_window->Show();
    }
  }
 private:
  std::weak_ptr<State> state_; std::weak_ptr<PanelPopup> owner_;
  IMPLEMENT_REFCOUNTING(SiteMenuDelegate);
};
}  // namespace

void PanelPopup::ShowSiteDetails() { ++site_details_; Publish(); }
void PanelPopup::SiteMenu(int x, int y, CefRefPtr<CefMessageRouterBrowserSide::Callback> callback) {
  auto s = state_.lock();
  const auto bounds = window_->GetBounds();
  if (x < 0 || y < 0 || x > bounds.width || y > bounds.height) { callback->Failure(400, "Invalid site menu"); return; }
  const bool site = !SiteOrigin(s->content).empty();
  const auto locale = s->session ? s->session->interface_locale : "en";
  const auto label = [locale](InterfaceMessage entry) { return InterfaceText(locale, entry); };
  auto model = CefMenuModel::CreateMenuModel(new SiteMenuDelegate(s, weak_from_this()));
  model->AddItem(kClearCache, label(InterfaceMessage::MenuClearCache)); model->AddItem(kClearCookies, label(InterfaceMessage::MenuClearCookies));
  model->AddSeparator();
  model->AddItem(kManageExtensions, label(InterfaceMessage::MenuManageExtensions)); model->AddItem(kAddExtension, label(InterfaceMessage::MenuAddExtension));
  model->AddSeparator();
  model->AddItem(kAllSiteSettings, label(InterfaceMessage::MenuSiteSettings));
  for (const int command : {kClearCache, kClearCookies, kAllSiteSettings}) model->SetEnabled(command, site);
  callback->Success(Response());
  menu_open_ = true;
  window_->ShowMenu(model, CefPoint(bounds.x + x, bounds.y + y), CEF_MENU_ANCHOR_TOPLEFT);
}

CefRefPtr<CefWindow> PanelPopup::parent() const { auto s = state_.lock(); return s ? s->window : nullptr; }
void PanelPopup::Created(CefRefPtr<CefBrowser> b) {
  browser_ = b;
  if (auto s = state_.lock()) {
    (hover_only_ ? s->integration_panel_id : s->panel_id) = b->GetIdentifier();
    RegisterSessionUi(s, b->GetIdentifier()); s->browsers[b->GetIdentifier()] = b; s->Record("panel_created");
  }
}
void PanelPopup::Closed(int id) {
  observer_ = nullptr; browser_ = nullptr;
  if (auto s = state_.lock()) {
    UnregisterSessionUi(s, id); s->browsers.erase(id);
    (hover_only_ ? s->integration_panel_id : s->panel_id) = -1;
    if (s->window_close) s->window_close->OnClosed(id);
    if (!s->window && s->browsers.empty()) QuitIfLastWindow(s);
  }
}
void PanelPopup::RestoreModalOwner() {
  const HWND owner = modal_owner_;
  modal_owner_ = nullptr;
  if (owner) if (const auto s = state_.lock(); s && s->embedded) s->embedded->SetModalShade(false);
  if (IsWindow(owner)) EnableWindow(owner, TRUE);
}
void PanelPopup::Destroyed() {
  CancelExtensionInstall();
  RestoreModalOwner(); presentation_.Reset(); window_ = nullptr; ready_ = prepared_ = presented_ = false;
}
void PanelPopup::Reposition(bool moving_card) {
  if (hover_ && hover_->is_open()) hover_->Reposition();
  auto p = parent(); if (!p || !window_) return;
  if (presentation_.closing()) { presentation_.Conceal(); return; }
  const auto root = p->GetClientAreaBoundsInScreen();
  const auto state=state_.lock();
  // Popovers stay below the top bar, or below the top inset without one.
  const int top = WorkspaceTop(state && state->sidebar_address);
  const int height = std::clamp(height_, 60, std::max(60, root.height - top - 16));
  // Center on the opening button where possible. At the window edges retain
  // the button's actual horizontal position as the growth origin, rather than
  // making the card grow from its unrelated geometric center.
  const bool compact_integration = hover_only_ && integration_;
  const bool modal = this->modal();
  const int desired=kind_=="folderIcon" || kind_=="qrCode" ? 288 : kind_=="translation" ? 292 : kind_=="selectionTranslation" || kind_=="moveToProfile" || kind_=="deleteSpace" || kind_=="deleteFolder" ? 360 : kind_=="installExtension" || kind_=="protectedMedia" ? 400 : kind_=="history" || modal ? kHistoryWidth : compact_integration ? 280 : kPanelWidth;
  // spaceTheme: the theme of a Space being created in the sidebar (preview only).
  const bool editor=kind_=="space" || kind_=="newSpace" || kind_=="theme" || kind_=="spaceTheme";
  const auto page=WorkspaceContentArea(root.width,root.height,state && state->sidebar_visible,state?state->sidebar_width:kSidebarWidth,
                                       state ? state->VisibleLibrarySection() : std::string_view{}, state ? state->library_spaces : 0, state ? state->PageTop() : top);
  // From a Library column the editor opens at its brush, over the Library.
  const bool beside_library = editor && state && (state->library_open || kind_ == "spaceTheme");  // spaceTheme: centred below
  const int width = std::max(1, std::min(desired, editor && !beside_library ? VisibleContentWidth(page,root.width)-32 : root.width-16));
  const float button_center = anchor_.x + anchor_.width / 2.f;
  int x = static_cast<int>(std::lround(button_center - width / 2.f));
  int y = kind_ == "archive" ? anchor_.y - height - 6 : anchor_.y + anchor_.height + 6;
  x = std::clamp(x, 8, std::max(8, root.width - width - 8));
  y = std::clamp(y, top, std::max(top, root.height - height - 8));
  if (editor && !beside_library) { x=page.x+std::min(24,std::max(0,(page.width-width)/2)); y=std::min(top+24,std::max(top,root.height-height-8)); }
  // The Create Space form's theme editor opens in the middle of the window.
  if (kind_ == "spaceTheme") { x = std::max(8, (root.width - width) / 2); y = std::max(top, (root.height - height) / 2); }
  if (beside_library) {
    x = std::clamp(anchor_.x + anchor_.width - width, 8, std::max(8, root.width - width - 8));
    y = std::clamp(anchor_.y + anchor_.height + 6, top, std::max(top, root.height - height - 8));
  }
  origin_x_ = std::clamp((button_center - x) / width, 0.f, 1.f);
  if (editor && !beside_library) origin_x_=0;
  if (modal) { x = (root.width - width) / 2; y = (root.height - height) / 2; origin_x_ = .5f; }
  CefRect target(root.x + x, root.y + y, width, height);
  if (hover_only_) {
    const auto placement = PlaceIntegrationCard(root, anchor_, width, height, top, integration_favorite_);
    target = placement.bounds; origin_x_ = placement.origin_x; integration_origin_y_ = placement.origin_y;
  }
  const auto current = window_->GetBounds();
  if (current != target) {
    if (state && state->site_probe && presented_ && kind_ == "site" && current.height != target.height) {
      auto details = CefDictionaryValue::Create(); details->SetInt("request", request_);
      details->SetInt("height", target.height); details->SetBool("composed", presentation_.composed());
      state->Record("site_popup_resized", details);
    }
    if (presented_) presentation_.Settle();
    if (hover_only_ && presented_ && moving_card && NativeMotionEnabled() &&
        (current.x != target.x || current.y != target.y)) {
      // Set the final viewport size immediately so the renderer can measure it.
      // Stop interpolating if another opening or a resize takes ownership.
      if (state && state->probe) state->Record("integration_move_started");
      CefRect previous(current.x, current.y, target.width, target.height);
      window_->SetBounds(previous);
      for (int frame = 1; frame <= 8; ++frame) {
        const double t = 1.0 - frame / 8.0;
        CefRect next = target;
        next.x += static_cast<int>(std::lround((current.x - target.x) * t * t * t));
        next.y += static_cast<int>(std::lround((current.y - target.y) * t * t * t));
        CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<PanelPopup> weak, int request,
                                                     CefRect from, CefRect to) {
          const auto self = weak.lock();
          if (self && self->open_ && self->request_ == request && self->window_ &&
              self->window_->GetBounds() == from) self->window_->SetBounds(to);
        }, weak_from_this(), request_, previous, next), frame * 15);
        previous = next;
      }
    } else window_->SetBounds(target);
  }
  if (modal_owner_ && state && state->embedded) state->embedded->SetModalShade(true);
}
bool PanelPopup::EditPinnedPage(const std::string& id) {
  const auto s = state_.lock();
  if (!s || !s->workspace || shutdown_ || modal() || menu_open_ || !PopupOwnerIsForeground(s->window) ||
      !IsWindowEnabled(s->window->GetWindowHandle())) return false;
  const auto snapshot = s->workspace->Snapshot();
  const auto nodes = snapshot->GetList("nodes");
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) {
    const auto node = nodes->GetDictionary(i);
    if (node->GetString("id") != id || node->GetString("kind") != "tab" || node->GetBool("archived") ||
        node->GetBool("closing") || !node->GetBool("pinned") ||
        (!node->GetBool("favorite") && node->GetString("space") != snapshot->GetString("activeSpace"))) continue;
    pinned_page_ = CefDictionaryValue::Create();
    pinned_page_->SetString("id", id);
    auto title = node->GetString("title");
    if (!node->GetBool("customTitle") && !node->GetString("pageTitle").empty() &&
        node->GetString("currentUrl") == node->GetString("url")) title = node->GetString("pageTitle");
    pinned_page_->SetString("title", title);
    pinned_page_->SetString("url", node->GetString("url"));
    Toggle("editPinned", {});
    return editing_pin();
  }
  return false;
}
bool PanelPopup::ConfirmSpaceDelete(const std::string& id) {
  const auto s = state_.lock();
  if (!s || !s->workspace || shutdown_ || modal() || menu_open_) return false;
  const auto snapshot = s->workspace->Snapshot();
  const auto spaces = snapshot->GetList("spaces");
  if (!spaces || spaces->GetSize() < 2) return false;
  for (size_t i = 0; i < spaces->GetSize(); ++i) {
    const auto row = spaces->GetDictionary(i);
    if (row->GetString("id") != id) continue;
    int tabs = 0;
    const auto nodes = snapshot->GetList("nodes");
    for (size_t n = 0; nodes && n < nodes->GetSize(); ++n) {
      const auto node = nodes->GetDictionary(n);
      if (node->GetString("space") == id && node->GetString("kind") == "tab" && !node->GetBool("archived") && !node->GetBool("favorite")) ++tabs;
    }
    space_delete_ = CefDictionaryValue::Create();
    space_delete_->SetString("id", id);
    space_delete_->SetString("name", row->GetString("name").ToString().substr(0, 120));
    space_delete_->SetInt("position", row->GetInt("position"));
    space_delete_->SetInt("tabs", tabs);
    deleting_space_ = false;
    Toggle("deleteSpace", {});
    return open_ && kind_ == "deleteSpace";
  }
  return false;
}
bool PanelPopup::ChooseFolderIcon(const std::string& id, const CefRect& anchor) {
  const auto s = state_.lock();
  if (!s || !s->workspace || shutdown_ || modal() || menu_open_) return false;
  const auto snapshot = s->workspace->Snapshot();
  const auto nodes = snapshot->GetList("nodes");
  std::map<std::string, CefRefPtr<CefDictionaryValue>> by_id;
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) by_id[nodes->GetDictionary(i)->GetString("id")] = nodes->GetDictionary(i);
  const auto found = by_id.find(id);
  if (found == by_id.end() || found->second->GetString("kind") != "folder" || found->second->GetBool("archived")) return false;
  // A folder of the Space on screen: its top-level ancestor's Space.
  auto root = found->second;
  for (int depth = 0; depth < 64 && !root->GetString("parentId").empty(); ++depth) {
    const auto parent = by_id.find(root->GetString("parentId"));
    if (parent == by_id.end()) return false;
    root = parent->second;
  }
  if (root->GetString("space") != snapshot->GetString("activeSpace")) return false;
  folder_icon_ = CefDictionaryValue::Create();
  folder_icon_->SetString("id", id);
  folder_icon_->SetString("icon", found->second->GetString("folderIcon"));
  if (open_ && kind_ == "folderIcon") Hide(false);
  Toggle("folderIcon", anchor);
  return open_ && kind_ == "folderIcon";
}
// folder_delete_ = {id, title, tabs, folders, revision} for a live folder of the Space on screen.
bool PanelPopup::DescribeFolderDelete(const std::string& id) {
  const auto s = state_.lock();
  if (!s || !s->workspace) return false;
  const auto snapshot = s->workspace->Snapshot();
  const auto nodes = snapshot->GetList("nodes");
  std::map<std::string, CefRefPtr<CefDictionaryValue>> by_id;
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) by_id[nodes->GetDictionary(i)->GetString("id")] = nodes->GetDictionary(i);
  const auto found = by_id.find(id);
  if (found == by_id.end() || found->second->GetString("kind") != "folder" || found->second->GetBool("archived") || found->second->GetBool("closing")) return false;
  auto root = found->second;
  for (int depth = 0; depth < 64 && !root->GetString("parentId").empty(); ++depth) {
    const auto parent = by_id.find(root->GetString("parentId"));
    if (parent == by_id.end()) return false;
    root = parent->second;
  }
  if (root->GetString("space") != snapshot->GetString("activeSpace")) return false;
  // Everything inside, at any depth (the snapshot leaves archived tabs out; folders hold none).
  int tabs = 0, folders = 0;
  std::set<std::string> inside{id};
  for (bool grew = true; grew;) {
    grew = false;
    for (const auto& [child, row] : by_id)
      if (!inside.contains(child) && inside.contains(row->GetString("parentId").ToString())) {
        inside.insert(child); grew = true;
        if (row->GetString("kind") == "folder") ++folders; else ++tabs;
      }
  }
  folder_delete_ = CefDictionaryValue::Create();
  folder_delete_->SetString("id", id);
  folder_delete_->SetString("title", found->second->GetString("title").ToString().substr(0, 240));
  folder_delete_->SetInt("tabs", tabs);
  folder_delete_->SetInt("folders", folders);
  folder_delete_->SetDouble("revision", snapshot->GetDouble("treeRevision"));
  if (s->probe) {
    auto details = CefDictionaryValue::Create(); details->SetInt("tabs", tabs); details->SetInt("folders", folders);
    s->Record("folder_delete_prompt", details);
  }
  return true;
}
bool PanelPopup::ConfirmFolderDelete(const std::string& id) {
  const auto s = state_.lock();
  if (!s || !s->window || shutdown_ || modal() || menu_open_ || !PopupOwnerIsForeground(s->window) ||
      !IsWindowEnabled(s->window->GetWindowHandle()) || !DescribeFolderDelete(id)) return false;
  deleting_folder_ = false;
  Toggle("deleteFolder", {});
  return open_ && kind_ == "deleteFolder";
}
bool PanelPopup::OfferProtectedMedia(const std::string& service, const std::string& url) {
  const auto s = state_.lock();
  if (!s || !s->window || !s->workspace || !s->session || !s->session->protected_media_installer || shutdown_ || modal() ||
      menu_open_ || !PopupOwnerIsForeground(s->window) || !IsWindowEnabled(s->window->GetWindowHandle())) return false;
  protected_offer_ = CefDictionaryValue::Create();
  protected_offer_->SetString("service", service.substr(0, 40));
  protected_url_ = url;
  Toggle("protectedMedia", {});
  if (open_ && kind_ == "protectedMedia") return true;
  protected_offer_ = nullptr;
  protected_url_.clear();
  return false;
}
bool PanelPopup::ConfirmProfileMove(const std::string& id, const std::string& space) {
  const auto s = state_.lock();
  if (!s || !s->workspace || shutdown_ || modal() || menu_open_ || !PopupOwnerIsForeground(s->window) ||
      !IsWindowEnabled(s->window->GetWindowHandle())) return false;
  const auto snapshot = s->workspace->Snapshot();
  const auto spaces = snapshot->GetList("spaces");
  const auto locale = s->session ? s->session->interface_locale : "en";
  auto profile_of = [&](const std::string& wanted, std::string* name) -> std::optional<std::string> {
    for (size_t i = 0; spaces && i < spaces->GetSize(); ++i) {
      const auto row = spaces->GetDictionary(i);
      if (row->GetString("id") != wanted) continue;
      if (name) *name = InterfaceSpaceName(locale, row->GetString("name").ToString(), row->GetInt("position"));
      const auto profile = row->GetString("profileId").ToString();
      return profile.empty() ? std::string("default") : profile;
    }
    return std::nullopt;
  };
  std::string space_name;
  const auto target = profile_of(space, &space_name);
  if (!target) return false;
  const auto nodes = snapshot->GetList("nodes");
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) {
    const auto node = nodes->GetDictionary(i);
    if (node->GetString("id") != id || node->GetBool("archived") || node->GetBool("closing")) continue;
    // Only a move across profiles needs this confirmation.
    const auto source = profile_of(node->GetString("space").ToString(), nullptr);
    if (!source || *source == *target) return false;
    auto title = node->GetString("title").ToString();
    if (node->GetString("kind") == "tab" && !node->GetBool("customTitle") && !node->GetString("pageTitle").empty())
      title = node->GetString("pageTitle").ToString();
    profile_move_ = CefDictionaryValue::Create();
    profile_move_->SetString("id", id);
    profile_move_->SetString("space", space);
    profile_move_->SetString("title", title.substr(0, 240));
    profile_move_->SetString("spaceName", space_name.substr(0, 120));
    moving_tab_ = false;
    Toggle("moveToProfile", {});
    return open_ && kind_ == "moveToProfile";
  }
  return false;
}
namespace {
// Chrome's prompt text, bounded for the panel document (UTF-16 units).
CefString Bounded(const CefString& text, size_t limit) {
  auto value = text.ToString16();
  if (value.size() > limit) {
    value.resize(limit);
    if (!value.empty() && value.back() >= 0xD800 && value.back() <= 0xDBFF) value.pop_back();
  }
  return CefString(value);
}
}  // namespace
bool PanelPopup::ConfirmExtensionInstall(int page, CefRefPtr<CefDictionaryValue> prompt, CefRefPtr<CefCallback> callback) {
  const auto s = state_.lock();
  if (!prompt || !callback) return false;
  // One prompt at a time: a second one is refused rather than stacked.
  if (install_callback_) { callback->Cancel(); return true; }
  if (!s || !s->workspace || shutdown_ || modal() || menu_open_ || !PopupOwnerIsForeground(s->window) ||
      !IsWindowEnabled(s->window->GetWindowHandle())) return false;
  auto info = CefDictionaryValue::Create();
  for (const auto& [key, limit] : {std::pair<const char*, size_t>{"name", 120}, {"title", 200}, {"heading", 300}, {"accept", 60}, {"cancel", 60}})
    info->SetString(key, prompt->GetType(key) == VTYPE_STRING ? Bounded(prompt->GetString(key), limit) : CefString());
  if (info->GetString("name").empty() || info->GetString("accept").empty() || info->GetString("cancel").empty()) return false;
  auto permissions = CefListValue::Create();
  if (const auto list = prompt->GetType("permissions") == VTYPE_LIST ? prompt->GetList("permissions") : nullptr)
    for (size_t i = 0; i < list->GetSize() && permissions->GetSize() < 40; ++i) {
      const auto row = list->GetType(i) == VTYPE_DICTIONARY ? list->GetDictionary(i) : nullptr;
      if (!row || row->GetType("text") != VTYPE_STRING) continue;
      auto item = CefDictionaryValue::Create();
      item->SetString("text", Bounded(row->GetString("text"), 400));
      item->SetString("details", row->GetType("details") == VTYPE_STRING ? Bounded(row->GetString("details"), 2000) : CefString());
      permissions->SetDictionary(permissions->GetSize(), item);
    }
  const int permission_count = static_cast<int>(permissions->GetSize());
  info->SetList("permissions", permissions);  // Detaches |permissions|.
  // Only a PNG, shown as an image: never markup.
  if (const auto icon = prompt->GetType("icon") == VTYPE_BINARY ? prompt->GetBinary("icon") : nullptr;
      icon && icon->GetSize() > 8 && icon->GetSize() <= 512 * 1024) {
    std::string bytes(icon->GetSize(), '\0'); icon->GetData(bytes.data(), bytes.size(), 0);
    if (bytes.starts_with("\x89PNG\r\n\x1A\n")) info->SetString("icon", "data:image/png;base64," + CefBase64Encode(bytes.data(), bytes.size()).ToString());
  }
  install_delay_ms_ = std::clamp(prompt->GetType("delay") == VTYPE_INT ? prompt->GetInt("delay") : 500, 0, 5000);
  info->SetInt("delay", install_delay_ms_);
  install_prompt_ = info; install_callback_ = callback; install_page_ = page; install_shown_at_ = 0;
  Toggle("installExtension", {});
  if (open_ && kind_ == "installExtension") {
    if (s->probe) {
      auto d = CefDictionaryValue::Create(); d->SetString("name", info->GetString("name"));
      d->SetInt("permissions", permission_count); d->SetBool("icon", info->HasKey("icon"));
      s->Record("extension_install_prompt", d);
    }
    return true;
  }
  install_prompt_ = nullptr; install_callback_ = nullptr; install_page_ = 0;
  return false;
}
void PanelPopup::CancelExtensionInstall() {
  if (!install_callback_) return;
  auto callback = std::move(install_callback_); install_callback_ = nullptr; install_prompt_ = nullptr; install_page_ = 0;
  callback->Cancel();
  if (auto s = state_.lock(); s && s->probe) s->Record("extension_install_canceled");
}
void PanelPopup::PageClosed(int page) {
  if (!install_callback_ || page != install_page_) return;
  CancelExtensionInstall();
  if (open_ && kind_ == "installExtension") Hide(true);
}
void PanelPopup::ReadSiteBlocker() {
  const auto s = state_.lock(); if (!s || !s->content) return;
  ReadSiteBlocking(s, s->content->GetMainFrame()->GetURL().ToString(),
      [weak = weak_from_this(), opening = request_](CefRefPtr<CefDictionaryValue> result, const std::string&) {
        const auto self = weak.lock();
        if (!self || !result || self->request_ != opening || !self->open_ || self->kind_ != "site") return;
        const bool changed = !self->site_blocker_ || !self->site_blocker_->IsEqual(result);
        self->site_blocker_ = result;
        if (changed) self->Publish();
        if (const auto state = self->state_.lock(); state && state->probe) state->Record("site_blocker_read", result->Copy(false));
        // The count grows while the page loads: follow it while the popover is open.
        if (result->GetBool("available"))
          CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<PanelPopup> weak, int opening) {
            if (const auto self = weak.lock(); self && self->request_ == opening && self->open_ && self->kind_ == "site") self->ReadSiteBlocker();
          }, weak, opening), 1500);
      });
}
void PanelPopup::Toggle(const std::string& kind, const CefRect& anchor, int automatic_offer) {
  auto s = state_.lock(); if (!s || !s->window || !s->workspace || s->workspace->WindowClosing() || shutdown_) return;
  if (hover_only_ != (kind == "integration") || modal()) return;
  if (automatic_offer) {
    const bool translation_probe = s->probe && s->menu_translate_offer;
    const HWND foreground = GetAncestor(GetForegroundWindow(), GA_ROOT);
    if (kind != "translation" || open_ || (hover_ && hover_->is_open()) || menu_open_ || s->ui_editing ||
        (s->command_bar && s->command_bar->is_open()) || (s->menu_popup && s->menu_popup->is_open()) ||
        (!translation_probe && foreground != s->window->GetWindowHandle())) return;
  }
  if (hover_) hover_->DismissIntegration();
  if (open_ && kind == kind_) { Hide(true, true); return; }
  if (kind == "translation") {
    const auto offer = DescribePageTranslationOffer(s, s->content);
    if (!offer) return;
    if (automatic_offer) {
      const bool marked = MarkAutomaticTranslationPopup(s->content, automatic_offer);
      if (!marked) return;
    }
    translation_id_ = offer->GetInt("id");
  }
  DropDraftTheme();
  if (kind != "selectionTranslation") selection_ = {};
  kind_ = kind; anchor_ = anchor; ++request_; open_ = true;
  if (s->embedded) s->embedded->ClearToolbarHint();
  site_blocker_ = nullptr;
  if (kind == "site") ReadSiteBlocker();
  opened_ms_ = GetTickCount64();
  prepared_ = presented_ = false; presentation_.Conceal();
  if (!window_) {
    auto shell = s->browsers.find(s->shell_id); if (shell == s->browsers.end()) return;
    CefBrowserSettings settings;
    const auto background = kPopupSurface;
    settings.background_color = CefColorSetARGB(255, background.r, background.g, background.b);
    auto extra = CefDictionaryValue::Create(); extra->SetBool("trusted_ui", true);
    auto view = CefBrowserView::CreateBrowserView(new PanelClient(weak_from_this(), s), std::string(kPanelUrl),
        settings, extra, shell->second->GetHost()->GetRequestContext(), new PanelView());
    view->SetBackgroundColor(settings.background_color);
    CefWindow::CreateTopLevelWindow(new PanelWindow(weak_from_this(), view, hover_only_));
  }
  Reposition(); Publish();
  auto d = CefDictionaryValue::Create(); d->SetString("kind", kind);
  if (kind == "translation") d->SetBool("automatic", automatic_offer != 0);
  s->Record("panel_open", d);
}
void PanelPopup::ShowPageTranslation() {
  const auto s = state_.lock();
  if (!s || !s->window || (open_ && kind_ == "translation")) return;
  const auto root = s->window->GetClientAreaBoundsInScreen();
  // Under the top bar's translate button; without a top bar, at the page's top right.
  Toggle("translation", s->sidebar_address ? CefRect(std::max(0, root.width - 40), 0, 24, kContentInset)
                                           : CefRect(std::max(0, root.width - 135), 0, 24, kToolbarHeight));
}
CefRect PanelPopup::PointerAnchor(const std::shared_ptr<State>& s) const {
  const auto root = s->window->GetClientAreaBoundsInScreen();
  POINT cursor{};
  GetCursorPos(&cursor);
  const auto point = CefDisplay::ConvertScreenPointFromPixels(CefPoint(cursor.x, cursor.y));
  const int top = WorkspaceTop(s->sidebar_address);
  return CefRect(std::clamp(point.x - root.x, 0, root.width), std::clamp(point.y - root.y, top, std::max(top, root.height)), 1, 1);
}
void PanelPopup::ShowQrCode(const std::string& url) {
  const auto s = state_.lock();
  if (!s || !s->window || !s->content) return;
  if (open_ && kind_ == "qrCode") Hide(false);
  qr_url_ = url; qr_page_ = s->content->GetIdentifier();
  Toggle("qrCode", PointerAnchor(s));
}
void PanelPopup::ShowSelectionTranslation(CefRefPtr<CefBrowser> page, const CefString& text) {
  const auto s = state_.lock();
  if (!s || !s->window || !s->content || s->content->GetIdentifier() != page->GetIdentifier()) return;
  if (open_ && kind_ == "selectionTranslation") Hide(false);
  selection_ = SelectionTranslation{PageTranslationTarget(s)};
  selection_browser_ = page->GetIdentifier();
  selection_document_ = 0;
  Toggle("selectionTranslation", PointerAnchor(s));
  if (!open_ || kind_ != "selectionTranslation") return;
  TranslateSelection(s, page, text, [weak = weak_from_this(), request = request_](const SelectionTranslation& next) {
    const auto self = weak.lock();
    if (!self || !self->open_ || self->kind_ != "selectionTranslation" || self->request_ != request) return false;
    const auto state = self->state_.lock();
    if (!state || !state->content || state->content->GetIdentifier() != self->selection_browser_) return false;
    if (next.phase != self->selection_.phase || next.download != self->selection_.download) {
      self->selection_ = next;
      self->Publish();
    }
    return true;
  });
  selection_document_ = PageTranslationDocumentId(page);
}
void PanelPopup::Ready() { ready_ = true; Publish(); }
bool PanelPopup::PreviewIntegration(const std::string& node, const CefRect& anchor, HWND surface, const std::string& pull) {
  const auto s = state_.lock();
  if (!s || !s->workspace || s->private_window || s->workspace->WindowClosing() ||
      s->window->IsMinimized() || !IsWindowVisible(surface) || shutdown_) return false;
  if (!hover_only_) {
    if (open_ || presentation_.closing()) return false;
    if (!hover_ || (hover_->shutting_down() && !hover_->browser() && !hover_->window()))
      hover_.reset(new PanelPopup(state_, true));
    return hover_->PreviewIntegration(node, anchor, surface, pull);
  }
  POINT cursor{};
  const HWND root = s->window->GetWindowHandle();
  if (!GetCursorPos(&cursor) || GetAncestor(WindowFromPoint(cursor),GA_ROOT) != GetAncestor(surface,GA_ROOT) ||
      !ScreenToClient(root,&cursor)) return false;
  const float scale = GetDpiForWindow(root)/96.f;
  const float x = cursor.x/scale, y = cursor.y/scale;
  if (x < anchor.x || x >= anchor.x+anchor.width || y < anchor.y || y >= anchor.y+anchor.height) return false;
  // Reuse an already presented hover surface when moving along the sidebar.
  // A new request invalidates the previous card's callbacks and clicks.
  const bool move = open_ && presented_ && window_ && integration_surface_ == surface;
  const auto show = [&] {
    integration_left_ = 0;
    if (!move) { Toggle("integration", anchor); return; }
    anchor_ = anchor;
    ++request_;
    opened_ms_ = GetTickCount64();
    prepared_ = false;
    Publish();
  };
  if (!pull.empty()) {
    const auto owner = s->workspace->ProfileForNode(node);
    if (!owner || owner != s->workspace->ProfileForNode("") || !s->workspace->HasLivePull(node, pull)) return false;
    if (open_ && integration_ && integration_->GetString("pull") == pull &&
        integration_->GetString("node") == node && integration_surface_ == surface) return true;
    if (open_ && !move) Hide(false);
    integration_ = CefDictionaryValue::Create();
    integration_->SetString("service", "github");
    integration_->SetString("node", node);
    integration_->SetString("pull", pull);
    integration_source_.clear();
    integration_profile_ = owner;
    integration_cached_ = integration_favorite_ = false;
    integration_surface_ = surface;
    const auto content = s->content;
    const bool fixture = s->probe && s->live_folders_probe && s->initial_url.starts_with("http://127.0.0.1:") &&
        s->profile.filename() == L"profile" && s->profile.parent_path().parent_path().filename() == L"artifacts";
    if (!s->probe || fixture) {
      const auto snapshot = s->workspace->Snapshot();
      const auto nodes = snapshot->GetList("nodes");
      for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) {
        const auto folder = nodes->GetDictionary(i);
        if (folder->GetString("id") != node) continue;
        const auto live = folder->GetDictionary("liveFolder");
        const auto rows = live ? live->GetList("rows") : nullptr;
        for (size_t j = 0; rows && j < rows->GetSize(); ++j) {
          const auto row = rows->GetDictionary(j);
          if (row->GetString("key") != pull) continue;
          auto login = row->GetString("author").ToString();
          if (login.ends_with("[bot]")) login.resize(login.size() - 5);
          if (login.empty() || login.size() > 39 ||
              login.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != login.npos) break;
          const auto cache = owner->integration_cache;
          if (!cache) break;
          if (const auto hit = cache->Avatar(login); !hit.empty()) {
            integration_->SetString("avatar", hit);
            break;
          }
          if (!content || !content->IsValid() || !owner->context ||
              !owner->context->IsSame(content->GetHost()->GetRequestContext())) break;
          const auto avatar = fixture ? s->initial_url + "/avatar.png" : "https://github.com/" + login + ".png?size=40";
          content->GetHost()->DownloadImage(avatar, true, 40, false,
              new PullAvatar([weak = weak_from_this(), profile = std::weak_ptr<BrowsingProfile>(owner),
                              login, generation = cache->AvatarGeneration(), card = integration_](std::string png) {
                const auto owner = profile.lock();
                if (!owner || !owner->integration_cache || generation != owner->integration_cache->AvatarGeneration()) return;
                owner->integration_cache->StoreAvatar(login, png);
                const auto self = weak.lock();
                if (!self || !self->open_ || self->integration_ != card || self->integration_profile_.lock() != owner) return;
                self->integration_->SetString("avatar", png);
                self->Publish();
              }));
          break;
        }
        break;
      }
    }
    show();
    WatchIntegration(request_);
    return true;
  }
  const auto target = s->workspace->SavedPreview(node);
  const auto seed = s->workspace->DetachedSeed(node);
  if (!seed || !seed->pinned) return false;
  const auto provider = !target ? RecentIntegration(seed->url) : std::nullopt;
  const auto live = target ? LiveIntegration(*target) : std::nullopt;
  const auto profile = provider || live ? s->workspace->ProfileForNode(node) : nullptr;
  if ((!provider && !live) || !BrowserIntegrationEnabled(s, live ? live->id : provider->id) ||
      !profile || (provider && !provider->query.empty() && !profile->history) || profile != s->workspace->ProfileForNode("")) return false;
  if (open_ && integration_ && integration_->GetString("node") == node && integration_surface_ == surface &&
      integration_favorite_ == seed->favorite) return true;
  CefRefPtr<CefListValue> cached;
  if (provider) {
    if (provider->id == "figma" && !profile->recent_documents.contains(provider->host))
      profile->recent_documents.emplace(provider->host,
          std::make_shared<RecentDocuments>(provider->host, profile->integration_cache));
    const auto found = profile->recent_documents.find(provider->host);
    if (found != profile->recent_documents.end() && found->second) cached = found->second->Cached();
  }
  if (open_ && !move) Hide(false);
  integration_ = CefDictionaryValue::Create();
  integration_->SetString("node", node); integration_->SetString("service", live ? live->id : provider->id); integration_->SetString("name", live ? live->name : provider->name);
  if (live) { integration_->SetString("kind", live->IsMail() ? "mail" : "calendar"); integration_->SetString("status", "loading"); }
  integration_->SetBool("loading", true); integration_->SetList("items", CefListValue::Create());
  integration_->SetInt("revision",0);
  integration_source_ = target ? *target : seed->url;
  integration_profile_ = profile;
  integration_cached_ = target.has_value();
  integration_favorite_ = seed->favorite;
  integration_cache_revision_ = -1;
  integration_surface_ = surface;
  if (cached) {
    integration_->SetString("source", "account");
    integration_->SetList("items", cached);
    integration_->SetBool("loading", false);
  }
  show();
  const int opening = request_;
  if (live) {
    // The card shows the last snapshot at once; one older than 30 s is read again and replaces it.
    if (const auto cache = s->workspace->integration_previews()) cache->RefreshIfOlder(integration_source_, std::chrono::seconds(30));
    WatchIntegration(opening); return true;
  }
  if (provider->query.empty() || profile->recent_documents.contains(provider->host)) {
    ReadRecentDocuments(opening, false);
    WatchIntegration(opening);
    return true;
  }
  integration_->SetString("source", "history");
  profile->history->Suggest(provider->query, 300, [weak = weak_from_this(), opening, node, policy = *provider, profile](std::vector<Visit> visits) {
    const auto self = weak.lock(); if (!self || !self->open_ || self->request_ != opening || !self->integration_) return;
    const auto state = self->state_.lock();
    const auto current = state && state->workspace ? state->workspace->DetachedSeed(node) : std::nullopt;
    if (!current || !BrowserIntegrationEnabled(state, policy.id) || current->url != self->integration_source_ ||
        state->workspace->ProfileForNode(node) != profile || state->workspace->ProfileForNode("") != profile) { self->Hide(false); return; }
    if (self->integration_->GetString("source") != "history") return;
    auto items = CefListValue::Create();
    std::set<std::string> seen;
    for (const auto& visit : visits) {
      if (!RecentIntegrationPage(policy, visit.url) || !seen.insert(visit.url).second) continue;
      auto row = CefDictionaryValue::Create();
      row->SetString("url", visit.url);
      row->SetString("title", visit.title.substr(0, 400));
      if (visit.visited_at >= 0 && visit.visited_at <= 8640000000000000LL)
        row->SetDouble("visitedAt", static_cast<double>(visit.visited_at));
      items->SetDictionary(items->GetSize(), row);
      if (items->GetSize() == 8) break;
    }
    self->integration_->SetList("items", items); self->integration_->SetBool("loading", false); self->Publish();
  });
  WatchIntegration(opening); return true;
}
void PanelPopup::ReadRecentDocuments(int opening, bool force) {
  const auto profile = integration_profile_.lock();
  const auto policy = RecentIntegration(integration_source_);
  if (!profile || !policy || !integration_) return;
  auto& reader = profile->recent_documents[policy->host];
  if (!reader) reader = std::make_shared<RecentDocuments>(policy->host, profile->integration_cache);
  integration_->SetString("source", "account");
  if (integration_->GetBool("loading") || (force && !reader->Cached())) {
    integration_->SetBool("loading", true);
    integration_->SetList("items", CefListValue::Create());
    Publish();
  }
  const auto state = state_.lock();
  reader->Read(state && (!state->probe || state->google_integrations_probe) ? profile->context : nullptr, force, [weak = weak_from_this(), opening, policy = *policy]
      (const std::string& source, CefRefPtr<CefListValue> rows) {
    const auto self = weak.lock();
    if (!self || !self->open_ || self->request_ != opening || !self->integration_) return;
    const auto state = self->state_.lock();
    const auto owner = self->integration_profile_.lock();
    const auto node = state && state->workspace ?
        state->workspace->DetachedSeed(self->integration_->GetString("node")) : std::nullopt;
    if (!node || !node->pinned || node->archived || node->url != self->integration_source_ ||
        !owner || !owner->recent_documents.contains(policy.host) || !BrowserIntegrationEnabled(state, policy.id) ||
        state->workspace->ProfileForNode(node->id) != owner || state->workspace->ProfileForNode("") != owner) {
      self->Hide(false); return;
    }
    self->integration_->SetInt("revision", self->integration_->GetInt("revision") + 1);
    self->integration_->SetString("source", source);
    self->integration_->SetList("items", rows);
    self->integration_->SetBool("loading", false);
    self->Publish();
  });
}

bool PanelPopup::DismissIntegration() {
  if (hover_) return hover_->DismissIntegration();
  if (!hover_only_ || !open_) return false;
  Hide(false); return true;
}
bool PanelPopup::PreviewOpeningValid(const std::shared_ptr<State>& s) const {
  if (!s || !s->workspace || !integration_ || !integration_cached_) return false;
  const auto id = integration_->GetString("node").ToString();
  const auto profile = integration_profile_.lock();
  return profile && s->workspace->ProfileForNode("") == profile && s->workspace->ProfileForNode(id) == profile &&
      s->workspace->SavedPreview(id) == integration_source_;
}
void PanelPopup::SyncIntegrationPreview() {
  const auto s = state_.lock();
  if (!PreviewOpeningValid(s)) { Hide(false); return; }
  const auto cache = s->workspace->integration_previews();
  const auto result = cache ? cache->Cached(integration_source_) : nullptr;
  const int revision = result ? result->GetInt("revision") : cache && cache->Queued(integration_source_) ? 0 : -2;
  if (integration_cache_revision_ == revision) return;
  integration_cache_revision_ = revision;
  integration_->SetInt("revision",integration_->GetInt("revision")+1);
  integration_->SetBool("loading",revision == 0);
  integration_->SetString("status",result ? result->GetString("status") : CefString(revision == 0 ? "loading" : "unsupported"));
  integration_->SetBool("composeAvailable",result && result->GetBool("composeAvailable"));
  if (result && result->GetType("mailView") == VTYPE_STRING) integration_->SetString("mailView",result->GetString("mailView"));
  else integration_->Remove("mailView");
  integration_->SetList("items",result ? result->GetList("items")->Copy() : CefListValue::Create());
}
namespace {
using PanelReply = CefRefPtr<CefMessageRouterBrowserSide::Callback>;
struct PinnedPreviewAction {
  std::weak_ptr<State> state;
  std::weak_ptr<int> opening;
  std::shared_ptr<BrowsingProfile> profile;
  std::string node, url, target, token, service;
  PanelReply reply;
  ULONGLONG deadline;
  bool compose, refresh_mail;
  bool navigated = false;
  std::string initial_url;
  int browser_id = -1;
};
void RefreshOpenedMail(std::shared_ptr<PinnedPreviewAction> action, bool wait_for_navigation) {
  const auto s = action->state.lock();
  if (!s || !s->workspace || s->workspace->WindowClosing() ||
      s->workspace->ProfileForNode("") != action->profile || s->workspace->ProfileForNode(action->node) != action->profile ||
      s->workspace->SavedPreview(action->node) != action->target) return;
  if (wait_for_navigation) {
    const auto browser = s->workspace->LiveBrowser(action->node);
    const auto frame = browser ? browser->GetMainFrame() : nullptr;
    if (!frame || browser->GetIdentifier() != action->browser_id) return;
    const auto source = frame->GetURL().ToString();
    const auto provider = LiveIntegration(action->target);
    const bool opened = source == action->url || (provider && source != action->initial_url &&
        source.starts_with(provider->base + "#all/") && MailboxTarget(source) == action->target);
    if (!opened || browser->IsLoading()) {
      if (GetTickCount64() < action->deadline)
        CefPostDelayedTask(TID_UI,base::BindOnce(&RefreshOpenedMail,action,true),350);
      return;
    }
  }
  if (const auto cache = s->workspace->integration_previews()) cache->RefreshAfterMailOpen(action->target);
}
void RunPinnedPreview(std::shared_ptr<PinnedPreviewAction> action) {
  const auto s = action->state.lock();
  if (action->opening.expired() || !s || !s->workspace || s->workspace->WindowClosing() ||
      !BrowserIntegrationEnabled(s, action->service) ||
      s->workspace->ActiveNode() != action->node ||
      s->workspace->ProfileForNode(action->node) != action->profile || s->workspace->ProfileForNode("") != action->profile ||
      (!action->target.empty() && s->workspace->SavedPreview(action->node) != action->target)) {
    action->reply->Failure(409,"Preview tab changed");
    return;
  }
  if (GetTickCount64() >= action->deadline) {
    s->workspace->Notify(action->compose ? "Couldn't open the compose form" : "Couldn't open the selected preview item");
    action->reply->Failure(409,"Preview item unavailable");
    return;
  }
  if (s->workspace->HasLinkPeek()) {
    s->workspace->DismissLinkPeek([action](bool closed) {
      if (closed) RunPinnedPreview(action);
      else action->reply->Failure(409,"The link preview is still open");
    });
    return;
  }
  const auto browser = s->workspace->LiveBrowser(action->node);
  const auto frame = browser ? browser->GetMainFrame() : nullptr;
  const auto retry = [action] {
    CefPostDelayedTask(TID_UI,base::BindOnce(&RunPinnedPreview,action),350);
  };
  if (!frame) { retry(); return; }
  if (action->browser_id < 0) action->browser_id = browser->GetIdentifier();
  if (action->browser_id != browser->GetIdentifier()) {
    action->reply->Failure(409,"Preview tab changed");
    return;
  }
  const auto source = frame->GetURL().ToString();
  // A favorite just loaded by the activation has no address until its first navigation
  // commits: wait for it rather than replacing it with the provider's inbox.
  if (!action->navigated && (source.empty() || source == "about:blank")) { retry(); return; }
  const bool click = action->compose || !action->token.empty();
  const bool on_target = IsPreviewPage(action->target,source) &&
      (!IsCalendarDayView(action->url) || action->navigated || source == action->url);
  if (!action->navigated && (!click || !on_target)) {
    action->initial_url = source;
    action->navigated = true;
    s->workspace->NavigatePinned(action->node,action->url,[action,click,retry](int code,const std::string& error,CefRefPtr<CefDictionaryValue>) {
      if (code) action->reply->Failure(code,error);
      else if (click) retry();
      else {
        if (action->refresh_mail) RefreshOpenedMail(action,true);
        action->reply->Success("{}");
      }
    });
    return;
  }
  if (on_target) {
    if (const auto provider=LiveIntegration(source)) {
      LiveRead::Click(browser,*provider,source,action->compose?LiveRead::Action::Compose:LiveRead::Action::Open,
          action->token,[action,retry](bool clicked) {
            if (!clicked) { retry(); return; }
            if (action->refresh_mail) RefreshOpenedMail(action,false);
            action->reply->Success("{}");
          });
    }
    return;
  }
  if (source.empty() || source == "about:blank" || source == action->initial_url || PreviewTarget(source) == action->target) {
    retry();
  } else {
    action->reply->Failure(409,"Preview tab changed");
  }
}
}
void PanelPopup::OpenCachedPreview(std::string token, bool compose, PanelReply cb) {
  const auto s = state_.lock();
  if (!PreviewOpeningValid(s)) { cb->Failure(409,"Preview changed"); return; }
  const auto target = integration_source_;
  const auto provider = LiveIntegration(target);
  if (!provider || (!token.empty() && !IntegrationRowToken(*provider, token))) {
    cb->Failure(403,"Invalid preview item"); return;
  }
  const bool direct = !compose && (token.empty() || provider->id == "gmail");
  const bool refresh_mail = provider->IsMail() && !compose && !token.empty();
  const auto url = direct && !token.empty() ? provider->base + "#all/" + token :
      provider->id == "googleCalendar" ? provider->base + "r/day" : target;
  OpenPreviewInPin(url,direct ? std::string{} : std::move(token),compose,cb,refresh_mail);
}
void PanelPopup::OpenPreviewInPin(const std::string& url, std::string token, bool compose, PanelReply cb, bool refresh_mail) {
  const auto s = state_.lock();
  const auto profile = integration_profile_.lock();
  if (!s || !s->workspace || !profile || !integration_) {
    cb->Failure(409,"Preview changed");
    return;
  }
  const auto node = integration_->GetString("node").ToString();
  pending_integration_action_ = std::make_shared<int>(0);
  auto action = std::make_shared<PinnedPreviewAction>(PinnedPreviewAction{
      state_,pending_integration_action_,profile,node,url,integration_cached_?integration_source_:std::string{},
      std::move(token),integration_->GetString("service").ToString(),cb,GetTickCount64()+12000,compose,refresh_mail,false,{},-1});
  Hide(false);
  auto activate = CefDictionaryValue::Create();
  activate->SetString("method","tree.activate");
  activate->SetString("id",node);
  activate->SetDouble("expectedRevision",s->workspace->Snapshot()->GetDouble("treeRevision"));
  s->workspace->Handle(activate,[action](int code,const std::string& error,CefRefPtr<CefDictionaryValue>) {
    if (code) action->reply->Failure(code,error);
    else RunPinnedPreview(action);
  });
}
void PanelPopup::WatchIntegration(int opening) {
  if (!open_ || request_ != opening || kind_ != "integration") return;
  const auto s = state_.lock();
  if (!s || !s->workspace || s->workspace->WindowClosing() || !IntegrationOwnerVisible()) { Hide(false); return; }
  if (integration_ && integration_->HasKey("pull")) {
    const auto id = integration_->GetString("node").ToString();
    if (s->workspace->ProfileForNode("") != integration_profile_.lock() ||
        !s->workspace->HasLivePull(id, integration_->GetString("pull"))) { Hide(false); return; }
  } else if (integration_cached_) {
    if (!PreviewOpeningValid(s)) { Hide(false); return; }
  } else {
    const auto node = integration_ ? s->workspace->DetachedSeed(integration_->GetString("node")) : std::nullopt;
    if (!node || !node->pinned || node->archived || node->url != integration_source_ ||
        !BrowserIntegrationEnabled(s, integration_->GetString("service").ToString()) ||
        !integration_profile_.lock() || s->workspace->ProfileForNode(node->id) != integration_profile_.lock() ||
        s->workspace->ProfileForNode("") != integration_profile_.lock()) { Hide(false); return; }
    const auto provider = RecentIntegration(node->url);
    if (!provider || (integration_->GetString("source") != "history" &&
        !integration_profile_.lock()->recent_documents.contains(provider->host))) { Hide(false); return; }
  }
  // A short grace period spans the gap between the tile and the owned card.
  if (PointerOverIntegration()) integration_left_ = 0;
  else if (!integration_left_) integration_left_ = GetTickCount64();
  else if (GetTickCount64() - integration_left_ > 320) { Hide(false); return; }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<PanelPopup> weak, int request) {
    if (auto self = weak.lock()) self->WatchIntegration(request);
  }, weak_from_this(), opening), 100);
}
bool PanelPopup::IntegrationOwnerVisible() const {
  const auto owner = parent();
  return owner && !owner->IsMinimized() && IsWindowVisible(owner->GetWindowHandle()) && IsWindowVisible(integration_surface_);
}
bool PanelPopup::PointerOverIntegration() const {
  if (!IntegrationOwnerVisible()) return false;
  POINT cursor{};
  if (!GetCursorPos(&cursor)) return false;
  const HWND hit = GetAncestor(WindowFromPoint(cursor),GA_ROOT);
  if (!hit) return false;
  if (presented_ && window_ && hit == window_->GetWindowHandle()) return true;
  return hit == GetAncestor(integration_surface_,GA_ROOT) && PointerOverOpener();
}
bool PanelPopup::PointerOverOpener() const {
  const auto owner = parent(); if (!owner) return false;
  const float scale = GetDpiForWindow(owner->GetWindowHandle()) / 96.f;
  POINT cursor{};
  if (!GetCursorPos(&cursor) || !ScreenToClient(owner->GetWindowHandle(), &cursor)) return false;
  const float x = cursor.x / scale, y = cursor.y / scale;
  return x >= anchor_.x && x < anchor_.x + anchor_.width &&
      y >= anchor_.y && y < anchor_.y + anchor_.height;
}
void PanelPopup::Deactivated() {
  if (!open_ || menu_open_ || modal()) return;
  // These probes can drive the trusted renderer while another app holds the foreground.
  if (const auto state = state_.lock(); state && (state->spaces_probe ||
      (state->probe && state->menu_translate_offer && (kind_ == "translation" || kind_ == "selectionTranslation")) ||
      (state->probe && kind_ == "qrCode"))) return;
  const bool over_opener = PointerOverOpener(), owner_foreground = PopupOwnerIsForeground(parent());
  if (const auto state = state_.lock()) {
    auto details = CefDictionaryValue::Create(); details->SetInt("request", request_);
    details->SetBool("over_opener", over_opener); details->SetBool("owner_foreground", owner_foreground);
    details->SetBool("left_down", PrimaryButtonDown());
    state->Record("popup_deactivated", details);
  }
  // Windows activates the shell on mouse-down; the renderer's button click
  // arrives on mouse-up. Preserve the open state for that one gesture so Toggle
  // closes it instead of reopening a panel already dismissed by activation.
  // Views activation notifications can arrive after mouse-up, so the current
  // physical button state cannot identify the click that caused deactivation.
  if (over_opener && owner_foreground) {
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<PanelPopup> weak, int request) {
      if (auto self = weak.lock()) self->FinishOpenerPress(request);
    }, weak_from_this(), request_));
  } else Hide(false);
}
void PanelPopup::FinishOpenerPress(int request) {
  if (!open_ || request != request_ || !window_ || window_->IsActive() || menu_open_) return;
  if (!PopupOwnerIsForeground(parent()) || !PointerOverOpener()) { Hide(false); return; }
  if (PrimaryButtonDown()) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<PanelPopup> weak, int opening) {
      if (auto self = weak.lock()) self->FinishOpenerPress(opening);
    }, weak_from_this(), request), 16);
    return;
  }
  // Cancelled pointer gestures still dismiss the panel. Allow the asynchronous
  // mouse-up IPC to run first; normal toggles close immediately, without waiting
  // for this fallback. Request/lifetime checks exclude a later opening.
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<PanelPopup> weak, int opening) {
    if (auto self = weak.lock()) self->DismissInactive(opening);
  }, weak_from_this(), request), 150);
}
void PanelPopup::DismissInactive(int request) {
  if (open_ && request == request_ && window_ && !window_->IsActive()) Hide(false);
}
void PanelPopup::Hide(bool restore_focus, bool animate) {
  if (hover_) hover_->Hide(false);
  if ((!open_ && !presentation_.closing()) || menu_open_) return;
  const bool animated = animate && presented_ && !modal();
  DropDraftTheme();
  if (kind_ == "integration" && integration_ && LiveIntegration(integration_source_)) {
    integration_->SetList("items",CefListValue::Create()); integration_->SetBool("composeAvailable",false);
  }
  open_ = false;
  selection_ = {};
  prepared_ = presented_ = false;
  pinned_page_ = nullptr; saving_pin_ = false;
  CancelExtensionInstall();  // Only the Add button continues.
  RestoreModalOwner();
  const bool closing = animated && presentation_.Dismiss(kind_ == "archive", origin_x_);
  if (!closing) presentation_.Conceal();
  if (observer_) observer_->Success(Response());
  if (auto s = state_.lock()) {
    s->Record("panel_hidden");
    auto details = CefDictionaryValue::Create(); details->SetInt("request", request_);
    details->SetBool("animated", closing); details->SetBool("button", animate);
    s->Record("popup_dismissed", details);
    if (restore_focus && s->window) { s->window->Activate(); if (s->content) FocusBrowser(s->content); else FocusShell(s); }
  }
}
void PanelPopup::DropDraftTheme() {
  if (!draft_theme_) return;
  draft_theme_ = false;
  if (auto s = state_.lock(); s && s->workspace) s->workspace->RevertThemePreview();
}
void PanelPopup::Shutdown() {
  if (hover_) hover_->Shutdown();
  menu_open_ = false; Hide(false); shutdown_ = true; observer_ = nullptr; if (window_) window_->Close();
}
std::string PanelPopup::Response(CefRefPtr<CefDictionaryValue> theme) const {
  auto s = state_.lock(); auto d = CefDictionaryValue::Create();
  d->SetInt("request", request_); d->SetString("kind", kind_); d->SetBool("open", open_);
  d->SetDictionary("snapshot", theme ? theme->Copy(false) : s && s->workspace ? s->workspace->Snapshot() : CefDictionaryValue::Create());
  // One archive for every Space, sent only while its panel is open.
  if (open_ && kind_ == "archive" && s && s->workspace) d->SetList("archive", s->workspace->ArchiveSnapshot());
  if (open_ && kind_ == "translation" && s) {
    if (const auto offer = DescribePageTranslationOffer(s, s->content))
      d->SetList("translationLanguages", PageTranslationLanguages(offer->GetString("from").ToString()));
  }
  if (open_ && kind_ == "selectionTranslation") {
    auto selection = CefDictionaryValue::Create();
    selection->SetString("phase", selection_.phase); selection->SetString("to", selection_.target);
    selection->SetString("from", selection_.source); selection->SetString("text", selection_.text);
    if (selection_.download >= 0) selection->SetInt("download", selection_.download);
    d->SetDictionary("selectionTranslation", selection);
  }
  if (open_ && kind_ == "qrCode") d->SetString("qrUrl", qr_url_);
  if (kind_ == "integration" && integration_) d->SetDictionary("integration", integration_->Copy(false));
  if (editing_pin() && pinned_page_) d->SetDictionary("pinnedPage", pinned_page_->Copy(false));
  if (open_ && kind_ == "moveToProfile" && profile_move_) d->SetDictionary("profileMove", profile_move_->Copy(false));
  if (open_ && kind_ == "deleteSpace" && space_delete_) d->SetDictionary("spaceDelete", space_delete_->Copy(false));
  if (open_ && kind_ == "folderIcon" && folder_icon_) d->SetDictionary("folderIcon", folder_icon_->Copy(false));
  if (open_ && kind_ == "deleteFolder" && folder_delete_) d->SetDictionary("folderDelete", folder_delete_->Copy(false));
  if (open_ && kind_ == "installExtension" && install_prompt_) d->SetDictionary("extensionInstall", install_prompt_->Copy(false));
  if (open_ && kind_ == "protectedMedia" && protected_offer_) {
    auto offer = protected_offer_->Copy(false);
    if (s && s->session && s->session->protected_media_installer) offer->SetDictionary("status", s->session->protected_media_installer->Status());
    d->SetDictionary("protectedMedia", offer);
  }
  if (s && kind_ == "reader")
    d->SetDictionary("readerSettings", ReaderSettingsDictionary(s->session && s->session->preferences ? s->session->preferences->Get().reader : ReaderSettings{}));
  if (s && kind_ == "site") {
    d->SetDictionary("site", SiteInfo(s));
    if (site_blocker_) d->SetDictionary("blocker", site_blocker_->Copy(false));
    // Installed extensions for the popover's Extensions row (names and PNG
    // icons from the packages; no paths).
    auto list = CefListValue::Create();
    // A private window's pages are off the record: its catalog is the default profile's,
    // read there, and only extensions allowed in private windows run in it.
    const auto main = s->private_window && s->session && s->session->profiles ? s->session->profiles->Get(s, "default") : nullptr;
    const auto catalog_context = s->private_window ? (main ? main->context : nullptr) : s->WebContext();
    if (s->extensions && catalog_context)
      for (const auto& item : s->extensions->List(catalog_context)) {
        if (s->private_window && !item.incognito) continue;
        auto row = CefDictionaryValue::Create();
        row->SetString("id", item.id); row->SetString("name", item.name); row->SetString("icon", item.icon);
        row->SetBool("popup", !item.popup.empty()); row->SetBool("options", !item.options.empty());
        row->SetBool("action", item.action);
        list->SetDictionary(list->GetSize(), row);
      }
    d->SetList("extensions", list);
    d->SetBool("extensionsAvailable", true);
    d->SetInt("siteDetails", site_details_);
  }
  auto value = CefValue::Create(); value->SetDictionary(d); return CefWriteJSON(value, JSON_WRITER_DEFAULT);
}
void PanelPopup::Publish(CefRefPtr<CefDictionaryValue> theme) {
  if (hover_) hover_->Publish(theme);
  if (open_ && kind_ == "integration" && integration_ && !integration_->HasKey("pull") &&
      !BrowserIntegrationEnabled(state_.lock(), integration_->GetString("service").ToString())) { Hide(false); return; }
  if (open_ && integration_cached_) SyncIntegrationPreview();
  // Measure a cold Figma card only after the account result arrives.
  if (open_ && kind_ == "integration" && integration_ && !presented_ &&
      integration_->GetString("service") == "figma" && integration_->GetBool("loading")) return;
  if (open_ && kind_ == "translation") {
    const auto s = state_.lock();
    const auto offer = s ? DescribePageTranslationOffer(s, s->content) : nullptr;
    if (!offer || offer->GetInt("id") != translation_id_) { Hide(false); return; }
  }
  if (open_ && kind_ == "selectionTranslation") {
    const auto s = state_.lock();
    if (!s || !s->content || s->content->GetIdentifier() != selection_browser_ ||
        (selection_document_ && PageTranslationDocumentId(s->content) != selection_document_)) { Hide(false); return; }
  }
  if (open_ && kind_ == "qrCode") {
    const auto s = state_.lock();
    if (!s || !s->content || s->content->GetIdentifier() != qr_page_) { Hide(false); return; }
  }
  if (observer_ && open_) observer_->Success(Response(theme));
}
void PanelPopup::Cancel(int64_t query) { if (query == observer_id_) { observer_ = nullptr; observer_id_ = -1; } }
void PanelPopup::DownloadMenu(int id, int x, int y, CefRefPtr<CefMessageRouterBrowserSide::Callback> callback) {
  auto s = state_.lock();
  bool complete = false, known = false;
  const auto list = s->downloads->List();
  for (size_t i = 0; i < list->GetSize(); ++i) {
    const auto row = list->GetDictionary(i);
    if (row->GetInt("id") == id) { known = true; complete = row->GetString("state") == "complete"; }
  }
  const auto bounds = window_->GetBounds();
  if (!known || x < 0 || y < 0 || x > bounds.width || y > bounds.height) { callback->Failure(400, "Invalid download menu"); return; }
  const auto locale = s->session ? s->session->interface_locale : "en";
  const auto label = [locale](InterfaceMessage entry) { return InterfaceText(locale, entry); };
  auto model = CefMenuModel::CreateMenuModel(new DownloadMenuDelegate(s, weak_from_this(), id));
  model->AddItem(28000, label(InterfaceMessage::MenuOpen)); model->AddItem(28001, label(InterfaceMessage::MenuCopy)); model->AddItem(28002, label(InterfaceMessage::MenuExplorer));
  model->AddSeparator();
  model->AddItem(28003, label(InterfaceMessage::MenuRemoveList)); model->AddItem(28004, label(InterfaceMessage::MenuRecycle));
  for (const int command : {28000, 28001, 28002, 28004}) model->SetEnabled(command, complete);
  callback->Success(Response());
  // The menu may take activation from the popover; keep it open meanwhile.
  menu_open_ = true;
  window_->ShowMenu(model, CefPoint(bounds.x + x, bounds.y + y), CEF_MENU_ANCHOR_TOPLEFT);
}
void PanelPopup::ProbeClick(const std::string& text, int attempts) {
  ProbeClickButton(text, false, attempts);
}
void PanelPopup::ProbeClickSelector(const std::string& selector) {
  ProbeClickButton(selector, true, 100);
}
void PanelPopup::ProbeClickButton(const std::string& target, bool selector, int attempts) {
  auto s = state_.lock(); if (!s || !s->probe || (!s->organization_probe && !s->downloads_probe && !s->site_probe && !s->extension_popup_probe && !s->pin_probe && !s->capture_mute_probe && !s->spaces_probe && !s->sidebar_peek_probe && !s->menu_translate_offer && !s->link_headers_probe && s->history_probe.empty())) return;
  // Commands that need a presented popover (translation, folder glyphs) wait until it is shown.
  if (!open_ || !ready_ || !observer_ || !browser_ ||
      (((selector && (s->menu_translate_offer || s->sidebar_peek_probe)) || s->organization_probe) && !presented_)) {
    if (attempts > 0) CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<PanelPopup> weak, std::string value, bool css, int tries) {
      if (auto o = weak.lock()) o->ProbeClickButton(value, css, tries);
    }, weak_from_this(), target, selector, attempts - 1), 30);
    return;
  }
  auto v = CefValue::Create(); v->SetString(target);
  const std::string find_button = selector ? "document.querySelector(t)" :
      "[...document.querySelectorAll('button')].find(x=>(x.getAttribute('aria-label')||'').includes(t)||x.textContent.includes(t))";
  const std::string script = "(async()=>{const t=" + CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString() + ";"
      "for(let i=0;i<60;i++){const b=" + find_button + ";"
      "if(b){b.click();return;}await new Promise(r=>setTimeout(r,30));}console.error('RED_PANEL_CLICK_MISSING');})()";
  browser_->GetMainFrame()->ExecuteJavaScript(script, std::string(kPanelUrl), 0);
}
void PanelPopup::MenuClosed() {
  menu_open_ = false;
  if (window_ && !window_->IsActive()) Hide(false);
}
bool PanelPopup::Query(CefRefPtr<CefBrowser> b, CefRefPtr<CefFrame> f, int64_t query, const CefString& raw,
                       bool persistent, CefRefPtr<CefMessageRouterBrowserSide::Callback> cb) {
  auto s = state_.lock();
  if (!s || !IsPanelUi(b->GetIdentifier(), hover_only_ ? s->integration_panel_id.load() : s->panel_id.load(),
                       f->IsMain(), f->GetURL().ToString())) { cb->Failure(403, "Untrusted panel document"); return true; }
  if (raw.length() > (modal() ? 8192u : 4096u)) { cb->Failure(413, "Request too large"); return true; }
  auto value = CefParseJSON(raw, JSON_PARSER_RFC);
  if (!value || value->GetType() != VTYPE_DICTIONARY || value->GetDictionary()->GetType("method") != VTYPE_STRING) { cb->Failure(400, "Invalid command"); return true; }
  auto d = value->GetDictionary(); const auto method = d->GetString("method").ToString();
  if (HandleUiFocus(s, b, method, d->GetSize(), persistent, cb)) return true;
  if (persistent != (method == "panel.subscribe")) { cb->Failure(400, "Only the subscription persists"); return true; }
  if (method == "panel.subscribe" && d->GetSize() == 1) {
    if (observer_) { cb->Failure(409, "Already subscribed"); return true; }
    observer_ = cb; observer_id_ = query; Publish(); return true;
  }
  if (method == "panel.close" && d->GetSize() == 1) {
    if (saving_pin_) { cb->Failure(409, "Saving pinned page"); return true; }
    if (moving_tab_) { cb->Failure(409, "Moving tab"); return true; }
    cb->Success(Response()); Hide(!hover_only_); return true;
  }
  if ((method == "panel.resize" || method == "panel.present") &&
      (!open_ || !window_ || d->GetType("request") != VTYPE_INT || d->GetInt("request") != request_)) {
    cb->Failure(409, "Panel opening changed"); return true;
  }
  const bool translation_probe = s->probe && ((s->menu_translate_offer && (kind_ == "translation" || kind_ == "selectionTranslation")) || kind_ == "qrCode");
  if (method == "panel.resize" && d->GetSize() == 3 && d->GetType("height") == VTYPE_INT &&
      d->GetInt("height") >= 60 && d->GetInt("height") <= 640) {
    if (!presented_ && !translation_probe && !(hover_only_ ? PointerOverIntegration() : PopupOwnerIsForeground(s->window))) {
      Hide(false); cb->Failure(409, "Panel opener is unavailable"); return true;
    }
    const int height = d->GetInt("height");
    if (s->site_probe && kind_ == "site" && presented_ && height != height_) {
      auto details = CefDictionaryValue::Create(); details->SetInt("request", request_);
      details->SetInt("height", height); details->SetBool("composed", presentation_.composed());
      s->Record("site_popup_resize_requested", details);
    }
    const bool moving_card = hover_only_ && presented_ && !prepared_;
    if (moving_card) presentation_.Settle();
    presentation_.ResizeAfterOpening(base::BindOnce([](std::weak_ptr<PanelPopup> weak, int height, int opening, bool move) {
      if (auto self = weak.lock(); self && self->open_ && self->window_ && self->request_ == opening) {
        self->height_ = height;
        self->Reposition(move); self->window_->Layout();
      }
    }, weak_from_this(), height, request_, moving_card));
    // Cloaking a staged active window can move foreground away from its owner.
    // The modal appears at once at its final size, so it needs no staging.
    prepared_ = true; if (!presented_ && !modal()) presentation_.Stage();
    cb->Success(PopupViewport(window_, request_)); return true;
  }
  if (method == "panel.present" && d->GetSize() == 3 && d->GetType("reducedMotion") == VTYPE_BOOL && prepared_) {
    if (!translation_probe && !(hover_only_ ? PointerOverIntegration() : PopupOwnerIsForeground(s->window))) {
      Hide(false); cb->Failure(409, "Panel opener is unavailable"); return true;
    }
    const bool reused = hover_only_ && presented_;
    if (!presented_) {
      presented_ = true;
      if (kind_ == "installExtension") install_shown_at_ = GetTickCount64();
      const bool reduced_motion = d->GetBool("reducedMotion");
      const bool modal = this->modal();
      if (!hover_only_ && !modal) { window_->Show(); window_->Activate(); FocusBrowser(browser_); }
      presentation_.Reveal(reduced_motion || modal, kind_ == "archive", origin_x_, !modal,
                           hover_only_ ? integration_origin_y_ : -1.f, !modal);
      if (modal) {
        window_->Activate(); FocusBrowser(browser_);
        if (s->sidebar_peek) s->sidebar_peek->Hide();
        // The same owned panel also hosts modeless popovers. Block input to
        // the root only for this opening, after the editor takes focus.
        const HWND owner = s->window->GetWindowHandle();
        if (IsWindowEnabled(owner)) {
          modal_owner_ = owner;
          EnableWindow(owner, FALSE);
          if (s->embedded) s->embedded->SetModalShade(true);
        }
      }
      auto details = CefDictionaryValue::Create(); details->SetInt("request", request_);
      details->SetString("kind", kind_);
      details->SetDouble("elapsed_ms", static_cast<double>(GetTickCount64() - opened_ms_));
      details->SetInt("height", window_->GetBounds().height); details->SetBool("layered", presentation_.layered());
      details->SetBool("composed", presentation_.composed());
      details->SetDouble("origin_x", origin_x_);
      details->SetInt("x", window_->GetBounds().x - s->window->GetClientAreaBoundsInScreen().x);
      details->SetDouble("button_center_x", anchor_.x + anchor_.width / 2.0);
      details->SetInt("width", window_->GetBounds().width);
      details->SetBool("bottom", kind_ == "archive");
      if (hover_only_) {
        const auto bounds = window_->GetBounds();
        const auto peek = s->browsers.find(s->peek_id);
        details->SetString("surface", peek != s->browsers.end() &&
            peek->second->GetHost()->GetWindowHandle() == integration_surface_ ? "floating" : "docked");
        details->SetBool("motion_enabled", !reduced_motion && NativeMotionEnabled());
        details->SetBool("favorite", integration_favorite_);
        details->SetDouble("origin_y", integration_origin_y_);
        details->SetInt("anchor_right", anchor_.x + anchor_.width);
        details->SetInt("anchor_top", anchor_.y);
        details->SetInt("anchor_bottom", anchor_.y + anchor_.height);
        details->SetInt("y", bounds.y - s->window->GetClientAreaBoundsInScreen().y);
      }
      details->SetBool("foreground", GetForegroundWindow() == window_->GetWindowHandle());
      details->SetBool("keyboard_focus", GetAncestor(GetFocus(), GA_ROOT) == window_->GetWindowHandle());
      details->SetBool("command", false); s->Record("popup_presented", details);
    }
    cb->Success(PopupViewport(window_, request_, presentation_.composed(), origin_x_, kind_ == "archive", !modal() && !reused,
                             hover_only_ ? integration_origin_y_ : -1.f)); return true;
  }
  if (!open_ || !s->workspace || s->workspace->WindowClosing()) { cb->Failure(409, "Panel is not open"); return true; }
  if (kind_ == "selectionTranslation" && method == "translation.copySelection" && d->GetSize() == 1) {
    if (!s->content || s->content->GetIdentifier() != selection_browser_ ||
        PageTranslationDocumentId(s->content) != selection_document_ || selection_.phase != "translated") {
      cb->Failure(409, "No selection translation to copy"); return true;
    }
    const int failure = CopyPlainText(window_->GetWindowHandle(), selection_.text.ToWString(), kMaxTranslationSelection * 4 + 2000);
    if (failure) cb->Failure(failure, "Could not copy the translation"); else cb->Success(Response());
    return true;
  }
  if (kind_ == "qrCode" && method == "qr.picture" && d->GetSize() == 4 && d->GetType("action") == VTYPE_STRING &&
      d->GetType("size") == VTYPE_INT && d->GetType("modules") == VTYPE_STRING) {
    // The code as drawn: |size| rows of |size| modules, four to a hexadecimal digit.
    const auto action = d->GetString("action").ToString(), digits = d->GetString("modules").ToString();
    const int size = d->GetInt("size");
    if ((action != "copy" && action != "save") || size < 21 || size > 177 || size % 4 != 1 ||
        digits.size() != static_cast<size_t>(size * size + 3) / 4 || digits.find_first_not_of("0123456789abcdef") != std::string::npos) {
      cb->Failure(400, "Invalid QR code"); return true;
    }
    std::vector<bool> modules(static_cast<size_t>(size) * size);
    for (size_t i = 0; i < modules.size(); ++i) {
      const char digit = digits[i / 4];
      modules[i] = ((digit <= '9' ? digit - '0' : digit - 'a' + 10) >> (3 - i % 4)) & 1;
    }
    const auto url = qr_url_;
    cb->Success(Response()); Hide(true, true);
    DeliverQrCode(s, modules, size, url, action == "copy" ? ScreenshotAction::Copy : ScreenshotAction::Save);
    return true;
  }
  if (kind_ == "translation" && method.starts_with("translation.")) {
    const auto offer = DescribePageTranslationOffer(s, s->content);
    if (!offer || d->GetType("id") != VTYPE_INT || d->GetInt("id") != translation_id_ || offer->GetInt("id") != translation_id_) {
      cb->Failure(409, "The page changed"); return true;
    }
    if (method == "translation.accept" && (d->GetSize() == 2 || (d->GetSize() == 3 && d->GetType("target") == VTYPE_STRING && !d->GetString("target").empty()))) {
      if (!AcceptPageTranslationOffer(s, translation_id_, d->GetString("target").ToString())) {
        cb->Failure(409, "This translation is unavailable"); return true;
      }
    } else if (method == "translation.original" && d->GetSize() == 2) {
      if (!RestorePageTranslation(s, translation_id_)) { cb->Failure(409, "The page is not translated"); return true; }
      cb->Success(Response()); Hide(true, true); return true;
    } else if (method == "translation.settings" && d->GetSize() == 2) {
      cb->Success(Response()); Hide(false); ShowSettings(s); s->settings_window->ShowSection("languages"); return true;
    } else if (method == "translation.never" && d->GetSize() == 2 && !s->private_window && s->session && s->session->preferences) {
      const auto origin = SiteOrigin(s->content);
      auto next = s->session->preferences->Get();
      if (origin.empty() || origin.size() > 300 || (next.translation_excluded_sites.size() >= 500 && !next.translation_excluded_sites.contains(origin))) {
        cb->Failure(400, "Cannot exclude this site"); return true;
      }
      next.translation_excluded_sites.insert(origin);
      const int opening = request_;
      s->session->preferences->Save(std::move(next), [weak = weak_from_this(), owner = std::weak_ptr<State>(s), cb, opening](const std::string& error) {
        if (!error.empty()) { cb->Failure(409, error); return; }
        auto state = owner.lock();
        auto panel = weak.lock();
        cb->Success(panel ? panel->Response() : "{}");
        if (panel && panel->request_ == opening && panel->kind_ == "translation") panel->Hide(true, true);
        if (state && state->session) for (const auto& window : state->session->Windows()) if (window->workspace) window->workspace->Refresh();
      });
      return true;
    } else { cb->Failure(400, "Invalid translation command"); return true; }
    cb->Success(Response()); return true;
  }
  // Settings → Protected content, offered in the window's modal (docs/codecs.md#protected-content-install).
  if (kind_ == "protectedMedia") {
    const auto installer = s->session ? s->session->protected_media_installer : nullptr;
    if (d->GetSize() != 2 || d->GetType("request") != VTYPE_INT || d->GetInt("request") != request_ || !presented_ ||
        !installer || !protected_offer_) { cb->Failure(409, "Protected content offer changed"); return true; }
    if (method == "protected.install") {
      if (!installer->Install()) { cb->Failure(409, "busy"); return true; }
      s->Record("protected_media_install");
    } else if (method == "protected.settings") {
      cb->Success("{}"); Hide(false); ShowSettings(s);
      if (s->settings_window) s->settings_window->ShowSection("protectedMedia");
      return true;
    } else if (method == "protected.open") {
      const auto host = s->session->protected_media;
      if (!host || !host->Available() || !s->workspace) { cb->Failure(409, "notInstalled"); return true; }
      const auto url = protected_url_;
      cb->Success("{}"); Hide(true);
      // The ordinary tab that could not play gives way to the protected one.
      s->workspace->ReopenProtected(url);
      return true;
    } else if (method != "protected.status") { cb->Failure(404, "Unknown Protected content command"); return true; }
    auto reply = CefValue::Create(); reply->SetDictionary(installer->Status());
    cb->Success(CefWriteJSON(reply, JSON_WRITER_DEFAULT));
    return true;
  }
  if (kind_ == "installExtension") {
    if (method != "install.confirm") { cb->Failure(404, "Unknown install confirmation command"); return true; }
    if (d->GetSize() != 2 || d->GetType("request") != VTYPE_INT || d->GetInt("request") != request_ ||
        !presented_ || !install_callback_ || !install_shown_at_) { cb->Failure(409, "Install confirmation changed"); return true; }
    // Chrome's anti-misclick delay, enforced here too, not only by the disabled button.
    if (GetTickCount64() - install_shown_at_ < static_cast<unsigned long long>(install_delay_ms_)) { cb->Failure(409, "Too early"); return true; }
    auto callback = std::move(install_callback_); install_callback_ = nullptr; install_prompt_ = nullptr; install_page_ = 0;
    callback->Continue();
    s->Record("extension_install_accepted");
    cb->Success("{}");
    Hide(true);
    return true;
  }
  if (kind_ == "deleteSpace") {
    if (method != "space.deleteConfirm") { cb->Failure(404, "Unknown delete confirmation command"); return true; }
    if (d->GetSize() != 2 || d->GetType("request") != VTYPE_INT || d->GetInt("request") != request_ ||
        !presented_ || deleting_space_ || !space_delete_) { cb->Failure(409, "Delete confirmation changed"); return true; }
    auto command = CefDictionaryValue::Create();
    command->SetString("method", "space.delete");
    command->SetString("id", space_delete_->GetString("id"));
    command->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
    deleting_space_ = true;
    s->workspace->Handle(command, [weak = weak_from_this(), cb, opening = request_](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
      if (code) cb->Failure(code, error); else cb->Success("{}");
      const auto self = weak.lock();
      if (!self || self->request_ != opening || !self->open_ || self->kind_ != "deleteSpace") return;
      self->deleting_space_ = false;
      if (!code) self->Hide(true);
    });
    return true;
  }
  if (kind_ == "deleteFolder") {
    if (method != "folder.deleteConfirm") { cb->Failure(404, "Unknown delete confirmation command"); return true; }
    if (d->GetSize() != 2 || d->GetType("request") != VTYPE_INT || d->GetInt("request") != request_ ||
        !presented_ || deleting_folder_ || !folder_delete_) { cb->Failure(409, "Delete confirmation changed"); return true; }
    // The sidebar's confirmed removal: native checks the revision and tab count shown here.
    auto command = CefDictionaryValue::Create();
    command->SetString("method", "tree.removeFolder");
    command->SetString("id", folder_delete_->GetString("id"));
    command->SetDouble("expectedRevision", folder_delete_->GetDouble("revision"));
    auto confirmation = CefDictionaryValue::Create();
    confirmation->SetDouble("revision", folder_delete_->GetDouble("revision"));
    confirmation->SetInt("tabs", folder_delete_->GetInt("tabs"));
    command->SetDictionary("confirmation", confirmation);
    deleting_folder_ = true;
    s->workspace->Handle(command, [weak = weak_from_this(), cb, opening = request_](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
      const auto self = weak.lock();
      const bool current = self && self->request_ == opening && self->open_ && self->kind_ == "deleteFolder";
      if (current) self->deleting_folder_ = false;
      if (!code) { cb->Success("{}"); if (current) self->Hide(true); return; }
      // The folder changed meanwhile: show the new counts to confirm again, or close if it is gone.
      if (current && code == 409 && self->folder_delete_ && self->DescribeFolderDelete(self->folder_delete_->GetString("id"))) {
        self->Publish(); cb->Failure(409, "changed"); return;
      }
      cb->Failure(code, error);
      if (current && code == 409) self->Hide(true);
    });
    return true;
  }
  if (kind_ == "moveToProfile") {
    if (method != "move.confirm") { cb->Failure(404, "Unknown move confirmation command"); return true; }
    if (d->GetSize() != 2 || d->GetType("request") != VTYPE_INT || d->GetInt("request") != request_ ||
        !presented_ || moving_tab_ || !profile_move_) { cb->Failure(409, "Move confirmation changed"); return true; }
    // The same command the sidebar sends; the controller validates it and
    // unloads the live pages before moving (WorkspaceController::UnloadThenDispatch).
    auto command = CefDictionaryValue::Create();
    command->SetString("method", "tree.moveToSpace");
    command->SetString("id", profile_move_->GetString("id"));
    command->SetString("space", profile_move_->GetString("space"));
    command->SetBool("unload", true);
    command->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
    moving_tab_ = true;
    s->workspace->Handle(command, [weak = weak_from_this(), cb, opening = request_](int code, const std::string& error,
                                                                                    CefRefPtr<CefDictionaryValue>) {
      if (code) cb->Failure(code, error);
      else cb->Success("{}");
      const auto self = weak.lock();
      if (!self || self->request_ != opening || !self->open_ || self->kind_ != "moveToProfile") return;
      self->moving_tab_ = false;
      if (!code) self->Hide(true);
    });
    return true;
  }
  if (editing_pin()) {
    if (method != "pin.save") { cb->Failure(404, "Unknown pinned page editor command"); return true; }
    if (d->GetSize() != 4 || d->GetType("request") != VTYPE_INT || d->GetInt("request") != request_ ||
        !presented_ || saving_pin_ || !pinned_page_) { cb->Failure(409, "Pinned page editor opening changed"); return true; }
    if (d->GetType("title") != VTYPE_STRING || d->GetType("url") != VTYPE_STRING || d->GetString("url").empty()) {
      cb->Failure(400, "Invalid title or address"); return true;
    }
    saving_pin_ = true;
    std::string error;
    const int code = s->workspace->SetPinnedPage(pinned_page_->GetString("id"), d->GetString("url"), d->GetString("title"), error,
        [weak = weak_from_this(), cb, opening = request_](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
          const auto self = weak.lock();
          if (code) cb->Failure(code, error);
          else cb->Success("{}");
          if (!self || self->request_ != opening || !self->editing_pin()) return;
          self->saving_pin_ = false;
          if (!code) self->Hide(true);
        });
    if (code) { saving_pin_ = false; cb->Failure(code, error); }
    return true;
  }
  if (kind_ == "integration" && method.starts_with("integration.") && integration_ && integration_->HasKey("pull")) {
    const auto id = integration_->GetString("node").ToString();
    const auto key = integration_->GetString("pull").ToString();
    if (!open_ || !presented_ || method != "integration.control" || d->GetSize() != 3 ||
        d->GetType("request") != VTYPE_INT || d->GetInt("request") != request_ ||
        d->GetType("action") != VTYPE_STRING || d->GetString("action") != "open" ||
        !s->workspace || !integration_profile_.lock() || s->workspace->ProfileForNode("") != integration_profile_.lock() ||
        s->workspace->ProfileForNode(id) != integration_profile_.lock() || !s->workspace->HasLivePull(id, key)) {
      cb->Failure(409, "Pull request changed"); return true;
    }
    auto command = CefDictionaryValue::Create();
    command->SetString("method", "live.open");
    command->SetString("id", id);
    command->SetString("key", key);
    Hide(false);
    s->workspace->Handle(command, [cb](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
      if (code) cb->Failure(code, error); else cb->Success("{}");
    });
    return true;
  }
  if (kind_ == "integration" && method.starts_with("integration.") && integration_ &&
      !BrowserIntegrationEnabled(s, integration_->GetString("service").ToString())) { cb->Failure(409, "Integration is disabled"); return true; }
  if (kind_ == "integration" && (method == "integration.open" || method == "integration.join")) {
    if (d->GetSize() != 4 || d->GetType("request") != VTYPE_INT || d->GetInt("request") != request_ ||
        d->GetType("revision") != VTYPE_INT || !integration_ || d->GetInt("revision") != integration_->GetInt("revision") ||
        d->GetType("index") != VTYPE_INT || !integration_ || integration_->GetBool("loading")) { cb->Failure(409, "Integration opening changed"); return true; }
    const auto items = integration_->GetList("items"); const int index = d->GetInt("index");
    if (integration_cached_) {
      if (!items || index < 0 || static_cast<size_t>(index) >= items->GetSize() ||
          !PreviewOpeningValid(s) || !s->workspace->integration_previews() || !s->workspace->integration_previews()->Cached(integration_source_)) {
        cb->Failure(409,"Preview changed"); return true;
      }
      const auto item = items->GetDictionary(index);
      if (method == "integration.open") {
        OpenCachedPreview(item->GetString("token"),false,cb); return true;
      }
      const auto live = LiveIntegration(integration_source_);
      const auto url = item->GetString("join").ToString();
      if (!live || live->id != "googleCalendar" || !IntegrationJoinUrl(url)) {
        cb->Failure(403,"Meeting link unavailable"); return true;
      }
      OpenPreviewInPin(url,{},false,cb);
      return true;
    }
    const auto node = s->workspace->DetachedSeed(integration_->GetString("node"));
    const auto provider = node ? RecentIntegration(node->url) : std::nullopt;
    const auto owner = integration_profile_.lock();
    if (method != "integration.open" || index < 0 || !items || static_cast<size_t>(index) >= items->GetSize() ||
        !node || !node->pinned || node->archived || !provider || node->url != integration_source_ ||
        !owner || s->workspace->ProfileForNode(node->id) != owner || s->workspace->ProfileForNode("") != owner ||
        (integration_->GetString("source") != "history" && !owner->recent_documents.contains(provider->host))) {
      cb->Failure(409, "Integration is unavailable"); return true;
    }
    const auto url = items->GetDictionary(index)->GetString("url").ToString();
    if (!RecentIntegrationPage(*provider,url)) { cb->Failure(403,"Page is outside this integration"); return true; }
    OpenPreviewInPin(url,{},false,cb);
    return true;
  }
  if (kind_ == "integration" && method == "integration.control") {
    if (d->GetSize()!=3 || d->GetType("request")!=VTYPE_INT || d->GetInt("request")!=request_ || d->GetType("action")!=VTYPE_STRING || !integration_) { cb->Failure(409,"Integration opening changed"); return true; }
    const auto action=d->GetString("action");
    if (integration_cached_) {
      if (!PreviewOpeningValid(s)) { cb->Failure(409,"Preview changed"); return true; }
      const auto cache = s->workspace->integration_previews();
      if (action == "createEvent") {
        const auto provider = GoogleIntegration(integration_source_);
        if (!provider || provider->id != "googleCalendar") { cb->Failure(400, "Not a calendar"); return true; }
        OpenPreviewInPin(provider->base + "r/eventedit", {}, false, cb);
        return true;
      }
      if (action == "refresh" && cache && cache->Queued(integration_source_)) {
        cache->Refresh(integration_source_); cb->Success("{}"); return true;
      }
      if (action == "open" || (action == "compose" && integration_->GetBool("composeAvailable") &&
          cache && cache->Cached(integration_source_))) {
        OpenCachedPreview({},action=="compose",cb); return true;
      }
      cb->Failure(400,"Invalid preview control"); return true;
    }
    if (action == "createFigma" || action == "createNotion" || action == "account" ||
        action == "history" || action == "refresh" || action == "open") {
      const auto node = s->workspace->DetachedSeed(integration_->GetString("node"));
      const auto provider = node ? RecentIntegration(node->url) : std::nullopt;
      const auto profile = integration_profile_.lock();
      if (!node || !node->pinned || node->archived || !provider || provider->id != integration_->GetString("service").ToString() ||
          node->url != integration_source_ || !profile || s->workspace->ProfileForNode(node->id) != profile ||
          s->workspace->ProfileForNode("") != profile) { cb->Failure(409,"Document tab changed"); return true; }
      if (action == "history" && provider->id == "notion") {
        profile->recent_documents.erase(provider->host);
        cb->Success("{}"); Hide(false); return true;
      }
      if ((action == "account" && provider->id == "notion") || action == "refresh") {
        if (integration_->GetBool("loading") || (action == "refresh" && !profile->recent_documents.contains(provider->host))) {
          cb->Failure(409, "Document source changed"); return true;
        }
        ReadRecentDocuments(request_, true); cb->Success("{}"); return true;
      }
      if (action == "createFigma" && provider->id == "figma")
        OpenPreviewInPin(std::string(CommandDocumentUrl("newFigmaDesign")),{},false,cb);
      else if (action == "createNotion" && provider->id == "notion")
        OpenPreviewInPin("https://" + provider->host + "/new",{},false,cb);
      else if (action == "open") OpenPreviewInPin(node->url,{},false,cb);
      else cb->Failure(400, "Invalid document action");
      return true;
    }
    cb->Failure(400,"Invalid integration control");return true;
  }
  if (hover_only_) { cb->Failure(404,"Unknown integration command"); return true; }
  if (kind_ == "folderIcon" && method == "folder.setIcon") {
    // Only the folder this opening was for; native validates the name and the folder again.
    if (d->GetSize() != 3 || d->GetType("request") != VTYPE_INT || d->GetInt("request") != request_ || !open_ || !presented_ ||
        !folder_icon_ || d->GetType("icon") != VTYPE_STRING) { cb->Failure(409, "Folder icon opening changed"); return true; }
    auto command = CefDictionaryValue::Create();
    command->SetString("method", "tree.setFolderIcon");
    command->SetString("id", folder_icon_->GetString("id"));
    command->SetString("icon", d->GetString("icon"));
    command->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
    s->workspace->Handle(command, [weak = weak_from_this(), cb, opening = request_](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
      if (code) cb->Failure(code, error); else cb->Success("{}");
      const auto self = weak.lock();
      if (!code && self && self->request_ == opening && self->open_ && self->kind_ == "folderIcon") self->Hide(true);
    });
    return true;
  }
  if (kind_ == "space" && method == "space.edit") {
    // The space editor names the space; the revision check happens natively.
    auto command = d->Copy(false);
    command->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
    const bool deleting = method == "space.delete";
    s->workspace->Handle(command, [weak = weak_from_this(), cb, deleting](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
      auto self = weak.lock(); if (!self) return;
      if (code) { cb->Failure(code, error); return; }
      cb->Success(self->Response());
      if (deleting) self->Hide(true);
    });
    return true;
  }
  if (kind_ == "newSpace" && method == "space.create") {
    // The new-space editor: the space is made only now, with its name, icon
    // and the theme previewed on the window, saved as that space's own theme.
    Theme theme; bool save = false;
    if (d->GetSize() != (d->HasKey("profileId") ? 5U : 4U) || d->GetType("theme") != VTYPE_DICTIONARY ||
        !WorkspaceController::ParseThemeCommand(d->GetDictionary("theme"), theme, save) || !save) { cb->Failure(400, "Invalid space command"); return true; }
    auto command = d->Copy(false); command->Remove("theme");
    command->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
    const auto before = s->workspace->Snapshot()->GetString("activeSpace").ToString();
    s->workspace->Handle(command, [weak = weak_from_this(), cb, theme, before](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
      auto self = weak.lock(); auto s = self ? self->state_.lock() : nullptr; if (!self || !s || !s->workspace) return;
      if (code) { cb->Failure(code, error); return; }
      const auto created = s->workspace->Snapshot()->GetString("activeSpace").ToString();
      if (created.empty() || created == before) { cb->Failure(500, "The new space did not open"); return; }
      self->draft_theme_ = false;
      s->workspace->SetTheme(theme, true, [weak, cb](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
        auto self = weak.lock(); if (!self) return;
        if (code) { cb->Failure(code, error); return; }
        cb->Success(self->Response()); self->Hide(true);
      }, created);
    });
    return true;
  }
  if ((kind_ == "theme" || kind_ == "space" || kind_ == "newSpace" || kind_ == "spaceTheme") && method == "workspace.setTheme") {
    Theme theme; bool save = false;
    if (!WorkspaceController::ParseThemeCommand(d, theme, save)) { cb->Failure(400, "Invalid theme command"); return true; }
    // The new-space editor only previews; its theme is saved with the space.
    if (kind_ == "newSpace") { if (save) { cb->Failure(400, "Create the space to keep its theme"); return true; } draft_theme_ = true; }
    // The sidebar's Create Space form owns this preview: closing the editor keeps
    // it; Create saves it to the new Space, Cancel reverts it (sidebar_actions.cpp).
    if (kind_ == "spaceTheme" && save) { cb->Failure(400, "Create the space to keep its theme"); return true; }
    s->workspace->SetTheme(theme, save, [weak = weak_from_this(), cb, save](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
      auto self = weak.lock(); if (!self) return;
      if (code) { cb->Failure(code, error); return; }
      cb->Success(save ? self->Response() : "{}");
    },d->GetString("spaceId").ToString());
    return true;
  }
  if (kind_ == "archive" && method == "tree.restore" && d->GetSize() == 2 && d->GetType("id") == VTYPE_STRING) {
    // Restore only an archived tab; the revision check happens in the controller.
    if (!s->workspace->IsArchived(d->GetString("id").ToString())) { cb->Failure(404, "Archived tab is no longer available"); return true; }
    auto command = CefDictionaryValue::Create(); command->SetString("method", "tree.restore"); command->SetString("id", d->GetString("id"));
    command->SetDouble("expectedRevision", s->workspace->tree_revision());
    s->workspace->Handle(command, [weak = weak_from_this(), cb](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
      auto self = weak.lock(); if (!self) return;
      if (code) { cb->Failure(code, error); return; }
      cb->Success(self->Response()); self->Hide(true);
    });
    return true;
  }
  if (kind_ == "reader" && method == "reader.settings" && d->GetSize() == 2 && d->GetType("settings") == VTYPE_DICTIONARY) {
    // Reader settings, from the gear on a reader page (reader/reader_mode.cpp): shown on the open
    // reader page at once, then saved for every reader page.
    const auto settings = ReaderSettingsFrom(d->GetDictionary("settings"));
    if (!settings) { cb->Failure(400, "Invalid reader settings"); return true; }
    if (!s->content || !IsReaderUrl(s->content->GetMainFrame()->GetURL().ToString())) { cb->Failure(409, "The page is not in reader mode"); return true; }
    ChangeReaderSettings(s, *settings, [weak = weak_from_this(), cb](const std::string& failure) {
      const auto self = weak.lock(); if (!self) return;
      if (!failure.empty()) { cb->Failure(500, failure); return; }
      cb->Success(self->Response()); self->Publish();
    });
    return true;
  }
  if (kind_ == "site" && method == "site.blocker") {
    // The built-in ad blocker on or off for the visible page's site, then a reload, as uBO's own popup does.
    if (d->GetSize() != 2 || d->GetType("enabled") != VTYPE_BOOL || !s->content || !site_blocker_ || !site_blocker_->GetBool("available")) {
      cb->Failure(409, "The ad blocker is not available for this page"); return true;
    }
    const bool enabled = d->GetBool("enabled");
    SetSiteBlocking(s, s->content->GetMainFrame()->GetURL().ToString(), enabled,
        [weak = weak_from_this(), owner = std::weak_ptr<State>(s), cb, enabled, opening = request_](CefRefPtr<CefDictionaryValue>, const std::string& error) {
          if (!error.empty()) { cb->Failure(409, error); return; }
          const auto self = weak.lock(); const auto state = owner.lock();
          if (self && self->request_ == opening && self->site_blocker_) {
            self->site_blocker_->SetBool("enabled", enabled); self->site_blocker_->SetDouble("blocked", 0);
          }
          cb->Success(self ? self->Response() : "{}");
          if (state && state->content) state->content->Reload();
          if (state) { auto data = CefDictionaryValue::Create(); data->SetBool("enabled", enabled); state->Record("site_blocker_changed", data); }
        });
    return true;
  }
  if (kind_ == "site") {
    // Changes apply to the visible page's origin only, echoed back by the UI.
    std::string error; int code = -1;
    if (method == "site.set" && d->GetSize() == 4 && d->GetType("origin") == VTYPE_STRING &&
        d->GetType("key") == VTYPE_STRING && d->GetType("value") == VTYPE_STRING)
      code = SetSitePermission(s, d->GetString("origin"), d->GetString("key"), d->GetString("value"), error);
    else if (method == "site.reset" && d->GetSize() == 2 && d->GetType("origin") == VTYPE_STRING)
      code = ResetSitePermissions(s, d->GetString("origin"), error);
    else if (method == "site.autoPip" && d->GetSize() == 3 && d->GetType("origin") == VTYPE_STRING && d->GetType("value") == VTYPE_BOOL) {
      // Saved per site in Red's preferences (applies to every window).
      const auto origin = d->GetString("origin").ToString();
      if (origin.empty() || origin != SiteOrigin(s->content) || !s->session || !s->session->preferences) { cb->Failure(409, "The page changed; reopen site controls"); return true; }
      auto next = s->session->preferences->Get();
      if (next.auto_pip_sites.size() >= 500 && !next.auto_pip_sites.contains(origin)) { cb->Failure(409, "Too many sites with their own setting"); return true; }
      next.auto_pip_sites[origin] = d->GetBool("value");
      s->session->preferences->Save(next, [weak = weak_from_this(), cb](const std::string& failure) {
        const auto self = weak.lock(); if (!self) return;
        if (!failure.empty()) { cb->Failure(500, failure); return; }
        // The switch shows the saved value, published like site.set's.
        cb->Success(self->Response()); self->Publish();
      });
      return true;
    }
    else if (method == "site.volume" && d->GetSize() == 4 && d->GetType("origin") == VTYPE_STRING && d->GetType("value") == VTYPE_INT &&
             d->GetType("save") == VTYPE_BOOL) {
      // The site's tab volume (site/site_volume.h): heard at once on its pages in this window
      // while the slider moves; saved for the site (every window, later visits) when it is let go.
      const auto origin = d->GetString("origin").ToString();
      const int percent = d->GetInt("value");
      if (!SiteVolumeAvailable() || percent < kSiteVolumeMin || percent > kSiteVolumeMax) { cb->Failure(400, "Invalid volume"); return true; }
      if (origin.empty() || origin != SiteOrigin(s->content) || !s->session || !s->session->preferences) { cb->Failure(409, "The page changed; reopen site controls"); return true; }
      if (!d->GetBool("save")) { ApplyVolumeToOrigin(s, origin, percent); cb->Success(Response()); return true; }
      SaveSiteVolume(s, origin, percent, [weak = weak_from_this(), cb](int code, const std::string& failure) {
        const auto self = weak.lock(); if (!self) return;
        if (code) { cb->Failure(code, failure); return; }
        cb->Success(self->Response()); self->Publish();
      });
      return true;
    }
    else if (method == "site.developer" && d->GetSize() == 3 && d->GetType("origin") == VTYPE_STRING && d->GetType("value") == VTYPE_BOOL) {
      // Developer mode for this site (windows/developer_mode.h); applies to every window.
      const auto origin = d->GetString("origin").ToString();
      if (origin.empty() || origin != SiteOrigin(s->content) || s->private_window) { cb->Failure(409, "The page changed; reopen site controls"); return true; }
      const bool started = SetDeveloperSite(s, s->content->GetMainFrame()->GetURL().ToString(), d->GetBool("value"),
          [weak = weak_from_this(), cb](const std::string& failure) {
            const auto self = weak.lock(); if (!self) return;
            if (!failure.empty()) { cb->Failure(500, failure); return; }
            cb->Success(self->Response()); self->Publish();
          });
      if (!started) cb->Failure(409, "Developer mode is off or this page is not a website");
      return true;
    }
    else if (method == "site.boostEditor" && (d->GetSize() == 1 || (d->GetSize() == 2 && d->GetType("id") == VTYPE_STRING)) && s->content) {
      // The editor is its own window bound to this page's host (windows/boost_window.cpp): a Boost of the
      // site by id, or a new one (Zen's Boost button).
      const auto page = s->content;
      cb->Success(Response()); Hide(false);
      ShowBoostEditor(s, page, d->GetSize() == 2 ? d->GetString("id").ToString() : ""); return true;
    }
    else if (method == "site.boostToggle" && d->GetSize() == 2 && d->GetType("id") == VTYPE_STRING && s->content && s->session && s->session->boosts) {
      // Zen's site panel: a Boost's row turns it on (the others off) or off.
      const auto key = BoostKeyFromOrigin(SiteOrigin(s->content));
      if (key.empty() || !s->session->boosts->Find(key, d->GetString("id"))) { cb->Failure(409, "The page changed; reopen site controls"); return true; }
      s->session->boosts->ToggleActive(key, d->GetString("id"));
      if (const auto failure = SaveBoosts(*s->session); !failure.empty()) { cb->Failure(500, failure); return true; }
      RefreshBoosts(*s->session);
      cb->Success(Response()); Publish(); return true;
    }
    else if (method == "site.reload" && d->GetSize() == 1 && s->content) {
      s->content->Reload(); cb->Success(Response()); Hide(true); return true;
    }
    else if (method == "site.capture" && d->GetSize() == 1 && s->content) {
      // The capture overlay opens on the page once this popup is gone.
      cb->Success(Response()); Hide(false);
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
        if (const auto state = weak.lock()) StartCapturePicker(state);
      }, std::weak_ptr<State>(s)), 160);
      return true;
    }
    else if (method == "site.reader" && d->GetSize() == 1 && s->content) {
      // Enter or leave reader mode once this popup is gone (reader/reader_mode.cpp).
      cb->Success(Response()); Hide(false);
      ToggleReaderMode(s);
      return true;
    }
    else if (method == "site.share" && d->GetSize() == 1) {
      // The visible page's address from the native snapshot, never from the UI.
      const auto snapshot = s->workspace->Snapshot();
      const auto url = snapshot->GetString("url").ToWString();
      if (url.empty()) { cb->Failure(409, "No page address to copy"); return true; }
      // The Windows share sheet, anchored to the main window (this popup hides
      // first so the sheet takes focus). Falls back to copying the address.
      const auto entry = s->content ? s->content->GetHost()->GetVisibleNavigationEntry() : nullptr;
      const auto title = entry ? entry->GetTitle().ToWString() : std::wstring{};
      const HWND owner = s->window ? s->window->GetWindowHandle() : nullptr;
      cb->Success(Response()); Hide(true);
      if (ShowShareSheet(owner, url, title)) { s->Record("page_share_opened"); return true; }
      const int failure = CopyLinkText(owner, url);
      std::string_view locale = "en";
      if (s->session) locale = s->session->interface_locale;
      const auto message = failure == 409 ? InterfaceMessage::WindowClipboardBusy :
          failure ? InterfaceMessage::WindowCopyFailed : InterfaceMessage::WindowCopied;
      if (s->embedded) s->embedded->Notify("copy", CefString(InterfaceText(locale, message)).ToWString());
      if (!failure) s->Record("page_link_copied");
      return true;
    }
    else if (method == "extension.open" && d->GetSize() == 2 && d->GetType("id") == VTYPE_STRING) {
      const auto* item = s->extensions ? s->extensions->Find(d->GetString("id")) : nullptr;
      if (!item) { cb->Failure(404, "Extension is no longer installed"); return true; }
      if (s->probe) {
        auto data = CefDictionaryValue::Create(); data->SetString("name", item->name);
        data->SetBool("icon", !item->icon.empty()); data->SetBool("popup", !item->popup.empty());
        s->Record("extension_open_clicked", data);
      }
      cb->Success(Response());
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
      // As a click on its toolbar button (Red engine patch 02): Chrome grants
      // the visible page's per-tab permissions (activeTab, tab capture) and
      // either asks us to show the popup it names (set at runtime too) or
      // dispatches action.onClicked itself (popup-less extensions, e.g. PiP).
      if (item->action && s->content) {
        const std::string id = item->id;
        CefString popup_url;
        const int ran = s->content->GetHost()->RunExtensionAction(id, popup_url);
        const std::string origin = "chrome-extension://" + id + "/", url = popup_url.ToString();
        if (s->probe) {
          auto data = CefDictionaryValue::Create(); data->SetInt("result", ran); data->SetBool("popup_url", !url.empty());
          s->Record("extension_action_run", data);
        }
        if (ran == 2) { Hide(true); return true; }
        if (ran == 1 && url.starts_with(origin) && s->extension_popup && window_) {
          const auto bounds = window_->GetBounds();
          Hide(false);
          s->extension_popup->Open(id, url.substr(origin.size()), CefPoint(bounds.x + bounds.width, bounds.y));
          return true;
        }
      }
#endif
      if (!item->popup.empty() && s->extension_popup && window_) {
        // The popup takes the popover's place, right-aligned under the toolbar.
        const auto bounds = window_->GetBounds();
        const std::string id = item->id, popup = item->popup;
        Hide(false);
        s->extension_popup->Open(id, popup, CefPoint(bounds.x + bounds.width, bounds.y));
      } else if (!item->options.empty()) {
        const std::string url = "chrome-extension://" + item->id + "/" + item->options;
        Hide(false); s->workspace->AdoptExtensionPage(url);
      }
      return true;
    }
    else if (method == "site.menu" && d->GetSize() == 3 && d->GetType("x") == VTYPE_INT && d->GetType("y") == VTYPE_INT && window_) {
      SiteMenu(d->GetInt("x"), d->GetInt("y"), cb); return true;
    }
    else if (method == "extension.menu" && d->GetSize() == 4 && d->GetType("id") == VTYPE_STRING && d->GetType("x") == VTYPE_INT &&
             d->GetType("y") == VTYPE_INT && window_ && s->extensions && s->extensions->Find(d->GetString("id"))) {
      // Right click on an extension: Open / Pin to Top Bar / Manage, at the pointer (panel DIP).
      const auto bounds = window_->GetBounds(); const std::string id = d->GetString("id");
      const int x = std::clamp(d->GetInt("x"), 0, bounds.width), y = std::clamp(d->GetInt("y"), 0, bounds.height);
      // The popover stays while the menu is open (as with its native menus) and gets focus back.
      cb->Success(Response()); menu_open_ = true;
      ShowExtensionMenu(s, id, CefPoint(bounds.x + x, bounds.y + y), CefPoint(bounds.x + bounds.width, bounds.y), window_,
          [weak = weak_from_this()] { if (auto self = weak.lock()) self->MenuDone(); },
          [weak = weak_from_this()] { if (auto self = weak.lock()) self->MenuClosed(); });
      return true;
    }
    else if (method == "extension.store" && d->GetSize() == 1) {
      cb->Success(Response()); Hide(false);
      s->workspace->OpenLink(kChromeWebStoreUrl, true); return true;
    }
    if (code > 0) { cb->Failure(code, error); return true; }
    if (code == 0) { cb->Success(Response()); Publish(); return true; }
  }
  if (kind_ == "history" && HandleHistoryCommand(s, method, d, cb, [weak = weak_from_this()] {
        if (auto self = weak.lock()) self->Hide(false);
      })) return true;
  if (kind_ == "downloads" && s->downloads) {
    if (method == "downloads.openPage" && d->GetSize() == 1) { s->workspace->OpenDownloads(); cb->Success(Response()); Hide(false); return true; }
    if (method == "downloads.clear" && d->GetSize() == 1) { s->downloads->ClearFinished(false); cb->Success(Response()); return true; }
    const auto action = d->GetType("action") == VTYPE_STRING ? d->GetString("action").ToString() : "";
    if (method == "downloads.control" && d->GetSize() == 3 && d->GetType("id") == VTYPE_INT && d->GetInt("id") >= 0 &&
        (action == "cancel" || action == "pause" || action == "resume" || action == "open" || action == "show" || action == "remove" || action == "drag")) {
      std::string error;
      if (action == "drag") {
        // Answered first: Windows runs its drag loop until the drop, longer
        // than the UI waits for a reply. The drag starts from this window.
        cb->Success(Response());
        s->downloads->Control(static_cast<uint32_t>(d->GetInt("id")), action, error, window_ ? window_->GetWindowHandle() : nullptr);
        return true;
      }
      if (const int code = s->downloads->Control(static_cast<uint32_t>(d->GetInt("id")), action, error)) { cb->Failure(code, error); return true; }
      cb->Success(Response()); return true;
    }
    if (method == "downloads.menu" && d->GetSize() == 4 && d->GetType("id") == VTYPE_INT && d->GetType("x") == VTYPE_INT && d->GetType("y") == VTYPE_INT) {
      DownloadMenu(d->GetInt("id"), d->GetInt("x"), d->GetInt("y"), cb); return true;
    }
  }
  cb->Failure(400, "Unsupported panel command"); return true;
}
}  // namespace red
