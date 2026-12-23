// Easel boards on disk (easels/easel_store.h) and their addresses (trust_policy.h).
#include "easels/easel_store.h"
#include "trust_policy.h"
#include <windows.h>
#include <chrono>
#include <cstdio>
#include <fstream>

namespace fs = std::filesystem;
namespace {
int failures = 0;
void Check(bool passed, const char* name) { if (!passed) { ++failures; std::fprintf(stderr, "FAIL: %s\n", name); } }
}

int main() {
  wchar_t base[MAX_PATH]{};
  GetTempPathW(MAX_PATH, base);
  const auto root = fs::path(base) / (L"sol-easel-test-" + std::to_wstring(GetCurrentProcessId()));
  std::error_code ignored;
  fs::remove_all(root, ignored);
  const red::EaselStore store(root / L"Easels");
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  constexpr int64_t kDay = 24 * 3600 * 1000;

  Check(store.List(now).empty(), "no folder: no boards");
  const auto id = store.Create("  Trip\n\"to\" \\ Lviv  ", now);
  Check(red::ValidEaselId(id), "a created board has a valid id");
  auto board = store.Load(id);
  Check(board && board->json.empty() && board->info.revision == 0 && board->info.title == "Trip \"to\" \\ Lviv", "a new board loads, its name survives quoting");

  red::EaselInfo saved;
  const std::string document = "{\"version\":1,\"items\":[{\"type\":\"text\",\"text\":\"a\\nb\"}]}";
  Check(store.Save(id, 0, "Trip", document, now + 5, saved) == 0 && saved.revision == 1 && saved.updated_at == now + 5, "saving moves the revision");
  board = store.Load(id);
  Check(board && board->json == document && board->info.title == "Trip", "the document comes back unchanged");
  Check(store.Save(id, 0, "Old", "{\"items\":[]}", now, saved) == 409 && store.Load(id)->json == document, "a stale copy does not overwrite");
  Check(store.Save(id, 1, "x", "{\"items\":1}", now, saved) == 400 && store.Save(id, 1, "x", "nonsense", now, saved) == 400, "only board documents are saved");
  Check(store.Save(id, 1, "x", std::string(red::kMaxEaselDocument + 1, ' '), now, saved) == 413, "a huge document is refused");
  Check(store.Load(id)->json == document && store.Load(id)->info.revision == 1, "refused saves change nothing");

  int code = 0;
  const std::string png("\x89PNG\r\n\x1a\nrest", 12);
  const auto used = store.AddPicture(id, png, code);
  Check(code == 0 && red::ValidEaselPictureId(used), "a picture is stored");
  const auto unused = store.AddPicture(id, std::string("\xff\xd8\xff\xe0jpeg", 8), code);
  auto picture = store.Picture(id, used);
  Check(picture && picture->mime == "image/png" && picture->bytes == png, "a picture comes back with its type");
  Check(store.Picture(id, unused) && store.Picture(id, unused)->mime == "image/jpeg", "the type follows the bytes");
  Check(store.AddPicture(id, "<svg xmlns='http://www.w3.org/2000/svg'/>", code).empty() && code == 415, "SVG is not a picture");
  Check(store.AddPicture("00000000-0000-4000-8000-000000000000", png, code).empty() && code == 404, "no pictures without a board");
  Check(!store.Picture(id, "../board.json") && !store.Picture("..", used) && !store.Load("../" + id), "ids never become paths");

  Check(store.Save(id, 1, "Trip", "{\"items\":[{\"picture\":\"" + used + "\"}]}", now, saved) == 0, "the document names a picture");
  Check(store.DropUnusedPictures(id, now, kDay) == 0 && store.Picture(id, unused), "a fresh unused picture stays for undo");
  Check(store.DropUnusedPictures(id, now + 2 * kDay, kDay) == 1 && !store.Picture(id, unused) && store.Picture(id, used), "an old unused one goes, a used one stays");

  const auto waiting = store.AddPicture(id, png, code);
  Check(store.AddCard(id, waiting, "{\"picture\":\"" + waiting + "\"}") && store.Cards(id).size() == 1, "a captured card waits for its board");
  Check(store.DropUnusedPictures(id, now + 90 * kDay, kDay) == 0 && !store.DropPicture(id, waiting), "a waiting card keeps its picture");
  Check(store.DropCard(id, waiting) && store.Cards(id).empty() && store.DropPicture(id, waiting) && !store.Picture(id, waiting), "a taken card is gone, its picture can go");
  Check(!store.DropPicture(id, used) && store.Picture(id, used), "a picture on the board stays");
  Check(!store.AddCard(id, "../x", "{}") && !store.AddCard("00000000-0000-4000-8000-000000000000", used, "{}"), "cards need a board and a picture id");

  const auto second = store.Create("", now + 50);
  auto list = store.List(now);
  Check(list.size() == 2 && list[0].id == second && list[1].title == "Trip", "newest first");
  Check(store.Delete(id) && store.List(now).size() == 1 && !store.Load(id), "a deleted board leaves the list");
  Check(store.Save(id, 2, "x", "{\"items\":[]}", now, saved) == 404, "a deleted board cannot be saved");
  Check(store.Restore(id) && store.Load(id) && store.Picture(id, used), "Undo brings it back with its pictures");
  Check(!store.Restore(id), "nothing to restore twice");
  Check(store.Delete(id), "deleted again");
  store.List(now + (red::kEaselTrashDays - 1) * kDay);
  Check(store.Restore(id) && store.Delete(id), "kept during the grace period");
  store.List(now + (red::kEaselTrashDays + 1) * kDay);
  Check(!store.Restore(id), "erased after it");
  fs::create_directories(root / L"Easels" / L"notes", ignored);
  { std::ofstream broken(root / L"Easels" / fs::path(second) / L"board.json", std::ios::binary | std::ios::trunc); broken << "broken"; }
  Check(store.List(now).empty() && !store.Load(second), "foreign folders and broken boards are not listed");

  Check(red::CleanEaselTitle(std::string(119, 'a') + "\xD0\x96").size() == 119, "a long name is cut between characters");
  const auto url = red::EaselUrl(id);
  Check(red::EaselIdFromUrl(url) == id && red::IsInternalPageUrl(url), "a board's address carries its id");
  for (const auto& bad : {"sol://ui/easel/" + id, "sol://ui/easel/" + id + ".html?x=1", "sol://ui/easel/" + id + ".html#x", "sol://evil/easel/" + id + ".html",
                          std::string("sol://ui/easel/../index.html"), "sol://ui/easel/" + std::string(36, 'z') + ".html", "https://ui/easel/" + id + ".html"})
    Check(red::EaselIdFromUrl(bad).empty() && !red::IsInternalPageUrl(bad), "only the exact board address is internal");
  Check(red::InternalPageForAddress("sol://easels") == red::kEaselsUrl && red::ShownAddress(red::kEaselsUrl) == "sol://easels", "the list has a short address");
  fs::remove_all(root, ignored);
  if (!failures) std::puts("easel store tests passed");
  return failures ? 1 : 0;
}
