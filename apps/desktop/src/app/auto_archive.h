#pragma once
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include <cstdint>
#include <filesystem>
namespace red {
class AppSession;
struct TreeResult;
class AutoArchive : public std::enable_shared_from_this<AutoArchive> {
 public:
  static std::shared_ptr<AutoArchive> Start(const std::shared_ptr<AppSession>& session);
  void Activity(const std::string& id);
  bool Reserved(const std::string& id) const;
  void Stop();
  void SetMemoryPressureForProbe(bool low);
  ~AutoArchive();
 private:
  explicit AutoArchive(std::weak_ptr<AppSession> session) : session_(std::move(session)) {}
  struct CloseNotification { void operator()(void* handle) const; };
  void Schedule(int milliseconds);
  void SchedulePoll();
  void Poll();
  bool MemoryIsLow() const;
  // Windows signals the low-memory notification; nothing polls while memory is fine.
  void ArmPressureWait();
  void DisarmPressureWait(bool wait_for_callback);
  void LowMemorySignaled();
  static void __stdcall OnLowMemory(void* context, unsigned char timed_out);
  void Tick();
  void Next();
  bool Safe() const;
  int64_t Now() const;
  void CloseNext();
  void Finish(bool success);
  // Memory unloading of idle pages (independent setting; no archive).
  bool UnloadNext(bool under_pressure);
  void Unloaded(const std::string& id, bool closed, bool under_pressure);
  std::weak_ptr<AppSession> session_;
  std::unique_ptr<void, CloseNotification> low_memory_notification_;
  void* pressure_wait_ = nullptr;  // RegisterWaitForSingleObject handle.
  // Context of the wait callback; outlives it (DisarmPressureWait).
  std::unique_ptr<std::weak_ptr<AutoArchive>> pressure_wait_owner_;
  bool pressure_active_ = false;  // Memory was low at the last check.
  uint64_t poll_generation_ = 0;
  bool poll_pending_ = false;  // A Poll task is queued (no scan/unload running).
  uint64_t next_idle_scan_ = 0, next_pressure_attempt_ = 0;
  // Tabs that refused a pressure unload: skipped by pressure until their next
  // use, still eligible for idle unloading and Today auto-archive.
  std::set<std::string> pressure_held_;
  std::filesystem::path test_clock_file_;  // Explicit disposable-fixture flag only.
  int64_t unload_test_ms_=0;  // --probe-unload: idle limit in ms, fast ticks.
  std::set<std::string> pending_, blocked_;
  std::map<std::string,int64_t> recent_;
  std::vector<std::string> ids_;
  size_t close_index_=0;
  int budget_=0, archived_=0, unload_budget_=0;
  int64_t cutoff_=0;
  bool stopped_=false, pressure_probe_=false, probe_memory_low_=false;
};
}  // namespace red
