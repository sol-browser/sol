#include "windows/extension_popup.h"
#include "app/browsing_profiles.h"
#include "app/session.h"
#include "web_url.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include "experiments/capture_mute_probe.h"
#include "experiments/extension_popup_probe.h"
#include "extensions/extension_manifest.h"
#include "extensions/extension_catalog.h"
#include "include/base/cef_callback.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/cef_download_handler.h"
#include "downloads/download_manager.h"
#include "include/views/cef_display.h"
#include "include/views/cef_box_layout.h"
#include "include/wrapper/cef_closure_task.h"
#include "extensions/pinned_extensions.h"
#include "interface_strings.h"
#include "workspace/controller.h"

namespace red {
namespace {
// Sol starts at a readable width and keeps Chrome's maximum size and minimum height.
const CefSize kMinimum(320, 25), kMaximum(800, 600), kInitialSize(kMinimum.width, 120);
// A size the user drags the edges to: at least this, at most the work area.
const CefSize kUserMinimum(200, 120);
constexpr int kHeaderHeight = 30;  // DIP: the bar the popup is moved by, with its pin and close buttons.
constexpr int kHeaderButton = 34;  // DIP: width of each header button.
// Segoe Fluent Icons (Windows 11; Segoe MDL2 Assets on Windows 10): Pin, ChromeClose.
constexpr wchar_t kPinGlyph[] = L"\uE718", kCloseGlyph[] = L"\uE8BB";
constexpr int kKeepOpenCommand = MENU_ID_USER_FIRST + 1, kDefaultSizeCommand = MENU_ID_USER_FIRST + 2;

std::string Origin(const std::string& id) { return "chrome-extension://" + id + "/"; }
bool IsWebLink(const std::string& url) { return HasWebScheme(url); }

// The popup windows by their root HWND, for the window procedures below.
std::map<HWND, std::weak_ptr<ExtensionPopup>>& PopupWindows() {
  static std::map<HWND, std::weak_ptr<ExtensionPopup>> windows;
  return windows;
}
std::shared_ptr<ExtensionPopup> PopupFor(HWND root) {
  const auto found = PopupWindows().find(root);
  return found == PopupWindows().end() ? nullptr : found->second.lock();
}
// The page's windows cover the frame's resize border; they let those
// through to the popup's own window, as Sol's main window does for its pages.
LRESULT CALLBACK PopupChildMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR) {
  if (message == WM_NCDESTROY) RemoveWindowSubclass(window, PopupChildMessage, id);
  if (message == WM_NCHITTEST) {
    static thread_local bool asking = false;
    const HWND root = GetAncestor(window, GA_ROOT);
    if (!asking && root && root != window) {
      asking = true;
      const LRESULT hit = SendMessageW(root, WM_NCHITTEST, 0, lparam);
      asking = false;
      if ((hit >= HTLEFT && hit <= HTBOTTOMRIGHT) || hit == HTCAPTION) return HTTRANSPARENT;
    }
  }
  return DefSubclassProc(window, message, wparam, lparam);
}
// The popup's own window: the user's size loop, the header (moves it), the smallest size.
LRESULT CALLBACK PopupRootMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR) {
  static thread_local bool sizing = false, moving = false;
  switch (message) {
    case WM_NCDESTROY:
      PopupWindows().erase(window);
      RemoveWindowSubclass(window, PopupRootMessage, id);
      break;
    case WM_NCHITTEST: {
      const LRESULT hit = DefSubclassProc(window, message, wparam, lparam);
      const auto popup = PopupFor(window);
      if (hit == HTCLIENT && popup && popup->OnGrip(window, POINT{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))})) return HTCAPTION;
      return hit;
    }
    case WM_WINDOWPOSCHANGED:
    case WM_ACTIVATE:
      // Views and Chrome add child windows after the page loaded (the header's): cover them too.
      EnumChildWindows(window, [](HWND child, LPARAM) -> BOOL { SetWindowSubclass(child, PopupChildMessage, 1, 0); return TRUE; }, 0);
      break;
    case WM_ENTERSIZEMOVE: sizing = moving = false; break;
    case WM_SIZING: {
      // Not smaller than kUserMinimum (Windows' minimum track size would also limit our own SetBounds).
      const double scale = GetDpiForWindow(window) / 96.0;
      auto& rect = *reinterpret_cast<RECT*>(lparam);
      const LONG width = static_cast<LONG>(std::lround(kUserMinimum.width * scale));
      const LONG height = static_cast<LONG>(std::lround(kUserMinimum.height * scale));
      if (rect.right - rect.left < width) {
        if (wparam == WMSZ_LEFT || wparam == WMSZ_TOPLEFT || wparam == WMSZ_BOTTOMLEFT) rect.left = rect.right - width;
        else rect.right = rect.left + width;
      }
      if (rect.bottom - rect.top < height) {
        if (wparam == WMSZ_TOP || wparam == WMSZ_TOPLEFT || wparam == WMSZ_TOPRIGHT) rect.top = rect.bottom - height;
        else rect.bottom = rect.top + height;
      }
      if (!sizing) { sizing = true; if (const auto popup = PopupFor(window)) popup->UserSizeStarted(); }
      break;
    }
    case WM_MOVING: moving = true; break;
    case WM_EXITSIZEMOVE:
      if (const auto popup = PopupFor(window)) {
        if (sizing) popup->UserSizeEnded();
        else if (moving) popup->UserMoved();
      }
      sizing = moving = false;
      break;
    default: break;
  }
  return DefSubclassProc(window, message, wparam, lparam);
}

class PopupClient final : public CefClient, public CefLifeSpanHandler, public CefRequestHandler, public CefDisplayHandler,
    public CefKeyboardHandler, public CefContextMenuHandler, public CefLoadHandler, public CefDownloadHandler {
 public:
  PopupClient(std::weak_ptr<ExtensionPopup> owner, std::weak_ptr<State> state, std::string id)
      : owner_(std::move(owner)), state_(std::move(state)), id_(std::move(id)) {}
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  // Downloads the popup starts (an export button: <a download> with a blob: link) go to the
  // profile's downloads like a tab's; without a handler an Alloy browser cancels them.
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  // window.close() right after an export: hide the popup until its downloads end (CEF would
  // cancel them with the browser); ExtensionPopup::DownloadEnded closes it then.
  bool DoClose(CefRefPtr<CefBrowser> browser) override {
    if (active_.empty()) return false;
    if (const auto owner = owner_.lock()) owner->HideForDownloads(browser->GetIdentifier());
    return true;
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    const auto state = state_.lock(); if (!state) return;
    const auto profile = ProfileForBrowser(state, browser);
    if (const auto downloads = profile ? profile->downloads : state->downloads) downloads->BrowserClosed(browser->GetIdentifier());
  }
  bool CanDownload(CefRefPtr<CefBrowser>, const CefString&, const CefString&) override {
    const auto state = state_.lock(); return state && state->downloads;
  }
  bool OnBeforeDownload(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item, const CefString& suggested_name,
                        CefRefPtr<CefBeforeDownloadCallback> callback) override {
    const auto state = state_.lock(); if (!state) return false;
    const auto profile = ProfileForBrowser(state, browser);
    const auto downloads = profile ? profile->downloads : state->downloads;
    // A Save As dialog (when the user asks where to save) belongs to the window's sidebar shell.
    const auto shell = state->browsers.find(state->shell_id.load());
    const bool accepted = downloads && downloads->OnBeforeDownload(browser, shell != state->browsers.end() ? shell->second : nullptr,
                                                                   item, suggested_name, callback);
    if (accepted && active_.insert(item->GetId()).second)
      if (const auto owner = owner_.lock()) owner->DownloadStarted(browser->GetIdentifier());
    return accepted;
  }
  void OnDownloadUpdated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
                         CefRefPtr<CefDownloadItemCallback> callback) override {
    const auto state = state_.lock(); if (!state) return;
    const auto profile = ProfileForBrowser(state, browser);
    if (const auto downloads = profile ? profile->downloads : state->downloads) downloads->OnUpdated(item, callback);
    if ((item->IsComplete() || item->IsCanceled() || item->IsInterrupted()) && active_.erase(item->GetId()))
      if (const auto owner = owner_.lock()) owner->DownloadEnded(browser->GetIdentifier());
  }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    const auto owner = owner_.lock();
    if (owner) owner->SetBrowser(browser);
    // A size the user gave this extension's popup is kept: no sizing by the document.
    if (!owner || !owner->manual_size()) browser->GetHost()->SetAutoResizeEnabled(true, kMinimum, kMaximum);
  }
  // Links and window.open from the popup open as workspace tabs, like Chrome
  // opens them in the window's tab strip; the popup then closes.
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString& url, const CefString&,
      cef_window_open_disposition_t, bool, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&,
      CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override {
    OpenAsTab(url.ToString()); return true;
  }
  // The popup document stays inside its extension. Navigating elsewhere opens
  // a tab instead (a user's link click); everything else is cancelled.
  bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request, bool gesture, bool) override {
    const auto url = request->GetURL().ToString();
    if (!frame->IsMain() || url.starts_with(Origin(id_))) return false;
    if (gesture) OpenAsTab(url);
    return true;
  }
  bool OnAutoResize(CefRefPtr<CefBrowser> browser, const CefSize& size) override {
    const auto owner = owner_.lock();
    if (owner && owner->Owns(browser->GetIdentifier())) owner->Resize(size);
    return true;
  }
  bool OnPreKeyEvent(CefRefPtr<CefBrowser>, const CefKeyEvent& event, CefEventHandle, bool*) override {
    if (event.type != KEYEVENT_RAWKEYDOWN || event.windows_key_code != VK_ESCAPE) return false;
    if (auto owner = owner_.lock()) owner->Close(); return true;
  }
  // No Back/Reload/View source on an extension popup; editing commands stay. Elsewhere
  // the menu has the window's own items: keep it open, and back to the default size.
  void OnBeforeContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefContextMenuParams> params,
                           CefRefPtr<CefMenuModel> model) override {
    if (params->GetTypeFlags() & (CM_TYPEFLAG_EDITABLE | CM_TYPEFLAG_SELECTION)) return;
    model->Clear();
    const auto owner = owner_.lock(); const auto state = state_.lock();
    if (!owner || !state) return;
    const std::string locale = state->session ? state->session->interface_locale : "en";
    model->AddCheckItem(kKeepOpenCommand, InterfaceText(locale, InterfaceMessage::MenuExtensionKeepOpen));
    model->SetChecked(kKeepOpenCommand, owner->keep_open());
    model->AddItem(kDefaultSizeCommand, InterfaceText(locale, InterfaceMessage::MenuExtensionDefaultSize));
    model->SetEnabled(kDefaultSizeCommand, owner->manual_size());
  }
  bool OnContextMenuCommand(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefContextMenuParams>,
                            int command, EventFlags) override {
    const auto owner = owner_.lock();
    if (!owner) return false;
    if (command == kKeepOpenCommand) { owner->ToggleKeepOpen(); return true; }
    if (command == kDefaultSizeCommand) { owner->ResetSize(); return true; }
    return false;
  }
  void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int status) override {
    if (!frame->IsMain()) return;
    if (const auto owner = owner_.lock(); owner && owner->Owns(browser->GetIdentifier())) owner->Loaded();
    auto state = state_.lock(); if (!state || !state->probe) return;
    auto data = CefDictionaryValue::Create(); data->SetInt("status", status);
    data->SetBool("extension_origin", frame->GetURL().ToString().starts_with(Origin(id_)));
    data->SetInt("style", browser->GetHost()->GetRuntimeStyle());
    state->Record("ext_popup_loaded", data);
  }
  bool OnConsoleMessage(CefRefPtr<CefBrowser>, cef_log_severity_t, const CefString& message, const CefString&, int) override {
    // Probe evidence from the owned fixture extension only.
    auto state = state_.lock(); const auto text = message.ToString();
    if (state && state->probe && text.starts_with("RED_EXT_POPUP:")) {
      auto data = CefDictionaryValue::Create(); data->SetString("result", text.substr(14, 4000));
      state->Record("ext_popup_query", data);
    }
    if (state && state->probe && text.starts_with("RED_EXT_POPUP_REPORT:")) {
      auto data = CefDictionaryValue::Create(); data->SetString("report", text.substr(21, 4000));
      state->Record("ext_popup_report", data);
    }
    // The page's own background at its top (Fit's sibling, ExtensionPopup::SampleBackground):
    // the header takes it, so it reads as part of the popup. Only "r,g,b" is accepted.
    if (text.starts_with("RED_EXT_POPUP_BG:") && text.size() < 40) {
      int r = -1, g = -1, b = -1; char tail = 0;
      if (sscanf_s(text.c_str() + 17, "%d,%d,%d%c", &r, &g, &b, &tail, 1) == 3 && r >= 0 && r < 256 && g >= 0 && g < 256 && b >= 0 && b < 256)
        if (const auto owner = owner_.lock()) owner->SetHeaderColor(static_cast<cef_color_t>(0xFF000000u | (r << 16) | (g << 8) | b));
    }
    if (state) ObserveCaptureMuteProbe(state, text);
    return false;
  }
 private:
  void OpenAsTab(const std::string& url) {
    auto state = state_.lock();
    if (!state || !state->workspace || !(IsWebLink(url) || url.starts_with(Origin(id_)))) return;
    // Same-extension pages are the extension's own request, like tabs.create.
    if (IsWebLink(url)) state->workspace->OpenLink(url, true); else state->workspace->AdoptExtensionPage(url);
    // The new tab is in this popup's window: give that window activation before the popup
    // goes, or Windows can hand it to another Sol window (a popup of a private window
    // runs in the main profile, user report 2026-11-17), and once more after.
    if (state->window) state->window->Activate();
    // A kept-open popup stays (it reloads for the new tab when that one is shown).
    if (auto owner = owner_.lock(); owner && !owner->keep_open()) owner->Close();
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
      if (const auto state = weak.lock(); state && state->window && !state->window->IsMinimized()) state->window->Activate();
    }, state_), 150);
  }
  std::weak_ptr<ExtensionPopup> owner_;
  std::weak_ptr<State> state_;
  std::string id_;
  std::set<uint32_t> active_;  // This popup's unfinished downloads.
  IMPLEMENT_REFCOUNTING(PopupClient);
};
class PopupView final : public CefBrowserViewDelegate {
 public: cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
 private: IMPLEMENT_REFCOUNTING(PopupView);
};
// The header's pin and close buttons.
class HeaderButtons final : public CefButtonDelegate {
 public:
  explicit HeaderButtons(std::weak_ptr<ExtensionPopup> owner) : owner_(std::move(owner)) {}
  static constexpr int kPin = 1, kClose = 2;
  void OnButtonPressed(CefRefPtr<CefButton> button) override {
    const auto owner = owner_.lock();
    if (!owner) return;
    if (button->GetID() == kPin) owner->ToggleKeepOpen();
    else if (button->GetID() == kClose) owner->Close();
  }
 private:
  std::weak_ptr<ExtensionPopup> owner_;
  IMPLEMENT_REFCOUNTING(HeaderButtons);
};
// A glyph of the Windows icon font drawn by GDI into a CefImage at the usual display
// scales (Views' own text rendering did not find the font: the buttons showed boxes).
// Grayscale antialiasing, white on black, gives the coverage that becomes the alpha.
// |pill|: an ARGB rounded box behind the glyph (a pressed toggle), 0 for none.
CefRefPtr<CefImage> GlyphImage(const wchar_t* glyph, cef_color_t color, cef_color_t pill = 0) {
  constexpr int kWidthDip = 28, kHeightDip = 22, kGlyphPx = 11, kRadiusDip = 6;  // At 100 %.
  auto image = CefImage::CreateImage();
  for (const float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f, 3.0f}) {
    const int width = static_cast<int>(std::lround(kWidthDip * scale)), height = static_cast<int>(std::lround(kHeightDip * scale));
    BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height; info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    const HDC dc = CreateCompatibleDC(nullptr);
    const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dc || !bitmap || !bits) { if (bitmap) DeleteObject(bitmap); if (dc) DeleteDC(dc); continue; }
    const HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
    HFONT font = CreateFontW(-static_cast<int>(std::lround(kGlyphPx * scale)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe Fluent Icons");
    const HGDIOBJ old_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
    RECT box{0, 0, width, height};
    DrawTextW(dc, glyph, -1, &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();
    // Coverage -> premultiplied BGRA: the glyph in |color| over the antialiased pill.
    auto* pixels = static_cast<uint8_t*>(bits);
    const double cr = (color >> 16) & 0xFF, cg = (color >> 8) & 0xFF, cb = color & 0xFF;
    const double pa = ((pill >> 24) & 0xFF) / 255.0, pr = (pill >> 16) & 0xFF, pg = (pill >> 8) & 0xFF, pb = pill & 0xFF;
    const double radius = kRadiusDip * scale;
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
      auto* p = pixels + (static_cast<size_t>(y) * width + x) * 4;
      const double glyph_a = std::max({p[0], p[1], p[2]}) / 255.0;
      // Signed distance to the rounded box, one pixel of antialiasing.
      const double qx = std::max(std::abs(x + 0.5 - width / 2.0) - (width / 2.0 - radius), 0.0);
      const double qy = std::max(std::abs(y + 0.5 - height / 2.0) - (height / 2.0 - radius), 0.0);
      const double pill_a = pa * std::clamp(radius - std::sqrt(qx * qx + qy * qy) + 0.5, 0.0, 1.0);
      const double a = glyph_a + pill_a * (1 - glyph_a);
      p[0] = static_cast<uint8_t>(std::lround(cb * glyph_a + pb * pill_a * (1 - glyph_a)));
      p[1] = static_cast<uint8_t>(std::lround(cg * glyph_a + pg * pill_a * (1 - glyph_a)));
      p[2] = static_cast<uint8_t>(std::lround(cr * glyph_a + pr * pill_a * (1 - glyph_a)));
      p[3] = static_cast<uint8_t>(std::lround(a * 255));
    }
    image->AddBitmap(scale, width, height, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_PREMULTIPLIED, bits,
                     static_cast<size_t>(width) * height * 4);
    SelectObject(dc, old_font); DeleteObject(font);
    SelectObject(dc, old_bitmap); DeleteObject(bitmap); DeleteDC(dc);
  }
  return image;
}
CefRefPtr<CefLabelButton> HeaderButton(CefRefPtr<HeaderButtons> delegate, int id, const wchar_t* glyph, const std::string& tip,
                                       cef_color_t text) {
  auto button = CefLabelButton::CreateLabelButton(delegate, "");
  button->SetID(id);
  button->SetImage(CEF_BUTTON_STATE_NORMAL, GlyphImage(glyph, text));
  button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
  button->SetMinimumSize(CefSize(kHeaderButton, kHeaderHeight));
  button->SetMaximumSize(CefSize(kHeaderButton, kHeaderHeight));
  button->SetInkDropEnabled(true);
  button->SetFocusable(false);
  button->SetTooltipText(tip); button->SetAccessibleName(tip);
  return button;
}
class PopupWindow final : public CefWindowDelegate {
 public:
  PopupWindow(std::weak_ptr<ExtensionPopup> owner, std::weak_ptr<State> state, CefRefPtr<CefBrowserView> view)
      : owner_(std::move(owner)), state_(std::move(state)), view_(view) {}
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
  bool IsFrameless(CefRefPtr<CefWindow>) override { return true; }
  // By the frame's edges; Windows' size loop tells the popup (PopupRootMessage).
  bool CanResize(CefRefPtr<CefWindow>) override { return true; }
  bool CanMaximize(CefRefPtr<CefWindow>) override { return false; }
  bool CanMinimize(CefRefPtr<CefWindow>) override { return false; }
  CefRefPtr<CefWindow> GetParentWindow(CefRefPtr<CefWindow>, bool* modal, bool*) override {
    *modal = false; auto state = state_.lock(); return state ? state->window : nullptr;
  }
  CefSize GetPreferredSize(CefRefPtr<CefView>) override { return kInitialSize; }
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window->SetTitle("Extension");
    const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
    DwmSetWindowAttribute(window->GetWindowHandle(), DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    // A header above the page: the free part moves the window (PopupRootMessage), then
    // pin and close. In the window background colour, like Sol's own bars.
    CefBoxLayoutSettings settings; settings.horizontal = false;
    const auto layout = window->SetToBoxLayout(settings);
    const auto state = state_.lock();
    const std::string locale = state && state->session ? state->session->interface_locale : "en";
    const bool dark = !state || state->theme_dark;
    const cef_color_t text = dark ? 0xFFE8E8EC : 0xFF1F1F23;
    auto header = CefPanel::CreatePanel(nullptr);
    if (state && state->theme_window_background) header->SetBackgroundColor(state->theme_window_background);
    CefBoxLayoutSettings row; row.horizontal = true; row.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
    const auto header_layout = header->SetToBoxLayout(row);
    auto spacer = CefPanel::CreatePanel(nullptr);
    header->AddChildView(spacer);
    header_layout->SetFlexForView(spacer, 1);
    CefRefPtr<HeaderButtons> buttons = new HeaderButtons(owner_);
    auto pin = HeaderButton(buttons, HeaderButtons::kPin, kPinGlyph, InterfaceText(locale, InterfaceMessage::WindowExtensionPin), text);
    header->AddChildView(pin);
    window->AddChildView(header); window->AddChildView(view_);
    layout->SetFlexForView(view_, 1);
    auto close = HeaderButton(buttons, HeaderButtons::kClose, kCloseGlyph, InterfaceText(locale, InterfaceMessage::WindowExtensionClose), text);
    header->AddChildView(close);
    if (auto owner = owner_.lock()) owner->Created(window, header, pin, close);
    window->Show();
    window->Activate();
    view_->RequestFocus();
  }
  // Like Chrome's popups: clicking anywhere else closes it.
  void OnWindowActivationChanged(CefRefPtr<CefWindow> window, bool active) override {
    if (const auto state = state_.lock(); state && state->probe) {
      const HWND foreground = GetForegroundWindow();
      auto details = CefDictionaryValue::Create();
      details->SetBool("active", active);
      details->SetBool("owner_foreground", state->window && foreground == state->window->GetWindowHandle());
      details->SetBool("popup_foreground", foreground == window->GetWindowHandle());
      state->Record("ext_popup_activation", details);
    }
    if (active) return;
    if (const auto owner = owner_.lock(); owner && owner->keep_open()) return;
    // During opening, Views can report deactivation while the native menu
    // releases focus. Close only if activation is still lost after it settles.
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<ExtensionPopup> weak, std::weak_ptr<State> state,
                                        CefRefPtr<CefWindow> window) {
      const auto owner = weak.lock();
      if (!owner || owner->keep_open() || !window->IsValid() || window->IsActive()) return;
      const auto foreground = GetForegroundWindow();
      if (foreground == window->GetWindowHandle()) return;
      if (const auto s = state.lock(); s && s->probe) {
        auto details = CefDictionaryValue::Create();
        details->SetBool("owner_foreground", s->window && foreground == s->window->GetWindowHandle());
        s->Record("ext_popup_focus_lost", details);
      }
      owner->Close(window);
    }, owner_, state_, window));
  }
  bool CanClose(CefRefPtr<CefWindow>) override {
    const auto browser = view_ ? view_->GetBrowser() : nullptr;
    return !browser || browser->GetHost()->TryCloseBrowser();
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override {
    view_ = nullptr; if (auto owner = owner_.lock()) owner->Destroyed(window);
  }
 private:
  std::weak_ptr<ExtensionPopup> owner_;
  std::weak_ptr<State> state_;
  CefRefPtr<CefBrowserView> view_;
  IMPLEMENT_REFCOUNTING(PopupWindow);
};
}  // namespace

void ExtensionPopup::Open(const std::string& id, const std::string& path, const CefPoint& anchor, ExtensionPopupSide side) {
  auto state = state_.lock();
  if (!state || !state->window || !IsExtensionId(id) || !ExtensionRelativePath(path, true)) return;
  if (window_) {
    const bool same = id_ == id;
    Close();
    if (same) return;  // A second click on the same extension closes it.
  }
  id_ = id; path_ = path; anchor_ = anchor; side_ = side;
  keep_open_ = false; moved_ = false;
  visible_tab_ = state->content ? state->content->GetIdentifier() : -1;
  // The user's size for this extension, else the document's size it had last time
  // (so a second opening does not start small and grow).
  LoadSizes();
  const auto saved = sizes_.find(id), last = last_sizes_.find(id);
  manual_ = saved != sizes_.end();
  size_ = manual_ ? saved->second : last != last_sizes_.end() ? last->second : kInitialSize;
  // In a private window, as in Chrome's incognito: a spanning extension's pages
  // live in its installed profile (Chromium blocks them off the record); only a
  // split one has an off-the-record instance of its own.
  auto context = state->WebContext();
  if (state->private_window) {
    const auto* item = state->extensions ? state->extensions->Find(id) : nullptr;
    const auto main = state->session && state->session->profiles ? state->session->profiles->Get(state, "default") : nullptr;
    if (item && !item->split && main && main->context) context = main->context;
  }
  // Engine patch red_21: Chrome's popup view type for this browser, so the extension
  // takes its popup layout (an older engine ignores the key).
  auto extra = CefDictionaryValue::Create(); extra->SetBool("sol_extension_popup", true);
  auto view = CefBrowserView::CreateBrowserView(new PopupClient(weak_from_this(), state_, id), Origin(id) + path,
      CefBrowserSettings(), extra, context, new PopupView());
  CefWindow::CreateTopLevelWindow(new PopupWindow(weak_from_this(), state_, view));
  auto data = CefDictionaryValue::Create(); data->SetString("id", id.substr(0, 8));
  if (state->probe && window_) {
    data->SetInt("x", window_->GetBounds().x);
    data->SetInt("anchor_x", anchor_.x);
  }
  state->Record("ext_popup_opened", data);
}
void ExtensionPopup::Created(CefRefPtr<CefWindow> window, CefRefPtr<CefPanel> header, CefRefPtr<CefLabelButton> pin,
                             CefRefPtr<CefLabelButton> close) {
  window_ = window; header_ = header; pin_ = pin; close_ = close;
  if (const auto state = state_.lock()) header_light_ = !state->theme_dark;
  const HWND root = window->GetWindowHandle();
  PopupWindows()[root] = weak_from_this();
  SetWindowSubclass(root, PopupRootMessage, 1, 0);
  Place();
}
void ExtensionPopup::WatchChildWindows() {
  if (!window_) return;
  EnumChildWindows(window_->GetWindowHandle(), [](HWND child, LPARAM) -> BOOL {
    SetWindowSubclass(child, PopupChildMessage, 1, 0);
    return TRUE;
  }, 0);
}
void ExtensionPopup::Loaded() {
  // Chrome creates the page's windows with the browser; subclass them once they exist.
  WatchChildWindows();
  if (manual_) Fit();
  SampleBackground();
}
void ExtensionPopup::UserSizeStarted() {
  if (!manual_ && browser_) browser_->GetHost()->SetAutoResizeEnabled(false, CefSize(), CefSize());
  manual_ = true;
}
void ExtensionPopup::UserSizeEnded() {
  if (!window_) return;
  const auto bounds = window_->GetBounds();
  size_ = CefSize(std::max(bounds.width, kUserMinimum.width), std::max(bounds.height, kUserMinimum.height));
  // The header is not part of the popup's own size.
  size_.height = std::max(kUserMinimum.height, size_.height - kHeaderHeight);
  LoadSizes();
  sizes_[id_] = size_;
  SaveSizes();
  Fit();
  if (auto state = state_.lock(); state && state->probe) {
    auto data = CefDictionaryValue::Create(); data->SetInt("width", size_.width); data->SetInt("height", size_.height);
    state->Record("ext_popup_user_sized", data);
  }
}
void ExtensionPopup::ResetSize() {
  LoadSizes();
  if (sizes_.erase(id_)) SaveSizes();
  if (!window_) return;
  // Opened again where it was, as a new click would: a popup that adapted its own
  // layout to the user's size (Proton Pass keeps the width it saw) starts from its
  // default, sized by its document. Not from inside the menu command.
  CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<ExtensionPopup> weak, bool keep_open) {
    const auto popup = weak.lock();
    if (!popup || !popup->window_) return;
    const auto id = popup->id_, path = popup->path_;
    const auto anchor = popup->anchor_; const auto side = popup->side_;
    popup->Close();
    popup->Open(id, path, anchor, side);
    if (keep_open && popup->window_ && !popup->keep_open_) popup->ToggleKeepOpen();
  }, weak_from_this(), keep_open_));
}
void ExtensionPopup::ToggleKeepOpen() {
  if (!window_) return;
  keep_open_ = !keep_open_;
  ShowPinState();
  if (auto state = state_.lock(); state && state->probe) {
    auto data = CefDictionaryValue::Create(); data->SetBool("keep_open", keep_open_);
    state->Record("ext_popup_keep_open", data);
  }
}
void ExtensionPopup::SampleBackground() {
  if (!browser_) return;
  // The colour at the top of the page (the first opaque background up from the element
  // there), else the canvas: dark when the page follows a dark color scheme. Again a
  // little later, for popups that paint after loading (Bitwarden, Proton Pass).
  browser_->GetMainFrame()->ExecuteJavaScript(R"JS((() => {
  const sample = () => {
    const pick = element => {
      for (; element; element = element.parentElement) {
        const m = getComputedStyle(element).backgroundColor.match(/^rgba?\((\d+), (\d+), (\d+)(?:, ([\d.]+))?\)$/);
        if (m && (m[4] === undefined || Number(m[4]) > 0.5)) return [m[1], m[2], m[3]];
      }
      return null;
    };
    const scheme = getComputedStyle(document.documentElement).colorScheme || '';
    const canvas = scheme.includes('dark') && matchMedia('(prefers-color-scheme: dark)').matches ? [18, 18, 18] : [255, 255, 255];
    const color = pick(document.elementFromPoint(innerWidth / 2, 2)) || pick(document.body) || canvas;
    console.info('RED_EXT_POPUP_BG:' + color.join(','));
  };
  sample(); setTimeout(sample, 400); setTimeout(sample, 1500);
})())JS", Origin(id_), 0);
}
void ExtensionPopup::SetHeaderColor(cef_color_t color) {
  if (!header_) return;
  header_->SetBackgroundColor(color);
  // Dark glyphs on a light header, light on a dark one (relative luminance).
  const double luminance = 0.2126 * ((color >> 16) & 0xFF) + 0.7152 * ((color >> 8) & 0xFF) + 0.0722 * (color & 0xFF);
  header_light_ = luminance > 140;
  if (close_) close_->SetImage(CEF_BUTTON_STATE_NORMAL, GlyphImage(kCloseGlyph, header_light_ ? 0xFF1F1F23 : 0xFFE8E8EC));
  ShowPinState();
}
void ExtensionPopup::ShowPinState() {
  if (!pin_) return;
  // Pinned: the glyph in an accent blue, like a pressed toggle; the tooltip says what a click does.
  const auto state = state_.lock();
  const std::string locale = state && state->session ? state->session->interface_locale : "en";
  // Pinned: the same pin in an accent blue on a soft rounded box, like a pressed toggle.
  pin_->SetImage(CEF_BUTTON_STATE_NORMAL, GlyphImage(kPinGlyph,
      keep_open_ ? (header_light_ ? 0xFF1A6FE0 : 0xFF8AB8FF) : header_light_ ? 0xFF1F1F23 : 0xFFE8E8EC,
      keep_open_ ? (header_light_ ? 0x1A1A6FE0 : 0x2E8AB8FF) : 0));
  const auto tip = InterfaceText(locale, keep_open_ ? InterfaceMessage::WindowExtensionUnpin : InterfaceMessage::WindowExtensionPin);
  pin_->SetTooltipText(tip); pin_->SetAccessibleName(tip);
}
bool ExtensionPopup::OnGrip(HWND root, POINT screen) const {
  if (!window_ || window_->GetWindowHandle() != root) return false;
  RECT rect{};
  if (!GetWindowRect(root, &rect)) return false;
  const double scale = GetDpiForWindow(root) / 96.0;
  // The header's free part: above the page, left of the two buttons.
  return screen.y >= rect.top && screen.y < rect.top + static_cast<LONG>(std::lround(kHeaderHeight * scale)) &&
         screen.x < rect.right - static_cast<LONG>(std::lround(2 * kHeaderButton * scale));
}
void ExtensionPopup::VisibleTabChanged(int browser_id) {
  if (!window_ || !browser_ || browser_id == visible_tab_) return;
  visible_tab_ = browser_id;
  // A popup reads the active tab once, when it opens: reload a kept-open one so
  // it shows the tab now in front. A transient popup closes on its own anyway.
  if (keep_open_) browser_->Reload();
}
void ExtensionPopup::Fit() {
  if (!browser_ || !manual_) return;
  // The body's width at zoom 1 against the window's: a fixed-width layout (Bitwarden
  // sets body.style.width) is scaled to fill the width; one that follows the window
  // (Proton Pass in popup mode) stays at 1. Vertically the page scrolls as before.
  // Measured once the page has laid out at the new size (the window's new bounds
  // reach the renderer a frame or two later), and again a little after.
  browser_->GetMainFrame()->ExecuteJavaScript(R"JS((() => {
  const fit = () => {
    const root = document.documentElement, body = document.body;
    if (!root || !body) return;
    root.style.zoom = '';
    const width = body.getBoundingClientRect().width, view = innerWidth;
    if (!(width > 0) || !(view > 0) || Math.abs(width - view) <= 2) return;
    const zoom = Math.min(2, Math.max(0.6, view / width));
    if (Math.abs(zoom - 1) > 0.02) root.style.zoom = String(Math.round(zoom * 1000) / 1000);
  };
  requestAnimationFrame(() => requestAnimationFrame(fit));
  setTimeout(fit, 300);
})())JS", Origin(id_), 0);
}
void ExtensionPopup::LoadSizes() {
  if (sizes_loaded_) return;
  sizes_loaded_ = true;
  const auto state = state_.lock();
  if (!state || state->profile.empty()) return;
  std::ifstream in(state->profile / "BrowserData" / "extension_popup_sizes.json", std::ios::binary);
  if (!in) return;
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (text.size() > 64 * 1024) return;
  const auto root = CefParseJSON(text, JSON_PARSER_RFC);
  const auto sizes = root && root->GetType() == VTYPE_DICTIONARY ? root->GetDictionary()->GetDictionary("sizes") : nullptr;
  CefDictionaryValue::KeyList keys;
  if (!sizes || !sizes->GetKeys(keys)) return;
  for (const auto& key : keys) {
    const std::string id = key.ToString();
    const auto entry = sizes->GetDictionary(key);
    if (!ValidExtensionId(id) || !entry) continue;
    const int width = entry->GetInt("width"), height = entry->GetInt("height");
    if (width >= kUserMinimum.width && height >= kUserMinimum.height && width <= 10000 && height <= 10000)
      sizes_[id] = CefSize(width, height);
  }
}
void ExtensionPopup::SaveSizes() const {
  const auto state = state_.lock();
  if (!state || state->profile.empty()) return;
  auto sizes = CefDictionaryValue::Create();
  for (const auto& [id, size] : sizes_) {
    auto entry = CefDictionaryValue::Create(); entry->SetInt("width", size.width); entry->SetInt("height", size.height);
    sizes->SetDictionary(id, entry);
  }
  auto root = CefDictionaryValue::Create(); root->SetInt("version", 1); root->SetDictionary("sizes", sizes);
  auto value = CefValue::Create(); value->SetDictionary(root);
  const auto file = state->profile / "BrowserData" / "extension_popup_sizes.json";
  std::error_code ignored; std::filesystem::create_directories(file.parent_path(), ignored);
  const auto temporary = std::filesystem::path(file).concat(L".tmp");
  { std::ofstream out(temporary, std::ios::binary | std::ios::trunc); out << CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString(); if (!out) return; }
  MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
void ExtensionPopup::Close(CefRefPtr<CefWindow> which) {
  if (!window_ || (which && !which->IsSame(window_))) return;
  auto window = window_; window_ = nullptr;
  // Closed while it has activation (its close button, Escape, window.close()): hand
  // activation to the Sol window first, or Windows gives it to whatever app is next and
  // Sol drops behind it (user report 2026-12-17). Closed by a click elsewhere: not active.
  if (const auto state = state_.lock(); state && state->window && !state->window->IsMinimized() &&
      GetForegroundWindow() == window->GetWindowHandle())
    state->window->Activate();
  const int browser = browser_id_;
  browser_id_ = -1; browser_ = nullptr; pin_ = nullptr; close_ = nullptr; header_ = nullptr; closed_at_ = GetTickCount64();
  keep_open_ = false;
  if (const auto pending = downloads_.find(browser); pending != downloads_.end() && pending->second > 0) {
    window->Hide(); lingering_[browser] = window; return;
  }
  window->Close();
}
void ExtensionPopup::HideForDownloads(int browser_id) {
  if (browser_id == browser_id_ && window_) Close(window_);
}
void ExtensionPopup::DownloadEnded(int browser_id) {
  const auto pending = downloads_.find(browser_id);
  if (pending == downloads_.end()) return;
  --pending->second;
  if (pending->second > 0) return;
  downloads_.erase(pending);
  if (const auto hidden = lingering_.find(browser_id); hidden != lingering_.end()) {
    auto window = hidden->second; lingering_.erase(hidden);
    // Not from inside the download callback.
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<CefWindow> w) { if (w->IsValid()) w->Close(); }, window));
  }
}
void ExtensionPopup::ProbeReport() {
  if (!browser_) return;
  browser_->GetMainFrame()->ExecuteJavaScript(R"JS((async () => {
  const settle = p => Promise.resolve(p).then(v => v, e => ({ error: String(e && e.message || e) }));
  const d = document.documentElement, b = document.body, cs = b ? getComputedStyle(b) : null;
  const views = settle((() => chrome.extension && chrome.extension.getViews ? chrome.extension.getViews({ type: 'popup' }).includes(window) : 'no-api')());
  const current = settle(chrome.tabs && chrome.tabs.getCurrent ? chrome.tabs.getCurrent() : 'no-api');
  const contexts = settle(chrome.runtime.getContexts ? chrome.runtime.getContexts({}) : 'no-api');
  const [popupView, tab, all] = await Promise.all([views, current, contexts]);
  console.info('RED_EXT_POPUP_REPORT:' + JSON.stringify({
    url: location.pathname + location.search, popupView,
    currentTab: tab === undefined ? 'undefined' : (tab && tab.error) || (tab && typeof tab === 'object' ? 'tab ' + tab.id : tab),
    contexts: Array.isArray(all) ? all.map(c => c.contextType + (c.documentUrl ? ' ' + new URL(c.documentUrl).pathname : '')) : all,
    inner: [innerWidth, innerHeight], client: [d.clientWidth, d.clientHeight], scroll: [d.scrollWidth, d.scrollHeight],
    bodyStyleWidth: b ? b.style.width : null, bodyWidth: cs ? cs.width : null, bodyHeight: cs ? cs.height : null,
    popupVar: getComputedStyle(d).getPropertyValue('--popup-width').trim(), dpr: devicePixelRatio,
    zoom: d.style.zoom, bodyRect: b ? Math.round(b.getBoundingClientRect().width) : null }));
})())JS", "sol://probe", 0);
}
CefRefPtr<CefDictionaryValue> ExtensionPopup::ProbeHitTests() const {
  auto result = CefDictionaryValue::Create();
  if (!window_) return result;
  const HWND root = window_->GetWindowHandle();
  RECT rect{}; GetWindowRect(root, &rect);
  const auto ask = [&](const char* name, POINT point) {
    HWND under = root;
    POINT client = point; ScreenToClient(root, &client);
    // As the mouse is routed: hidden and disabled windows (Chromium's GPU "Intermediate D3D
    // Window" over the whole client area) are skipped.
    constexpr UINT kSkip = CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT;
    if (const HWND child = ChildWindowFromPointEx(root, client, kSkip)) under = child;
    // The deepest window, as Windows would ask it first.
    for (HWND next = under; next;) {
      POINT local = point; ScreenToClient(next, &local);
      const HWND deeper = ChildWindowFromPointEx(next, local, kSkip);
      if (!deeper || deeper == next) break;
      under = next = deeper;
    }
    const auto lparam = MAKELPARAM(point.x, point.y);
    auto entry = CefDictionaryValue::Create();
    entry->SetBool("child", under != root);
    wchar_t window_class[64]{}; GetClassNameW(under, window_class, 64);
    entry->SetString("class", CefString(window_class));
    entry->SetInt("under", static_cast<int>(SendMessageW(under, WM_NCHITTEST, 0, lparam)));
    entry->SetInt("root", static_cast<int>(SendMessageW(root, WM_NCHITTEST, 0, lparam)));
    result->SetDictionary(name, entry);
  };
  const LONG middle = (rect.top + rect.bottom) / 2;
  ask("right_edge", POINT{rect.right - 2, middle});
  ask("inside", POINT{(rect.left + rect.right) / 2, middle});
  ask("top", POINT{(rect.left + rect.right) / 2, rect.top + 4});
  return result;
}
void ExtensionPopup::ProbeUserResize(const CefSize& size) {
  if (!window_) return;
  UserSizeStarted();
  auto bounds = window_->GetBounds(); bounds.width = size.width; bounds.height = size.height;
  window_->SetBounds(bounds);
  UserSizeEnded();
}
bool ExtensionPopup::recently_open() const { return window_ || (closed_at_ && GetTickCount64() - closed_at_ < 3000); }
void ExtensionPopup::Resize(const CefSize& size) {
  if (manual_) return;  // The user's size wins over the document's.
  size_ = CefSize(std::clamp(size.width, kMinimum.width, kMaximum.width), std::clamp(size.height, kMinimum.height, kMaximum.height));
  last_sizes_[id_] = size_;
  Place();
  if (auto state = state_.lock(); state && state->probe) {
    auto data = CefDictionaryValue::Create(); data->SetInt("width", size_.width); data->SetInt("height", size_.height);
    state->Record("ext_popup_resized", data);
  }
}
void ExtensionPopup::Place() {
  if (!window_) return;
  // Align to the opener's edge and keep the popup on its display; a kept-open popup
  // the user moved stays where it is. The header adds to the popup's own height.
  const auto area = CefDisplay::GetDisplayNearestPoint(anchor_, false)->GetWorkArea();
  const int width = std::min(size_.width, area.width);
  const int height = std::min(size_.height + kHeaderHeight, area.height);
  const auto current = window_->GetBounds();
  const int preferred_x = moved_ ? current.x : side_ == ExtensionPopupSide::Left ? anchor_.x : anchor_.x - width;
  const int preferred_y = moved_ ? current.y : anchor_.y;
  const int x = std::clamp(preferred_x, area.x, std::max(area.x, area.x + area.width - width));
  const int y = std::clamp(preferred_y, area.y, std::max(area.y, area.y + area.height - height));
  window_->SetBounds(CefRect(x, y, width, height));
}
void ExtensionPopup::Destroyed(CefRefPtr<CefWindow> window) {
  std::erase_if(lingering_, [&](const auto& entry) { return entry.second->IsSame(window); });
  if (window_ && window_->IsSame(window)) { window_ = nullptr; pin_ = nullptr; close_ = nullptr; header_ = nullptr; browser_id_ = -1; browser_ = nullptr; keep_open_ = false; }
  if (auto state = state_.lock()) {
    state->Record("ext_popup_closed");
    OnExtensionPopupProbeClosed(state);
  }
}
void RunExtension(const std::shared_ptr<State>& s, const std::string& id, const CefPoint& at, ExtensionPopupSide side) {
  if (s->content && s->workspace && s->workspace->IsProtectedMediaBrowser(s->content->GetIdentifier())) return;
  const auto* item = s->extensions ? s->extensions->Find(id) : nullptr;
  if (!item) return;
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
  if (item->action && s->content) {
    CefString popup_url;
    const int ran = s->content->GetHost()->RunExtensionAction(id, popup_url);
    const std::string origin = "chrome-extension://" + id + "/", url = popup_url.ToString();
    if (ran == 2) return;
    if (ran == 1 && url.starts_with(origin) && s->extension_popup) { s->extension_popup->Open(id, url.substr(origin.size()), at, side); return; }
  }
#endif
  if (!item->popup.empty() && s->extension_popup) s->extension_popup->Open(id, item->popup, at, side);
  else if (!item->options.empty() && s->workspace) s->workspace->AdoptExtensionPage("chrome-extension://" + id + "/" + item->options);
}
}  // namespace red
