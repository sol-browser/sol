#include "windows/embedded_content.h"
#include "windows/command_bar.h"
#include "windows/menu_popup.h"
#include "windows/panel_popup.h"
#include "windows/sidebar_actions.h"
#include "windows/sidebar_peek.h"
#include "workspace/controller.h"

namespace red {
void EmbeddedContent::ClearToolbarHint() {
  toolbar_hint_.Clear();
  corners_.HideToolbarHint();
}

int EmbeddedContent::ToolbarHintQuery(CefRefPtr<CefBrowser> shell, CefRefPtr<CefDictionaryValue> data) {
  const auto state = state_.lock();
  if (!state || !state->window || data->GetType("action") != VTYPE_STRING) return -1;
  const auto action = data->GetString("action");
  if (action == "arm") {
    if (data->GetSize() != 2) return -1;
    ClearToolbarHint();
    return toolbar_hint_.Arm();
  }
  if (data->GetType("token") != VTYPE_INT || data->GetInt("token") <= 0) return -1;
  const int token = data->GetInt("token");
  if (action == "hide") {
    if (data->GetSize() != 3) return -1;
    if (toolbar_hint_.Current(token)) ClearToolbarHint();
    return 0;
  }
  if (action != "show" || data->GetSize() != 9 || data->GetType("kind") != VTYPE_STRING ||
      data->GetType("text") != VTYPE_STRING) return -1;
  if (!toolbar_hint_.Current(token)) return 0;
  const auto kind = data->GetString("kind");
  const auto text = data->GetString("text").ToWString();
  if ((kind != "button" && kind != "information") || text.empty() || text.size() > 512 ||
      text.find(L'\0') != std::wstring::npos) return -1;
  for (const auto* name : {"x", "y", "width", "height"}) if (data->GetType(name) != VTYPE_INT) return -1;
  const HintBox box{data->GetInt("x"), data->GetInt("y"), data->GetInt("width"), data->GetInt("height")};
  const auto client = state->window->GetClientAreaBoundsInScreen();
  if (!ValidHintAnchor(box, client.width, client.height)) return -1;

  // Recheck the actual HWND, including during the interval before pointerGuard notices a missed leave.
  const HWND root = state->window->GetWindowHandle();
  const float scale = state->window->GetDisplay()->GetDeviceScaleFactor();
  const auto px = [scale](int dip) { return std::lround(dip * scale); };
  const RECT anchor{px(box.x), px(box.y), px(box.x + box.width), px(box.y + box.height)};
  POINT point{};
  if (!PointerOverDocument(*state, shell, point) || !ScreenToClient(root, &point) ||
      !PtInRect(&anchor, point) || GetForegroundWindow() != root || IsIconic(root) || !IsWindowEnabled(root) ||
      state->workspace->WindowClosing() || HasLinkPeek() || IsFullscreen() || TabSwitcherVisible() ||
      corners_.modal_shade_visible() || (state->sidebar_peek && state->sidebar_peek->is_open()) ||
      (state->panel_popup && state->panel_popup->is_open()) || (state->menu_popup && state->menu_popup->is_open()) ||
      (state->command_bar && state->command_bar->is_open())) {
    ClearToolbarHint();
    return 0;
  }
  RECT bounds{};
  corners_.HideToolbarHint();
  if (!corners_.ShowToolbarHint(root, anchor, scale, text, kind == "information",
                                 state->theme, state->theme_dark, bounds)) {
    ClearToolbarHint();
    return 0;
  }
  if (state->probe) {
    auto details = CefDictionaryValue::Create();
    details->SetInt("left", bounds.left); details->SetInt("top", bounds.top);
    details->SetInt("right", bounds.right); details->SetInt("bottom", bounds.bottom);
    details->SetDouble("scale", scale); details->SetBool("information", kind == "information");
    details->SetBool("splitCorners", split_enabled_ && corners_.visible());
    if (split_enabled_) details->SetInt("divider", SplitCell(0).x + SplitCell(0).width);
    state->Record("toolbar_hint_shown", details);
  }
  return 0;
}
}  // namespace red
