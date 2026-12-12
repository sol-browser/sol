#pragma once
#include "app/state.h"
#include "windows/menu_drawing.h"
#include "include/views/cef_window.h"
#include <array>
#include <functional>
#include <map>

namespace red {
class MenuAccessible;

class MenuPopup : public std::enable_shared_from_this<MenuPopup> {
 public:
  static constexpr int kLevels = 3;
  enum class Selection { RestoreFocus, OpenPopup };
  struct Action { std::function<void()> run; Selection selection; };

  class Builder {
   public:
    explicit Builder(std::shared_ptr<FaviconCache> favicons = nullptr);
    void Add(const std::string& label, const std::string& icon, std::function<void()> action, const std::string& shortcut = "",
             bool enabled = true, bool checked = false, const std::string& image = "", const std::string& key = "",
             Selection selection = Selection::RestoreFocus);
    void Separator();
    Builder& Submenu(const std::string& label, const std::string& icon, bool enabled = true, const std::string& key = "");
    std::map<std::string, Action>& actions() { return *actions_; }

   private:
    friend class MenuPopup;
    Builder(std::shared_ptr<std::map<std::string, Action>> actions, std::shared_ptr<int> next);
    struct Entry { MenuRow row; std::unique_ptr<Builder> submenu; };
    std::vector<MenuRow> Rows() const;
    std::shared_ptr<std::map<std::string, Action>> actions_;
    std::shared_ptr<int> next_;
    std::shared_ptr<FaviconCache> favicons_;
    std::vector<Entry> entries_;
  };

  explicit MenuPopup(std::weak_ptr<State> state) : state_(std::move(state)) {}
  ~MenuPopup();
  void Open(Builder& builder, const CefPoint& at, const std::string& anchor_key, std::function<void()> dismissed = nullptr,
            CefRefPtr<CefWindow> return_to = nullptr, HWND native_return_to = nullptr);
  void Close(bool animate = true, bool restore_focus = true);
  void Shutdown();
  bool is_open() const { return open_; }
  bool handing_off_focus() const { return handing_off_focus_; }
  void RefreshTheme();

  struct ProbeRow {
    std::string key, label;
    CefRect bounds;
    bool enabled, separator, checked, submenu, ellipsized, shortcut_fits;
    std::string image;
    bool image_loaded;
  };
  std::vector<ProbeRow> ProbeRows(int level);
  void ProbeHover(int level, int row);
  void ProbeKey(int level, int vk);
  bool ProbeChoose(int level, std::string_view key);

 private:
  friend class MenuAccessible;
  struct Level {
    MenuPopup* popup = nullptr;
    int index = 0;
    HWND window = nullptr;
    MenuDrawing::Scene scene;
    std::span<const MenuRow> rows;
    std::vector<MenuRowState> states;
    std::vector<int> tops;
    CefRect bounds;
    float dpi = 96.f;
    unsigned long long opening = 0;
    int content_height = 0, scroll = 0, selected = -1, expanded = -1, pressed = -1, pending = -1;
    POINT pointer{};
    bool open = false, icons = false, keyboard = false, tracking = false;
  };

  static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM w, LPARAM l);
  LRESULT Accessible(Level& level, WPARAM w);
  bool Ensure(Level& level);
  bool Show(Level& level, std::span<const MenuRow> rows, CefPoint at, bool focus);
  void Hide(Level& level);
  bool Paint(Level& level);
  void CloseFrom(int index, bool animate);
  void CheckFocus();
  void Hover(Level& level, int row);
  void Choose(Level& level, int row);
  void OpenChild(Level& level, int row, bool focus);
  void Key(Level& level, int vk);
  void Back(Level& level);
  void Select(Level& level, int row, bool keyboard);
  void Scroll(Level& level, int offset);
  int Hit(const Level& level, int x, int y) const;
  RECT RowScreenBounds(const Level& level, int row) const;
  Level* ProbeLevel(int index);

  std::weak_ptr<State> state_;
  MenuDrawing drawing_;
  std::array<Level, kLevels> levels_;
  std::vector<MenuRow> rows_;
  std::map<std::string, Action> actions_;
  std::shared_ptr<FaviconCache> favicons_;
  std::function<void()> dismissed_;
  CefRefPtr<CefWindow> return_to_;
  HWND native_return_to_ = nullptr;
  std::string anchor_key_, closed_key_;
  ULONGLONG closed_ms_ = 0;
  bool open_ = false, shutdown_ = false, checking_ = false, handing_off_focus_ = false;
};
}  // namespace red
