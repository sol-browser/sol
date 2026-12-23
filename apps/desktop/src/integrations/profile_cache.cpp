#include "integrations/profile_cache.h"
#include "history/history_service.h"
#include "integrations/providers.h"
#include "sync/sync_platform.h"
#include "include/cef_parser.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include <ctime>
#include <fstream>

namespace red {
namespace {
using Dict = CefRefPtr<CefDictionaryValue>;
using Path = std::filesystem::path;
constexpr int kDay = 86400;
constexpr size_t kMaxAuthors = 128;
constexpr size_t kMaxPng = 44000;
constexpr size_t kMaxFiles = 8;
bool Figma(const std::string& host) { return host == "www.figma.com" || host == "figma.com"; }
Path File(const Path& directory, const std::string& section) {
  return directory / (section == "github" ? "github-avatars.v1.dpapi" :
      section == "figma" ? "figma-recents.v1.dpapi" : "sidebar-indicators.v1.dpapi");
}
std::string Prefix(const std::string& profile, const std::string& section) {
  return "SolCards/1/" + profile + "/" + section + "\n";
}
Dict Load(const Path& directory, const std::string& profile, const std::string& section) {
  const bool avatars = section == "github";
  const auto path = File(directory, section);
  std::ifstream stream(path, std::ios::binary | std::ios::ate);
  if (!stream) return nullptr;
  const std::streamoff size = stream.tellg();
  if (size <= 0 || size > (avatars ? 6 * 1024 * 1024 : 128 * 1024)) return nullptr;
  std::string bytes(static_cast<size_t>(size), 0), plain;
  const auto prefix = Prefix(profile, section);
  if (!stream.seekg(0).read(bytes.data(), size) ||
      !sync::platform::UnprotectLocalSecret(bytes, plain) || !plain.starts_with(prefix)) return nullptr;
  const auto value = CefParseJSON(plain.substr(prefix.size()), JSON_PARSER_RFC);
  if (!value || value->GetType() != VTYPE_DICTIONARY) return nullptr;
  auto entries = value->GetDictionary()->Copy(false);
  if (entries->GetSize() > (avatars ? kMaxAuthors : section == "figma" ? 2 : 12)) return nullptr;
  CefDictionaryValue::KeyList keys;
  entries->GetKeys(keys);
  const auto now = std::time(nullptr);
  for (const auto& key : keys) {
    const auto item = entries->GetDictionary(key);
    const auto timestamp = item ? item->GetDouble("saved") : 0;
    if (!item || timestamp > now + 300 || timestamp < now - (avatars ? 30 : section == "figma" ? 7 : 1) * kDay)
      entries->Remove(key);
  }
  return entries;
}
}  // namespace

std::shared_ptr<IntegrationCache> IntegrationCache::Open(std::shared_ptr<HistoryService> worker,
    Path directory, std::string profile) {
  auto cache = std::make_shared<IntegrationCache>();
  cache->directory_ = directory;
  cache->profile_ = profile;
  cache->worker_ = worker;
  if (worker) worker->ProfileIO([weak = cache->weak_from_this(), directory, profile] {
    auto files = Load(directory, profile, "figma");
    auto avatars = Load(directory, profile, "github");
    auto indicators = Load(directory, profile, "indicators");
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<IntegrationCache> weak, Dict files, Dict avatars, Dict indicators) {
      const auto cache = weak.lock();
      if (!cache) return;
      // A late startup read cannot undo a clear or replace a newer response.
      if (files && !cache->files_changed_) cache->files_ = files;
      if (avatars && !cache->avatars_changed_) cache->avatars_ = avatars;
      if (indicators && !cache->indicators_changed_) cache->indicators_ = indicators;
      cache->loaded_ = true;
    }, weak, files, avatars, indicators));
  });
  return cache;
}

void IntegrationCache::Save(const std::string& section) {
  const bool avatars = section == "github", files = section == "figma";
  (avatars ? avatars_changed_ : files ? files_changed_ : indicators_changed_) = true;
  const auto worker = worker_.lock();
  if (!worker) return;
  auto snapshot = (avatars ? avatars_ : files ? files_ : indicators_)->Copy(false);
  worker->ProfileIO([path = File(directory_, section), prefix = Prefix(profile_, section), snapshot] {
    std::error_code ignored;
    if (!snapshot->GetSize()) { std::filesystem::remove(path, ignored); return; }
    auto value = CefValue::Create();
    value->SetDictionary(snapshot);
    const auto json = CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
    std::string encrypted;
    if (json.empty() || !sync::platform::ProtectLocalSecret(prefix + json, encrypted) ||
        !sync::platform::AtomicWrite(path, encrypted)) std::filesystem::remove(path, ignored);
  });
}

CefRefPtr<CefListValue> IntegrationCache::Files(const std::string& host) const {
  if (!Figma(host)) return nullptr;
  const auto entry = files_->GetDictionary(host);
  auto rows = entry ? entry->GetList("rows") : nullptr;
  if (!rows || rows->GetSize() > kMaxFiles) return nullptr;
  const auto provider = RecentIntegration("https://" + host);
  for (size_t i = 0; i < rows->GetSize(); ++i) {
    const auto item = rows->GetDictionary(i);
    if (!item || !provider || item->GetType("title") != VTYPE_STRING || item->GetString("title").length() > 400 ||
        !RecentIntegrationPage(*provider, item->GetString("url").ToString())) return nullptr;
  }
  return rows->Copy();
}
void IntegrationCache::StoreFiles(const std::string& host, CefRefPtr<CefListValue> rows) {
  if (!Figma(host)) return;
  if (!rows) { ClearFiles(); return; }
  auto entry = CefDictionaryValue::Create();
  entry->SetDouble("saved", static_cast<double>(std::time(nullptr)));
  entry->SetList("rows", rows->Copy());
  files_->SetDictionary(host, entry);
  Save("figma");
}
void IntegrationCache::ClearFiles() { files_->Clear(); Save("figma"); }

std::string IntegrationCache::Avatar(const std::string& login) const {
  const auto item = avatars_->GetDictionary(login);
  const auto png = item ? item->GetString("png").ToString() : std::string{};
  return png.size() <= kMaxPng && png.starts_with("data:image/png;base64,") ? png : std::string{};
}
void IntegrationCache::StoreAvatar(const std::string& login, const std::string& png) {
  if (login.empty() || login.size() > 39 || png.size() > kMaxPng || !png.starts_with("data:image/png;base64,")) return;
  if (!avatars_->HasKey(login) && avatars_->GetSize() >= kMaxAuthors) {
    CefDictionaryValue::KeyList keys;
    avatars_->GetKeys(keys);
    auto oldest = keys.front();
    for (const auto& key : keys)
      if (avatars_->GetDictionary(key)->GetDouble("saved") < avatars_->GetDictionary(oldest)->GetDouble("saved")) oldest = key;
    avatars_->Remove(oldest);
  }
  auto entry = CefDictionaryValue::Create();
  entry->SetDouble("saved", static_cast<double>(std::time(nullptr)));
  entry->SetString("png", png);
  avatars_->SetDictionary(login, entry);
  Save("github");
}
void IntegrationCache::ClearAvatars() { ++avatar_generation_; avatars_->Clear(); Save("github"); }
// Display-only hints. Never persist subjects, event names, URLs or join tokens.
Dict IntegrationCache::Indicator(const std::string& target) const {
  const auto item = indicators_->GetDictionary(target);
  if (!item || item->GetDouble("saved") < std::time(nullptr) - 12 * 3600) return nullptr;
  return item;
}
void IntegrationCache::RememberIndicator(const std::string& target, Dict value) {
  const auto provider = LiveIntegration(target);
  if (!provider) return;
  auto entry = CefDictionaryValue::Create();
  auto times = CefListValue::Create();
  const auto rows = value ? value->GetList("items") : nullptr;
  const bool mail = provider->IsMail();
  if (!mail) for (size_t i = 0; rows && i < rows->GetSize() && i < 8; ++i) {
    const auto row = rows->GetDictionary(i);
    if (!row || row->GetBool("reminderDismissed") || !row->HasKey("startAt") ||
        row->GetDouble("endAt") <= std::time(nullptr) * 1000.0) continue;
    auto time = CefDictionaryValue::Create();
    time->SetDouble("startAt", row->GetDouble("startAt"));
    time->SetDouble("endAt", row->GetDouble("endAt"));
    times->SetDictionary(times->GetSize(), time);
  }
  if (mail ? !rows || !rows->GetSize() : !times->GetSize()) {
    if (indicators_->Remove(target)) Save("indicators");
    return;
  }
  const auto now = static_cast<double>(std::time(nullptr));
  // A refresh every 90 s usually finds the same hint. Skip the protected write
  // then, but renew the timestamp hourly so the 12-hour expiry still counts
  // from the last time the hint was confirmed.
  if (const auto old = indicators_->GetDictionary(target); old &&
      old->GetString("service") == provider->id && old->GetBool("unread") == mail &&
      old->GetList("items") && old->GetList("items")->IsEqual(times) && old->GetDouble("saved") > now - 3600) return;
  if (!indicators_->HasKey(target) && indicators_->GetSize() >= 12) {
    // Make room by dropping the hint that was confirmed longest ago.
    CefDictionaryValue::KeyList keys;
    indicators_->GetKeys(keys);
    auto oldest = keys.front();
    for (const auto& key : keys)
      if (indicators_->GetDictionary(key)->GetDouble("saved") < indicators_->GetDictionary(oldest)->GetDouble("saved")) oldest = key;
    indicators_->Remove(oldest);
  }
  entry->SetString("service", provider->id);
  entry->SetDouble("saved", now);
  entry->SetBool("unread", mail);
  entry->SetList("items", times);
  indicators_->SetDictionary(target, entry);
  Save("indicators");
}
void IntegrationCache::ClearIndicators(const std::string& service) {
  CefDictionaryValue::KeyList keys;
  indicators_->GetKeys(keys);
  for (const auto& key : keys)
    if (indicators_->GetDictionary(key)->GetString("service") == service) indicators_->Remove(key);
  Save("indicators");
}
}  // namespace red
