#include "app/auto_archive.h"
#include "app/session.h"
#include "workspace/controller.h"
#include "windows/embedded_content.h"
#include "integrations/providers.h"
#include "include/cef_command_line.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <utility>
#include <fstream>
#include <charconv>
namespace red {
namespace {
int64_t NativeNow() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
bool Today(const TreeNode& n) { return !n.folder && !n.archived && !n.pinned && !n.favorite && n.parent.empty(); }
constexpr int kPressureCooldownMs = 10000;
constexpr int64_t kPressureMinIdleMs = 5 * 60000;
}
void AutoArchive::CloseNotification::operator()(void* handle) const { CloseHandle(handle); }
AutoArchive::~AutoArchive() { DisarmPressureWait(true); }
void AutoArchive::ArmPressureWait() {
  if (stopped_ || !low_memory_notification_ || pressure_wait_) return;
  if (!pressure_wait_owner_) pressure_wait_owner_ = std::make_unique<std::weak_ptr<AutoArchive>>(weak_from_this());
  HANDLE wait = nullptr;
  if (RegisterWaitForSingleObject(&wait, low_memory_notification_.get(), &AutoArchive::OnLowMemory,
                                  pressure_wait_owner_.get(), INFINITE, WT_EXECUTEONLYONCE))
    pressure_wait_ = wait;
}
void AutoArchive::DisarmPressureWait(bool wait_for_callback) {
  if (!pressure_wait_) return;
  // INVALID_HANDLE_VALUE waits for a running callback, which only posts a task.
  UnregisterWaitEx(pressure_wait_, wait_for_callback ? INVALID_HANDLE_VALUE : nullptr);
  pressure_wait_ = nullptr;
}
void __stdcall AutoArchive::OnLowMemory(void* context, unsigned char) {
  // Thread-pool thread: hand over to the UI thread.
  const auto weak = *static_cast<std::weak_ptr<AutoArchive>*>(context);
  CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<AutoArchive> weak) {
    if (const auto self = weak.lock()) self->LowMemorySignaled();
  }, weak));
}
void AutoArchive::LowMemorySignaled() {
  // The one-shot wait has fired. It is armed again once memory recovers.
  DisarmPressureWait(false);
  if (stopped_) return;
  pressure_active_ = true;
  // Bring a waiting poll forward. While a scan or unload is running, it
  // schedules the next poll itself when it finishes.
  if (poll_pending_) SchedulePoll();
}
std::shared_ptr<AutoArchive> AutoArchive::Start(const std::shared_ptr<AppSession>& session) {
  auto self=std::shared_ptr<AutoArchive>(new AutoArchive(session));
  if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("auto-archive-test-clock")=="manual-fixture")
    for (const auto& state:session->Windows()) if (state->profile.filename()==L"profile" &&
        state->profile.parent_path().filename().wstring().starts_with(L"manual-input-") && state->profile.parent_path().parent_path().filename()==L"artifacts") {
      self->test_clock_file_=state->profile/"BrowserData"/"auto-archive-test-clock-ms"; break;
    }
  const auto command = CefCommandLine::GetGlobalCommandLine();
  if (command->HasSwitch("probe-report")) {
    if (command->HasSwitch("probe-unload")) {
      self->pressure_probe_ = command->GetSwitchValue("probe-unload") == "pressure";
      if (!self->pressure_probe_) self->unload_test_ms_ = 3000;
    }
  } else {
    self->low_memory_notification_.reset(CreateMemoryResourceNotification(LowMemoryResourceNotification));
    self->ArmPressureWait();
  }
  self->Schedule(self->unload_test_ms_ ? 2000 : 30000); return self;
}
void AutoArchive::Stop() {
  stopped_ = true;
  DisarmPressureWait(true);
  low_memory_notification_.reset();
}
void AutoArchive::SetMemoryPressureForProbe(bool low) {
  if (pressure_probe_) probe_memory_low_ = low;
}
bool AutoArchive::MemoryIsLow() const {
  if (pressure_probe_) return probe_memory_low_;
  BOOL low = FALSE;
  return low_memory_notification_ && QueryMemoryResourceNotification(low_memory_notification_.get(), &low) && low;
}
int64_t AutoArchive::Now() const {
  int64_t offset=0;
  if (!test_clock_file_.empty()) {
    std::ifstream stream(test_clock_file_); char value[32]{}; stream.getline(value,sizeof(value));
    const auto end=value+std::char_traits<char>::length(value); const auto parsed=std::from_chars(value,end,offset);
    if (!stream || parsed.ec!=std::errc{} || parsed.ptr!=end || offset<0 || offset>7LL*86400000) offset=0;
  }
  return NativeNow()+offset;
}
void AutoArchive::Activity(const std::string& id) {
  if (stopped_ || id.empty()) return;
  pending_.insert(id); recent_[id]=Now(); blocked_.erase(id); pressure_held_.erase(id);
}
bool AutoArchive::Reserved(const std::string& id) const { return std::find(ids_.begin(),ids_.end(),id)!=ids_.end(); }
void AutoArchive::Schedule(int milliseconds) {
  if (stopped_) return;
  if (!test_clock_file_.empty()) milliseconds=std::min(milliseconds,5000);
  if (unload_test_ms_) milliseconds=std::min(milliseconds,2000);
  next_idle_scan_ = GetTickCount64() + milliseconds;
  SchedulePoll();
}
void AutoArchive::SchedulePoll() {
  if (stopped_) return;
  const auto now = GetTickCount64();
  auto delay = next_idle_scan_ > now ? next_idle_scan_ - now : 0;
  // The probe's simulated pressure has no Windows signal. Real pressure is
  // checked again only while Windows reports low memory.
  if (pressure_probe_) delay = std::min<uint64_t>(delay, 250);
  else if (pressure_active_) delay = std::min<uint64_t>(delay, next_pressure_attempt_ > now ? next_pressure_attempt_ - now : 0);
  // Only the latest scheduled poll runs, so the chain stays single.
  const auto generation = ++poll_generation_;
  poll_pending_ = true;
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<AutoArchive> weak, uint64_t generation) {
    const auto self = weak.lock();
    if (!self || self->poll_generation_ != generation) return;
    self->poll_pending_ = false;
    self->Poll();
  }, weak_from_this(), generation), delay);
}
void AutoArchive::Poll() {
  if (stopped_) return;
  const auto now = GetTickCount64();
  if (pressure_probe_ || pressure_active_) {
    if (MemoryIsLow()) {
      if (now >= next_pressure_attempt_) {
        next_pressure_attempt_ = now + (pressure_probe_ ? 3000 : kPressureCooldownMs);
        if (UnloadNext(true)) return;
      }
    } else if (pressure_active_) {
      pressure_active_ = false;
      ArmPressureWait();
    }
  }
  if (now >= next_idle_scan_) Tick();
  else SchedulePoll();
}
void AutoArchive::Tick() {
  const auto session=session_.lock();
  if (stopped_ || !session) return;
  const auto data=session->workspace;
  if (!data->ready || !data->worker) { Schedule(60000); return; }
  auto touched=std::exchange(pending_,{});
  for (const auto& node:data->tree.nodes) {
    if (node.archived || node.folder) continue;
    bool protect=node.last_active_at<=0 || node.last_active_at>Now();
    for (const auto& state:session->Windows()) if (state->workspace_data==data && state->workspace && state->workspace->AutoArchiveProtected(node.id)) protect=true;
    if (protect) { touched.insert(node.id); recent_[node.id]=Now(); }
  }
  std::map<std::string,int64_t> activity;
  for (const auto& id:touched) { const auto at=recent_.find(id); activity[id]=at==recent_.end() ? Now() : at->second; }
  data->worker->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce([](std::shared_ptr<AutoArchive> self,std::shared_ptr<WorkspaceData> data,std::map<std::string,int64_t> activity) {
    auto result=data->store->TouchTabs(activity);
    CefPostTask(TID_UI,base::BindOnce([](std::shared_ptr<AutoArchive> self,std::shared_ptr<WorkspaceData> data,TreeResult result) {
      const auto session=self->session_.lock(); if (self->stopped_ || !session) return;
      if (!result) { self->Schedule(60000); return; }
      session->PublishTree(data,result.snapshot,nullptr); self->budget_=8; self->unload_budget_=8; self->archived_=0; self->Next();
    },self,data,std::move(result)));
  },shared_from_this(),data,std::move(activity))));
}
bool AutoArchive::Safe() const {
  const auto session=session_.lock();
  if (stopped_ || !session || !session->preferences || !session->preferences->Get().auto_archive_hours) return false;
  const auto& tree=session->workspace->tree;
  const auto cutoff=std::min(cutoff_,Now()-static_cast<int64_t>(session->preferences->Get().auto_archive_hours)*3600000);
  for (const auto& id:ids_) {
    const auto node=std::find_if(tree.nodes.begin(),tree.nodes.end(),[&](const auto& n) { return n.id==id; });
    if (node==tree.nodes.end() || !Today(*node) || node->last_active_at<=0 || node->last_active_at>cutoff || blocked_.contains(id)) return false;
    if (const auto activity=recent_.find(id); activity!=recent_.end() && activity->second>cutoff) return false;
  }
  // A newly-created/changed split must not be partly archived by a stale job.
  for (const auto& split:tree.splits) if (std::any_of(ids_.begin(),ids_.end(),[&](const auto& id) { return split.Contains(id); }))
    if (ids_!=split.pages) return false;
  for (const auto& state:session->Windows()) if (state->workspace_data==session->workspace && state->workspace) {
    if (state->workspace->AutoArchiveBusy()) return false;
    for (const auto& id:ids_) if (state->workspace->AutoArchiveProtected(id)) return false;
  }
  return true;
}
void AutoArchive::Next() {
  const auto session=session_.lock(); if (stopped_ || !session) return;
  const int hours=session->preferences ? session->preferences->Get().auto_archive_hours : 0;
  cutoff_=Now()-static_cast<int64_t>(hours)*3600000;
  if (hours && budget_>0) for (const auto& node:session->workspace->tree.nodes) {
    if (!Today(node) || node.last_active_at<=0 || node.last_active_at>cutoff_ || blocked_.contains(node.id)) continue;
    ids_={node.id};
    for (const auto& split:session->workspace->tree.splits) if (split.Contains(node.id)) { ids_=split.pages; break; }
    if (!Safe()) continue;
    --budget_; close_index_=0; CloseNext(); return;
  }
  ids_.clear();
  if (UnloadNext(false)) return;
  if (archived_) for (const auto& state:session->Windows()) if (!state->standalone_window && state->embedded && state->window && !state->window->IsMinimized()) {
    state->embedded->Notify("archive",L"Auto-archived "+std::to_wstring(archived_)+L" tabs"); break;
  }
  Schedule(60000);
}
void AutoArchive::CloseNext() {
  const auto session=session_.lock(); if (!Safe() || !session) { Finish(false); return; }
  const auto windows=session->Windows();
  for (const auto& state:windows) for (const auto& id:ids_) {
    if (state->workspace_data!=session->workspace || !state->workspace || !state->workspace->LiveBrowser(id)) continue;
    state->workspace->AutoArchiveUnload(id,[weak=weak_from_this()](bool closed) { if (auto self=weak.lock()) { if (closed) self->CloseNext(); else self->Finish(false); } }); return;
  }
  // Metadata commits only after every live instance has accepted closing.
  const auto data=session->workspace; const auto ids=ids_; const auto cutoff=cutoff_;
  data->worker->GetTaskRunner()->PostTask(CefCreateClosureTask(base::BindOnce([](std::shared_ptr<AutoArchive> self,std::shared_ptr<WorkspaceData> data,std::vector<std::string> ids,int64_t cutoff) {
    auto current=data->store->Read(); TreeResult result=current;
    if (current) { TreeCommand command{TreeAction::AutoArchive}; command.id=ids.front(); command.not_after=cutoff; command.expected_revision=current.snapshot.revision; result=data->store->Apply(command); }
    CefPostTask(TID_UI,base::BindOnce([](std::shared_ptr<AutoArchive> self,std::shared_ptr<WorkspaceData> data,TreeResult result) {
      if (self->stopped_) return;
      if (const auto session=self->session_.lock(); session && result) session->PublishTree(data,result.snapshot,nullptr);
      self->Finish(static_cast<bool>(result));
    },self,data,std::move(result)));
  },shared_from_this(),data,ids,cutoff)));
}
bool AutoArchive::UnloadNext(bool under_pressure) {
  const auto session=session_.lock();
  const int minutes=session && session->preferences ? session->preferences->Get().unload_minutes : 0;
  if (stopped_ || !session || !session->workspace->ready || (!minutes && !unload_test_ms_) ||
      (!under_pressure && unload_budget_<=0)) return false;
  const auto now = Now();
  const auto general = now - (under_pressure ? (pressure_probe_ ? 2000 : kPressureMinIdleMs) :
      (unload_test_ms_ ? unload_test_ms_ : static_cast<int64_t>(minutes) * 60000));
  // A pinned WhatsApp home tab leaves memory 30 minutes after its last use (when the setting is
  // longer); hidden checks then keep its badge current (integrations/whatsapp_unread.h).
  const auto whatsapp=under_pressure || unload_test_ms_ || minutes<=30 ? general : now-30*60000LL;
  const auto windows = session->Windows();
  for (const auto& state : windows)
    if (state->workspace_data == session->workspace && state->workspace && state->workspace->AutoArchiveBusy()) return false;
  std::shared_ptr<State> selected_window;
  const TreeNode* selected_node = nullptr;
  int64_t oldest = now;
  for (const auto& node:session->workspace->tree.nodes) {
    const auto cutoff=node.pinned && StartupBadgeFor(node.url,false)==StartupBadgeSite::WhatsApp ? whatsapp : general;
    if (node.folder || node.archived || node.last_active_at<=0 || node.last_active_at>cutoff || blocked_.contains(node.id)) continue;
    if (under_pressure && pressure_held_.contains(node.id)) continue;
    const auto activity = recent_.find(node.id);
    const auto last_active = activity == recent_.end() ? node.last_active_at : std::max(node.last_active_at, activity->second);
    if (last_active > cutoff || last_active >= oldest) continue;
    std::shared_ptr<State> window; bool held=false;
    for (const auto& state:windows) if (state->workspace_data==session->workspace && state->workspace) {
      if (state->workspace->AutoArchiveProtected(node.id)) { held=true; break; }
      if (state->workspace->LiveBrowser(node.id)) {
        if (!state->workspace->UnloadKeepsPlace(node.id, under_pressure)) { held=true; break; }
        window=state;
      }
    }
    if (held || !window) continue;
    oldest = last_active;
    selected_node = &node;
    selected_window = std::move(window);
    if (!under_pressure) break;
  }
  if (!selected_node) return false;
  if (!under_pressure) --unload_budget_;
  const auto id = selected_node->id;
  selected_window->workspace->AutoArchiveUnload(id,
    [weak=weak_from_this(),id,under_pressure](bool closed) {
      if (const auto self=weak.lock()) self->Unloaded(id, closed, under_pressure);
    }, under_pressure);
  return true;
}
void AutoArchive::Unloaded(const std::string& id, bool closed, bool under_pressure) {
  if (stopped_) return;
  // A refused pressure unload (beforeunload veto, no saved navigation state)
  // holds the tab from pressure until its next use. It stays eligible for
  // idle unloading and Today auto-archive, which have their own checks.
  if (!closed) {
    if (under_pressure) pressure_held_.insert(id);
    else blocked_.insert(id);
  }
  if (const auto session=session_.lock()) { auto data=CefDictionaryValue::Create(); data->SetBool("closed",closed);
    data->SetBool("memory_pressure", under_pressure);
    for (const auto& state:session->Windows()) if (state->probe) { state->Record("tab_unloaded",data); break; } }
  // Another window may still have this tab open. Recheck pressure and recent
  // use before continuing the same unload there.
  if (under_pressure) {
    const auto activity = recent_.find(id);
    if (activity != recent_.end() && Now() - activity->second < (pressure_probe_ ? 2000 : kPressureMinIdleMs)) {
      SchedulePoll();
      return;
    }
  }
  if (closed) if (const auto session=session_.lock(); session && (!under_pressure ||
      (MemoryIsLow() && session->preferences && session->preferences->Get().unload_minutes))) for (const auto& state:session->Windows())
    if (state->workspace_data==session->workspace && state->workspace && state->workspace->LiveBrowser(id)) {
      state->workspace->AutoArchiveUnload(id,[weak=weak_from_this(),id,under_pressure](bool again) {
        if (const auto self=weak.lock()) self->Unloaded(id, again, under_pressure);
      }, under_pressure);
      return;
    }
  if (under_pressure) SchedulePoll();
  else Next();
}
void AutoArchive::Finish(bool success) {
  if (stopped_) return;
  if (success) archived_+=static_cast<int>(ids_.size());
  else for (const auto& id:ids_) blocked_.insert(id);
  ids_.clear();
  if (!success) if (const auto session=session_.lock()) for (const auto& state:session->Windows())
    if (state->window && state->workspace && state->workspace_data==session->workspace) state->workspace->AttachContent();
  Next();
}
}  // namespace red
