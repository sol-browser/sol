#include "windows/command_bar.h"
#include "experiments/site_search_probe.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "navigation/shortcuts.h"
#include "windows/command_edit_scale.h"
#include "workspace/controller.h"
#include <algorithm>
#include <cmath>

namespace red {
namespace {
LONG TextLength(std::string_view value) { return static_cast<LONG>(CefString(std::string(value)).length()); }
}

void CommandBar::ProbeType(const std::string& text, bool insertion) {
  const auto state = state_.lock();
  if (!state || !state->probe || !open_) return;
  SetEdit(text, TextLength(text), -1);
  input_ = EditText();
  QueryChanged(insertion);
}
// Runs a typed search through this window's own query path without showing the bar, which needs the
// foreground. Reports whether the text went on to Google: a normal probe window records its query
// instead of sending it; a private window has no probe State of its own, so there it would be sent.
void CommandBar::ProbeSuggestionQuery(const std::shared_ptr<State>& prober, const std::string& text) {
  const auto state = state_.lock();
  if (!prober || !prober->probe || !state || !state->window || !state->workspace || open_ ||
      !Ensure(state->window->GetWindowHandle())) return;
  snapshot_ = ReadCommandSnapshot(state->workspace->Snapshot());
  new_tab_ = open_ = true;
  SetEdit(text, TextLength(text), -1);
  input_ = EditText();
  QueryChanged(false);
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<CommandBar> weak, std::weak_ptr<State> weak_prober, std::string text) {
    const auto self = weak.lock();
    const auto prober = weak_prober.lock();
    const auto state = self ? self->state_.lock() : nullptr;
    if (!state || !prober) return;
    auto details = CefDictionaryValue::Create();
    details->SetBool("private", state->private_window);
    details->SetBool("typed", self->open_ && self->input_ == text);
    details->SetBool("search_row", std::ranges::any_of(self->rows_, [](const auto& row) { return row.kind == CommandKind::Search; }));
    details->SetBool("asked", self->suggestions_ != nullptr);
    prober->Record("private_suggestions", details);
    self->open_ = false;
    ++self->query_;
  }, weak_from_this(), std::weak_ptr<State>(prober), text), 500);
}
// The history reply for the current edit, as HistoryService::Suggest would deliver it.
void CommandBar::ProbeHistory(std::vector<CommandVisit> visits) {
  const auto state = state_.lock();
  if (!state || !state->probe || !open_) return;
  history_ = std::move(visits);
  LateRows();
}
bool CommandBar::ProbeKey(int key, bool shift, bool composing) {
  const auto state = state_.lock();
  return state && state->probe && open_ && Key(key, shift ? Modifier::Shift : Modifier::None, composing);
}
std::span<const CommandRow> CommandBar::ProbeRows() const {
  const auto state = state_.lock();
  return state && state->probe && open_ ? std::span<const CommandRow>(rows_) : std::span<const CommandRow>();
}
std::optional<std::string> CommandBar::ProbeSelectedAddress() const {
  const auto state = state_.lock();
  if (!state || !state->probe || !open_ || GetFocus() != edit_) return std::nullopt;
  const auto text = EditText();
  const auto range = EditSelection();
  return range.cpMin == 0 && range.cpMax == TextLength(text) ? std::optional(text) : std::nullopt;
}
void CommandBar::ProbeSubmit() { ProbeKey(VK_RETURN); }
void CommandBar::ProbeCancel() {
  if (const auto state = state_.lock(); state && state->probe) Hide(true);
}
void CommandBar::ProbeLauncher(const std::shared_ptr<State>& prober, const std::string& url) {
  if (!prober->probe || !detached_ || !open_) return;
  if (url.empty()) { Hide(false); return; }
  ProbeTextScale(prober);
  if (const auto destination = ResolveCommandInput(url); destination && !destination->search)
    Execute({CommandKind::Visit, "probe", {}, {}, destination->url});
}
// Typed text in the real bar has the size of its placeholder on this display, and typing clears
// the placeholder (command_edit_scale.h): the RichEdit's width for the text against the
// placeholder font's width for the same text.
void CommandBar::ProbeTextScale(const std::shared_ptr<State>& prober) {
  const bool placeholder_before = placeholder_shown_;
  const std::string text = "\xD1\x84\xD0\xB0\xD1\x8B\xD1\x84\xD0\xB2\xD0\xB0 Search or Enter URL";  // "фаыфва ..."
  // The launcher's own State is not the probe window, so ProbeType would refuse: edit directly.
  SetEdit(text, TextLength(text), -1);
  input_ = EditText();
  QueryChanged(false);
  const auto wide = CefString(text).ToWString();
  const auto measured = static_cast<LPARAM>(wide.size() - 1);
  POINTL first{}, last{};
  SendMessageW(edit_, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&first), 0);
  SendMessageW(edit_, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&last), measured);
  SIZE placeholder{};
  if (const HDC dc = GetDC(edit_)) {
    if (const HFONT font = CreateCommandTextFont(dpi_)) {
      const HGDIOBJ previous = SelectObject(dc, font);
      GetTextExtentPoint32W(dc, wide.c_str(), static_cast<int>(measured), &placeholder);
      SelectObject(dc, previous);
      DeleteObject(font);
    }
    ReleaseDC(edit_, dc);
  }
  int numerator = 0, denominator = 0;
  SendMessageW(edit_, EM_GETZOOM, reinterpret_cast<WPARAM>(&numerator), reinterpret_cast<LPARAM>(&denominator));
  auto details = CefDictionaryValue::Create();
  details->SetDouble("display_dpi", dpi_);
  details->SetInt("edit_dpi", static_cast<int>(GetDpiForWindow(edit_)));
  details->SetInt("zoom_numerator", numerator);
  details->SetInt("zoom_denominator", denominator);
  details->SetInt("edit_width", static_cast<int>(last.x - first.x));
  details->SetInt("placeholder_width", static_cast<int>(placeholder.cx));
  details->SetBool("placeholder_before", placeholder_before);
  details->SetBool("placeholder_cleared", !placeholder_shown_);
  prober->Record("little_launcher_text_scale", details);
}
void CommandBar::ProbeInput(const std::string& input, int attempts, bool actions_checked) {
  const auto state = state_.lock();
  if (!state || !state->probe || (!state->browsing_probe && !state->organization_probe) || state->workspace->WindowClosing()) return;
  if (!presented_) {
    if (attempts > 0) CefPostDelayedTask(TID_UI, base::BindOnce(
        [](std::weak_ptr<CommandBar> weak, std::string input, int remaining, bool checked) {
          if (const auto self = weak.lock()) self->ProbeInput(input, remaining, checked);
        }, weak_from_this(), input, attempts - 1, actions_checked), 40);
    return;
  }
  const bool new_tab = new_tab_;
  if (state->browsing_probe && !site_probe_started_) {
    site_probe_started_ = true;
    StartSiteSearchProbe(state, input, [weak = weak_from_this(), input, new_tab] {
      if (const auto self = weak.lock()) { self->Open(new_tab); self->ProbeInput(input); }
    });
    ProbeType("Site Search Settings");
    ProbeSubmit();
    return;
  }
  if (!actions_checked) {
    const bool sidebar = state->sidebar_visible;
    ProbeType("");
    ProbeKey(VK_TAB);
    const bool filtered = actions_ && !rows_.empty() &&
        std::ranges::all_of(rows_, [](const CommandRow& row) { return row.kind == CommandKind::Action; });
    ProbeType("no matching action");
    const bool empty = rows_.empty();
    ProbeKey(VK_ESCAPE);
    const bool exited = !actions_ && GetFocus() == edit_;
    ProbeType("toggle sidebar");
    const bool exact = !rows_.empty() && rows_[0].target == "sidebar";
    if (exact) ProbeSubmit();
    const bool passed = filtered && empty && exited && exact && !open_ && state->sidebar_visible != sidebar;
    auto details = CefDictionaryValue::Create();
    details->SetBool("pass", passed);
    state->Record("command_actions_probe", details);
    if (!passed) return;
    ExecuteShortcut(state, Shortcut::Sidebar);
    Open(new_tab);
    ProbeInput(input, 100, true);
    return;
  }
  const auto root = state->window->GetClientAreaBoundsInScreen();
  auto geometry = CefDictionaryValue::Create();
  geometry->SetBool("centeredX", std::abs((bounds_.x - root.x) * 2 + bounds_.width - root.width) <= 1);
  geometry->SetBool("centeredY", std::abs((bounds_.y - root.y) * 2 + bounds_.height - root.height) <= 1);
  geometry->SetBool("anchoredY", std::abs((bounds_.y - root.y) * 2 + AnchorHeight(root.height) - root.height) <= 1);
  geometry->SetInt("width", bounds_.width); geometry->SetInt("height", bounds_.height);
  state->Record("command_layout_probe", geometry);
  auto details = CefDictionaryValue::Create();
  details->SetBool("focused", GetFocus() == edit_);
  details->SetBool("selected", ProbeSelectedAddress().has_value());
  details->SetString("initial", EditText());
  int predictions = 0, checks = 0, rejected = 0;
  const auto leads = [&](CommandKind kind) { return !rows_.empty() && rows_[0].kind == kind; };
  ProbeType("youtu");
  predictions += leads(CommandKind::Visit) && rows_[0].target == "https://youtube.com/" && rows_.size() >= 2 && rows_[1].kind == CommandKind::Search;
  ProbeType("yt");
  predictions += leads(CommandKind::Visit) && rows_[0].title == "YouTube" && rows_.size() >= 2 && rows_[1].kind == CommandKind::Search;
  ProbeType("youtube tutorial");
  predictions += leads(CommandKind::Search);
  ProbeType("yotube");
  const auto predicts = [&](const CommandRow& row) { return row.target == "https://youtube.com/"; };
  predictions += leads(CommandKind::Search) && std::ranges::any_of(rows_, predicts);
  ProbeKey(VK_DOWN);
  auto selection = EditSelection();
  checks += EditText() == "https://youtube.com/" && selection.cpMin == selection.cpMax && selection.cpMax == TextLength(EditText());
  ProbeKey(VK_UP);
  checks += EditText() == "yotube" && std::ranges::any_of(rows_, predicts);
  ProbeKey(VK_DOWN);
  SendMessageW(edit_, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"watch?v=fixture"));
  checks += EditText() == "https://youtube.com/watch?v=fixture" && leads(CommandKind::Visit);
  ProbeType("first.last+tag@example.org");
  checks += leads(CommandKind::Search) && rows_[0].title.find(EditText()) != std::string::npos;
  ProbeType("10.10.10.10:304");
  checks += leads(CommandKind::Visit);
  for (const auto unsafe : {"sol://ui/index.html", "javascript:alert(1)", "https://user:pass@example.com/"}) {
    ProbeType(unsafe);
    rejected += rows_.empty();
  }
  details->SetInt("nativeRejected", rejected);
  details->SetInt("predictionChecks", predictions);
  details->SetInt("inputChecks", checks);
  state->Record("command_input_probe", details);

  if (state->browsing_probe) {
    int scoped = 0;
    ProbeType("yt");
    scoped += !Key(VK_TAB, Modifier::Control, false) && !site_;
    scoped += !ProbeKey(VK_TAB, false, true) && !site_;
    ProbeKey(VK_TAB);
    scoped += site_ && site_->keyword == "yt" && EditText().empty();
    state->Record("site_search_scoped_begin");
    ProbeType("кот & hi");
    scoped += EditText() == "кот & hi" && rows_.size() == 1 && rows_[0].title.find("YouTube") != std::string::npos;
    scoped += !ProbeKey(VK_RETURN, false, true) && site_.has_value();
    state->Record("site_search_scoped_end");
    ProbeKey(VK_ESCAPE);
    scoped += !site_ && EditText() == "yt кот & hi";
    ProbeType("yt"); ProbeKey(VK_TAB); ProbeKey(VK_BACK);
    scoped += !site_ && EditText() == "yt";
    ProbeType("wiki"); ProbeKey(VK_TAB);
    const bool wiki = site_ && site_->keyword == "wiki";
    ProbeType("query"); ProbeKey(VK_TAB, true);
    scoped += wiki && !site_ && EditText() == "wiki query";
    ProbeType("yt"); ProbeKey(VK_SPACE);
    scoped += site_ && site_->keyword == "yt";
    ProbeKey(VK_ESCAPE);
    ProbeType("owned.test"); ProbeKey(VK_TAB);
    scoped += site_ && site_->name == "Owned search";
    details = CefDictionaryValue::Create();
    details->SetBool("passed", scoped == 10);
    details->SetInt("checks", scoped);
    state->Record("site_search_input_probe", details);
    // A visited site whose host starts with the typed word arrives after the edit: it becomes
    // the selected first row and completes inline, unless the person already picked a row.
    int late = 0;
    const std::string site = "staging-abyss.dev/tournaments";
    const std::vector<CommandVisit> visits{{"https://" + site, "Abyss Cup - Tournaments"}};
    // The site-search checks above end inside "Owned search"; leave it first.
    if (site_) ProbeKey(VK_ESCAPE);
    ProbeType("staging", true);
    late += leads(CommandKind::Search) && CommandSelectionIndex(rows_, selected_) == 0;
    ProbeHistory(visits);
    const auto range = EditSelection();
    late += leads(CommandKind::History) && CommandSelectionIndex(rows_, selected_) == 0 && EditText() == site &&
        range.cpMin == 7 && range.cpMax == TextLength(site);
    ProbeType("staging", true);
    ProbeKey(VK_DOWN);
    const auto chosen = selected_;
    ProbeHistory(visits);
    late += selected_ == chosen && leads(CommandKind::History) && CommandSelectionIndex(rows_, selected_) != 0;
    details = CefDictionaryValue::Create();
    details->SetBool("passed", late == 3);
    details->SetInt("checks", late);
    state->Record("command_late_history_probe", details);
    // Back into the owned site: the submit below searches it, which opens the fixture's /typed.
    ProbeType("owned.test"); ProbeKey(VK_TAB);
    ProbeType("typed");
  } else ProbeType(input);
  ProbeSubmit();
}

}  // namespace red
