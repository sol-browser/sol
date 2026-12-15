#include "experiments/live_folders_probe.h"

#include <functional>
#include <string>
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "workspace/controller.h"

namespace red {
namespace {
using Step = std::function<void(const std::shared_ptr<State>&)>;
std::string Result(const std::string& repo, int number, const std::string& title, bool draft = false) {
  return "{\"number\":" + std::to_string(number) + ",\"hl_title\":\"" + title + "\",\"state\":\"open\",\"merged\":false,"
         "\"reviewable_state\":\"" + (draft ? "draft" : "ready") + "\",\"repo\":{\"repository\":{\"owner_login\":\"sol-probe\",\"name\":\"" + repo + "\"}}}";
}
std::string Page(bool logged_in, const std::string& results) {
  return "{\"payload\":{\"blackbirdSearchRoute\":{\"logged_in\":" + std::string(logged_in ? "true" : "false") + ",\"results\":[" + results + "]}}}";
}
void Fixture(State& s, std::string review, std::string mine) {
  s.live_github_fixture = {{"review", std::move(review)}, {"mine", std::move(mine)}};
}
void Record(const std::shared_ptr<State>& s, const char* check, bool pass, CefRefPtr<CefDictionaryValue> details = nullptr) {
  auto d = details ? details : CefDictionaryValue::Create();
  d->SetString("check", check); d->SetBool("pass", pass);
  s->Record("live_folders_check", d);
}
CefRefPtr<CefDictionaryValue> Request(const std::string& method) {
  auto r = CefDictionaryValue::Create(); r->SetString("method", method); return r;
}
// The live folder row of the snapshot, if any.
CefRefPtr<CefDictionaryValue> LiveFolder(const std::shared_ptr<State>& s, std::string* id = nullptr) {
  // Values from a CEF dictionary reference its data: the snapshot must outlive them.
  const auto snapshot = s->workspace->Snapshot();
  const auto nodes = snapshot->GetList("nodes");
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) {
    const auto n = nodes->GetDictionary(i);
    if (n->HasKey("liveFolder")) { if (id) *id = n->GetString("id"); return n->Copy(false); }
  }
  return nullptr;
}
CefRefPtr<CefDictionaryValue> Node(const std::shared_ptr<State>& s, const std::string& id) {
  const auto snapshot = s->workspace->Snapshot();
  const auto nodes = snapshot->GetList("nodes");
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) if (nodes->GetDictionary(i)->GetString("id") == id) return nodes->GetDictionary(i)->Copy(false);
  return nullptr;
}
// Waits up to ~5 s for |ready|, then runs |next| with whether it came.
void WaitFor(std::weak_ptr<State> weak, std::function<bool(const std::shared_ptr<State>&)> ready,
             std::function<void(const std::shared_ptr<State>&, bool)> next, int tries = 50) {
  const auto s = weak.lock();
  if (!s || !s->workspace) return;
  if (ready(s) || tries <= 0) { next(s, tries > 0); return; }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> w, std::function<bool(const std::shared_ptr<State>&)> r,
                                               std::function<void(const std::shared_ptr<State>&, bool)> n, int t) { WaitFor(w, r, n, t - 1); },
                                            weak, ready, next, tries), 100);
}
// What the sidebar draws (LiveFolderRows.tsx), reported by the shell as RED_LIVE:<json>.
void ReadSidebar(const std::shared_ptr<State>& s, const std::string& step) {
  const auto shell = s->browsers.find(s->shell_id.load());
  if (shell == s->browsers.end()) return;
  shell->second->GetMainFrame()->ExecuteJavaScript(
      // Waits (up to 2 s) for React to draw what the snapshot already says.
      "(async () => { const text = s => [...document.querySelectorAll(s)].map(n => n.textContent);"
      "const tabs = () => document.querySelectorAll('.live-heading-node ~ .tree-node[data-node-id]').length;"
      "for (let i = 0; i < 40 && ('" + step + "' === 'opened' ? tabs() < 1 : !document.querySelector('.live-item')); ++i)"
      " await new Promise(r => setTimeout(r, 50));"
      "console.info('RED_LIVE:' + JSON.stringify({ step: '" + step + "', heads: text('.live-heading'), items: text('.live-item .node-title'),"
      "drafts: document.querySelectorAll('.live-row[data-draft=\"true\"]').length, tabsInList: tabs(),"
      "rowIconX: document.querySelector('.live-item .node-icon')?.getBoundingClientRect().left ?? null,"
      "tabIconX: document.querySelector('.live-heading-node ~ .tree-node[data-node-id] .node-icon')?.getBoundingClientRect().left ?? null,"
      "githubGlyph: !!document.querySelector('.folder-icon[data-glyph=\"live-github\"]') })); })()", "", 0);
}
// Runs |script| in the docked sidebar's document (the shell), as the user's clicks would.
void InSidebar(const std::shared_ptr<State>& s, const std::string& script) {
  const auto shell = s->browsers.find(s->shell_id.load());
  if (shell != s->browsers.end()) shell->second->GetMainFrame()->ExecuteJavaScript(script, "", 0);
}
std::string Url(const std::string& repo, int number) { return "https://github.com/sol-probe/" + repo + "/pull/" + std::to_string(number); }
CefRefPtr<CefDictionaryValue> Row(CefRefPtr<CefDictionaryValue> folder, const std::string& key) {
  const auto rows = folder ? folder->GetDictionary("liveFolder")->GetList("rows") : nullptr;
  for (size_t i = 0; rows && i < rows->GetSize(); ++i) if (rows->GetDictionary(i)->GetString("key") == key) return rows->GetDictionary(i)->Copy(false);
  return nullptr;
}
bool Status(const std::shared_ptr<State>& s, const char* status, size_t rows) {
  const auto folder = LiveFolder(s);
  const auto live = folder ? folder->GetDictionary("liveFolder") : nullptr;
  return live && live->GetString("status") == status && !live->GetBool("loading") && live->GetList("rows")->GetSize() == rows;
}

void Convert(std::weak_ptr<State> weak, std::string folder, std::string tab) {
  const auto s = weak.lock(); if (!s) return;
  auto convert = Request("live.convert"); convert->SetString("id", folder);
  s->workspace->Handle(convert, [weak, folder, tab](int code, const std::string&, CefRefPtr<CefDictionaryValue>) {
    WaitFor(weak, [](const auto& s) { return !LiveFolder(s); }, [folder, tab, code](const auto& s, bool ok) {
      const auto node = Node(s, folder), page = Node(s, tab);
      Record(s, "convert_keeps_tabs", !code && ok && node && !node->HasKey("folderIcon") && page && page->GetString("parentId") == folder);
      s->Record("live_folders_probe_finished", CefDictionaryValue::Create());
    });
  });
}
void SignedOutAndFailure(std::weak_ptr<State> weak, std::string folder, std::string tab) {
  const auto s = weak.lock(); if (!s) return;
  Fixture(*s, Page(false, ""), Page(false, ""));
  auto refresh = Request("live.refresh"); refresh->SetString("id", folder);
  s->workspace->Handle(refresh, [weak, folder, tab](int, const std::string&, CefRefPtr<CefDictionaryValue>) {
    WaitFor(weak, [](const auto& s) { return Status(s, "signedOut", 0); }, [weak, folder, tab](const auto& s, bool ok) {
      Record(s, "signed_out_clears_rows", ok);
      s->live_github_fixture.clear();  // No answer at all: a failed refresh.
      auto again = Request("live.refresh"); again->SetString("id", folder);
      s->workspace->Handle(again, [weak, folder, tab](int, const std::string&, CefRefPtr<CefDictionaryValue>) {
        WaitFor(weak, [](const auto& s) { return Status(s, "failed", 0); }, [weak, folder, tab](const auto& s, bool ok) {
          Record(s, "failure_is_shown", ok);
          Convert(weak, folder, tab);
        });
      });
    });
  });
}
void NewRowAndLeave(std::weak_ptr<State> weak, std::string folder, std::string tab) {
  const auto s = weak.lock(); if (!s) return;
  // #12 (open in a tab) leaves the review list; #20 arrives.
  Fixture(*s, Page(true, Result("app", 7, "Draft work", true) + "," + Result("app", 20, "Brand new")), Page(true, Result("lib", 3, "Mine")));
  auto refresh = Request("live.refresh"); refresh->SetString("id", folder);
  s->workspace->Handle(refresh, [weak, folder, tab](int code, const std::string&, CefRefPtr<CefDictionaryValue>) {
    WaitFor(weak, [](const auto& s) { return Status(s, "ready", 3) && Row(LiveFolder(s), Url("app", 20)); }, [weak, folder, tab, code](const auto& s, bool ok) {
      const auto live = LiveFolder(s);
      const auto fresh = Row(live, Url("app", 20)), old = Row(live, Url("app", 7));
      const auto page = Node(s, tab);
      Record(s, "refresh_marks_new_rows", !code && ok && fresh && fresh->GetBool("isNew") && old && !old->GetBool("isNew"));
      Record(s, "left_pull_keeps_its_tab", page && page->GetString("parentId") == folder && !Row(live, Url("app", 12)));
      SignedOutAndFailure(weak, folder, tab);
    });
  });
}
// Unloading the pull request's tab (the sidebar's "-") brings the row back; then it is opened again.
void UnloadReturnsRow(std::weak_ptr<State> weak, std::string folder, std::string tab) {
  const auto s = weak.lock(); if (!s) return;
  auto close = Request("tree.close"); close->SetString("id", tab);
  close->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
  s->workspace->Handle(close, [weak, folder, tab](int code, const std::string& error, CefRefPtr<CefDictionaryValue>) {
    WaitFor(weak, [tab](const auto& s) { const auto row = Row(LiveFolder(s), Url("app", 12)); return !Node(s, tab) && row && !row->HasKey("tabId"); },
            [weak, folder, code, error](const auto& s, bool ok) {
      auto details = CefDictionaryValue::Create(); details->SetInt("code", code); details->SetString("error", error);
      Record(s, "unload_returns_row", !code && ok, details);
      auto open = Request("live.open"); open->SetString("id", folder); open->SetString("key", Url("app", 12));
      s->workspace->Handle(open, [weak, folder](int, const std::string&, CefRefPtr<CefDictionaryValue>) {
        WaitFor(weak, [](const auto& s) { const auto row = Row(LiveFolder(s), Url("app", 12)); return row && row->HasKey("tabId"); },
                [weak, folder](const auto& s, bool) {
          const auto row = Row(LiveFolder(s), Url("app", 12));
          NewRowAndLeave(weak, folder, row ? row->GetString("tabId").ToString() : "");
        });
      });
    });
  });
}
void OpenRow(std::weak_ptr<State> weak, std::string folder) {
  const auto s = weak.lock(); if (!s) return;
  // The row's own button, through React and the shell's query route (not the controller directly).
  InSidebar(s, "(async () => { let b; for (let i = 0; i < 40 && !(b = document.querySelector('.live-item[data-live-key=\"" + Url("app", 12) +
                   "\"] .node-name')); ++i) await new Promise(r => setTimeout(r, 50));"
               "b?.click(); console.info('RED_LIVE:' + JSON.stringify({ step: 'click', found: !!b })); })()");
  const int code = 0;
  {
    WaitFor(weak, [](const auto& s) { const auto row = Row(LiveFolder(s), Url("app", 12)); return row && row->HasKey("tabId"); },
            [weak, folder, code](const auto& s, bool ok) {
      const auto row = Row(LiveFolder(s), Url("app", 12));
      const std::string tab = row ? row->GetString("tabId").ToString() : "";
      const auto page = Node(s, tab);
      auto details = CefDictionaryValue::Create();
      details->SetInt("code", code); details->SetBool("waited", ok); details->SetString("tab", tab);
      if (page) { details->SetString("parent", page->GetString("parentId")); details->SetString("url", page->GetString("url")); }
      details->SetString("active", s->workspace->Snapshot()->GetString("activeId"));
      if (const auto shown = Node(s, s->workspace->Snapshot()->GetString("activeId"))) {
        details->SetString("activeParent", shown->GetString("parentId")); details->SetString("activeUrl", shown->GetString("url"));
        details->SetBool("activePinned", shown->GetBool("pinned"));
      }
      details->SetString("folder", folder);
      Record(s, "open_makes_tab_in_folder", !code && ok && page && page->GetString("parentId") == folder &&
             page->GetString("url") == Url("app", 12) && s->workspace->Snapshot()->GetString("activeId") == tab, details);
      ReadSidebar(s, "opened");
      // A forged key opens nothing.
      auto forged = Request("live.open"); forged->SetString("id", folder); forged->SetString("key", "https://example.com/");
      s->workspace->Handle(forged, [weak, folder, tab](int forged_code, const std::string&, CefRefPtr<CefDictionaryValue>) {
        if (const auto st = weak.lock()) Record(st, "unknown_key_refused", forged_code == 404);
        // After the sidebar was read (ReadSidebar waits up to 2 s), the lists change.
        CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> w, std::string f, std::string t) { UnloadReturnsRow(w, f, t); },
                                                  weak, folder, tab), 2500);
      });
    });
  }
}
void Start(std::weak_ptr<State> weak) {
  const auto s = weak.lock(); if (!s || !s->workspace) return;
  Fixture(*s, Page(true, Result("app", 12, "Fix <em>sidebar</em> &amp; peek") + "," + Result("app", 7, "Draft work", true)),
          Page(true, Result("lib", 3, "Mine")));
  // As the sidebar menu sends it: the shell's query route, which checks the method allowlist.
  InSidebar(s, "window.cefQuery({ request: JSON.stringify({ method: 'live.create', title: 'Pull Requests' }), persistent: false,"
               " onSuccess: () => console.info('RED_LIVE:' + JSON.stringify({ step: 'create', code: 0 })),"
               " onFailure: (code, message) => console.info('RED_LIVE:' + JSON.stringify({ step: 'create', code, message })) });");
  const int code = 0; const std::string error;
  {
    WaitFor(weak, [](const auto& s) { return Status(s, "ready", 3); }, [weak, code, error](const auto& s, bool ok) {
      std::string folder;
      const auto node = LiveFolder(s, &folder);
      const auto live = node ? node->GetDictionary("liveFolder") : nullptr;
      const auto first = Row(node, Url("app", 12)), draft = Row(node, Url("app", 7)), mine = Row(node, Url("lib", 3));
      auto details = CefDictionaryValue::Create();
      if (first) details->SetString("title", first->GetString("title"));
      if (live) details->SetDictionary("live", live->Copy(false));
      details->SetBool("folder", node != nullptr);
      details->SetInt("code", code); details->SetString("error", error);
      Record(s, "create_fills_rows", !code && ok && live && live->GetInt("reviewCount") == 2 && first && draft && mine &&
             first->GetString("title") == "Fix sidebar & peek" && first->GetString("group") == "review" &&
             draft->GetBool("draft") && mine->GetString("group") == "mine" && !first->GetBool("isNew") &&
             node->GetString("folderIcon") == "live-github", details);
      ReadSidebar(s, "filled");
      // Collapse, then expand while the shell watches: the folder's rows must animate like tabs.
      auto collapse = Request("tree.expand"); collapse->SetString("id", folder); collapse->SetBool("value", false);
      collapse->SetDouble("expectedRevision", s->workspace->Snapshot()->GetDouble("treeRevision"));
      s->workspace->Handle(collapse, [weak, folder](int, const std::string&, CefRefPtr<CefDictionaryValue>) {
        CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> w, std::string f) {
          const auto st = w.lock(); if (!st) return;
          InSidebar(st, "(async () => { let seen = 0; for (let i = 0; i < 80 && !seen; ++i) {"
                        " seen = [...document.querySelectorAll('.live-item > .tree-row, .live-heading')].filter(r => r.getAnimations().length).length;"
                        " if (!seen) await new Promise(r => setTimeout(r, 15)); }"
                        " console.info('RED_LIVE:' + JSON.stringify({ step: 'animated', rows: seen })); })()");
          auto expand = Request("tree.expand"); expand->SetString("id", f); expand->SetBool("value", true);
          expand->SetDouble("expectedRevision", st->workspace->Snapshot()->GetDouble("treeRevision"));
          st->workspace->Handle(expand, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
        }, weak, folder), 700);
      });
      auto second = Request("live.create"); second->SetString("title", "Again");
      s->workspace->Handle(second, [weak, folder](int again, const std::string& why, CefRefPtr<CefDictionaryValue>) {
        const auto st = weak.lock(); if (!st) return;
        auto d = CefDictionaryValue::Create(); d->SetString("error", why);
        Record(st, "one_live_folder_per_space", again == 409 && why == "This Space already has a Live Folder", d);
        auto glyph = Request("tree.setFolderIcon"); glyph->SetString("id", folder); glyph->SetString("icon", "star");
        glyph->SetDouble("expectedRevision", st->workspace->Snapshot()->GetDouble("treeRevision"));
        st->workspace->Handle(glyph, [weak, folder](int icon_code, const std::string&, CefRefPtr<CefDictionaryValue>) {
          if (const auto s2 = weak.lock()) Record(s2, "glyph_is_reserved", icon_code == 409);
          OpenRow(weak, folder);
        });
      });
    });
  }
}
}  // namespace

void OnLiveFoldersProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser>) {
  if (!state || !state->probe || !state->live_folders_probe || state->live_folders_started || !state->workspace) return;
  state->live_folders_started = true;
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) { Start(weak); }, std::weak_ptr<State>(state)), 500);
}
}  // namespace red
