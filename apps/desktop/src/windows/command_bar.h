#pragma once
#include "app/state.h"
#include "interface_strings.h"
#include <richedit.h>
#include "navigation/command_model.h"
#include "windows/menu_drawing.h"

namespace red {
class SearchSuggestions;
class CommandAccessible;

class CommandBar : public std::enable_shared_from_this<CommandBar> {
 public:
  explicit CommandBar(std::weak_ptr<State> state) : state_(std::move(state)) {}
  ~CommandBar();
  void Open(bool new_tab, std::optional<CefRect> anchor = std::nullopt);
  void OpenDetached();
  void Hide(bool restore_focus);
  void Shutdown();
  void Reposition();
  void Refresh();
  void Activate();
  HWND window() const { return window_; }
  CefRect bounds() const { return bounds_; }
  bool detached() const { return detached_; }
  bool is_open() const { return open_; }
  bool is_presented() const { return presented_; }

  void ProbeInput(const std::string& input, int attempts = 100, bool actions_checked = false);
  void ProbeCancel();
  void ProbeLauncher(const std::shared_ptr<State>& prober, const std::string& url);
  void ProbeTextScale(const std::shared_ptr<State>& prober);
  void ProbeType(const std::string& text, bool insertion = false);
  void ProbeSuggestionQuery(const std::shared_ptr<State>& prober, const std::string& text);
  void ProbeHistory(std::vector<CommandVisit> visits);
  bool ProbeKey(int key, bool shift = false, bool composing = false);
  std::span<const CommandRow> ProbeRows() const;
  void ProbeSubmit();
  std::optional<std::string> ProbeSelectedAddress() const;

 private:
  friend class CommandAccessible;
  enum class Modifier { None, Shift, Control, Alt, Other };
  struct Draft {
    std::string text;
    LONG start = 0, end = 0;
    std::optional<SiteSearch> site;
  };
  bool Ensure(HWND owner);
  static int AnchorHeight(int parent_height);
  void Destroy();
  void Deactivated();
  void MenuClosed();
  void RestoreAfterMove();
  void BeginOwnerGesture();
  void FinishOwnerGesture();
  void TrackOwnerGesture();
  void FollowOwnerGesture(int request);
  void CloseVisual(bool animate);
  bool Paint();
  int MaxScroll() const;
  RECT RowBounds(int index) const;
  RECT EditBounds() const;
  void SetEdit(std::string_view value, LONG start, LONG end, bool reset_undo = false);
  std::string EditText() const;
  CHARRANGE EditSelection() const;
  void SaveDraft();
  void Edited();
  void QueryChanged(bool allow_inline);
  void UpdateRows(bool reset_selection, bool allow_inline = false);
  void LateRows();
  void Select(int index, bool preview);
  void Submit();
  void Execute(const CommandRow& row);
  void Error(std::string_view text);
  bool Key(int key, Modifier modifier, bool composing);
  bool ChangeMode(bool entering);
  const SiteSearch* SiteMatch() const;
  std::string_view Locale() const;
  std::string Message(InterfaceMessage id) const;
  void PaintPlaceholder();
  void ClearPlaceholder();
  void ContextMenu(POINT screen);
  void SetEditCloaked(bool cloaked);
  LRESULT Accessible(WPARAM w, LPARAM l);
  static LRESULT CALLBACK WindowMessage(HWND, UINT, WPARAM, LPARAM);
  static LRESULT CALLBACK EditMessage(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
  static LRESULT CALLBACK OwnerMessage(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);

  std::weak_ptr<State> state_;
  HWND window_ = nullptr, edit_ = nullptr, owner_handle_ = nullptr;
  HMODULE rich_edit_ = nullptr;
  MenuDrawing drawing_;
  MenuDrawing::Scene scene_;
  CefRect bounds_, detached_area_;
  std::optional<CefRect> anchor_;
  float dpi_ = 96.f;
  int margin_ = 0, height_ = 66, request_ = 0, query_ = 0;
  int scroll_ = 0, pressed_ = -1;
  bool new_tab_ = true, open_ = false, presented_ = false, shutdown_ = false, submitting_ = false;
  bool detached_ = false, launcher_keep_ = false, menu_open_ = false, cloaked_ = false;
  bool edit_writing_ = false, editing_insertion_ = false, composing_ = false, preview_ = false, actions_ = false;
  bool suppress_space_ = false;
  bool placeholder_shown_ = false;  // Drawn over the edit since its last full repaint.
  // The person picked a row since the last edit; the last edit typed at the end (may complete inline).
  bool chosen_ = false, inline_allowed_ = false;
  bool owner_moving_ = false, gesture_pending_ = false, gesture_dragged_ = false;
  RECT gesture_bounds_{};
  POINT gesture_cursor_{}, last_pointer_{};
  std::string source_id_, source_url_, input_, inline_, error_;
  std::optional<SiteSearch> site_;
  std::optional<std::string> selected_;
  Draft draft_;
  CommandSnapshot snapshot_;
  std::vector<CommandRow> rows_;
  std::vector<CommandVisit> history_;
  std::vector<std::string> completions_;
  std::shared_ptr<SearchSuggestions> suggestions_;
  bool site_probe_started_ = false;
};
}  // namespace red
