#pragma once
#include "include/cef_values.h"
#include <filesystem>
#include <memory>
#include <string>

namespace red {
class HistoryService;

// One instance per normal browsing profile. Only detached copies cross threads.
class IntegrationCache : public std::enable_shared_from_this<IntegrationCache> {
 public:
  static std::shared_ptr<IntegrationCache> Open(std::shared_ptr<HistoryService> worker,
      std::filesystem::path directory, std::string profile);
  CefRefPtr<CefListValue> Files(const std::string& host) const;
  void StoreFiles(const std::string& host, CefRefPtr<CefListValue> rows);
  void ClearFiles();
  std::string Avatar(const std::string& login) const;
  void StoreAvatar(const std::string& login, const std::string& png);
  void ClearAvatars();
  bool Loaded() const { return loaded_; }
  CefRefPtr<CefDictionaryValue> Indicator(const std::string& target) const;
  void RememberIndicator(const std::string& target, CefRefPtr<CefDictionaryValue> value);
  void ClearIndicators(const std::string& service);
  unsigned AvatarGeneration() const { return avatar_generation_; }
 private:
  void Save(const std::string& section);
  CefRefPtr<CefDictionaryValue> indicators_ = CefDictionaryValue::Create();
  bool indicators_changed_ = false, loaded_ = false;
  std::weak_ptr<HistoryService> worker_;
  std::filesystem::path directory_;
  std::string profile_;
  CefRefPtr<CefDictionaryValue> files_ = CefDictionaryValue::Create();
  CefRefPtr<CefDictionaryValue> avatars_ = CefDictionaryValue::Create();
  bool files_changed_ = false, avatars_changed_ = false;
  unsigned avatar_generation_ = 0;
};
}  // namespace red
