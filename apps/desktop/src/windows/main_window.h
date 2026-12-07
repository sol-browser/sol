#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "include/views/cef_browser_view.h"
#include "include/views/cef_window_delegate.h"

namespace red {
struct State;

namespace main_detail {
void RestoreContentStack(const std::shared_ptr<State>& state);
void ChooseBackdrop(const std::shared_ptr<State>& state);
CefRefPtr<CefWindowDelegate> CreateMainWindowDelegate(std::shared_ptr<State> state, CefRefPtr<CefBrowserView> shell,
                                                     CefRefPtr<CefBrowserView> content);
bool TransferPage(const std::shared_ptr<State>& from, const std::shared_ptr<State>& to, const std::string& source_id,
                  const std::string& node_id, bool remove_entry);
bool CreateWorkspaceWindow(const std::shared_ptr<State>& source, const std::filesystem::path& directory,
                           const std::string& tab, bool private_window = false, const std::string& link = "",
                           bool little_window = false, bool launcher = false);

class StyleDelegate final : public CefBrowserViewDelegate {
 public:
  // |background|: re-applied on theme changes (CEF resets view backgrounds to
  // the native theme's then); 0 keeps CEF's default.
  explicit StyleDelegate(cef_runtime_style_t style, cef_color_t background = 0) : style_(style), background_(background) {}
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return style_; }
  void OnThemeChanged(CefRefPtr<CefView> view) override { if (background_) view->SetBackgroundColor(background_); }
  CefSize GetPreferredSize(CefRefPtr<CefView>) override {
    return style_ == CEF_RUNTIME_STYLE_ALLOY ? CefSize(1200, 96) : CefSize(1200, 700);
  }
 private:
  cef_runtime_style_t style_;
  cef_color_t background_;
  IMPLEMENT_REFCOUNTING(StyleDelegate);
};
}  // namespace main_detail
}  // namespace red
