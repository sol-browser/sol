#include "easels/easel_commands.h"

#include <chrono>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

#include "app/session.h"
#include "easels/easel_live.h"
#include "easels/easel_page.h"
#include "include/cef_parser.h"
#include "interface_strings.h"
#include "trust_policy.h"
#include "windows/embedded_content.h"
#include "workspace/controller.h"

namespace red {
namespace {
using Callback = CefRefPtr<CefMessageRouterBrowserSide::Callback>;
constexpr int64_t kUnusedPictureAge = 24 * 3600 * 1000;
constexpr std::string_view kPicturePath = "/easel-picture/";

class PathChosen final : public CefRunFileDialogCallback {
 public:
  explicit PathChosen(std::function<void(const std::vector<CefString>&)> done) : done_(std::move(done)) {}
  void OnFileDialogDismissed(const std::vector<CefString>& paths) override { done_(paths); }
 private:
  std::function<void(const std::vector<CefString>&)> done_;
  IMPLEMENT_REFCOUNTING(PathChosen);
};

int64_t Now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string Json(CefRefPtr<CefDictionaryValue> value) {
  auto root = CefValue::Create(); root->SetDictionary(value);
  return CefWriteJSON(root, JSON_WRITER_DEFAULT);
}
std::string Text(CefRefPtr<CefDictionaryValue> data, const char* key) {
  return data->GetType(key) == VTYPE_STRING ? data->GetString(key).ToString() : std::string{};
}
std::string Decoded(CefRefPtr<CefDictionaryValue> data) {
  if (data->GetType("data") != VTYPE_STRING) return {};
  const auto binary = CefBase64Decode(data->GetString("data"));
  if (!binary || !binary->GetSize()) return {};
  std::string bytes(binary->GetSize(), '\0');
  binary->GetData(bytes.data(), bytes.size(), 0);
  return bytes;
}
double Number(CefRefPtr<CefDictionaryValue> data, const char* key) {
  const auto type = data ? data->GetType(key) : VTYPE_INVALID;
  return type == VTYPE_INT ? data->GetInt(key) : type == VTYPE_DOUBLE ? data->GetDouble(key) : std::numeric_limits<double>::quiet_NaN();
}
EaselRegion Region(CefRefPtr<CefDictionaryValue> data) {
  const auto part = [&data](const char* key) { return data->GetType(key) == VTYPE_DICTIONARY ? data->GetDictionary(key) : nullptr; };
  const auto view = part("view"), scroll = part("scroll"), region = part("region");
  return {Text(data, "url"), Text(data, "profile"), Number(view, "w"), Number(view, "h"), Number(scroll, "x"), Number(scroll, "y"),
          Number(region, "x"), Number(region, "y"), Number(region, "w"), Number(region, "h")};
}
const char* Problem(int code) {
  switch (code) {
    case 404: return "This Easel is not on this computer";
    case 409: return "This Easel was changed in another tab";
    case 413: return "Too large";
    case 415: return "Not a supported picture";
    case 429: return "Another card is being updated";
    case 502: return "The page did not load";
    case 503: return "Not enough free memory";
    case 504: return "The page did not draw in time";
    case 400: return "Invalid Easel";
    default: return "Could not write to the profile folder";
  }
}

// Answers with a card's new picture, stored on the board.
std::function<void(EaselRegionPicture)> PictureReply(const std::shared_ptr<State>& state, const std::string& id, Callback callback) {
  return [weak = std::weak_ptr<State>(state), id, callback](EaselRegionPicture taken) {
    const auto state = weak.lock();
    if (!state) { callback->Failure(502, Problem(502)); return; }
    auto details = CefDictionaryValue::Create();
    details->SetInt("code", taken.code); details->SetInt("bytes", static_cast<int>(taken.png.size()));
    state->Record("easel_card_refreshed", details);
    int code = taken.code;
    const auto picture = code ? std::string{} : EaselStoreOf(*state).AddPicture(id, taken.png, code);
    if (code) { callback->Failure(code, code == 409 ? "The page led to another site" : code == 404 ? "The profile of this page is gone" : Problem(code)); return; }
    auto result = CefDictionaryValue::Create();
    result->SetString("picture", picture); result->SetString("title", taken.title); result->SetDouble("capturedAt", static_cast<double>(Now()));
    if (taken.media.at > 0) {
      auto media = CefDictionaryValue::Create();
      media->SetDouble("at", taken.media.at); media->SetDouble("duration", taken.media.duration); result->SetDictionary("media", media);
    }
    callback->Success(Json(result));
  };
}

bool LiveCommand(const std::shared_ptr<State>& state, int board, const std::string& id, const std::string& method, CefRefPtr<CefDictionaryValue> data, Callback callback) {
  if (method == "easel.liveStart" && (data->GetSize() == 6 || (data->GetSize() == 7 && data->GetType("media") == VTYPE_DICTIONARY))) {
    const auto region = Region(data);
    const auto saved = data->GetSize() == 7 ? data->GetDictionary("media") : nullptr;
    EaselMediaPlace media{Number(saved, "at"), Number(saved, "duration")};
    if (!(media.at > 0 && media.duration > media.at && media.duration <= 1e7)) media = {};
    if (!ValidEaselRegion(region)) { callback->Failure(400, Problem(400)); return true; }
    int code = 0;
    const int live = StartLiveEasel(state, board, region, media, code);
    if (code) { callback->Failure(code, code == 404 ? "The profile of this page is gone" : "Too many live cards"); return true; }
    auto result = CefDictionaryValue::Create(); result->SetInt("live", live);
    callback->Success(Json(result)); return true;
  }
  if (data->GetType("live") != VTYPE_INT) return false;
  const int live = data->GetInt("live");
  bool known = false;
  if (method == "easel.liveInput" && data->GetSize() == 3 && data->GetType("events") == VTYPE_LIST && data->GetList("events")->GetSize() <= 200)
    known = SendLiveEasel(board, live, data->GetList("events"));
  else if (method == "easel.liveMedia" && data->GetSize() == 3) known = LiveEaselMedia(board, live, Text(data, "action"));
  else if (method == "easel.liveStop" && data->GetSize() == 2) {
    if (!StopLiveEasel(board, live, PictureReply(state, id, callback))) callback->Failure(404, "This card is not live");
    return true;
  } else return false;
  if (known) callback->Success("{}"); else callback->Failure(404, "This card is not live");
  return true;
}

bool ListCommand(const std::shared_ptr<State>& state, const std::string& method, CefRefPtr<CefDictionaryValue> data, Callback callback) {
  const auto store = EaselStoreOf(*state);
  if (method == "easels.list" && data->GetSize() == 1) {
    auto boards = CefListValue::Create();
    for (const auto& board : store.List(Now())) {
      auto row = CefDictionaryValue::Create();
      row->SetString("id", board.id); row->SetString("title", board.title);
      row->SetDouble("updatedAt", static_cast<double>(board.updated_at));
      boards->SetDictionary(boards->GetSize(), row);
    }
    auto result = CefDictionaryValue::Create(); result->SetList("boards", boards);
    callback->Success(Json(result)); return true;
  }
  if (method == "easels.create" && data->GetSize() == 1) {
    if (OpenNewEasel(state)) callback->Success("{}"); else callback->Failure(500, Problem(500));
    return true;
  }
  const auto id = Text(data, "id");
  if (data->GetSize() != 2 || !ValidEaselId(id)) return false;
  if (method == "easels.open") {
    if (!store.Load(id)) { callback->Failure(404, Problem(404)); return true; }
    state->workspace->SetLibraryOpen(false);  // The board gets the window.
    state->workspace->OpenInternalAddress(EaselUrl(id));
  } else if (method == "easels.delete") {
    if (!store.Delete(id)) { callback->Failure(500, "Could not delete this Easel"); return true; }
  } else if (method == "easels.restore") {
    if (!store.Restore(id)) { callback->Failure(404, Problem(404)); return true; }
  } else return false;
  callback->Success("{}"); return true;
}

void Export(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> browser, const std::string& id, std::string content, Callback callback) {
  const auto board = EaselStoreOf(*state).Load(id);
  if (!board) { callback->Failure(404, Problem(404)); return; }
  // The name as a file name, without the characters Windows reserves.
  std::string file;
  for (const char c : board->info.title) if (!std::strchr("/\\?<>:*|\"", c)) file += c;
  if (file.find_first_not_of(". ") == std::string::npos) file = "Easel";
  const std::string type = content.starts_with("%PDF-") ? ".pdf" : ".png";
  const auto bytes = std::make_shared<std::string>(std::move(content));
  browser->GetHost()->RunFileDialog(FILE_DIALOG_SAVE, "", CefString(file + type), {type},
      new PathChosen([bytes, callback](const std::vector<CefString>& paths) {
        if (paths.size() != 1) { callback->Success("{\"saved\":false}"); return; }
        std::ofstream out(std::filesystem::path(paths[0].ToWString()), std::ios::binary | std::ios::trunc);
        out.write(bytes->data(), static_cast<std::streamsize>(bytes->size()));
        out.flush();
        if (out) callback->Success("{\"saved\":true}"); else callback->Failure(500, "Could not save the file");
      }));
}
}  // namespace

EaselStore EaselStoreOf(const State& state) { return EaselStore(state.profile / "BrowserData" / "Easels"); }

std::string NewEasel(const std::shared_ptr<State>& state) {
  return state->private_window ? std::string{} : EaselStoreOf(*state).Create("", Now());
}

bool OpenNewEasel(const std::shared_ptr<State>& state) {
  if (!state->workspace) return false;
  const auto id = NewEasel(state);
  if (id.empty()) return false;
  state->workspace->SetLibraryOpen(false);
  state->workspace->OpenInternalAddress(EaselUrl(id));
  return true;
}

std::optional<EaselPicture> EaselPictureForPath(const State& state, const std::string& path) {
  // Exactly "/easel-picture/<36>/<32>"; the store checks both ids.
  if (state.private_window || !path.starts_with(kPicturePath) || path.size() != kPicturePath.size() + 36 + 1 + 32 ||
      path[kPicturePath.size() + 36] != '/') return std::nullopt;
  return EaselStoreOf(state).Picture(path.substr(kPicturePath.size(), 36), path.substr(kPicturePath.size() + 37));
}

bool HandleEaselLibrary(const std::shared_ptr<State>& state, const std::string& method, CefRefPtr<CefDictionaryValue> data, bool persistent, Callback callback) {
  if (!method.starts_with("easels.")) return false;
  // Library is never open in private windows, which have no Easels.
  if (!state->workspace || state->private_window || !state->library_open || state->library_section != "easels") {
    callback->Failure(409, "The Library is closed"); return true;
  }
  if (persistent || !ListCommand(state, method, data, callback)) callback->Failure(400, "Invalid Easels request");
  return true;
}

bool HandleEaselCommand(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> browser, const std::string& url,
                        const std::string& method, CefRefPtr<CefDictionaryValue> data, Callback callback) {
  if (!state->workspace || !method.starts_with("easel")) return false;
  if (state->private_window) { callback->Failure(403, "Easels are not available in private windows"); return true; }
  if (url == kEaselsUrl) return ListCommand(state, method, data, callback);
  const std::string id(EaselIdFromUrl(url));
  if (id.empty()) return false;
  const auto store = EaselStoreOf(*state);
  if (method == "easel.load" && data->GetSize() == 1) {
    StopLiveEasels(browser->GetIdentifier());  // Of this page before it was loaded again.
    store.DropUnusedPictures(id, Now(), kUnusedPictureAge);
    const auto board = store.Load(id);
    if (!board) { callback->Failure(404, Problem(404)); return true; }
    auto result = CefDictionaryValue::Create();
    result->SetString("title", board->info.title); result->SetDouble("revision", static_cast<double>(board->info.revision));
    result->SetString("document", board->json);
    callback->Success(Json(result)); return true;
  }
  if (method == "easel.save" && data->GetSize() == 4 && data->GetType("title") == VTYPE_STRING && data->GetType("document") == VTYPE_STRING) {
    const auto type = data->GetType("revision");
    const double revision = type == VTYPE_INT ? data->GetInt("revision") : type == VTYPE_DOUBLE ? data->GetDouble("revision") : -1;
    if (revision < 0 || revision > 9007199254740991.0) { callback->Failure(400, Problem(400)); return true; }
    EaselInfo saved;
    if (const int code = store.Save(id, static_cast<int64_t>(revision), Text(data, "title"), Text(data, "document"), Now(), saved)) {
      callback->Failure(code, Problem(code)); return true;
    }
    auto result = CefDictionaryValue::Create(); result->SetDouble("revision", static_cast<double>(saved.revision));
    callback->Success(Json(result)); return true;
  }
  if (method == "easel.addPicture" && data->GetSize() == 2) {
    int code = 0;
    const auto picture = store.AddPicture(id, Decoded(data), code);
    if (code) { callback->Failure(code, Problem(code)); return true; }
    auto result = CefDictionaryValue::Create(); result->SetString("id", picture);
    callback->Success(Json(result)); return true;
  }
  if (method == "easel.openLink" && data->GetSize() == 2) {
    const auto link = Text(data, "url");
    if (link.size() > 4096 || !HasWebScheme(link)) { callback->Failure(400, "Not a web address"); return true; }
    state->workspace->OpenLink(link, true, [callback](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
      if (code) callback->Failure(code, error); else callback->Success("{}");
    });
    return true;
  }
  if (method == "easel.cards" && data->GetSize() == 1) {
    auto cards = CefListValue::Create();
    for (const auto& card : store.Cards(id)) cards->SetString(cards->GetSize(), card);
    auto result = CefDictionaryValue::Create(); result->SetList("cards", cards);
    callback->Success(Json(result)); return true;
  }
  if ((method == "easel.cardSaved" || method == "easel.dropPicture") && data->GetSize() == 2) {
    const auto picture = Text(data, "picture");
    if (!ValidEaselPictureId(picture)) return false;
    if (method == "easel.cardSaved") store.DropCard(id, picture); else store.DropPicture(id, picture);
    callback->Success("{}"); return true;
  }
  if (method == "easel.refreshCard" && data->GetSize() == 6) {
    const auto region = Region(data);
    if (!ValidEaselRegion(region)) { callback->Failure(400, Problem(400)); return true; }
    TakeEaselRegion(state, region, PictureReply(state, id, callback));
    return true;
  }
  if (method.starts_with("easel.live")) return LiveCommand(state, browser->GetIdentifier(), id, method, data, callback);
  if (method == "easel.showAll" && data->GetSize() == 1) {
    state->workspace->OpenEasels(); callback->Success("{}"); return true;
  }
  if (method == "easel.export" && data->GetSize() == 2) {
    auto file = Decoded(data);
    if (EaselPictureType(file) != "image/png" && !file.starts_with("%PDF-")) { callback->Failure(400, "Not a picture"); return true; }
    Export(state, browser, id, std::move(file), callback); return true;
  }
  return false;
}
}  // namespace red
