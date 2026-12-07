#include "windows/command_bar.h"
#include "experiments/site_search_probe.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "navigation/shortcuts.h"
#include "workspace/controller.h"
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
  if (const auto destination = ResolveCommandInput(url); destination && !destination->search)
    Execute({CommandKind::Visit, "probe", {}, {}, destination->url});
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
