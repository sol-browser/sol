#include "windows/boost_library.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>
#include "app/session.h"
#include "include/cef_parser.h"
#include "interface_strings.h"
#include "site/site_settings.h"
#include "windows/boost_window.h"
#include "windows/boosts.h"
#include "windows/embedded_content.h"
#include "workspace/controller.h"

namespace red {
namespace {
class FileChosen final : public CefRunFileDialogCallback {
 public:
  explicit FileChosen(std::function<void(const std::vector<CefString>&)> done) : done_(std::move(done)) {}
  void OnFileDialogDismissed(const std::vector<CefString>& paths) override { done_(paths); }
 private:
  std::function<void(const std::vector<CefString>&)> done_;
  IMPLEMENT_REFCOUNTING(FileChosen);
};

// Every Boost, sorted by name and then site (Zen's order).
std::string List(const BoostStore& store) {
  struct Row { std::string host; const BoostEntry* entry; bool active; };
  std::vector<Row> rows;
  for (const auto& [host, site] : store.All())
    for (const auto& entry : site.boosts) rows.push_back({host, &entry, entry.id == site.active});
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    return a.entry->name != b.entry->name ? a.entry->name < b.entry->name : a.host < b.host;
  });
  auto list = CefListValue::Create();
  for (const auto& row : rows) {
    auto item = CefDictionaryValue::Create();
    const auto& boost = row.entry->boost;
    item->SetString("host", row.host); item->SetString("id", row.entry->id); item->SetString("name", row.entry->name);
    item->SetBool("active", row.active);
    // What the Boost changes, for the row's second line.
    item->SetInt("zaps", static_cast<int>(boost.zaps.size())); item->SetInt("focus", static_cast<int>(boost.focus.size()));
    item->SetBool("css", !boost.css.empty()); item->SetBool("color", boost.color && (boost.look.tint || boost.look.tint2 || boost.look.dark ||
        boost.look.brightness || boost.look.contrast || boost.look.saturation));
    item->SetBool("font", boost.look.font != 0 || boost.look.size != 0 || boost.look.caps != 0);
    list->SetDictionary(list->GetSize(), item);
  }
  auto root = CefDictionaryValue::Create(); root->SetList("boosts", list);
  auto value = CefValue::Create(); value->SetDictionary(root);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT);
}

// The editor of a Boost of |host| would show (and save) an outdated Boost: it closes, as Zen's does when
// the active Boost changes.
void CloseEditorOf(const std::shared_ptr<State>& state, const std::string& host) {
  if (state->boost_window && state->boost_window->host() == host) state->boost_window->Close();
}

long long Now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

void SaveBoostFile(CefRefPtr<CefBrowser> dialog, const std::string& host, const BoostEntry& entry,
                   std::function<void(bool, std::string)> done) {
  if (!dialog) { done(false, "Open a tab to save files"); return; }
  auto root = CefDictionaryValue::Create();
  root->SetString("format", "sol-boost"); root->SetInt("version", 1);
  root->SetString("name", entry.name); root->SetString("host", host); root->SetDictionary("boost", WriteBoost(entry.boost));
  auto value = CefValue::Create(); value->SetDictionary(root);
  auto text = std::make_shared<std::string>(CefWriteJSON(value, JSON_WRITER_PRETTY_PRINT).ToString());
  // The name as a file name: Windows' reserved characters and names left out (Zen's export does the same).
  std::string file;
  for (const char c : entry.name) if (!std::strchr("/\\?<>:*|\"", c) && static_cast<unsigned char>(c) >= 0x20) file += c;
  if (file.empty() || file.find_first_not_of('.') == std::string::npos) file = "Boost";
  dialog->GetHost()->RunFileDialog(FILE_DIALOG_SAVE, "Save Boost", CefString(file + ".json"), {".json"},
      new FileChosen([done, text](const std::vector<CefString>& paths) {
        if (paths.size() != 1) { done(false, ""); return; }
        std::ofstream out(std::filesystem::path(paths[0].ToWString()), std::ios::binary | std::ios::trunc);
        out << *text;
        if (!out) { done(false, "Could not save the Boost"); return; }
        done(true, "");
      }));
}

void BoostToast(const std::shared_ptr<State>& state, bool saved) {
  // Sol's one toast style (EmbeddedContent::Notify), in the browser window.
  if (!state || !state->embedded) return;
  const auto locale = state->session ? state->session->interface_locale : "en";
  state->embedded->Notify("copy", CefString(InterfaceText(locale, saved ? InterfaceMessage::WindowBoostSaved : InterfaceMessage::WindowBoostLoaded)).ToWString());
}

bool HandleBoostLibrary(const std::shared_ptr<State>& state, const std::string& method, CefRefPtr<CefDictionaryValue> data,
                        bool persistent, CefRefPtr<CefMessageRouterBrowserSide::Callback> callback) {
  if (!method.starts_with("library.boost") && method != "library.getBoosts") return false;
  if (!state->library_open || !state->session || !state->session->boosts) { callback->Failure(409, "The Library is closed"); return true; }
  auto& store = *state->session->boosts;
  if (method == "library.getBoosts") {
    if (persistent || data->GetSize() != 1) { callback->Failure(400, "Invalid Boosts request"); return true; }
    callback->Success(List(store)); return true;
  }
  // Every other command names one Boost.
  if (persistent || data->GetSize() != 3 || data->GetType("host") != VTYPE_STRING || data->GetType("id") != VTYPE_STRING) {
    callback->Failure(400, "Invalid Boosts request"); return true;
  }
  const auto host = data->GetString("host").ToString(), id = data->GetString("id").ToString();
  const auto* entry = store.Find(host, id);
  if (!entry) { callback->Failure(404, "This Boost no longer exists"); return true; }
  const auto saved = [&] {
    if (const auto failure = SaveBoosts(*state->session); !failure.empty()) { callback->Failure(500, failure); return false; }
    RefreshBoosts(*state->session);
    return true;
  };
  if (method == "library.boostToggle") {
    store.ToggleActive(host, id); CloseEditorOf(state, host);
    if (saved()) callback->Success(List(store));
    return true;
  }
  if (method == "library.boostDelete") {
    CloseEditorOf(state, host); store.Remove(host, id);
    if (saved()) callback->Success(List(store));
    return true;
  }
  if (method == "library.boostExport") {
    SaveBoostFile(state->content, host, *entry, [weak = std::weak_ptr<State>(state), callback](bool written, std::string error) {
      const auto state = weak.lock();
      if (!state || !state->session || !state->session->boosts) return;
      if (!error.empty()) { callback->Failure(500, error); return; }
      if (written) BoostToast(state, true);
      callback->Success(List(*state->session->boosts));
    });
    return true;
  }
  if (method == "library.boostEdit") {
    // The Library closes so the page shows; the site opens in a new tab unless it is already on screen.
    if (state->workspace) state->workspace->SetLibraryOpen(false);
    if (state->content && BoostKeyFromOrigin(SiteOrigin(state->content)) == host) {
      ShowBoostEditor(state, state->content, id);
    } else {
      state->boost_pending_edit = host + "/" + id; state->boost_pending_since = Now();
      if (state->workspace) state->workspace->OpenLink("https://" + host + "/", true);
    }
    callback->Success(List(store)); return true;
  }
  callback->Failure(400, "Unsupported Boosts command"); return true;
}

void OpenPendingBoostEditor(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page) {
  if (state->boost_pending_edit.empty() || !page || !state->content || !state->content->IsSame(page)) return;
  // Asked for a while ago (the site never loaded, or the person went elsewhere): forgotten.
  if (Now() - state->boost_pending_since > 60000) { state->boost_pending_edit.clear(); return; }
  const auto slash = state->boost_pending_edit.find('/');
  const auto host = state->boost_pending_edit.substr(0, slash), id = state->boost_pending_edit.substr(slash + 1);
  if (BoostKeyFromOrigin(SiteOrigin(page)) != host) return;
  state->boost_pending_edit.clear();
  ShowBoostEditor(state, page, id);
}
}  // namespace red
