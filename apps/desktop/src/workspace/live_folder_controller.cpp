#include "workspace/controller.h"

#include "app/session.h"
#include "app/browsing_profiles.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include <algorithm>
#include <chrono>

// Live Folders (docs/live-folders.md): a Pinned folder whose rows are the user's GitHub pull
// requests. The folder is live by its reserved glyph (workspace/live_folders.h). Rows are not
// tree nodes: opening one makes an ordinary pinned tab in the folder, and a row and its tab
// are the same pull request when the tab's URL is the row's URL.
namespace red {
namespace {
const TreeNode* FindNode(const TreeSnapshot& tree, const std::string& id) {
  const auto found = std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const TreeNode& n) { return n.id == id; });
  return found == tree.nodes.end() ? nullptr : &*found;
}
// The Space of a Pinned entry: its top-level ancestor's.
std::string RootSpace(const TreeSnapshot& tree, const TreeNode& node) {
  const TreeNode* current = &node;
  for (int depth = 0; current && !current->parent.empty() && depth < 64; ++depth) current = FindNode(tree, current->parent);
  return current ? current->space : std::string();
}
bool IsLiveGitHub(const TreeNode& node) { return node.folder && !node.archived && node.icon == kLiveGitHubIcon; }
double EpochMs(std::chrono::system_clock::time_point at) {
  return static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count());
}
}  // namespace

std::vector<const TreeNode*> WorkspaceController::ShownLiveFolders() const {
  std::vector<const TreeNode*> result;
  const auto state = state_.lock();
  if (!state || state->private_window || state->standalone_window || !ready_ || stopped_) return result;
  for (const auto& node : tree_.nodes)
    if (IsLiveGitHub(node) && node.pinned && !node.favorite && RootSpace(tree_, node) == tree_.active_space) result.push_back(&node);
  return result;
}

void WorkspaceController::AskLiveRows(const std::string& profile_id, bool force) {
  const auto state = state_.lock();
  const auto profile = state && session_ && session_->profiles ? session_->profiles->Get(state, profile_id) : nullptr;
  if (!profile || !profile->context) return;
  auto& reader = github_pulls_[profile_id];
  if (!reader) reader = std::make_shared<GitHubPulls>(state, profile);
  auto& rows = live_rows_[profile_id];
  if (!rows.loading) { rows.loading = true; Publish(); }
  reader->Get(force, [weak = weak_from_this(), profile_id](const GitHubPulls::Answer& answer) {
    const auto self = weak.lock();
    if (!self || self->stopped_) return;
    auto& view = self->live_rows_[profile_id];
    view.loading = false;
    std::set<std::string> current;
    for (const auto* list : {&answer.review, &answer.mine})
      for (const auto& pull : *list) current.insert(LivePullUrl(pull));
    if (answer.status != GitHubPulls::Status::Failed) {
      // The first answer, or the first after being signed out, marks nothing new.
      const bool first = !view.answer || view.answer->status != GitHubPulls::Status::Ready;
      view.fresh = NextLiveNewKeys(view.shown, current, view.fresh, first);
      view.shown = std::move(current);
    }
    view.answer = answer;
    self->Publish();
  });
}

void WorkspaceController::RefreshLiveFolders(bool force) {
  std::set<std::string> profiles;
  for (const auto* folder : ShownLiveFolders()) profiles.insert(BrowsingProfileId(tree_, folder->id));
  for (const auto& profile : profiles) AskLiveRows(profile, force);
}

void WorkspaceController::UpdateLiveFolders() {
  const auto shown = ShownLiveFolders();
  std::set<std::string> known, expanded, ask;
  for (const auto* folder : shown) {
    const auto profile = BrowsingProfileId(tree_, folder->id);
    known.insert(folder->id);
    if (folder->expanded) expanded.insert(folder->id);
    // Asked when it is newly shown (made, its Space shown, a profile change) or expanded.
    if (!live_known_.contains(folder->id) || (folder->expanded && !live_expanded_.contains(folder->id)) ||
        tree_.active_space != live_space_ || !live_rows_.contains(profile)) ask.insert(profile);
  }
  live_known_ = std::move(known); live_expanded_ = std::move(expanded); live_space_ = tree_.active_space;
  if (ask.empty()) return;
  // Never from inside Publish: the answer (or a reused one) publishes again.
  CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, std::set<std::string> profiles) {
    if (const auto self = weak.lock(); self && !self->stopped_)
      for (const auto& profile : profiles) self->AskLiveRows(profile, false);
  }, weak_from_this(), std::move(ask)));
}

bool WorkspaceController::IsLiveRowTab(const TreeNode& tab) const {
  if (tab.folder || tab.archived || !tab.pinned || tab.parent.empty()) return false;
  return HasLivePull(tab.parent, tab.url, false);
}

bool WorkspaceController::HasLivePull(const std::string& id, const std::string& key, bool require_expanded) const {
  const auto shown = ShownLiveFolders();
  const auto folder = std::find_if(shown.begin(), shown.end(), [&](const TreeNode* f) { return f->id == id; });
  if (folder == shown.end() || (require_expanded && !(*folder)->expanded)) return false;
  const auto rows = live_rows_.find(BrowsingProfileId(tree_, id));
  if (rows == live_rows_.end() || !rows->second.answer) return false;
  for (const auto* list : {&rows->second.answer->review, &rows->second.answer->mine})
    for (const auto& pull : *list) if (LivePullUrl(pull) == key) return true;
  return false;
}

CefRefPtr<CefDictionaryValue> WorkspaceController::DescribeLiveFolder(const TreeNode& folder) const {
  auto live = CefDictionaryValue::Create();
  live->SetString("source", "github");
  const auto found = live_rows_.find(BrowsingProfileId(tree_, folder.id));
  const LiveRows* view = found == live_rows_.end() ? nullptr : &found->second;
  const auto* answer = view && view->answer ? &*view->answer : nullptr;
  live->SetString("status", !answer ? "loading" : answer->status == GitHubPulls::Status::Ready ? "ready" :
                  answer->status == GitHubPulls::Status::SignedOut ? "signedOut" : "failed");
  live->SetBool("loading", view && view->loading);
  if (answer) live->SetDouble("updatedAt", EpochMs(answer->at));
  // A child tab showing a row's pull request takes the row's place.
  std::map<std::string,std::string> tabs;
  for (const auto& node : tree_.nodes)
    if (node.parent == folder.id && !node.folder && !node.archived) tabs.emplace(node.url, node.id);
  auto rows = CefListValue::Create();
  std::set<std::string> listed;
  int reviews = 0;
  if (answer) {
    for (const auto& [group, list] : {std::pair{"review", &answer->review}, std::pair{"mine", &answer->mine}}) {
      for (const auto& pull : *list) {
        const auto url = LivePullUrl(pull);
        if (!listed.insert(url).second) continue;
        auto row = CefDictionaryValue::Create();
        row->SetString("key", url); row->SetString("url", url); row->SetString("group", group);
        row->SetString("title", pull.title); row->SetString("repo", pull.owner + "/" + pull.repo);
        row->SetInt("number", pull.number);
        if (pull.draft) row->SetBool("draft", true);
        if (!pull.author.empty()) row->SetString("author", pull.author);
        if (!pull.status.empty()) row->SetString("status", pull.status);
        if (!pull.checks.empty()) row->SetString("checks", pull.checks);
        if (pull.comments >= 0) row->SetInt("comments", pull.comments);
        if (view->fresh.contains(url)) row->SetBool("isNew", true);
        if (const auto tab = tabs.find(url); tab != tabs.end()) row->SetString("tabId", tab->second);
        if (std::string_view(group) == "review") ++reviews;
        rows->SetDictionary(rows->GetSize(), row);
      }
    }
  }
  live->SetList("rows", rows);
  live->SetInt("reviewCount", reviews);
  return live;
}

bool WorkspaceController::HandleLiveFolder(CefRefPtr<CefDictionaryValue> request, Reply done) {
  const auto method = request->GetString("method").ToString();
  if (!method.starts_with("live.")) return false;
  const auto state = state_.lock();
  if (!state || state->private_window || state->standalone_window || state->little_window) {
    done(409, "Live Folders are in the main browser", nullptr); return true;
  }
  const auto text = [&](const char* key, size_t max, std::string& out) {
    if (request->GetType(key) != VTYPE_STRING) return false;
    out = request->GetString(key).ToString();
    return !out.empty() && out.size() <= max;
  };
  const auto reject = [&] { done(400, "Invalid Live Folder command", nullptr); };
  if (method == "live.create") {
    std::string title;
    if (request->GetSize() != 2 || !text("title", 240, title)) { reject(); return true; }
    for (const auto& node : tree_.nodes)
      if (IsLiveGitHub(node) && RootSpace(tree_, node) == tree_.active_space) { done(409, "This Space already has a Live Folder", nullptr); return true; }
    TreeCommand command{TreeAction::CreateFolder};
    command.title = title; command.icon = std::string(kLiveGitHubIcon);
    Dispatch(std::move(command), std::move(done), true);
    return true;
  }
  std::string id;
  if (!text("id", 36, id)) { reject(); return true; }
  const auto* folder = FindNode(tree_, id);
  const auto shown = ShownLiveFolders();
  if (!folder || std::find(shown.begin(), shown.end(), folder) == shown.end()) { done(404, "Live Folder is not in this sidebar", nullptr); return true; }
  const auto profile = BrowsingProfileId(tree_, id);
  if (method == "live.refresh") {
    if (request->GetSize() != 2) { reject(); return true; }
    AskLiveRows(profile, true);
    done(0, "", Snapshot());
  } else if (method == "live.convert") {
    // A plain folder again: its pull request tabs stay, its rows go.
    if (request->GetSize() != 2) { reject(); return true; }
    TreeCommand command{TreeAction::SetFolderIcon};
    command.id = id; command.icon.clear();
    Dispatch(std::move(command), std::move(done), true);
  } else if (method == "live.open") {
    // Addressed by the row's key only; the URL comes from GitHub's answer, never the renderer.
    std::string key;
    if (request->GetSize() != 3 || !text("key", 512, key)) { reject(); return true; }
    const auto rows = live_rows_.find(profile);
    const auto* answer = rows == live_rows_.end() || !rows->second.answer ? nullptr : &*rows->second.answer;
    const LivePull* pull = nullptr;
    if (answer)
      for (const auto* list : {&answer->review, &answer->mine})
        for (const auto& candidate : *list) if (!pull && LivePullUrl(candidate) == key) pull = &candidate;
    if (!pull) { done(404, "This pull request is no longer listed", nullptr); return true; }
    rows->second.fresh.erase(key);
    for (const auto& node : tree_.nodes)
      if (node.parent == id && !node.folder && !node.archived && node.url == key) {
        TreeCommand command{TreeAction::Activate}; command.id = node.id;
        Dispatch(std::move(command), std::move(done), true);
        return true;
      }
    TreeCommand command{TreeAction::CreateTab};
    command.parent = id; command.title = pull->title; command.url = key; command.value = true;
    Dispatch(std::move(command), std::move(done), true);
  } else {
    reject();
  }
  return true;
}
}  // namespace red
