#include "windows/boosts.h"
#include <fstream>
#include <windows.h>
#include "app/session.h"
#include "include/base/cef_callback.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "site/boost_store.h"
#include "windows/image_scale.h"

namespace red {
namespace {
constexpr char kWorld[] = "red-boost";
constexpr char kBinding[] = "redBoostPick";
// Remembers the registration's DevTools identifier so a renewal replaces it, and forwards
// element picks. The binding exists only in the Boost world, so a page cannot report a pick.
class Observer final : public CefDevToolsMessageObserver {
 public:
  explicit Observer(std::weak_ptr<BoostSlot> slot) : slot_(std::move(slot)) {}
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int id, bool success, const void* data, size_t size) override {
    // A picture for a Zap's scatter (called on the UI thread): handed over whole, decoded off this thread.
    if (const auto slot = slot_.lock(); slot && slot->capture && id == slot->capture) {
      auto captured = std::move(slot->captured); slot->captured = nullptr; slot->capture = 0;
      if (captured) captured(success && size <= 64 * 1024 * 1024 ? std::string(static_cast<const char*>(data), size) : std::string());
      return;
    }
    std::string json; if (success && size && size <= 4096) json.assign(static_cast<const char*>(data), size);
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<BoostSlot> weak, int id, std::string json) {
      const auto slot = weak.lock(); if (!slot || json.empty() || slot->pending != id) return;
      const auto value = CefParseJSON(json, JSON_PARSER_RFC);
      if (value && value->GetType() == VTYPE_DICTIONARY) slot->identifier = value->GetDictionary()->GetString("identifier").ToString().substr(0, 64);
    }, slot_, id, std::move(json)));
  }
  void OnDevToolsEvent(CefRefPtr<CefBrowser>, const CefString& method, const void* data, size_t size) override {
    if (method != "Runtime.bindingCalled" || !size || size > 4096) return;
    std::string json(static_cast<const char*>(data), size);
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<BoostSlot> weak, std::string json) {
      const auto slot = weak.lock(); if (!slot || slot->pick.empty() || !slot->picked) return;
      const auto value = CefParseJSON(json, JSON_PARSER_RFC);
      const auto params = value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
      if (!params || params->GetString("name") != kBinding) return;
      const auto payload = CefParseJSON(params->GetString("payload"), JSON_PARSER_RFC);
      if (!payload || payload->GetType() != VTYPE_DICTIONARY) return;
      auto pick = payload->GetDictionary();
      if (!pick->GetBool("cancel") && (pick->GetString("mode") != slot->pick || pick->GetType("selector") != VTYPE_STRING)) return;
      auto picked = slot->picked; picked(pick);
    }, slot_, std::move(json)));
  }
 private:
  std::weak_ptr<BoostSlot> slot_;
  IMPLEMENT_REFCOUNTING(Observer);
};
// Dark mode is Chromium's own Auto Dark Mode (the DevTools override, per page): text and backgrounds
// are recoloured as they are painted, photos are classified and mostly kept. Sent only on a change;
// "cleared" gives the page back its own setting.
void Dark(const BoostStore& store, BoostSlot& slot, const std::string& url) {
  if (!slot.page) return;
  const int want = store.DarkFor(BoostKeyFromOrigin(url)) ? 1 : 0;
  if (slot.dark == want || (slot.dark == -1 && !want)) { slot.dark = want; return; }
  slot.dark = want;
  auto params = CefDictionaryValue::Create();
  if (want) params->SetBool("enabled", true);
  slot.page->GetHost()->ExecuteDevToolsMethod(0, "Emulation.setAutoDarkModeOverride", params);
}

void Register(const std::shared_ptr<BoostStore>& store, const std::shared_ptr<BoostSlot>& owner) {
  auto& slot = *owner;
  if (!slot.page) return;
  Dark(*store, slot, slot.page->GetMainFrame()->GetURL().ToString());
  if (!slot.identifier.empty()) {
    auto remove = CefDictionaryValue::Create(); remove->SetString("identifier", slot.identifier);
    slot.page->GetHost()->ExecuteDevToolsMethod(0, "Page.removeScriptToEvaluateOnNewDocument", remove);
    slot.identifier.clear();
  }
  auto params = CefDictionaryValue::Create();
  // The picker part also stops a picker left running from before (empty mode). A Zap's scatter goes first,
  // once: it keeps the element on screen over the loader's new CSS until its particles cover it.
  BoostPickerBar bar;
  if (slot.pick_text.size() == 4) { bar.add = slot.pick_text[0]; bar.remove = slot.pick_text[1]; bar.done = slot.pick_text[2]; bar.unpick = slot.pick_text[3]; }
  bar.picks = slot.pick_items; bar.labels = slot.pick_labels;
  std::string source = store->Loader() + ";" + BoostPicker(slot.pick, bar);
  const bool scatter = !slot.scatter.empty();
  if (scatter) { source = slot.scatter + ";" + source; slot.scatter.clear(); }
  params->SetString("source", source);
  params->SetString("worldName", kWorld); params->SetBool("runImmediately", true);
  slot.pending = slot.page->GetHost()->ExecuteDevToolsMethod(0, "Page.addScriptToEvaluateOnNewDocument", params);
  if (!scatter) return;
  // The registration also covers new documents: renewed without the picture soon after (the scatter
  // itself also checks the address and the time, so a navigation in between does not replay it).
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<BoostSlot> weak, std::weak_ptr<BoostStore> store, int pending) {
    const auto slot = weak.lock(); const auto boosts = store.lock();
    if (slot && boosts && slot->pending == pending) Register(boosts, slot);
  }, std::weak_ptr<BoostSlot>(owner), std::weak_ptr<BoostStore>(store), slot.pending), 2000);
}
int Number(CefRefPtr<CefDictionaryValue> d, const char* name) { return d->GetType(name) == VTYPE_INT ? d->GetInt(name) : 0; }
}  // namespace

bool ReadBoost(CefRefPtr<CefDictionaryValue> d, Boost& boost) {
  if (!d || d->GetType("css") != VTYPE_STRING) return false;
  boost.color = d->GetType("color") != VTYPE_BOOL || d->GetBool("color");
  boost.css = d->GetString("css");
  if (const auto l = d->GetType("look") == VTYPE_DICTIONARY ? d->GetDictionary("look") : nullptr) {
    auto& look = boost.look;
    look.hue = Number(l, "hue"); look.tint = Number(l, "tint"); look.hue2 = Number(l, "hue2"); look.tint2 = Number(l, "tint2"); look.brightness = Number(l, "brightness");
    look.contrast = Number(l, "contrast"); look.saturation = Number(l, "saturation"); look.dark = Number(l, "dark");
    look.font = Number(l, "font"); look.size = Number(l, "size"); look.caps = Number(l, "caps");
  }
  if (d->GetType("zaps") == VTYPE_LIST) {
    const auto zaps = d->GetList("zaps");
    if (zaps->GetSize() > kMaxBoostZaps) return false;
    for (size_t i = 0; i < zaps->GetSize(); ++i) {
      if (zaps->GetType(i) != VTYPE_STRING) return false;
      boost.zaps.push_back(zaps->GetString(i));
    }
  } else if (d->HasKey("zaps")) return false;
  // Focus: a list since several parts can be kept; a single string in files from before.
  if (d->GetType("focus") == VTYPE_STRING) { if (!d->GetString("focus").empty()) boost.focus.push_back(d->GetString("focus")); }
  else if (d->GetType("focus") == VTYPE_LIST) {
    const auto parts = d->GetList("focus");
    if (parts->GetSize() > kMaxBoostZaps) return false;
    for (size_t i = 0; i < parts->GetSize(); ++i) {
      if (parts->GetType(i) != VTYPE_STRING) return false;
      boost.focus.push_back(parts->GetString(i));
    }
  } else if (d->HasKey("focus")) return false;
  if (const auto labels = d->GetType("zapLabels") == VTYPE_LIST ? d->GetList("zapLabels") : nullptr) {
    for (size_t i = 0; i < labels->GetSize() && i < boost.zaps.size(); ++i)
      boost.zap_labels.push_back(labels->GetType(i) == VTYPE_STRING ? labels->GetString(i).ToString() : std::string());
  }
  if (const auto labels = d->GetType("focusLabels") == VTYPE_LIST ? d->GetList("focusLabels") : nullptr) {
    for (size_t i = 0; i < labels->GetSize() && i < boost.focus.size(); ++i)
      boost.focus_labels.push_back(labels->GetType(i) == VTYPE_STRING ? labels->GetString(i).ToString() : std::string());
  } else if (d->GetType("focusLabel") == VTYPE_STRING && !boost.focus.empty()) boost.focus_labels.push_back(d->GetString("focusLabel"));
  return true;
}

CefRefPtr<CefDictionaryValue> WriteBoost(const Boost& boost) {
  auto d = CefDictionaryValue::Create();
  d->SetBool("color", boost.color); d->SetString("css", boost.css);
  const auto& l = boost.look;
  auto look = CefDictionaryValue::Create();
  look->SetInt("hue", l.hue); look->SetInt("tint", l.tint); look->SetInt("hue2", l.hue2); look->SetInt("tint2", l.tint2); look->SetInt("brightness", l.brightness); look->SetInt("contrast", l.contrast);
  look->SetInt("saturation", l.saturation); look->SetInt("dark", l.dark); look->SetInt("font", l.font); look->SetInt("size", l.size);
  look->SetInt("caps", l.caps);
  d->SetDictionary("look", look);
  auto zaps = CefListValue::Create();
  for (size_t i = 0; i < boost.zaps.size(); ++i) zaps->SetString(i, boost.zaps[i]);
  auto labels = CefListValue::Create();
  for (size_t i = 0; i < boost.zaps.size(); ++i) labels->SetString(i, i < boost.zap_labels.size() ? boost.zap_labels[i] : std::string());
  auto focus = CefListValue::Create(), focus_labels = CefListValue::Create();
  for (size_t i = 0; i < boost.focus.size(); ++i) {
    focus->SetString(i, boost.focus[i]); focus_labels->SetString(i, i < boost.focus_labels.size() ? boost.focus_labels[i] : std::string());
  }
  d->SetList("zaps", zaps); d->SetList("zapLabels", labels); d->SetList("focus", focus); d->SetList("focusLabels", focus_labels);
  return d;
}

CefRefPtr<CefDictionaryValue> WriteBoostEntry(const BoostEntry& entry, bool active) {
  auto d = CefDictionaryValue::Create();
  d->SetString("id", entry.id); d->SetString("name", entry.name); d->SetBool("active", active);
  d->SetDictionary("boost", WriteBoost(entry.boost));
  return d;
}

bool LoadBoosts(AppSession& session, const std::filesystem::path& file) {
  if (session.boosts) return true;
  session.boosts = std::make_shared<BoostStore>(); session.boosts_path = file;
  std::ifstream in(file, std::ios::binary);
  if (!in) return true;  // First run.
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (text.size() > 16 * 1024 * 1024) return false;
  const auto root = CefParseJSON(text, JSON_PARSER_RFC);
  const auto data = root && root->GetType() == VTYPE_DICTIONARY ? root->GetDictionary() : nullptr;
  if (!data) return false;
  std::string error;
  BoostStore checked;
  // A damaged entry is dropped, the rest kept.
  if (const auto sites = data->GetType("sites") == VTYPE_DICTIONARY ? data->GetDictionary("sites") : nullptr) {
    // Version 2: named Boosts per site, one active (Zen's model).
    CefDictionaryValue::KeyList keys; sites->GetKeys(keys);
    for (const auto& key : keys) {
      const auto site = sites->GetType(key) == VTYPE_DICTIONARY ? sites->GetDictionary(key) : nullptr;
      const auto list = site && site->GetType("boosts") == VTYPE_LIST ? site->GetList("boosts") : nullptr;
      if (!list) continue;
      const auto active = site->GetString("active").ToString();
      for (size_t i = 0; i < list->GetSize(); ++i) {
        const auto item = list->GetType(i) == VTYPE_DICTIONARY ? list->GetDictionary(i) : nullptr;
        BoostEntry entry;
        if (!item || item->GetType("id") != VTYPE_STRING || !ReadBoost(item->GetType("boost") == VTYPE_DICTIONARY ? item->GetDictionary("boost") : nullptr, entry.boost)) continue;
        entry.id = item->GetString("id"); entry.name = item->GetString("name");
        checked.Put(key, std::move(entry), item->GetString("id") == active, error);
      }
    }
  } else if (const auto items = data->GetType("boosts") == VTYPE_DICTIONARY ? data->GetDictionary("boosts") : nullptr) {
    // Version 1: one Boost per site with an on/off switch; it becomes "My Boost", active when it was on.
    CefDictionaryValue::KeyList keys; items->GetKeys(keys);
    for (const auto& key : keys) {
      const auto item = items->GetType(key) == VTYPE_DICTIONARY ? items->GetDictionary(key) : nullptr;
      BoostEntry entry;
      if (!ReadBoost(item, entry.boost)) continue;
      entry.id = checked.NewId(); entry.name = kDefaultBoostName;
      checked.Put(key, std::move(entry), item->GetType("enabled") != VTYPE_BOOL || item->GetBool("enabled"), error);
    }
  } else return false;
  session.boosts->Replace(checked.All());
  return true;
}

std::string SaveBoosts(const AppSession& session) {
  if (!session.boosts || session.boosts_path.empty()) return "Boosts are not available";
  auto sites = CefDictionaryValue::Create(), legacy = CefDictionaryValue::Create();
  for (const auto& [key, site] : session.boosts->All()) {
    auto entries = CefListValue::Create();
    for (const auto& entry : site.boosts) entries->SetDictionary(entries->GetSize(), WriteBoostEntry(entry, entry.id == site.active));
    auto item = CefDictionaryValue::Create(); item->SetString("active", site.active); item->SetList("boosts", entries);
    sites->SetDictionary(key, item);
    // Versions before 2 read "boosts": the active Boost of each site, so going back keeps it working.
    if (const auto* active = site.Active()) {
      auto old = WriteBoost(active->boost); old->SetBool("enabled", true);
      old->SetString("focus", active->boost.focus.empty() ? "" : active->boost.focus.front()); old->Remove("focusLabels");
      legacy->SetDictionary(key, old);
    }
  }
  auto root = CefDictionaryValue::Create(); root->SetInt("version", 2); root->SetDictionary("sites", sites); root->SetDictionary("boosts", legacy);
  auto value = CefValue::Create(); value->SetDictionary(root);
  const std::string text = CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  std::error_code ignored;
  std::filesystem::create_directories(session.boosts_path.parent_path(), ignored);
  const auto temporary = std::filesystem::path(session.boosts_path).concat(L".tmp");
  { std::ofstream out(temporary, std::ios::binary | std::ios::trunc); out << text; if (!out) return "Could not save the Boost"; }
  if (!MoveFileExW(temporary.c_str(), session.boosts_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return "Could not save the Boost";
  return "";
}

void InstallBoosts(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  const auto session = state->session;
  if (!session || !session->boosts) return;
  auto& slot = session->boost_slots[page->GetIdentifier()];
  if (!slot) {
    slot = std::make_shared<BoostSlot>(); slot->page = page;
    slot->observer = page->GetHost()->AddDevToolsMessageObserver(new Observer(slot));
    // Without Page.enable the script is accepted but runs only through runImmediately (after the load):
    // measured with scripts/boost_store_experiment.py, the page showed unstyled first.
    page->GetHost()->ExecuteDevToolsMethod(0, "Page.enable", nullptr);
  } else slot->page = page;
  // Nothing to apply and nothing installed before: leave the page alone.
  if (session->boosts->All().empty() && slot->identifier.empty() && slot->pending == 0 && slot->pick.empty()) return;
  Register(session->boosts, slot);
}

void RefreshBoosts(AppSession& session) {
  if (!session.boosts) return;
  for (auto& [id, slot] : session.boost_slots) Register(session.boosts, slot);
}

void UpdateBoostDarkMode(AppSession& session, CefRefPtr<CefBrowser> page, const std::string& url) {
  const auto found = page && session.boosts ? session.boost_slots.find(page->GetIdentifier()) : session.boost_slots.end();
  if (found != session.boost_slots.end()) Dark(*session.boosts, *found->second, url);
}

void ForgetBoostPage(AppSession& session, int browser_id) { session.boost_slots.erase(browser_id); }

bool StartBoostPick(AppSession& session, int browser_id, const std::string& mode,
                    std::function<void(CefRefPtr<CefDictionaryValue>)> picked, std::vector<std::string> text) {
  const auto found = session.boost_slots.find(browser_id);
  if (!session.boosts || found == session.boost_slots.end() || !found->second->page || (mode != "zap" && mode != "focus" && mode != "css")) return false;
  auto& slot = *found->second;
  if (!slot.binding) {
    // Runtime events carry the binding calls; the binding is limited to the Boost world by name.
    auto binding = CefDictionaryValue::Create(); binding->SetString("name", kBinding); binding->SetString("executionContextName", kWorld);
    slot.page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.addBinding", binding);
    slot.binding = true;
  }
  slot.page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.enable", nullptr);
  slot.pick = mode; slot.pick_text = std::move(text); slot.picked = std::move(picked);
  Register(session.boosts, found->second);
  return true;
}

void StopBoostPick(AppSession& session, int browser_id) {
  const auto found = session.boost_slots.find(browser_id);
  if (found == session.boost_slots.end() || found->second->pick.empty()) return;
  auto& slot = *found->second;
  slot.pick.clear(); slot.pick_text.clear(); slot.pick_items.clear(); slot.pick_labels.clear(); slot.picked = nullptr; slot.binding = false;  // Runtime.disable may drop the binding.
  Register(session.boosts, found->second);
  if (slot.page) slot.page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.disable", nullptr);
}
void CaptureBoostArea(AppSession& session, int browser_id, const double crop[4], double width, double height,
                      std::function<void(std::string)> done) {
  const auto found = session.boost_slots.find(browser_id);
  if (found == session.boost_slots.end() || !found->second->page || width < 1 || height < 1) { done(""); return; }
  const auto slot = found->second;
  if (auto earlier = std::move(slot->captured)) { slot->captured = nullptr; earlier(""); }  // One picture at a time.
  // The whole view, no clip: a clipped capture resizes the page's widget in the pinned Chromium for a
  // moment (windows/image_scale.h). The element's part is cut out off the UI thread.
  auto params = CefDictionaryValue::Create(); params->SetString("format", "png");
  const double left = crop[0] / width, top = crop[1] / height, part_width = crop[2] / width, part_height = crop[3] / height;
  slot->captured = [done, left, top, part_width, part_height](std::string json) {
    if (json.empty()) { done(""); return; }
    CefPostTask(TID_FILE_USER_BLOCKING, base::BindOnce([](std::function<void(std::string)> done, std::string json, double left, double top,
                                                          double width, double height) {
      std::string url;
      const auto value = CefParseJSON(json, JSON_PARSER_RFC);
      const auto binary = value && value->GetType() == VTYPE_DICTIONARY ? CefBase64Decode(value->GetDictionary()->GetString("data")) : nullptr;
      if (binary && binary->GetSize()) {
        std::string png(binary->GetSize(), '\0'); binary->GetData(png.data(), png.size(), 0);
        if (const auto part = CroppedPng(png, left, top, width, height); part && !part->empty())
          url = "data:image/png;base64," + CefBase64Encode(part->data(), part->size()).ToString();
      }
      CefPostTask(TID_UI, base::BindOnce([](std::function<void(std::string)> done, std::string url) { done(std::move(url)); }, std::move(done), std::move(url)));
    }, done, std::move(json), left, top, part_width, part_height));
  };
  slot->capture = slot->page->GetHost()->ExecuteDevToolsMethod(0, "Page.captureScreenshot", params);
  if (!slot->capture) { auto failed = std::move(slot->captured); slot->captured = nullptr; failed(""); return; }
  // A picture that does not come in time is given up: the Zap is saved without its scatter.
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<BoostSlot> weak, int id) {
    const auto slot = weak.lock();
    if (!slot || slot->capture != id || !slot->captured) return;
    auto late = std::move(slot->captured); slot->captured = nullptr; slot->capture = 0; late("");
  }, std::weak_ptr<BoostSlot>(slot), slot->capture), 1500);
}

void SetBoostPickItems(AppSession& session, int browser_id, std::vector<std::string> picks, std::vector<std::string> labels) {
  const auto found = session.boost_slots.find(browser_id);
  if (found == session.boost_slots.end()) return;
  found->second->pick_items = std::move(picks); found->second->pick_labels = std::move(labels);
}

void PlayBoostScatter(AppSession& session, int browser_id, std::string script) {
  const auto found = session.boost_slots.find(browser_id);
  if (found != session.boost_slots.end()) found->second->scatter = std::move(script);
}
}  // namespace red
