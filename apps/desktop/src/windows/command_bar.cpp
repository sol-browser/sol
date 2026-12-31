#include "windows/command_bar.h"
#include "windows/embedded_content.h"
#include "windows/developer_mode.h"
#include "app/preferences.h"
#include "app/session.h"
#include "experiments/focus_probe.h"
#include "history/history_service.h"
#include "include/base/cef_callback.h"
#include "include/cef_app.h"
#include "include/views/cef_display.h"
#include "include/wrapper/cef_closure_task.h"
#include "navigation/search_suggestions.h"
#include "navigation/shortcuts.h"
#include "trust_policy.h"
#include "windows/command_actions.h"
#include "windows/command_edit_scale.h"
#include "windows/focus.h"
#include "windows/menu_popup.h"
#include "windows/motion.h"
#include "windows/pointer.h"
#include "windows/popup_presentation.h"
#include "windows/settings_window.h"
#include "workspace/controller.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <cmath>

namespace red {
namespace {
constexpr int kBaseHeight = 66, kRowHeight = 48, kMaxRows = 6, kErrorHeight = 34;
constexpr UINT_PTR kFinishOpening = 1, kFinishClosing = 2;
constexpr wchar_t kWindowClass[] = L"SolNativeCommandBar";
LONG TextLength(std::string_view value) { return static_cast<LONG>(CefString(std::string(value)).length()); }
bool KeyDown(int key) { return (GetKeyState(key) & 0x8000) != 0; }

}

CommandBar::~CommandBar() {
  if (owner_handle_) RemoveWindowSubclass(owner_handle_, OwnerMessage, reinterpret_cast<UINT_PTR>(this));
  Destroy();
}

int CommandBar::AnchorHeight(int parent_height) {
  return std::max(1, std::min(kBaseHeight + kMaxRows * kRowHeight + kErrorHeight, parent_height - 76));
}

std::string_view CommandBar::Locale() const {
  const auto state = state_.lock();
  return state && state->session ? std::string_view(state->session->interface_locale) : "en";
}
std::string CommandBar::Message(InterfaceMessage id) const { return InterfaceText(Locale(), id); }

bool CommandBar::Ensure(HWND owner) {
  if (window_ && GetWindow(window_, GW_OWNER) == owner) return true;
  Destroy();
  const auto instance = GetModuleHandleW(nullptr);
  static const ATOM registered = [instance] {
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpszClassName = kWindowClass;
    wc.lpfnWndProc = WindowMessage;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    return RegisterClassW(&wc);
  }();
  if (!rich_edit_) rich_edit_ = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!registered || !rich_edit_ || !drawing_.Initialize()) return false;
  const auto title = CefString(Message(InterfaceMessage::CommandAddress)).ToWString();
  window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kWindowClass, title.c_str(),
      WS_POPUP, 0, 0, 1, 1, owner, nullptr, instance, this);
  if (!window_) return false;
  MenuDrawing::ConfigureWindow(window_);
  edit_ = CreateWindowExW(WS_EX_LAYERED, MSFTEDIT_CLASS, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
      0, 0, 1, 1, window_, nullptr, instance, nullptr);
  if (!edit_ || !SetLayeredWindowAttributes(edit_, 0, 255, LWA_ALPHA) ||
      !drawing_.Attach(scene_, window_, false) || !drawing_.AttachChild(scene_, edit_) ||
      !SetWindowSubclass(edit_, EditMessage, 1, reinterpret_cast<DWORD_PTR>(this))) {
    Destroy();
    return false;
  }
  SendMessageW(edit_, EM_EXLIMITTEXT, 0, 4096);
  SendMessageW(edit_, EM_SETTEXTMODE, TM_PLAINTEXT | TM_MULTILEVELUNDO, 0);
  SendMessageW(edit_, EM_SETBKGNDCOLOR, FALSE, RGB(16, 16, 18));
  CHARFORMATW format{};
  format.cbSize = sizeof(format);
  format.dwMask = CFM_COLOR | CFM_FACE | CFM_SIZE;
  format.crTextColor = RGB(246, 243, 246);
  format.yHeight = kCommandTextTwips;
  wcscpy_s(format.szFaceName, L"Segoe UI");
  SendMessageW(edit_, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
  SendMessageW(edit_, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_STARTCOMPOSITION | ENM_ENDCOMPOSITION);
  if (auto state = state_.lock()) state->Record("command_created");
  return true;
}

void CommandBar::Destroy() {
  if (suggestions_) suggestions_->Cancel();
  scene_ = {};
  if (window_) DestroyWindow(window_);
  window_ = edit_ = nullptr;
  bounds_ = {};
  cloaked_ = false;
  if (rich_edit_) { FreeLibrary(rich_edit_); rich_edit_ = nullptr; }
}

void CommandBar::Activate() {
  if (!window_ || !open_) return;
  SetActiveWindow(window_);
  if (GetForegroundWindow() == window_) SetFocus(edit_);
}

void CommandBar::OpenDetached() {
  POINT cursor{};
  GetCursorPos(&cursor);
  const auto dip = CefDisplay::ConvertScreenPointFromPixels(CefPoint(cursor.x, cursor.y));
  const auto display = CefDisplay::GetDisplayNearestPoint(dip, false);
  if (!display) return;
  detached_area_ = display->GetWorkArea();
  detached_ = true;
  launcher_keep_ = false;
  Open(true);
  if (!open_) detached_ = false;
}

void CommandBar::Open(bool new_tab, std::optional<CefRect> anchor) {
  const auto state = state_.lock();
  if (!state || !state->window || !state->workspace || state->workspace->WindowClosing() || shutdown_ || submitting_) return;
  const auto snapshot = state->workspace->Snapshot();
  if (!snapshot->GetBool("ready")) return;
  if (!new_tab && !anchor && state->sidebar_address && state->sidebar_visible && !state->library_open) anchor = state->address_anchor;
  anchor_ = new_tab || !state->sidebar_address ? std::nullopt : anchor;
  if (open_ && new_tab_ == new_tab) { Reposition(); Activate(); return; }
  const HWND owner = state->window->GetWindowHandle();
  if (!detached_ && state->probe && !PopupOwnerIsForeground(state->window) &&
      (state->browsing_probe || state->organization_probe || state->sidebar_peek_probe ||
       !state->history_probe.empty() || state->menu_probe)) FocusProbeWindow(owner);
  if (!detached_ && !PopupOwnerIsForeground(state->window) && !(open_ && GetForegroundWindow() == window_)) {
    if (state->probe) {
      auto details = CefDictionaryValue::Create();
      wchar_t name[128]{};
      GetClassNameW(GetForegroundWindow(), name, 128);
      details->SetString("foreground_class", name);
      details->SetBool("owner_active", GetActiveWindow() == owner);
      state->Record("command_owner_inactive", details);
    }
    return;
  }
  if (open_) SaveDraft();
  if (!Ensure(detached_ ? nullptr : owner)) { state->Record("command_initialization_failed"); return; }
  if (!owner_handle_ && !detached_) {
    if (SetWindowSubclass(owner, OwnerMessage, reinterpret_cast<UINT_PTR>(this), reinterpret_cast<DWORD_PTR>(this))) owner_handle_ = owner;
    auto details = CefDictionaryValue::Create();
    details->SetBool("attached", owner_handle_ != nullptr);
    state->Record("command_owner_hook", details);
  }
  const auto opened = GetTickCount64();
  KillTimer(window_, kFinishClosing);
  new_tab_ = new_tab;
  source_id_ = snapshot->GetString("activeId");
  source_url_ = snapshot->GetString("url");
  snapshot_ = ReadCommandSnapshot(snapshot);
  if (state->embedded) state->embedded->ClearToolbarHint();
  open_ = true;
  gesture_pending_ = composing_ = actions_ = suppress_space_ = false;
  scroll_ = 0;
  pressed_ = -1;
  ++request_;
  input_ = new_tab ? draft_.text : CommandShownAddress(source_url_);
  site_ = new_tab ? draft_.site : std::nullopt;
  SetEdit(input_, new_tab ? draft_.start : 0, new_tab ? draft_.end : -1, true);
  POINT point{};
  GetCursorPos(&point);
  last_pointer_ = point;
  auto details = CefDictionaryValue::Create();
  details->SetString("mode", new_tab ? "new" : "navigate");
  state->Record("command_open", details);
  QueryChanged(false);
  if (!Paint()) { Hide(false); return; }
  const bool animate = !presented_ && NativeMotionEnabled();
  if (animate) {
    SetEditCloaked(true);
    SetTimer(window_, kFinishOpening, 190, nullptr);
  }
  drawing_.Open(scene_, animate && cloaked_, .5f, 0.f);
  SetWindowPos(window_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
  ShowWindow(window_, SW_SHOWNOACTIVATE);
  presented_ = true;
  RedrawWindow(edit_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE);
  if (detached_ && state->probe && state->little_launcher_probe) FocusProbeWindow(window_);
  Activate();
  details = CefDictionaryValue::Create();
  details->SetInt("request", request_);
  details->SetDouble("elapsed_ms", static_cast<double>(GetTickCount64() - opened));
  details->SetInt("height", bounds_.height);
  details->SetBool("layered", false);
  details->SetBool("composed", true);
  details->SetBool("foreground", GetForegroundWindow() == window_);
  details->SetBool("keyboard_focus", GetFocus() == edit_);
  details->SetBool("command", true);
  if (state->probe) details->SetBool("edit_matches_query", EditText() == input_);
  state->Record("popup_presented", details);
}

void CommandBar::SetEditCloaked(bool cloaked) {
  if (!edit_ || cloaked_ == cloaked) return;
  const BOOL value = cloaked;
  if (SUCCEEDED(DwmSetWindowAttribute(edit_, DWMWA_CLOAK, &value, sizeof(value)))) cloaked_ = cloaked;
}

void CommandBar::CloseVisual(bool animate) {
  KillTimer(window_, kFinishOpening);
  if (animate && IsWindowVisible(window_)) {
    SetEditCloaked(true);
    if (cloaked_ && drawing_.Fade(scene_) && SetTimer(window_, kFinishClosing, 120, nullptr)) return;
  }
  ShowWindow(window_, SW_HIDE);
  SetEditCloaked(false);
}

void CommandBar::Hide(bool restore_focus) {
  if (!open_) return;
  SaveDraft();
  open_ = presented_ = gesture_pending_ = false;
  ++query_;
  if (suggestions_) suggestions_->Cancel();
  if (menu_open_) {
    if (auto state = state_.lock(); state && state->menu_popup) state->menu_popup->Close(false, false);
    menu_open_ = false;
  }
  CloseVisual(!detached_ && NativeMotionEnabled());
  const auto state = state_.lock();
  if (!state) return;
  auto data = CefDictionaryValue::Create();
  data->SetBool("restore_focus", restore_focus);
  state->Record("command_hidden", data);
  if (detached_) {
    detached_ = false;
    const bool keep = std::exchange(launcher_keep_, false);
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, bool keep) {
      if (const auto s = weak.lock(); s && s->workspace) s->workspace->FinishLittleSolLauncher(keep);
    }, state_, keep));
    return;
  }
  if (!restore_focus || !state->window) return;
  state->window->Activate();
  if (state->content) FocusBrowser(state->content); else FocusShell(state);
  const int page_id = state->content ? state->content->GetIdentifier() : -1;
  CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<CommandBar> weak, int page_id) {
    const auto owner = weak.lock();
    if (!owner || owner->open_ || owner->shutdown_) return;
    const auto s = owner->state_.lock();
    if (!s || !s->window || GetForegroundWindow() != s->window->GetWindowHandle() || s->workspace->WindowClosing()) return;
    if (s->content && s->content->GetIdentifier() == page_id) FocusBrowser(s->content);
    else if (page_id == -1 && !s->content) FocusShell(s);
  }, weak_from_this(), page_id));
}

void CommandBar::Shutdown() {
  Hide(false);
  shutdown_ = true;
  if (owner_handle_) {
    RemoveWindowSubclass(owner_handle_, OwnerMessage, reinterpret_cast<UINT_PTR>(this));
    owner_handle_ = nullptr;
  }
  if (auto state = state_.lock(); state && window_) state->Record("command_closed");
  Destroy();
}

void CommandBar::Reposition() {
  const auto state = state_.lock();
  if (!state || !state->window || !window_ || !open_) return;
  if (!detached_) TrackOwnerGesture();
  const auto parent = detached_ ? detached_area_ : state->window->GetClientAreaBoundsInScreen();
  const int reference = AnchorHeight(parent.height);
  int width = std::max(1, std::min(720, parent.width - 32)), height = std::clamp(height_, 1, reference);
  CefRect target(parent.x + (parent.width - width) / 2, parent.y + (parent.height - reference) / 2, width, height);
  if (anchor_ && !detached_) {
    const int x = std::clamp(anchor_->x - 4, 4, std::max(4, parent.width - 324));
    const int y = std::clamp(anchor_->y - 4, 4, std::max(4, parent.height - 120));
    width = std::clamp(std::max(anchor_->width + 8, 600), 320, std::max(320, parent.width - x - 8));
    height = std::clamp(height_, 1, std::max(1, parent.height - y - 8));
    target = CefRect(parent.x + x, parent.y + y, width, height);
  }
  const auto display = CefDisplay::GetDisplayMatchingBounds(target, false);
  const float dpi = display ? 96.f * display->GetDeviceScaleFactor() : 96.f;
  if (target == bounds_ && dpi == dpi_) return;
  bounds_ = target;
  dpi_ = dpi;
  margin_ = static_cast<int>(std::lround(MenuDrawing::kShadowMargin * dpi_ / 96));
  const auto origin = CefDisplay::ConvertScreenPointToPixels(CefPoint(target.x, target.y));
  SetWindowPos(window_, nullptr, origin.x - margin_, origin.y - margin_,
      static_cast<int>(std::lround(width * dpi_ / 96)) + 2 * margin_,
      static_cast<int>(std::lround(height * dpi_ / 96)) + 2 * margin_,
      SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
  if (state->input_probe) {
    auto data = CefDictionaryValue::Create();
    data->SetInt("x", target.x); data->SetInt("y", target.y);
    data->SetInt("width", width); data->SetInt("height", height); data->SetInt("referenceHeight", reference);
    data->SetBool("anchored", anchor_.has_value());
    state->Record("command_bounds", data);
  }
  if (presented_) Paint();
}

void CommandBar::SetEdit(std::string_view value, LONG start, LONG end, bool reset_undo) {
  const auto text = CefString(std::string(value)).ToWString();
  edit_writing_ = true;
  if (reset_undo) {
    SetWindowTextW(edit_, text.c_str());
    SendMessageW(edit_, EM_EMPTYUNDOBUFFER, 0, 0);
  } else if (EditText() != value) {
    SendMessageW(edit_, EM_SETSEL, 0, -1);
    SendMessageW(edit_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
  }
  CHARRANGE range{start, end < 0 ? static_cast<LONG>(text.size()) : end};
  SendMessageW(edit_, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
  edit_writing_ = false;
}
std::string CommandBar::EditText() const {
  const GETTEXTLENGTHEX length{GTL_NUMCHARS | GTL_PRECISE, 1200};
  const auto count = SendMessageW(edit_, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&length), 0);
  if (count <= 0) return {};
  std::wstring value(static_cast<size_t>(count) + 1, L'\0');
  const GETTEXTEX read{static_cast<DWORD>(value.size() * sizeof(wchar_t)), GT_DEFAULT, 1200, nullptr, nullptr};
  const auto written = SendMessageW(edit_, EM_GETTEXTEX, reinterpret_cast<WPARAM>(&read), reinterpret_cast<LPARAM>(value.data()));
  if (written < 0) return {};
  value.resize(static_cast<size_t>(written));
  return CefString(value).ToString();
}
CHARRANGE CommandBar::EditSelection() const {
  CHARRANGE range{};
  SendMessageW(edit_, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&range));
  return range;
}
void CommandBar::SaveDraft() {
  if (!new_tab_ || !edit_ || detached_) return;
  const auto range = EditSelection();
  const LONG end = TextLength(input_);
  draft_ = {input_, std::min(range.cpMin, end), std::min(range.cpMax, end), site_};
}
void CommandBar::Edited() {
  if (edit_writing_ || !open_ || composing_) return;
  input_ = EditText();
  const auto range = EditSelection();
  QueryChanged(editing_insertion_ && range.cpMin == range.cpMax && range.cpMax == TextLength(input_));
}

const SiteSearch* CommandBar::SiteMatch() const {
  const auto state = state_.lock();
  const auto prefs = state && state->session ? state->session->preferences : nullptr;
  return prefs && !site_ && !actions_ ? MatchCommandSiteSearch(prefs->Get().site_searches, input_) : nullptr;
}

void CommandBar::QueryChanged(bool allow_inline) {
  const auto state = state_.lock();
  if (!state) return;
  const int query = ++query_;
  if (suggestions_) suggestions_->Cancel();
  chosen_ = false;
  inline_allowed_ = allow_inline;
  history_.clear();
  completions_.clear();
  inline_.clear();
  error_.clear();
  preview_ = false;
  UpdateRows(true, allow_inline);
  const auto text = TrimCommandText(input_);
  if (actions_ || site_ || text.empty() || TextLength(text) > 200) return;
  if (state->history) CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<CommandBar> weak, int query, std::string text) {
    const auto bar = weak.lock();
    if (!bar || !bar->open_ || bar->query_ != query) return;
    const auto state = bar->state_.lock();
    if (!state || !state->history) return;
    if (state->probe) state->Record("command_history_query");
    state->history->Suggest(text, 5, [weak, query](std::vector<Visit> visits) {
      if (const auto self = weak.lock(); self && self->open_ && self->query_ == query) {
        for (auto& visit : visits) self->history_.push_back({std::move(visit.url), visit.title.substr(0, 400)});
        self->LateRows();
      }
    });
  }, weak_from_this(), query, text), 80);
  if (snapshot_.engine != "google" || !snapshot_.suggestions || !ValidSuggestionQuery(text)) return;
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<CommandBar> weak, int query, std::string text) {
    const auto self = weak.lock();
    if (!self || !self->open_ || self->query_ != query) return;
    const auto s = self->state_.lock();
    const auto prefs = s && s->session ? s->session->preferences : nullptr;
    if (!s || s->private_window) return;
    if (s->probe) { s->Record("command_suggestion_query"); return; }
    if (!prefs || !prefs->error().empty() || prefs->Get().search_engine != "google" || !prefs->Get().search_suggestions) return;
    if (!self->suggestions_) self->suggestions_ = std::make_shared<SearchSuggestions>();
    self->suggestions_->Fetch(text, [weak, query](std::vector<std::string> results) {
      if (const auto bar = weak.lock(); bar && bar->open_ && bar->query_ == query) {
        const auto count = static_cast<int>(results.size());
        bar->completions_ = std::move(results);
        bar->LateRows();
        if (const auto state = bar->state_.lock()) {
          auto details = CefDictionaryValue::Create();
          details->SetInt("count", count);
          state->Record("command_suggestions", details);
        }
      }
    });
  }, weak_from_this(), query, text), 180);
}

void CommandBar::UpdateRows(bool reset_selection, bool allow_inline) {
  if (site_) {
    rows_.clear();
    if (const auto result = CommandSiteSearchUrl(*site_, input_)) {
      const auto text = TrimCommandText(input_);
      const auto address = ParseCommandAddress(*result);
      rows_.push_back({CommandKind::Visit, "site:" + site_->keyword,
          FormatInterfaceText(Message(InterfaceMessage::CommandSiteQuery), {{"name", site_->name}, {"query", text}}),
          address ? address->host : site_->name, *result});
    }
  } else {
    const auto& model_input = !new_tab_ && input_ == CommandShownAddress(source_url_) ? source_url_ : input_;
    rows_ = CommandRows(snapshot_, model_input, new_tab_, source_url_, history_, completions_, {actions_, !detached_, Locale()});
  }
  if (reset_selection) selected_ = rows_.empty() ? std::nullopt : std::optional(rows_.front().key);
  if (allow_inline && !actions_ && !site_ && !composing_) {
    const auto candidate = rows_.empty() ? std::nullopt : InlineCommandCompletion(snapshot_, input_, &rows_.front());
    if (candidate && *candidate != inline_) {
      inline_ = *candidate;
      SetEdit(inline_, TextLength(input_), -1);
    } else if (!candidate && !inline_.empty()) {
      // A late reply moved another row first: take back the completion it no longer supports.
      inline_.clear();
      SetEdit(input_, TextLength(input_), -1);
    }
  }
  const int desired = kBaseHeight + static_cast<int>(rows_.size()) * kRowHeight +
      ((!error_.empty() || rows_.empty()) ? kErrorHeight : 0);
  height_ = presented_ ? std::max(height_, desired) : desired;
  if (reset_selection) scroll_ = 0;
  Reposition();
  if (presented_) Paint();
  NotifyWinEvent(EVENT_OBJECT_REORDER, window_, OBJID_CLIENT, CHILDID_SELF);
}

void CommandBar::LateRows() {
  // History and Google replies arrive after the edit (80 / 180 ms). Until the person picks a row
  // (arrows, pointer), the default follows the new first row and may complete inline, as Chrome's
  // omnibox does: typing "stag" selects and completes a visited staging-… site (user report
  // 2026-12-05). A chosen row stays chosen.
  const auto selection = EditSelection();
  const bool at_end = !preview_ && selection.cpMin == TextLength(input_) &&
      selection.cpMax == TextLength(inline_.empty() ? input_ : inline_);
  UpdateRows(!chosen_, inline_allowed_ && !chosen_ && at_end);
}

void CommandBar::Refresh() {
  if (!open_) return;
  if (const auto state = state_.lock(); state && state->workspace) {
    snapshot_ = ReadCommandSnapshot(state->workspace->Snapshot());
    UpdateRows(false);
  }
}

void CommandBar::Select(int index, bool preview) {
  if (index < 0 || index >= static_cast<int>(rows_.size())) return;
  const auto& row = rows_[index];
  selected_ = row.key;
  chosen_ = true;
  const auto text = preview && !row.edit_text.empty() ? row.edit_text : input_;
  if (preview || preview_ || !inline_.empty()) {
    preview_ = preview;
    inline_.clear();
    SetEdit(text, TextLength(text), -1);
  }
  if (preview) {
    const int page = std::max(1, bounds_.height - 66);
    const int top = index * kRowHeight;
    scroll_ = std::clamp(std::max(std::min(scroll_, top), top + kRowHeight - page), 0, MaxScroll());
  }
  Paint();
  NotifyWinEvent(EVENT_OBJECT_SELECTION, window_, OBJID_CLIENT, index + 2);
}
void CommandBar::Error(std::string_view text) {
  error_ = text;
  UpdateRows(false);
}
void CommandBar::Submit() {
  const int selected = CommandSelectionIndex(rows_, selected_);
  if (selected < 0) { Error(Message(rows_.empty() ? InterfaceMessage::CommandInvalidInput : InterfaceMessage::CommandResultGone)); return; }
  Execute(rows_[selected]);
}

void CommandBar::Execute(const CommandRow& row) {
  const auto s = state_.lock();
  if (!s || !open_ || submitting_ || s->workspace->WindowClosing()) return;
  const auto current = s->workspace->Snapshot();
  const auto active = current->GetString("activeId").ToString();
  const auto reject = [&] { Error(Message(InterfaceMessage::CommandResultGone)); };
  if (row.kind == CommandKind::Action) {
    const auto action = CommandShortcut(row.target);
    if (!action || detached_ || !CommandAvailable(*action, s->content != nullptr,
        current->GetString("windowKind") == "standalone", current->GetBool("canGoBack"), current->GetBool("canGoForward"))) {
      Error(Message(InterfaceMessage::CommandUnavailable));
      return;
    }
    if (CommandNeedsPage(*action) && active != source_id_) { Error(Message(InterfaceMessage::CommandActiveChanged)); return; }
    const auto prefs = s->session ? s->session->preferences : nullptr;
    const auto document_url = prefs ? EnabledDocumentUrl(row.target, prefs->Get().notes_provider, prefs->Get().integrations)
                                    : CommandDocumentUrl(row.target);
    if (!CommandDocumentUrl(row.target).empty() && document_url.empty()) { Error(Message(InterfaceMessage::CommandUnavailable)); return; }
    const bool site_settings = row.target == "siteSearchSettings";
    Hide(true);
    if (new_tab_) draft_ = {};
    if (!document_url.empty()) s->workspace->OpenLink(std::string(document_url), true);
    else if (row.target == "devConsole" || row.target == "devNetwork" || row.target == "devInspect")
      ShowPageDevToolsPanel(s, s->content, row.target == "devConsole" ? "console" : row.target == "devNetwork" ? "network" : "inspect");
    else if (row.target == "developerSite") {
      if (!ToggleDeveloperSite(s)) Error(Message(InterfaceMessage::CommandUnavailable));
    } else ExecuteShortcut(s, *action);
    if (site_settings && s->settings_window) {
      s->settings_window->ShowSection("siteSearch");
      if (s->probe) s->Record("site_search_command_route");
    }
    return;
  }
  const auto done = [weak = weak_from_this()](int code, const std::string&, CefRefPtr<CefDictionaryValue>) {
    if (const auto self = weak.lock()) {
      self->submitting_ = false;
      if (!self->open_) return;
      if (code) { self->Error(self->Message(InterfaceMessage::CommandResultGone)); return; }
      self->launcher_keep_ = self->detached_;
      self->Hide(true);
      if (self->new_tab_) self->draft_ = {};
    }
  };
  if (row.kind == CommandKind::Tab) {
    if (!std::ranges::any_of(ReadCommandSnapshot(current).tabs, [&](const CommandTab& tab) { return tab.id == row.target; })) { reject(); return; }
    auto command = CefDictionaryValue::Create();
    command->SetString("method", "tree.activate");
    command->SetString("id", row.target);
    command->SetDouble("expectedRevision", current->GetDouble("treeRevision"));
    submitting_ = true;
    s->workspace->Handle(command, done);
    return;
  }
  if (!new_tab_ && active != source_id_) { Error(Message(InterfaceMessage::CommandActiveChanged)); return; }
  auto url = row.target;
  if (const auto page = InternalPageForAddress(url); !page.empty()) url = page;
  if (!new_tab_ && url == source_url_ && !current->GetBool("activeCrashed")) { Hide(true); return; }
  if (IsInternalPageUrl(url)) {
    s->workspace->OpenInternalAddress(url);
    launcher_keep_ = detached_;
    Hide(true);
    if (new_tab_) draft_ = {};
    return;
  }
  submitting_ = true;
  if (new_tab_ || source_id_.empty()) s->workspace->OpenTyped(url, done);
  else s->workspace->Navigate(url, done);
}

bool CommandBar::ChangeMode(bool entering) {
  if (!entering) {
    if (site_) {
      input_ = site_->keyword + (input_.empty() ? "" : " " + input_);
      site_.reset();
    } else if (actions_) actions_ = false;
    else return false;
  } else if (const auto* site = SiteMatch()) {
    site_ = *site;
    input_.clear();
  } else if (input_.empty() && !detached_ && !actions_ && !site_) actions_ = true;
  else return false;
  SetEdit(input_, TextLength(input_), -1);
  // A new mode starts from its own height: the card may shrink (it only grows while typing).
  height_ = 0;
  QueryChanged(false);
  return true;
}
bool CommandBar::Key(int key, Modifier modifier, bool composing) {
  if (composing) return false;
  const auto s = state_.lock();
  if (!open_ || !s) return false;
  if (modifier == Modifier::Control && (key == 'T' || key == 'L')) {
    if (key == 'T') s->workspace->OpenNewTab(); else s->workspace->FocusAddress();
    return true;
  }
  if (modifier == Modifier::Alt && key == VK_F4) {
    if (detached_) Hide(false); else s->window->Close();
    return true;
  }
  if (key == VK_TAB && modifier == Modifier::Shift) { ChangeMode(false); return true; }
  if (modifier != Modifier::None) {
    if (modifier == Modifier::Control && key == 'Z' && (!inline_.empty() || preview_)) {
      inline_.clear();
      preview_ = false;
      SetEdit(input_, TextLength(input_), -1);
    }
    return false;
  }
  if (key == VK_ESCAPE) { if (!ChangeMode(false)) Hide(true); return true; }
  if (key == VK_RETURN) { Submit(); return true; }
  if (key == VK_UP || key == VK_DOWN) {
    if (rows_.empty()) return true;
    const int index = CommandSelectionIndex(rows_, selected_);
    const int count = static_cast<int>(rows_.size());
    Select(index < 0 ? (key == VK_DOWN ? 0 : count - 1) : (index + count + (key == VK_DOWN ? 1 : -1)) % count, true);
    return true;
  }
  const auto selection = EditSelection();
  const bool at_end = !preview_ && selection.cpMin == TextLength(input_) &&
      selection.cpMax == TextLength(inline_.empty() ? input_ : inline_);
  if (key == VK_TAB) {
    if (at_end) ChangeMode(true);
    return true;
  }
  if (key == VK_SPACE && at_end && SiteMatch() && s->session && s->session->preferences &&
      CommandSiteSearchKey(s->session->preferences->Get().site_search_activation, " ")) return ChangeMode(true);
  if (key == VK_BACK && site_ && input_.empty()) return ChangeMode(false);
  if (!inline_.empty() && (key == VK_LEFT || key == VK_RIGHT || key == VK_HOME || key == VK_END)) {
    input_ = std::exchange(inline_, {});
    if (key == VK_RIGHT || key == VK_END) SetEdit(input_, TextLength(input_), -1);
    QueryChanged(false);
    return key == VK_RIGHT || key == VK_END;
  }
  return false;
}
LRESULT CALLBACK CommandBar::OwnerMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR data) {
  auto* self = reinterpret_cast<CommandBar*>(data);
  if (message == WM_NCDESTROY) {
    self->owner_handle_ = nullptr; RemoveWindowSubclass(window,OwnerMessage,id);
    return DefSubclassProc(window,message,wparam,lparam);
  }
  const bool start = message == WM_ENTERSIZEMOVE ||
      (message == WM_NCLBUTTONDOWN && (wparam == HTCAPTION || (wparam >= HTLEFT && wparam <= HTBOTTOMRIGHT))) ||
      (message == WM_SYSCOMMAND && ((wparam & 0xfff0) == SC_MOVE || (wparam & 0xfff0) == SC_SIZE));
  if (start && self->open_) { self->BeginOwnerGesture(); self->owner_moving_ = true; }
  if (self->open_ && (start || message == WM_EXITSIZEMOVE)) if (const auto state = self->state_.lock()) {
    auto details = CefDictionaryValue::Create(); details->SetInt("message",static_cast<int>(message));
    details->SetBool("begin",start); state->Record("command_owner_gesture",details);
  }
  const auto result = DefSubclassProc(window,message,wparam,lparam);
  if (message == WM_EXITSIZEMOVE || (start && message != WM_ENTERSIZEMOVE)) {
    self->owner_moving_ = false; self->FinishOwnerGesture();
  }
  return result;
}
void CommandBar::RestoreAfterMove() {
  if (!open_ || !presented_ || !window_ || !owner_handle_ || IsIconic(owner_handle_)) return;
  Reposition();
  // Return focus only when this exact owner is still foreground, never Alt+Tab.
  if (GetForegroundWindow() == owner_handle_) { Activate(); }
}
void CommandBar::BeginOwnerGesture() {
  if (gesture_pending_ || !owner_handle_) return;
  gesture_pending_ = true; gesture_dragged_ = false;
  GetWindowRect(owner_handle_,&gesture_bounds_); GetCursorPos(&gesture_cursor_);
}
void CommandBar::TrackOwnerGesture() {
  if (!gesture_pending_) return;
  RECT bounds{}; POINT cursor{};
  if (GetWindowRect(owner_handle_,&bounds) && !EqualRect(&bounds,&gesture_bounds_)) gesture_dragged_ = true;
  if (GetCursorPos(&cursor) && (std::abs(cursor.x - gesture_cursor_.x) > GetSystemMetrics(SM_CXDRAG) ||
      std::abs(cursor.y - gesture_cursor_.y) > GetSystemMetrics(SM_CYDRAG))) gesture_dragged_ = true;
}
void CommandBar::FinishOwnerGesture() {
  if (!gesture_pending_) return;
  TrackOwnerGesture(); gesture_pending_ = false;
  if (gesture_dragged_) RestoreAfterMove();
  else Hide(false);
}
void CommandBar::Deactivated() {
  if (menu_open_) return;
  // Activation precedes WM_NCLBUTTONDOWN/WM_ENTERSIZEMOVE. Identify that click
  // at deactivation, before the native move loop has set its thread flags.
  POINT cursor{}; LRESULT hit = HTNOWHERE;
  if (owner_handle_ && GetCursorPos(&cursor)) hit = SendMessage(owner_handle_,WM_NCHITTEST,0,MAKELPARAM(cursor.x,cursor.y));
  const bool frame_click = PrimaryButtonDown() &&
      (hit == HTCAPTION || (hit >= HTLEFT && hit <= HTBOTTOMRIGHT));
  if (frame_click) BeginOwnerGesture();
  CefPostTask(TID_UI,base::BindOnce([](std::weak_ptr<CommandBar> weak, bool frame_click) {
    const auto self = weak.lock();
    if (!self || !self->open_ || !self->presented_ || !self->window_ || self->menu_open_) return;
    const auto foreground = GetForegroundWindow();
    if (foreground == self->window_) return;
    GUITHREADINFO info{sizeof(info)};
    const bool moving = GetGUIThreadInfo(GetCurrentThreadId(),&info) && (info.flags & GUI_INMOVESIZE);
    if (const auto state = self->state_.lock()) {
      auto details = CefDictionaryValue::Create(); details->SetBool("owner_foreground",foreground == self->owner_handle_);
      details->SetBool("move_flag",self->owner_moving_); details->SetBool("native_move",moving); details->SetBool("frame_click",frame_click);
      if (foreground && IsWindow(foreground)) {
        wchar_t name[128]{};
        GetClassNameW(foreground, name, 128);
        details->SetString("foreground_class", name);
      }
      state->Record("command_deactivated", details);
      state->Record("command_focus_lost", details);
    }
    if (foreground == self->owner_handle_ && (self->owner_moving_ || moving || frame_click)) {
      self->FollowOwnerGesture(self->request_); return;
    }
    self->Hide(false);
  },weak_from_this(),frame_click));
}
void CommandBar::FollowOwnerGesture(int request) {
  if (!open_ || !presented_ || request != request_ || !window_ || !gesture_pending_) return;
  const auto foreground = GetForegroundWindow();
  if (foreground != owner_handle_ && foreground != window_) { Hide(false); return; }
  GUITHREADINFO info{sizeof(info)};
  const bool moving = GetGUIThreadInfo(GetCurrentThreadId(),&info) && (info.flags & GUI_INMOVESIZE);
  TrackOwnerGesture();
  if (!owner_moving_ && !moving && !PrimaryButtonDown()) { FinishOwnerGesture(); return; }
  CefPostDelayedTask(TID_UI,base::BindOnce([](std::weak_ptr<CommandBar> weak, int request) {
    if (const auto self = weak.lock()) self->FollowOwnerGesture(request);
  },weak_from_this(),request), 16);
}

LRESULT CALLBACK CommandBar::WindowMessage(HWND window, UINT message, WPARAM w, LPARAM l) {
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<CREATESTRUCTW*>(l);
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
  }
  const auto self = reinterpret_cast<CommandBar*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (!self) return DefWindowProcW(window, message, w, l);
  switch (message) {
    case WM_NCCALCSIZE: return 0;
    case WM_ERASEBKGND: return 1;
    case WM_CLOSE: self->Hide(true); return 0;
    case WM_SETFOCUS: if (self->open_ && self->edit_) SetFocus(self->edit_); return 0;
    case WM_ACTIVATE: if (LOWORD(w) == WA_INACTIVE && self->open_) self->Deactivated(); break;
    case WM_DPICHANGED:
      PostMessageW(window, WM_APP + 1, 0, 0);
      return 0;
    case WM_APP + 1:
      self->Reposition();
      // The edit followed the window to the new DPI; Reposition may not repaint.
      if (self->edit_ && self->open_) {
        ApplyCommandEditZoom(self->edit_, self->dpi_);
        InvalidateRect(self->edit_, nullptr, FALSE);
      }
      return 0;
    case WM_GETOBJECT: return self->Accessible(w, l);
    case WM_NCHITTEST: {
      POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      ScreenToClient(window, &point);
      const RECT card{self->margin_, self->margin_,
          self->margin_ + self->scene_.size.cx, self->margin_ + self->scene_.size.cy};
      return self->open_ && PtInRect(&card, point) ? HTCLIENT : HTTRANSPARENT;
    }
    case WM_TIMER:
      KillTimer(window, w);
      if (w == kFinishClosing && !self->open_) ShowWindow(window, SW_HIDE);
      self->SetEditCloaked(false);
      if (w == kFinishOpening && self->open_) RedrawWindow(self->edit_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE);
      return 0;
    case WM_COMMAND:
      if (reinterpret_cast<HWND>(l) == self->edit_ && HIWORD(w) == EN_CHANGE) {
        self->ClearPlaceholder();
        self->Edited();
      }
      return 0;
    case WM_NOTIFY: {
      const auto* notification = reinterpret_cast<NMHDR*>(l);
      if (notification && notification->hwndFrom == self->edit_) {
        if (notification->code == EN_STARTCOMPOSITION) {
          self->composing_ = true;
          self->ClearPlaceholder();
        }
        if (notification->code == EN_ENDCOMPOSITION && self->composing_) {
          self->composing_ = false;
          self->Edited();
        }
      }
      return 0;
    }
    case WM_CONTEXTMENU:
      self->ContextMenu({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
      return 0;
    case WM_MOUSEWHEEL:
      self->scroll_ = std::clamp(self->scroll_ - GET_WHEEL_DELTA_WPARAM(w) * kRowHeight / WHEEL_DELTA, 0, self->MaxScroll());
      self->Paint();
      return 0;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP: {
      if (!self->open_) return 0;
      const POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      POINT screen = point;
      ClientToScreen(window, &screen);
      if (message == WM_MOUSEMOVE && screen.x == self->last_pointer_.x && screen.y == self->last_pointer_.y) return 0;
      self->last_pointer_ = screen;
      const int pressed = message == WM_LBUTTONUP ? std::exchange(self->pressed_, -1) : -1;
      for (int i = 0; i < static_cast<int>(self->rows_.size()); ++i) {
        const auto row = self->RowBounds(i);
        if (!PtInRect(&row, point)) continue;
        if (message == WM_MOUSEMOVE) {
          if (!self->selected_ || *self->selected_ != self->rows_[i].key) self->Select(i, false);
        } else if (message == WM_LBUTTONDOWN) self->pressed_ = i;
        else if (pressed == i) self->Execute(self->rows_[i]);
        return 0;
      }
      if (message == WM_LBUTTONUP && point.y < self->margin_ + 54 * self->dpi_ / 96.f) {
        const auto edit = self->EditBounds();
        if ((point.x < edit.left && (self->actions_ || self->site_)) || point.x >= edit.right) {
          self->ChangeMode(!(self->actions_ || self->site_));
          SetFocus(self->edit_);
        }
      }
      return 0;
    }
    case WM_NCDESTROY:
      SetWindowLongPtrW(window, GWLP_USERDATA, 0);
      self->window_ = self->edit_ = nullptr;
      break;
  }
  return DefWindowProcW(window, message, w, l);
}
LRESULT CALLBACK CommandBar::EditMessage(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
  auto& self = *reinterpret_cast<CommandBar*>(data);
  if (message == WM_PAINT) {
    const auto result = DefSubclassProc(window, message, w, l);
    self.PaintPlaceholder();
    return result;
  }
  if (message == WM_CONTEXTMENU) {
    self.ContextMenu({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
    return 0;
  }
  if (message == WM_IME_STARTCOMPOSITION) {
    self.composing_ = true;
    self.ClearPlaceholder();
  }
  if (message == WM_IME_ENDCOMPOSITION) {
    const auto result = DefSubclassProc(window, message, w, l);
    if (self.composing_) { self.composing_ = false; self.Edited(); }
    return result;
  }
  if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
    const bool shift = KeyDown(VK_SHIFT), control = KeyDown(VK_CONTROL), alt = KeyDown(VK_MENU);
    const auto modifier = shift + control + alt > 1 ? Modifier::Other :
        shift ? Modifier::Shift : control ? Modifier::Control : alt ? Modifier::Alt : Modifier::None;
    if (self.Key(static_cast<int>(w), modifier, self.composing_)) {
      if (w == VK_SPACE) self.suppress_space_ = true;
      return 0;
    }
  }
  if (message == WM_CHAR && !self.composing_) {
    if (w == ' ' && std::exchange(self.suppress_space_, false)) return 0;
    if (w == VK_TAB || w == VK_RETURN || w == VK_ESCAPE) return 0;
  }
  if (message == WM_UNICHAR && w == UNICODE_NOCHAR) return TRUE;
  self.editing_insertion_ = (message == WM_CHAR && w >= L' ' && w != 127) || message == WM_PASTE || message == WM_UNICHAR;
  const auto result = DefSubclassProc(window, message, w, l);
  self.editing_insertion_ = false;
  return result;
}

void CommandBar::PaintPlaceholder() {
  if (!open_ || composing_ || !edit_ || !EditText().empty()) return;
  const HDC dc = GetDC(edit_);
  if (!dc) return;
  RECT bounds{};
  GetClientRect(edit_, &bounds);
  bounds.left = 3;
  const auto text = site_ ? FormatInterfaceText(Message(InterfaceMessage::CommandSitePlaceholder), {{"name", site_->name}}) :
      Message(actions_ ? InterfaceMessage::CommandSearchActions : InterfaceMessage::CommandAddressPlaceholder);
  const auto wide = CefString(text).ToWString();
  // The size of the typed text: both follow the display's DPI (command_edit_scale.h).
  const auto font = CreateCommandTextFont(dpi_);
  if (font) {
    const auto previous = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(155, 150, 161));
    DrawTextW(dc, wide.c_str(), static_cast<int>(wide.size()), &bounds, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, previous);
    DeleteObject(font);
    placeholder_shown_ = true;
  }
  ReleaseDC(edit_, dc);
}

// The placeholder is drawn over the RichEdit after it paints, so the RichEdit does not know of
// it: once text or a composition starts, the whole field is repainted. RichEdit repaints only
// the changed line, and any part of the placeholder outside that line stayed visible.
void CommandBar::ClearPlaceholder() {
  if (!placeholder_shown_ || !edit_ || (!composing_ && EditText().empty())) return;
  placeholder_shown_ = false;
  InvalidateRect(edit_, nullptr, FALSE);
}

void CommandBar::ContextMenu(POINT screen) {
  const auto s = state_.lock();
  if (!s || !open_ || !s->menu_popup) return;
  if (screen.x == -1 && screen.y == -1) {
    GetCaretPos(&screen);
    ClientToScreen(edit_, &screen);
  }
  const auto range = EditSelection();
  const bool selected = range.cpMin != range.cpMax, clipboard = IsClipboardFormatAvailable(CF_UNICODETEXT);
  MenuPopup::Builder builder;
  const auto edit_action = [weak = weak_from_this()](UINT message, WPARAM w = 0, LPARAM l = 0) {
    return [weak, message, w, l] {
      if (const auto self = weak.lock(); self && self->open_) SendMessageW(self->edit_, message, w, l);
    };
  };
  builder.Add(Message(InterfaceMessage::CommandUndo), "undo", edit_action(WM_UNDO), "Ctrl+Z",
      SendMessageW(edit_, EM_CANUNDO, 0, 0) != 0);
  builder.Separator();
  builder.Add(Message(InterfaceMessage::CommandCut), "cut", edit_action(WM_CUT), "Ctrl+X", selected);
  builder.Add(Message(InterfaceMessage::MenuCopy), "copy", edit_action(WM_COPY), "Ctrl+C", selected);
  builder.Add(Message(InterfaceMessage::CommandPaste), "paste", edit_action(WM_PASTE), "Ctrl+V", clipboard);
  builder.Add(Message(InterfaceMessage::CommandPasteGo), "globe", [weak = weak_from_this()] {
    if (const auto self = weak.lock(); self && self->open_) {
      SendMessageW(self->edit_, EM_SETSEL, 0, -1);
      SendMessageW(self->edit_, WM_PASTE, 0, 0);
      self->Submit();
    }
  }, "", clipboard);
  builder.Add(Message(InterfaceMessage::CommandDelete), "trash", edit_action(WM_CLEAR), "", selected);
  builder.Separator();
  builder.Add(Message(InterfaceMessage::CommandSelectAll), "selectAll", edit_action(EM_SETSEL, 0, -1), "Ctrl+A", !EditText().empty());
  menu_open_ = true;
  const auto dip = CefDisplay::ConvertScreenPointFromPixels(CefPoint(screen.x, screen.y));
  s->menu_popup->Open(builder, dip, "command-edit", [weak = weak_from_this()] {
    if (const auto self = weak.lock()) self->MenuClosed();
  }, nullptr, window_);
}

void CommandBar::MenuClosed() {
  CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<CommandBar> weak) {
    const auto self = weak.lock();
    if (!self || !self->menu_open_) return;
    self->menu_open_ = false;
    if (!self->open_) return;
    if (GetForegroundWindow() == self->window_) SetFocus(self->edit_);
    else self->Hide(false);
  }, weak_from_this()));
}

int CommandBar::MaxScroll() const {
  return std::max(0, 66 + static_cast<int>(rows_.size()) * kRowHeight - bounds_.height);
}
RECT CommandBar::RowBounds(int index) const {
  const auto pixels = [this](int dip) { return margin_ + static_cast<LONG>(std::lround(dip * dpi_ / 96)); };
  const int top = 60 + index * kRowHeight - scroll_;
  return {pixels(5), pixels(std::max(top, 60)), pixels(bounds_.width - 5), pixels(std::min(top + kRowHeight, bounds_.height - 5))};
}
RECT CommandBar::EditBounds() const {
  const auto pixels = [this](float dip) { return margin_ + static_cast<LONG>(std::lround(dip * dpi_ / 96)); };
  const auto* match = SiteMatch();
  const auto chip = actions_ ? Message(InterfaceMessage::CommandActions) : site_ ? site_->name : std::string();
  const auto hint = match ? match->name : Message(InterfaceMessage::CommandSearchActions);
  // The pill spans 41 .. left - 8 DIP: 9 DIP of padding on each side of its text.
  const float left = 44.f + (chip.empty() ? 0 : 23.f + std::min(bounds_.width * .35f,
      const_cast<MenuDrawing&>(drawing_).Measure(CefString(chip).ToWString(), drawing_.chip_font())));
  const bool has_hint = !actions_ && !site_ && !detached_ && (match || input_.empty());
  const float right = has_hint ? 54.f + std::min(bounds_.width * .35f,
      const_cast<MenuDrawing&>(drawing_).Measure(CefString(hint).ToWString(), drawing_.label_font())) : 16.f;
  return {pixels(left), pixels(19), pixels(std::max(left + 1.f, bounds_.width - right)), pixels(40)};
}
bool CommandBar::Paint() {
  const auto s = state_.lock();
  if (!s || !window_ || bounds_.width <= 0 || bounds_.height <= 0) return false;
  const auto pixels = [this](int dip) { return static_cast<LONG>(std::lround(dip * dpi_ / 96)); };
  const SIZE size{pixels(bounds_.width), pixels(bounds_.height)};
  if (!drawing_.PrepareCard(scene_, size, margin_, dpi_)) return false;
  scroll_ = std::min(scroll_, MaxScroll());
  const auto edit = EditBounds();
  SetWindowPos(edit_, nullptr, edit.left, edit.top, edit.right - edit.left, edit.bottom - edit.top, SWP_NOZORDER | SWP_NOACTIVATE);
  // The text at the size of the card on this display, also when the edit's window DPI is stale.
  ApplyCommandEditZoom(edit_, dpi_);
  if (input_.empty()) InvalidateRect(edit_, nullptr, FALSE);
  drawing_.MoveChild(scene_, edit.left - margin_, edit.top - margin_);
  const auto width = static_cast<float>(bounds_.width);
  const auto& theme = s->theme;
  const auto rgb = [](Rgb value) { return D2D1::ColorF(value.r / 255.f, value.g / 255.f, value.b / 255.f); };
  const auto themed = [&](double lightness, double chroma, double hue) {
    return rgb(OklchToSrgb(lightness, chroma * ThemeChromaScale(theme.intensity), theme.hue + hue));
  };
  const auto border = themed(.4926, .0082, -2.9);
  const auto selected = CommandSelectionIndex(rows_, selected_);
  const bool ok = drawing_.PaintCard(scene_, {16, 16, 18}, border, [&](ID2D1SolidColorBrush* brush) {
    auto* context = drawing_.context();
    auto* font = drawing_.label_font();
    const auto ink = D2D1::ColorF(0xf6f3f6), muted = D2D1::ColorF(0xb9b3bf);
    const auto accent = themed(.3655, .0501, 20.9);
    const auto rect = [](float a, float b, float c, float d) { return D2D1::RectF(a, b, c, d); };
    const auto draw = [&](const std::string& text, D2D1_RECT_F box, D2D1_COLOR_F color) {
      const auto wide = CefString(text).ToWString();
      brush->SetColor(color);
      context->DrawText(wide.data(), static_cast<UINT32>(wide.size()), font, box, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    };
    drawing_.Icon("search", 16, 19, 17, muted);
    brush->SetColor(themed(.2927, .0077, 1.2));
    context->FillRectangle(rect(8, 53, width - 8, 54), brush);
    const float edit_x = (edit.left - margin_) * 96.f / dpi_;
    const float edit_right = (edit.right - margin_) * 96.f / dpi_;
    if (actions_ || site_) {
      // Mode pill (Actions, or the site being searched): filled, fully rounded, small
      // semi-bold white text and no close mark; Backspace, Esc or a click leaves the mode.
      brush->SetColor(themed(.5506, .0921, 20.9));
      context->FillRoundedRectangle(D2D1::RoundedRect(rect(41, 17, edit_x - 8, 37), 10, 10), brush);
      const auto wide = CefString(actions_ ? Message(InterfaceMessage::CommandActions) : site_->name).ToWString();
      brush->SetColor(D2D1::ColorF(1, 1, 1));
      context->DrawText(wide.data(), static_cast<UINT32>(wide.size()), drawing_.chip_font(), rect(41, 17, edit_x - 8, 37.5f),
          brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    } else if (const auto* match = SiteMatch(); !detached_ && (match || input_.empty())) {
      draw(match ? match->name : Message(InterfaceMessage::CommandSearchActions), rect(edit_right + 7, 12, width - 44, 42), muted);
      brush->SetColor(D2D1::ColorF(0x343039));
      context->FillRoundedRectangle(D2D1::RoundedRect(rect(width - 44, 16, width - 16, 38), 4, 4), brush);
      draw("Tab", rect(width - 39, 14, width - 16, 40), ink);
    }
    context->PushAxisAlignedClip(rect(5, 59, width - 5, static_cast<float>(bounds_.height - 5)), D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
      const auto& row = rows_[i];
      const auto top = static_cast<float>(60 + i * kRowHeight - scroll_);
      if (i == selected) {
        brush->SetColor(accent);
        context->FillRoundedRectangle(D2D1::RoundedRect(rect(5, top, width - 5, top + kRowHeight), 7, 7), brush);
      }
      if (auto* bitmap = drawing_.Image(row.favicon, s->favicons.get()))
        context->DrawBitmap(bitmap, rect(21, top + 14, 41, top + 34));
      else drawing_.Icon(row.glyph.empty() ? (row.kind == CommandKind::Search ? "search" :
          row.kind == CommandKind::History ? "history" : "globe") : row.glyph, 23, top + 15, 17, ink);
      // Right side: a tab row's label and an arrow in a small rounded box; the selected
      // address or search row's Enter box; an action's shortcut as a key chip.
      const bool chosen = i == selected;
      const auto chip_fill = D2D1::ColorF(1, 1, 1, chosen ? .16f : .08f);
      const auto chip_ink = chosen ? ink : muted;
      constexpr float kChip = 22, kEdge = 14;
      const float chip_top = top + (kRowHeight - kChip) / 2;
      float right = width - kEdge;
      const auto chip = [&](float left, float chip_right) {
        brush->SetColor(chip_fill);
        context->FillRoundedRectangle(D2D1::RoundedRect(rect(left, chip_top, chip_right, chip_top + kChip), 5, 5), brush);
      };
      const char* arrow = row.kind == CommandKind::Tab ? "arrowRight" : chosen && row.shortcut.empty() ? "enter" : nullptr;
      if (arrow) {
        chip(right - kChip, right);
        drawing_.Icon(arrow, right - kChip + 4, chip_top + 4, 14, chip_ink);
        right -= kChip + 8;
      } else if (!row.shortcut.empty()) {
        const float text = drawing_.Measure(CefString(row.shortcut).ToWString(), font);
        chip(right - text - 14, right);
        draw(row.shortcut, rect(right - text - 7, top, right - 6, top + kRowHeight), chip_ink);
        right -= text + 14 + 8;
      }
      if (row.kind == CommandKind::Tab) {
        const auto label = Message(row.live ? InterfaceMessage::CommandSwitchTab : InterfaceMessage::CommandOpenSaved);
        const float label_width = drawing_.Measure(CefString(label).ToWString(), font);
        draw(label, rect(right - label_width - 1, top, right + 1, top + kRowHeight), chosen ? D2D1::ColorF(0xf6f3f6, .78f) : muted);
        right -= label_width + 12;
      }
      right = std::max(63.f, right);
      const float title_width = drawing_.Measure(CefString(row.title).ToWString(), font);
      draw(row.title, rect(55, top, right, top + kRowHeight), ink);
      if (!row.detail.empty() && 55 + title_width + 14 < right)
        draw(" — " + row.detail, rect(55 + title_width, top, right, top + kRowHeight), muted);
    }
    if (!error_.empty() || rows_.empty()) {
      const auto y = 60.f + static_cast<float>(rows_.size() * kRowHeight) - scroll_;
      const auto message = !error_.empty() ? error_ : Message(actions_ ? InterfaceMessage::CommandNoActions :
          site_ ? InterfaceMessage::CommandSitePrompt : InterfaceMessage::CommandEmpty);
      draw(site_ && error_.empty() ? FormatInterfaceText(message, {{"name", site_->name}}) : message,
          rect(24, y, width - 16, y + kErrorHeight), muted);
    }
    context->PopAxisAlignedClip();
  });
  return ok && drawing_.Commit();
}

}  // namespace red
