#include "windows/menu_popup.h"
#include "windows/embedded_content.h"
#include "experiments/focus_probe.h"
#include "windows/menu_placement.h"
#include "windows/motion.h"
#include "workspace/controller.h"
#include "include/base/cef_callback.h"
#include "include/views/cef_display.h"
#include "include/wrapper/cef_closure_task.h"
#include <dwmapi.h>
#include <oleacc.h>
#include <windowsx.h>
#include <cmath>

namespace red {
namespace {
constexpr int kPadding = 5, kRow = kMenuRowHeight, kMaxHeight = 640, kMaxWidth = 420;
constexpr UINT_PTR kHover = 1, kClosing = 2;
constexpr wchar_t kWindowClass[] = L"SolNativeMenu";

int Pixels(int dip, float dpi) { return static_cast<int>(std::lround(dip * dpi / 96)); }
int Dips(int px, float dpi) { return static_cast<int>(std::lround(px * 96 / dpi)); }
int Height(const MenuRow& row) { return MenuRowHeight(row); }
std::wstring Percent(int value) { return std::to_wstring(value) + L"%"; }
// The window is the card plus its shadow on every side (MenuDrawing::kShadowMargin).
constexpr int kShadow = MenuDrawing::kShadowMargin;
}  // namespace

MenuPopup::Builder::Builder(std::shared_ptr<FaviconCache> favicons)
    : actions_(std::make_shared<std::map<std::string, Action>>()), next_(std::make_shared<int>(0)), favicons_(std::move(favicons)) {}
MenuPopup::Builder::Builder(std::shared_ptr<std::map<std::string, Action>> actions, std::shared_ptr<int> next)
    : actions_(std::move(actions)), next_(std::move(next)) {}

void MenuPopup::Builder::Add(const std::string& label, const std::string& icon, std::function<void()> action, const std::string& shortcut,
                            bool enabled, bool checked, const std::string& image, const std::string& key, Selection selection) {
  auto& row = entries_.emplace_back().row;
  row.id = "m" + std::to_string((*next_)++);
  row.key = key;
  row.label = CefString(label).ToWString();
  row.icon = icon;
  row.image = image;
  row.shortcut = CefString(shortcut).ToWString();
  row.enabled = enabled;
  row.checked = checked;
  if (enabled && action) actions_->emplace(row.id, Action{std::move(action), selection});
}

void MenuPopup::Builder::Slider(const std::string& label, const std::string& icon, MenuSlider slider, int value,
                               std::function<void(int, bool)> slide, const std::string& key) {
  auto& row = entries_.emplace_back().row;
  row.id = "m" + std::to_string((*next_)++);
  row.key = key;
  row.label = CefString(label).ToWString();
  row.icon = icon;
  row.slider = slider;
  row.value = std::clamp(value, slider.minimum, slider.maximum);
  row.shortcut = Percent(row.value);
  row.slide = std::move(slide);
}

void MenuPopup::Builder::Separator() {
  if (!entries_.empty() && !entries_.back().row.separator) entries_.emplace_back().row.separator = true;
}

MenuPopup::Builder& MenuPopup::Builder::Submenu(const std::string& label, const std::string& icon, bool enabled, const std::string& key) {
  auto& entry = entries_.emplace_back();
  entry.row.id = "m" + std::to_string((*next_)++);
  entry.row.key = key;
  entry.row.label = CefString(label).ToWString();
  entry.row.icon = icon;
  entry.row.enabled = enabled;
  entry.row.submenu = true;
  entry.submenu.reset(new Builder(actions_, next_));
  return *entry.submenu;
}

std::vector<MenuRow> MenuPopup::Builder::Rows() const {
  std::vector<MenuRow> rows;
  rows.reserve(entries_.size());
  for (const auto& entry : entries_) {
    auto& row = rows.emplace_back(entry.row);
    if (entry.submenu) {
      row.children = entry.submenu->Rows();
      row.enabled = row.enabled && !row.children.empty();
    }
  }
  if (!rows.empty() && rows.back().separator) rows.pop_back();
  return rows;
}

MenuPopup::~MenuPopup() { Shutdown(); }

bool MenuPopup::Ensure(Level& level) {
  if (level.window) return true;
  const auto s = state_.lock();
  if (!s || !s->window || !drawing_.Initialize()) return false;
  const auto instance = GetModuleHandleW(nullptr);
  static const ATOM registered = [instance] {
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpszClassName = kWindowClass;
    wc.lpfnWndProc = WindowProc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    return RegisterClassW(&wc);
  }();
  if (!registered) return false;
  level.popup = this;
  level.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kWindowClass, L"", WS_POPUP,
      0, 0, 1, 1, s->window->GetWindowHandle(), nullptr, instance, &level);
  if (!level.window) return false;
  // No Windows frame: its border and shadow are drawn at full size and opacity and would not
  // follow the menu's opening and closing motion. The card draws its own (MenuDrawing).
  MenuDrawing::ConfigureWindow(level.window);
  if (drawing_.Attach(level.scene, level.window)) return true;
  DestroyWindow(level.window);
  return false;
}

void MenuPopup::Open(Builder& builder, const CefPoint& at, const std::string& anchor_key, std::function<void()> dismissed,
                     CefRefPtr<CefWindow> return_to, HWND native_return_to) {
  const auto s = state_.lock();
  if (!s || !s->window || !s->workspace || s->workspace->WindowClosing() || shutdown_) {
    if (dismissed) dismissed();
    return;
  }
  if (s->embedded) s->embedded->ClearToolbarHint();
  if (s->probe && (s->menu_probe || s->tab_actions_probe || s->sidebar_peek_probe || s->organization_probe)) {
    const HWND target = native_return_to ? native_return_to : return_to ? return_to->GetWindowHandle() : s->window->GetWindowHandle();
    const HWND foreground = GetForegroundWindow();
    if (target && GetAncestor(foreground, GA_ROOTOWNER) != GetAncestor(target, GA_ROOTOWNER)) FocusProbeWindow(target);
  }
  if (open_ && anchor_key == anchor_key_) {
    Close();
    if (dismissed) dismissed();
    return;
  }
  if (!open_ && anchor_key == closed_key_ && GetTickCount64() - closed_ms_ < 350) {
    closed_key_.clear();
    if (dismissed) dismissed();
    return;
  }
  if (open_) Close(false);
  CloseFrom(0, false);
  rows_ = builder.Rows();
  actions_ = builder.actions();
  favicons_ = builder.favicons_;
  dismissed_ = std::move(dismissed);
  return_to_ = return_to;
  native_return_to_ = native_return_to;
  anchor_key_ = anchor_key;
  open_ = true;
  s->Record("menu_opened");
  if (!Show(levels_[0], rows_, at, true)) Close(false);
}

// How wide the menu must be for |row|: a slider's row keeps its width while the value changes.
float MenuPopup::RowWidth(const MenuRow& row, bool icons, float max_width) {
  if (row.separator) return 0;
  if (!row.slider) return drawing_.Widths(row, icons, max_width).total;
  auto widest = row;
  widest.shortcut = Percent(row.slider->maximum);
  return std::max(std::min(240.f, max_width), drawing_.Widths(widest, icons, max_width).total);
}

bool MenuPopup::Show(Level& level, std::span<MenuRow> rows, CefPoint at, bool focus) {
  if (rows.empty() || !Ensure(level)) return false;
  const int index = level.index;
  const auto display = index == 0 ? CefDisplay::GetDisplayNearestPoint(at, false) :
      CefDisplay::GetDisplayMatchingBounds(levels_[index - 1].bounds, false);
  const auto work = display ? display->GetWorkArea() : CefRect(at.x, at.y, kMaxWidth, kMaxHeight);
  const int parent_left = index > 0 ? levels_[index - 1].bounds.x : at.x;
  level.dpi = display ? 96.f * display->GetDeviceScaleFactor() : 96.f;
  level.rows = rows;
  level.states.clear();
  level.tops.clear();
  level.content_height = kPadding;
  level.scroll = 0;
  level.selected = level.expanded = level.pressed = level.pending = level.dragging = level.unsettled = -1;
  level.keyboard = level.tracking = false;
  level.icons = std::ranges::any_of(rows, [](const MenuRow& row) { return !row.icon.empty() || !row.image.empty() || row.checked; });
  const float max_width = static_cast<float>(std::clamp(work.width, 1, kMaxWidth));
  float width = std::min(180.f, max_width);
  for (const auto& row : rows) {
    width = std::max(width, RowWidth(row, level.icons, max_width));
    level.tops.push_back(level.content_height);
    level.content_height += Height(row);
    level.states.push_back({row.enabled, row.separator});
  }
  level.content_height += kPadding;
  const auto placed = PlaceMenu({work.x, work.y, work.width, work.height}, at.x, at.y, static_cast<int>(std::ceil(width)),
      std::clamp(level.content_height, 40, kMaxHeight), index > 0, parent_left);
  level.bounds = CefRect(placed.x, placed.y, placed.width, placed.height);
  const auto origin = CefDisplay::ConvertScreenPointToPixels(CefPoint(placed.x, placed.y));
  const int margin = Pixels(kShadow, level.dpi);
  KillTimer(level.window, kClosing);
  if (!SetWindowPos(level.window, HWND_TOP, origin.x - margin, origin.y - margin, Pixels(placed.width, level.dpi) + 2 * margin,
      Pixels(placed.height, level.dpi) + 2 * margin, SWP_NOACTIVATE | SWP_NOOWNERZORDER)) return false;
  RECT actual{};
  if (!GetWindowRect(level.window, &actual)) return false;
  // |bounds| is the card (screen DIP), without the shadow around it.
  const auto actual_origin = CefDisplay::ConvertScreenPointFromPixels(CefPoint(actual.left + margin, actual.top + margin));
  level.bounds = CefRect(actual_origin.x, actual_origin.y, Dips(actual.right - actual.left - 2 * margin, level.dpi),
      Dips(actual.bottom - actual.top - 2 * margin, level.dpi));
  if (!Paint(level)) return false;
  const float origin_x = index > 0 ? (placed.x < parent_left ? 1.f : 0.f) :
      std::clamp(static_cast<float>(at.x - placed.x) / placed.width, 0.f, 1.f);
  drawing_.Open(level.scene, NativeMotionEnabled(), origin_x, placed.y < at.y ? 1.f : 0.f);
  ++level.opening;
  level.open = true;
  ShowWindow(level.window, SW_SHOWNOACTIVATE);
  if (focus) {
    SetActiveWindow(level.window);
    SetFocus(level.window);
  }
  NotifyWinEvent(EVENT_SYSTEM_MENUPOPUPSTART, level.window, OBJID_CLIENT, CHILDID_SELF);
  if (const auto s = state_.lock()) {
    if (s->menu_probe) {
      auto d = CefDictionaryValue::Create();
      d->SetString("anchor", anchor_key_); d->SetInt("level", index);
      d->SetInt("atX", at.x); d->SetInt("atY", at.y); d->SetInt("parentLeft", parent_left);
      d->SetInt("x", level.bounds.x); d->SetInt("y", level.bounds.y);
      d->SetInt("width", level.bounds.width); d->SetInt("height", level.bounds.height);
      d->SetInt("workX", work.x); d->SetInt("workY", work.y); d->SetInt("workWidth", work.width); d->SetInt("workHeight", work.height);
      s->Record("menu_placement", d);
    }
    auto details = CefDictionaryValue::Create();
    details->SetInt("level", index);
    s->Record("menu_presented", details);
  }
  return true;
}

bool MenuPopup::Paint(Level& level) {
  const auto s = state_.lock();
  RECT rect{};
  const int margin = Pixels(kShadow, level.dpi);
  return s && GetClientRect(level.window, &rect) && drawing_.Paint(level.scene, {rect.right - 2 * margin, rect.bottom - 2 * margin}, margin, level.dpi,
      s->theme, level.rows, level.tops, level.scroll, level.selected, level.expanded, level.keyboard, level.icons,
      favicons_ ? favicons_.get() : s->favicons.get());
}

void MenuPopup::RefreshTheme() {
  for (auto& level : levels_) if (level.open) Paint(level);
}

void MenuPopup::Hide(Level& level) {
  if (!level.window) return;
  KillTimer(level.window, kHover);
  KillTimer(level.window, kClosing);
  SetWindowPos(level.window, nullptr, 0, 0, 0, 0,
      SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER);
}

void MenuPopup::CloseFrom(int index, bool animate) {
  for (int i = kLevels - 1; i >= index; --i) {
    auto& level = levels_[i];
    if (!level.window) continue;
    const bool was_open = level.open;
    Settle(level);
    level.open = false;
    level.rows = {};
    KillTimer(level.window, kHover);
    if (was_open) NotifyWinEvent(EVENT_SYSTEM_MENUPOPUPEND, level.window, OBJID_CLIENT, CHILDID_SELF);
    if (!(animate && was_open && NativeMotionEnabled() && drawing_.Fade(level.scene) && SetTimer(level.window, kClosing, 110, nullptr))) Hide(level);
  }
  if (index > 0 && levels_[index - 1].open) {
    levels_[index - 1].expanded = -1;
    Paint(levels_[index - 1]);
  }
}

void MenuPopup::Close(bool animate, bool restore_focus) {
  if (!open_) return;
  open_ = false;
  closed_ms_ = GetTickCount64();
  closed_key_ = std::move(anchor_key_);
  const HWND active = GetActiveWindow();
  const bool focused = std::ranges::any_of(levels_, [active](const Level& level) { return level.open && active == level.window; });
  const auto s = state_.lock();
  auto target = return_to_ && return_to_->IsVisible() ? return_to_ : s ? s->window : nullptr;
  CloseFrom(0, animate);
  if (restore_focus && focused) {
    if (native_return_to_ && IsWindowVisible(native_return_to_)) SetActiveWindow(native_return_to_);
    else if (target) target->Activate();
  }
  return_to_ = nullptr;
  native_return_to_ = nullptr;
  rows_.clear();
  actions_.clear();
  favicons_.reset();
  if (s) s->Record("menu_closed");
  if (auto dismissed = std::exchange(dismissed_, {})) dismissed();
}

void MenuPopup::Shutdown() {
  if (shutdown_) return;
  shutdown_ = true;
  Close(false);
  for (auto& level : levels_) if (level.window) DestroyWindow(level.window);
}

void MenuPopup::CheckFocus() {
  checking_ = false;
  if (!open_) return;
  const auto active = GetForegroundWindow();
  for (const auto& level : levels_) if (level.open && level.window == active) return;
  if (const auto s = state_.lock(); s && s->probe) {
    // Probe evidence: which window took activation away from the menu.
    wchar_t name[64]{};
    GetClassNameW(active, name, 64);
    DWORD process = 0;
    GetWindowThreadProcessId(active, &process);
    auto details = CefDictionaryValue::Create();
    details->SetString("foreground_class", CefString(name).ToString());
    details->SetBool("same_process", process == GetCurrentProcessId());
    details->SetBool("owner", s->window && active == s->window->GetWindowHandle());
    s->Record("menu_focus_lost", details);
  }
  Close(true, false);
}

void MenuPopup::Hover(Level& level, int row) {
  level.pending = row;
  if (row >= 0 && !level.states[row].separator && level.states[row].enabled) Select(level, row, false);
  else Select(level, -1, false);
  SetTimer(level.window, kHover, 140, nullptr);
}

void MenuPopup::Choose(Level& level, int index) {
  if (index < 0 || index >= static_cast<int>(level.rows.size())) return;
  const auto& row = level.rows[index];
  if (!row.enabled || row.separator) return;
  if (row.submenu) { OpenChild(level, index, true); return; }
  const auto found = actions_.find(row.id);
  if (found == actions_.end()) return;
  auto action = found->second;
  const bool opens_popup = action.selection == Selection::OpenPopup;
  handing_off_focus_ = opens_popup;
  dismissed_ = {};
  Close(!opens_popup, !opens_popup);
  if (const auto s = state_.lock()) s->Record("menu_chosen");
  CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<MenuPopup> weak, std::function<void()> run) {
    const auto menu = weak.lock();
    const auto s = menu ? menu->state_.lock() : nullptr;
    if (s && s->extension_popup_probe) {
      auto details = CefDictionaryValue::Create();
      details->SetBool("concealed", std::ranges::none_of(menu->levels_, [](const Level& level) { return IsWindowVisible(level.window); }));
      s->Record("menu_action_handoff", details);
    }
    run();
    if (menu) menu->handing_off_focus_ = false;
    if (s) s->Record("menu_action_ran");
  }, weak_from_this(), std::move(action.run)));
}

void MenuPopup::OpenChild(Level& level, int row, bool focus) {
  if (level.index + 1 >= kLevels || row < 0 || row >= static_cast<int>(level.rows.size())) return;
  auto& entry = level.rows[row];
  if (!entry.enabled || entry.children.empty()) return;
  auto& child = levels_[level.index + 1];
  if (level.expanded == row && child.open) {
    if (focus) { SetActiveWindow(child.window); SetFocus(child.window); }
    return;
  }
  CloseFrom(level.index + 1, false);
  child.index = level.index + 1;
  const int top = std::clamp(level.tops[row] - level.scroll, kPadding, level.bounds.height - kPadding);
  if (Show(child, entry.children, CefPoint(level.bounds.x + level.bounds.width + 2, level.bounds.y + top - 6), focus)) {
    level.expanded = row;
    Paint(level);
  }
}

void MenuPopup::Back(Level& level) {
  if (level.index == 0) { Close(); return; }
  auto& parent = levels_[level.index - 1];
  SetActiveWindow(parent.window);
  SetFocus(parent.window);
  CloseFrom(level.index, false);
}

void MenuPopup::Slide(Level& level, int index, int value) {
  auto& row = level.rows[index];
  value = std::clamp(value, row.slider->minimum, row.slider->maximum);
  if (value == row.value) return;
  row.value = value;
  row.shortcut = Percent(value);
  level.unsettled = index;
  NotifyWinEvent(EVENT_OBJECT_VALUECHANGE, level.window, OBJID_CLIENT, index + 1);
  Paint(level);
  if (row.slide) row.slide(value, false);
}

void MenuPopup::SlideTo(Level& level, int index, int x) {
  const float dip = static_cast<float>(x) * 96 / level.dpi - kShadow;
  Slide(level, index, MenuSliderValue(*level.rows[index].slider, dip, MenuTrackLeft(level.icons),
      MenuTrackRight(static_cast<float>(level.bounds.width))));
}

// The slider was let go, left or its menu closes: its value is final.
void MenuPopup::Settle(Level& level) {
  if (std::exchange(level.dragging, -1) >= 0 && GetCapture() == level.window) ReleaseCapture();
  const int index = std::exchange(level.unsettled, -1);
  if (index < 0 || index >= static_cast<int>(level.rows.size())) return;
  const auto& row = level.rows[index];
  if (row.slide) row.slide(row.value, true);
}

void MenuPopup::Key(Level& level, int vk) {
  KillTimer(level.window, kHover);
  if ((vk == VK_LEFT || vk == VK_RIGHT) && level.selected >= 0 && level.rows[level.selected].slider) {
    const auto& row = level.rows[level.selected];
    Slide(level, level.selected, row.value + (vk == VK_RIGHT ? row.slider->step : -row.slider->step));
    return;
  }
  switch (vk) {
    case VK_DOWN: Select(level, StepMenuRow(level.states, level.selected, 1), true); break;
    case VK_UP: Select(level, StepMenuRow(level.states, level.selected, -1), true); break;
    case VK_HOME: Select(level, StepMenuRow(level.states, -1, 1), true); break;
    case VK_END: Select(level, StepMenuRow(level.states, -1, -1), true); break;
    case VK_ESCAPE: Back(level); break;
    case VK_LEFT: if (level.index > 0) Back(level); break;
    case VK_RIGHT: OpenChild(level, level.selected, true); break;
    case VK_RETURN: case VK_SPACE: Choose(level, level.selected); break;
  }
}

void MenuPopup::Select(Level& level, int row, bool keyboard) {
  if (level.selected == row && level.keyboard == keyboard) return;
  if (level.selected != row) Settle(level);
  level.selected = row;
  level.keyboard = keyboard;
  if (keyboard && row >= 0) {
    const int top = level.tops[row], bottom = top + Height(level.rows[row]);
    if (top < level.scroll + kPadding) Scroll(level, top - kPadding);
    if (bottom > level.scroll + level.bounds.height - kPadding) Scroll(level, bottom - level.bounds.height + kPadding);
    NotifyWinEvent(EVENT_OBJECT_FOCUS, level.window, OBJID_CLIENT, row + 1);
  }
  Paint(level);
}

void MenuPopup::Scroll(Level& level, int offset) {
  offset = std::clamp(offset, 0, std::max(0, level.content_height - level.bounds.height));
  if (level.scroll == offset) return;
  level.scroll = offset;
  CloseFrom(level.index + 1, false);
  Paint(level);
}

int MenuPopup::Hit(const Level& level, int x, int y) const {
  if (x < kPadding || x >= level.bounds.width - kPadding || y < kPadding || y >= level.bounds.height - kPadding) return -1;
  const auto row = std::upper_bound(level.tops.begin(), level.tops.end(), y + level.scroll);
  if (row == level.tops.begin()) return -1;
  const int index = static_cast<int>(row - level.tops.begin()) - 1;
  return y + level.scroll < level.tops[index] + Height(level.rows[index]) ? index : -1;
}

RECT MenuPopup::RowScreenBounds(const Level& level, int row) const {
  const auto top = level.tops[row] - level.scroll;
  POINT origin{Pixels(kShadow, level.dpi), Pixels(kShadow, level.dpi)};
  ClientToScreen(level.window, &origin);
  return {origin.x + Pixels(kPadding, level.dpi), origin.y + Pixels(top, level.dpi),
          origin.x + Pixels(level.bounds.width - kPadding, level.dpi), origin.y + Pixels(top + Height(level.rows[row]), level.dpi)};
}

MenuPopup::Level* MenuPopup::ProbeLevel(int index) {
  const auto s = state_.lock();
  return s && s->probe && index >= 0 && index < kLevels && levels_[index].open ? &levels_[index] : nullptr;
}

std::vector<MenuPopup::ProbeRow> MenuPopup::ProbeRows(int index) {
  std::vector<ProbeRow> rows;
  const auto* level = ProbeLevel(index);
  if (!level) return rows;
  const auto state = state_.lock();
  const auto cache = favicons_ ? favicons_.get() : state ? state->favicons.get() : nullptr;
  for (size_t i = 0; i < level->rows.size(); ++i) {
    const auto& row = level->rows[i];
    const auto width = drawing_.Widths(row, level->icons, static_cast<float>(level->bounds.width));
    rows.push_back({row.key, CefString(row.label).ToString(),
      CefRect(level->bounds.x + kPadding, level->bounds.y + level->tops[i] - level->scroll, level->bounds.width - 2 * kPadding, Height(row)),
      row.enabled, row.separator, row.checked, row.submenu, width.ellipsized,
      width.shortcut + 38 + (level->icons ? 28 : 0) + (row.submenu ? 34 : 0) + (width.shortcut ? 28 : 0) <= level->bounds.width,
      row.image, drawing_.Image(row.image, cache) != nullptr});
  }
  return rows;
}

void MenuPopup::ProbeHover(int index, int row) {
  if (auto* level = ProbeLevel(index); level && row >= 0 && row < static_cast<int>(level->rows.size())) Hover(*level, row);
}

void MenuPopup::ProbeKey(int index, int vk) {
  if (auto* level = ProbeLevel(index)) Key(*level, vk);
}

bool MenuPopup::ProbeChoose(int index, std::string_view key) {
  auto* level = ProbeLevel(index);
  if (!level || key.empty()) return false;
  const auto found = std::ranges::find_if(level->rows, [key](const MenuRow& row) {
    return row.enabled && !row.separator && (row.key == key || CefString(row.label).ToString() == key);
  });
  if (found == level->rows.end()) return false;
  Choose(*level, static_cast<int>(found - level->rows.begin()));
  return true;
}

bool MenuPopup::ProbeSlide(int index, std::string_view key, int value) {
  auto* level = ProbeLevel(index);
  if (!level) return false;
  const auto found = std::ranges::find_if(level->rows, [key](const MenuRow& row) { return row.slider && row.key == key; });
  if (found == level->rows.end()) return false;
  Slide(*level, static_cast<int>(found - level->rows.begin()), value);
  Settle(*level);
  return true;
}

// Scrolls the open menu whose window is under the pointer.
void MenuPopup::Wheel(HWND hit, int delta) {
  const auto target = std::ranges::find_if(levels_, [hit](const Level& level) { return level.open && level.window == hit; });
  if (target != levels_.end()) Scroll(*target, target->scroll - delta * kRow * 3 / WHEEL_DELTA);
}

LRESULT CALLBACK MenuPopup::WindowProc(HWND window, UINT message, WPARAM w, LPARAM l) {
  if (message == WM_NCCREATE) {
    auto* created = static_cast<Level*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
  }
  auto* level = reinterpret_cast<Level*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (!level) return DefWindowProcW(window, message, w, l);
  auto* popup = level->popup;
  switch (message) {
    case WM_NCHITTEST: {
      // Only the card takes the pointer; its shadow lets clicks through to what is below.
      POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      ScreenToClient(window, &point);
      const int x = Dips(point.x, level->dpi) - kShadow, y = Dips(point.y, level->dpi) - kShadow;
      return level->open && x >= 0 && y >= 0 && x < level->bounds.width && y < level->bounds.height ? HTCLIENT : HTTRANSPARENT;
    }
    case WM_MOUSEACTIVATE: return level->open ? MA_ACTIVATE : MA_NOACTIVATEANDEAT;
    case WM_ERASEBKGND: return 1;
    case WM_CLOSE: popup->Close(false); return 0;
    case WM_NCDESTROY:
      level->window = nullptr;
      level->scene = {};
      SetWindowLongPtrW(window, GWLP_USERDATA, 0);
      break;
    case WM_ACTIVATE:
      if (LOWORD(w) == WA_INACTIVE && popup->open_ && !popup->checking_) {
        popup->checking_ = true;
        CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<MenuPopup> weak) { if (auto menu = weak.lock()) menu->CheckFocus(); },
            popup->weak_from_this()));
      }
      break;
    case WM_SYSKEYDOWN:
      if (w == VK_F4 && (l & (1 << 29))) {
        if (const auto s = popup->state_.lock(); s && s->window) s->window->Close();
        return 0;
      }
      break;
    case WM_KEYDOWN:
      if (level->open) popup->Key(*level, static_cast<int>(w));
      return 0;
    case WM_GETOBJECT:
      if (level->open && static_cast<LONG>(l) == OBJID_CLIENT) return popup->Accessible(*level, w);
      break;
    case WM_MOUSEMOVE: {
      if (!level->open) return 0;
      const POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      if (level->tracking && point.x == level->pointer.x && point.y == level->pointer.y) return 0;
      level->pointer = point;
      if (level->dragging >= 0) { popup->SlideTo(*level, level->dragging, point.x); return 0; }
      if (!level->tracking) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
        level->tracking = TrackMouseEvent(&track) != FALSE;
      }
      popup->Hover(*level, popup->Hit(*level, Dips(point.x, level->dpi) - kShadow, Dips(point.y, level->dpi) - kShadow));
      return 0;
    }
    case WM_MOUSELEAVE:
      level->tracking = false;
      KillTimer(window, kHover);
      if (level->open && level->expanded < 0 && !level->keyboard) popup->Select(*level, -1, false);
      return 0;
    case WM_MOUSEWHEEL:
      if (level->dragging < 0) popup->Wheel(WindowFromPoint({GET_X_LPARAM(l), GET_Y_LPARAM(l)}), GET_WHEEL_DELTA_WPARAM(w));
      return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
      if (level->open) {
        level->pressed = popup->Hit(*level, Dips(GET_X_LPARAM(l), level->dpi) - kShadow, Dips(GET_Y_LPARAM(l), level->dpi) - kShadow);
        if (message == WM_LBUTTONDOWN && level->pressed >= 0 && level->rows[level->pressed].slider) {
          popup->Select(*level, level->pressed, false);
          level->dragging = level->pressed;
          SetCapture(window);
          popup->SlideTo(*level, level->dragging, GET_X_LPARAM(l));
        }
      }
      return 0;
    case WM_CAPTURECHANGED:
      if (level->open && level->dragging >= 0) popup->Settle(*level);
      return 0;
    case WM_LBUTTONUP: case WM_RBUTTONUP:
      if (level->open && level->dragging >= 0) {
        if (message == WM_LBUTTONUP) { level->pressed = -1; popup->Settle(*level); }
      } else if (level->open) {
        const int row = popup->Hit(*level, Dips(GET_X_LPARAM(l), level->dpi) - kShadow, Dips(GET_Y_LPARAM(l), level->dpi) - kShadow);
        if (row == std::exchange(level->pressed, -1)) popup->Choose(*level, row);
      }
      return 0;
    case WM_TIMER:
      if (w == kClosing) { popup->Hide(*level); return 0; }
      if (w == kHover) {
        KillTimer(window, kHover);
        if (level->open) {
          const int row = level->pending;
          if (row >= 0 && level->rows[row].enabled && level->rows[row].submenu) popup->OpenChild(*level, row, false);
          else popup->CloseFrom(level->index + 1, false);
        }
        return 0;
      }
      break;
  }
  return DefWindowProcW(window, message, w, l);
}
}  // namespace red
