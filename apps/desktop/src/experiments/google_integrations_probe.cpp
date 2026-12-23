#include "experiments/google_integrations_probe.h"
#include "integrations/live_reader.h"
#include "experiments/shell_capture.h"
#include "integrations/recent_documents.h"
#include "app/browsing_profiles.h"
#include "integrations/integration_previews.h"
#include "windows/panel_popup.h"
#include "windows/command_actions.h"
#include "workspace/controller.h"
#include "include/wrapper/cef_stream_resource_handler.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include <cstdio>
#include <cstring>
#include <ctime>
#include "include/cef_parser.h"
namespace red {
namespace {
constexpr char kMail[]="https://mail.google.com/mail/u/0/?sol-owned-integration-fixture=1#inbox";
constexpr char kReadMail[]="https://mail.google.com/mail/u/0/?sol-owned-integration-inbox=recent#inbox";
constexpr char kSearchMail[]="https://mail.google.com/mail/u/0/?sol-owned-integration-search=1#search/in%3Ainbox+is%3Aunread+newer_than%3A7d";
constexpr char kSecondInbox[]="https://mail.google.com/mail/u/1/?sol-owned-integration-inbox=1#inbox";
constexpr char kEmptySearch[]="https://mail.google.com/mail/u/1/?sol-owned-integration-empty=1#search/in%3Ainbox+is%3Aunread+newer_than%3A7d";
constexpr char kRecentSearch[]="https://mail.google.com/mail/u/1/?sol-owned-integration-recent=1#search/in%3Ainbox";
constexpr char kRecentSearchDefault[]="https://mail.google.com/mail/u/0/?sol-owned-integration-recent=1#search/in%3Ainbox";
constexpr char kCalendar[]="https://calendar.google.com/calendar/u/0/r/day?sol-owned-integration-fixture=1";
constexpr char kWhatsAppHtml[]=R"HTML(<!doctype html><title>WhatsApp</title>
<script>setTimeout(() => document.title = '(3) WhatsApp', 100)</script>)HTML";
constexpr char kMailHtml[]=R"HTML(<!doctype html><html><title>Owned Gmail fixture</title><main role="main"><button gh="cm">Compose</button><table role="grid" class="F"><tbody>
<tr class="zA zE" data-legacy-thread-id="1234567890abcdef"><td class="yW"><span class="zF">Owned sender</span></td><td><span class="bog">Owned unread thread</span></td><td class="xW"><span title="Monday 10:00">10:00</span></td></tr>
<tr class="zA" data-legacy-thread-id="abcdef1234567890"><td><span class="bog">Read thread excluded</span></td></tr>
<tr class="zA zE" style="display:none" data-legacy-thread-id="1122334455667788"><td><span class="bog">Hidden thread excluded</span></td></tr>
<tr class="zA zE" data-legacy-thread-id="javascript:alert(1)"><td><span class="bog">Bad token excluded</span></td></tr>
</tbody></table></main></html>)HTML";
constexpr char kSearchMailHtml[]=R"HTML(<!doctype html><title>Owned cross-category Gmail search</title>
<input name="q" value="in:inbox is:unread newer_than:7d"><main role="main"><table role="grid"><tbody>
<tr class="zA zE" data-legacy-thread-id="1234567890abcd01"><td><span class="bog">Owned primary thread</span></td></tr>
<tr class="zA zE" data-legacy-thread-id="1234567890abcd02"><td><span class="bog">Owned updates thread</span></td></tr>
<tr class="zA zE" data-legacy-thread-id="1234567890abcd03"><td><span class="bog">Owned promotions thread</span></td></tr>
</tbody></table></main>)HTML";
constexpr char kReadMailHtml[]=R"HTML(<!doctype html><title>Owned read Gmail fixture</title><main role="main">
<button gh="cm">Compose</button><table role="grid" class="F"><tbody>
<tr class="zA" data-legacy-thread-id="abcdef1234567890"><td class="yW"><span class="zG">Owned sender</span></td>
<td><span class="bog">Owned recent thread</span><span class="y2">Private preview excluded</span></td></tr>
</tbody></table></main>)HTML";
constexpr char kEmptySearchHtml[]=R"HTML(<!doctype html><title>Owned empty Gmail search</title>
<input name="q" value="in:inbox is:unread newer_than:7d"><main role="main"><table role="grid"></table></main>)HTML";
constexpr char kRecentSearchHtml[]=R"HTML(<!doctype html><title>Owned recent Gmail search</title>
<input name="q" value="in:inbox"><main role="main"><table role="grid"><tbody>
<tr class="zA" data-legacy-thread-id="abcdef1234567890"><td><span class="bog">Owned read updates thread</span></td></tr>
</tbody></table></main>)HTML";
constexpr char kCalendarHtml[]=R"HTML(<!doctype html><html><meta charset="utf-8"><title>Owned calendar fixture</title><main role="main"><div role="grid">
<button data-eventid="owned_event_1" aria-label="10:00 AM – 11:15 AM, Owned meeting"><a href="https://meet.google.com/abc-defg-hij">Join</a></button>
<button data-eventid="owned_event_2" aria-label="Owned second event at 14:00"><a href="https://meet.google.com.evil.test/fake">Spoofed join excluded</a></button>
<button data-eventid="owned_event_3" aria-label="Робоча зустріч, з 18:30 до 19:15">Робоча зустріч</button>
</div></main></html>)HTML";
bool Enabled(const std::shared_ptr<State>& state) {
  return state && state->probe && state->google_integrations_probe && state->profile.filename()==L"profile" &&
      state->profile.parent_path().filename().wstring().starts_with(L"google-integrations-fixture-") &&
      state->profile.parent_path().parent_path().filename()==L"artifacts";
}
class Fixture final : public CefResourceRequestHandler {
 public:
  explicit Fixture(const char* html):html_(html){}
  CefRefPtr<CefResourceHandler> GetResourceHandler(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,CefRefPtr<CefRequest>) override {
    CefResponse::HeaderMap headers;
    // Only these owned documents use scripts for simulated website updates.
    headers.emplace("Content-Security-Policy",html_==kWhatsAppHtml ?
      "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; base-uri 'none'" :
      "default-src 'none'; style-src 'unsafe-inline'; base-uri 'none'");
    return new CefStreamResourceHandler(200,"OK","text/html",headers,CefStreamReader::CreateForData(const_cast<char*>(html_),std::strlen(html_)));
  }
 private:
  const char* html_;
  IMPLEMENT_REFCOUNTING(Fixture);
};
void Hold(std::shared_ptr<LiveRead> read) { CefPostDelayedTask(TID_UI,base::BindOnce([](std::shared_ptr<LiveRead>){},std::move(read)),2700); }
void Record(const std::shared_ptr<State>& state,const char* event,bool passed) {
  auto details=CefDictionaryValue::Create();details->SetBool("passed",passed);state->Record(event,details);
  state->google_integrations_checks=state->google_integrations_checks&&passed;
}
void Pin(const std::shared_ptr<State>& state, const std::string& node, WorkspaceController::Reply done) {
  auto command=CefDictionaryValue::Create();command->SetString("method","tree.pin");command->SetString("id",node);
  command->SetBool("value",true);command->SetDouble("expectedRevision",state->workspace->Snapshot()->GetDouble("treeRevision"));
  state->workspace->Handle(command,std::move(done));
}
constexpr char kOwnedMeeting[] = "https://meet.google.com/abc-defg-hij";
constexpr char kNotionHome[] = "https://app.notion.com/";
constexpr char kNotionPage[] = "https://app.notion.com/11111111111141118111111111111111";
constexpr char kNotionEditor[] = "https://app.notion.com/new";
constexpr char kAgenda[] = "https://calendar.google.com/calendar/u/0/r";
constexpr char kEditor[] = "https://calendar.google.com/calendar/u/0/r/eventedit";
void PreviewFavorite(const std::shared_ptr<State>& s, const std::string& node, size_t count);

void CheckCalendarRefresh(std::weak_ptr<State> weak, int revision, bool moved, int attempts) {
  const auto s = weak.lock();
  if (!s || !s->workspace) return;
  const auto cache = s->workspace->integration_previews();
  const auto calendar = cache ? cache->Cached(kAgenda) : nullptr;
  if (!calendar || calendar->GetInt("revision") == revision) {
    if (attempts > 0) CefPostDelayedTask(TID_UI, base::BindOnce(
        &CheckCalendarRefresh, weak, revision, moved, attempts - 1), 100);
    return;
  }
  const auto items = calendar->GetList("items");
  const auto row = items && items->GetSize() ? items->GetDictionary(0) : nullptr;
  const auto snapshot = s->workspace->Snapshot();
  const bool ok = row && row->GetString("join") == kOwnedMeeting &&
      row->GetBool("reminderDismissed") != moved && snapshot->GetList("meetings") && snapshot->GetList("meetings")->GetSize() == (moved ? 2 : 1);
  Record(s, moved ? "calendar_rescheduled_visible" : "calendar_dismiss_survives_refresh", ok);
  if (!ok) return;
  if (!moved) {
    // Simulate the same event at a different time on the next real day-view read.
    row->SetDouble("startAt", row->GetDouble("startAt") - 60000);
    cache->RefreshIfOlder(kAgenda, std::chrono::seconds(0));
    CefPostDelayedTask(TID_UI, base::BindOnce(
        &CheckCalendarRefresh, weak, calendar->GetInt("revision"), true, 50), 100);
    return;
  }
  const auto meeting = snapshot->GetList("meetings")->GetDictionary(0);
  PreviewFavorite(s, meeting->GetString("id"), snapshot->GetList("nodes")->GetSize());
}
void CheckDismissal(std::weak_ptr<State> weak, int attempts) {
  const auto s = weak.lock();
  if (!s || !s->workspace) return;
  const auto snapshot = s->workspace->Snapshot();
  const auto cache = s->workspace->integration_previews();
  const auto calendar = cache ? cache->Cached("https://calendar.google.com/calendar/u/0/r") : nullptr;
  const auto rows = calendar ? calendar->GetList("items") : nullptr;
  const bool hidden = snapshot->GetList("meetings") && snapshot->GetList("meetings")->GetSize() == 1 &&
      snapshot->GetList("meetings")->GetDictionary(0)->GetBool("tileOnly") && rows && rows->GetSize() == 3 &&
      rows->GetDictionary(0)->GetBool("reminderDismissed") &&
      rows->GetDictionary(0)->GetString("join") == kOwnedMeeting;
  if (!hidden && attempts > 0) {
    CefPostDelayedTask(TID_UI, base::BindOnce(&CheckDismissal, weak, attempts - 1), 100);
    return;
  }
  Record(s, "calendar_dismiss_keeps_agenda", hidden);
  if (hidden) {
    const auto row = rows->GetDictionary(0);
    row->SetDouble("startAt", row->GetDouble("fixtureStart"));
    row->SetDouble("endAt", row->GetDouble("fixtureStart") + 75 * 60000);
    cache->RefreshIfOlder(kAgenda, std::chrono::seconds(0));
    CefPostDelayedTask(TID_UI, base::BindOnce(
        &CheckCalendarRefresh, weak, calendar->GetInt("revision"), false, 50), 100);
  }
}
void CheckDestination(std::weak_ptr<State> weak, int browser_id, int attempts) {
  const auto s = weak.lock();
  if (!s || !s->workspace) return;
  const auto active = s->workspace->LiveBrowser(s->workspace->ActiveNode());
  const auto entry = active ? active->GetHost()->GetVisibleNavigationEntry() : nullptr;
  const bool ready = active && active->GetIdentifier() == browser_id && entry &&
      entry->GetURL() == kOwnedMeeting && entry->GetTitle() == "Owned meeting destination";
  if (!ready && attempts > 0) {
    CefPostDelayedTask(TID_UI, base::BindOnce(&CheckDestination, weak, browser_id, attempts - 1), 100);
    return;
  }
  Record(s, "calendar_join_destination", ready);
  const auto shell = s->browsers.find(s->shell_id);
  if (shell == s->browsers.end()) return;
  shell->second->GetMainFrame()->ExecuteJavaScript(
      "document.querySelector('.meeting-reminder button[aria-label]')?.click()", "", 0);
  CheckDismissal(weak, 20);
}
void CheckJoin(const std::shared_ptr<State>& s) {
  const auto cache = s->workspace->integration_previews();
  const auto calendar = cache ? cache->Cached("https://calendar.google.com/calendar/u/0/r") : nullptr;
  const auto shell = s->browsers.find(s->shell_id);
  if (!calendar || shell == s->browsers.end()) return;
  const auto items = calendar->GetList("items");
  const auto event = items && items->GetSize() ? items->GetDictionary(0) : nullptr;
  if (!event || event->GetString("join") != kOwnedMeeting) return;
  // Move the fixture into the join window regardless of the machine clock.
  const double now = static_cast<double>(std::time(nullptr)) * 1000;
  event->SetDouble("fixtureStart", event->GetDouble("startAt"));
  event->SetDouble("startAt", now + 300000);
  event->SetDouble("endAt", now + 900000);
  s->workspace->Refresh();
  const auto snapshot = s->workspace->Snapshot();
  const auto meetings = snapshot->GetList("meetings");
  const auto row = meetings && meetings->GetSize() ? meetings->GetDictionary(0) : nullptr;
  if (!row) return;
  auto stale = CefDictionaryValue::Create();
  stale->SetString("method", "integration.joinMeeting");
  stale->SetString("id", row->GetString("id"));
  stale->SetInt("index", row->GetInt("index"));
  stale->SetInt("revision", row->GetInt("revision") - 1);
  auto payload = CefValue::Create();
  payload->SetDictionary(stale);
  // Only a 409 from the stale selection should release the real React click.
  shell->second->GetMainFrame()->ExecuteJavaScript(
      "window.cefQuery({persistent:false,request:JSON.stringify(" + CefWriteJSON(payload, JSON_WRITER_DEFAULT).ToString() +
      "),onSuccess:()=>{},onFailure:async code=>{if(code!==409)return;"
      "for(let i=0;i<40;i++){const b=document.querySelector('.meeting-reminder .meeting-join');"
      "const tile=document.querySelector('.favorites .calendar-tile');"
      "const mail=document.querySelector('.integration-unread[data-provider=gmail]');"
      "if(b && b.getClientRects().length && !b.disabled && tile?.getClientRects().length && tile.textContent.trim() && mail?.getClientRects().length){b.click();return;}"
      "await new Promise(r=>setTimeout(r,50));}}})", "", 0);
}
void CheckNotionHistory(std::weak_ptr<State> weak, std::string node, int attempts) {
  const auto s = weak.lock();
  if (!s || !s->workspace) return;
  const auto profile = s->workspace->ProfileForNode(node);
  const bool cleared = profile && !profile->recent_documents.contains("app.notion.com") &&
      profile->recent_documents.contains("www.figma.com");
  if (!cleared && attempts > 0) {
    CefPostDelayedTask(TID_UI, base::BindOnce(&CheckNotionHistory, weak, node, attempts - 1), 100);
    return;
  }
  Record(s, "notion_revoke_only_this_host", cleared);
}
void ShowNotionCard(std::weak_ptr<State> weak, std::string node) {
  const auto s = weak.lock();
  if (!s || !s->workspace) return;
  const auto snapshot = s->workspace->Snapshot();
  PreviewFavorite(s, node, snapshot->GetList("nodes")->GetSize());
}
void ClickFavoritePreview(std::weak_ptr<State> weak, std::string node, size_t count, int attempts) {
  const auto s=weak.lock();
  if (!s) return;
  const auto panel=s->panel_popup->hover_panel();
  if (!panel || !panel->is_presented() || !panel->browser()) {
    if (attempts>0) CefPostDelayedTask(TID_UI,base::BindOnce(&ClickFavoritePreview,weak,node,count,attempts-1),100);
    else Record(s,"preview_opens_original_favorite",false);
    return;
  }
  if (attempts >= 0) {
    CefPostDelayedTask(TID_UI, base::BindOnce(&ClickFavoritePreview,weak,node,count,-1),250);
    return;
  }
  const auto frame=panel->browser()->GetMainFrame();
  const auto capture = CaptureShell(panel->browser(), s->evidence_directory /
      (s->workspace->SavedPreview(node) == kAgenda ? "calendar-card.png" : "notion-card.png"));
  CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefRegistration>) {}, capture), 500);
  const auto seed = s->workspace->DetachedSeed(node);
  if (seed && seed->url.starts_with(kNotionHome)) {
    const auto active = s->workspace->LiveBrowser(node);
    const auto url = active ? active->GetMainFrame()->GetURL().ToString() : std::string{};
    if (url == kNotionHome) {
      frame->ExecuteJavaScript(
          "setTimeout(()=>document.querySelector('.integration-figma-row[title=Newest]')?.click(),120)", frame->GetURL(), 0);
    } else if (url == kNotionPage) {
      frame->ExecuteJavaScript(
          "setTimeout(()=>document.querySelector('[data-action=createNotion]')?.click(),120)", frame->GetURL(), 0);
    } else if (url == kNotionEditor) {
      frame->ExecuteJavaScript(
          "setTimeout(()=>document.querySelector('.integration-source button:first-child')?.click(),120)", frame->GetURL(), 0);
      CheckNotionHistory(weak, node, 20);
    }
    return;
  }
  if (s->workspace->SavedPreview(node) == kAgenda)
    frame->ExecuteJavaScript("setTimeout(()=>document.querySelector('.integration-controls button:first-child')?.click(),120)",
        frame->GetURL(), 0);
}
void PreviewFavorite(const std::shared_ptr<State>& s, const std::string& node, size_t count) {
  const auto shell=s->browsers.find(s->shell_id);
  if (shell==s->browsers.end() || !s->window || !s->panel_popup) {
    Record(s,"preview_opens_original_favorite",false);
    return;
  }
  const auto root=s->window->GetWindowHandle();
  s->window->Activate();
  if (!SetForegroundWindow(root) && !PopupOwnerIsForeground(s->window)) {
    // Use the same disposable-window activation as the sidebar probe.
    INPUT keys[2]{};
    keys[0].type=keys[1].type=INPUT_KEYBOARD;
    keys[0].ki.wVk=keys[1].ki.wVk=VK_MENU;
    keys[1].ki.dwFlags=KEYEVENTF_KEYUP;
    SendInput(2,keys,sizeof(INPUT));
    SetForegroundWindow(root);
  }
  POINT original{};
  const bool restore_cursor=GetCursorPos(&original);
  const auto surface=shell->second->GetHost()->GetWindowHandle();
  POINT origin{}, owner{};
  POINT p{60,116};
  const float scale=GetDpiForWindow(root)/96.f;
  p.x=static_cast<LONG>(p.x*scale);
  p.y=static_cast<LONG>(p.y*scale);
  const bool positioned=ClientToScreen(surface,&p)&&ClientToScreen(surface,&origin)&&ClientToScreen(root,&owner)&&SetCursorPos(p.x,p.y);
  const CefRect anchor(16+static_cast<int>((origin.x-owner.x)/scale),100+static_cast<int>((origin.y-owner.y)/scale),160,32);
  const bool presented=positioned&&s->panel_popup->PreviewIntegration(node,anchor,surface);
  auto evidence=CefDictionaryValue::Create();
  evidence->SetBool("foreground",PopupOwnerIsForeground(s->window));
  evidence->SetBool("positioned",positioned);
  evidence->SetBool("cursor_hit",GetAncestor(WindowFromPoint(p),GA_ROOT)==GetAncestor(surface,GA_ROOT));
  evidence->SetBool("surface_visible",IsWindowVisible(surface)!=FALSE);
  evidence->SetBool("saved_preview",s->workspace->SavedPreview(node).has_value());
  s->Record("preview_favorite_probe_setup",evidence);
  if (!presented) {
    if (restore_cursor) SetCursorPos(original.x,original.y);
    Record(s,"preview_opens_original_favorite",false);
    return;
  }
  ClickFavoritePreview(s,node,count,20);
  if (restore_cursor) CefPostDelayedTask(TID_UI,base::BindOnce([](POINT p){SetCursorPos(p.x,p.y);},original),1400);
}
void CheckBackground(std::weak_ptr<State> weak, int attempts) {
  const auto s=weak.lock();if(!s||!s->workspace)return;
  const auto cache=s->workspace->integration_previews();
  const auto gmail=cache?cache->Cached("https://mail.google.com/mail/u/0/#inbox"):nullptr;
  const auto calendar=cache?cache->Cached("https://calendar.google.com/calendar/u/0/r"):nullptr;
  const auto gmail_recent=cache?cache->Cached("https://mail.google.com/mail/u/1/#inbox"):nullptr;
  if ((!gmail||!calendar||!gmail_recent) && attempts>0) {
    CefPostDelayedTask(TID_UI,base::BindOnce(&CheckBackground,weak,attempts-1),400);
    return;
  }
  bool away=false, calendar_unloaded=false;
  const auto snapshot=s->workspace->Snapshot();
  const auto nodes=snapshot->GetList("nodes");
  for(size_t i=0;nodes&&i<nodes->GetSize();++i) {
    const auto row=nodes->GetDictionary(i);
    const auto id=row->GetString("id").ToString();
    if(s->workspace->SavedPreview(id)=="https://mail.google.com/mail/u/0/#inbox") {
      const auto browser=s->workspace->LiveBrowser(id);
      away=browser&&browser->GetMainFrame()->GetURL()==s->initial_url+"?away=mail";
    }
    if(s->workspace->SavedPreview(id)=="https://calendar.google.com/calendar/u/0/r")
      calendar_unloaded=!s->workspace->LiveBrowser(id);
  }
  const auto unread = snapshot->GetList("mailUnread");
  Record(s,"mail_badges_before_hover", unread && unread->GetSize() == 1);
  Record(s,"background_gmail_while_away",away&&gmail&&gmail->GetString("status")=="ready"&&gmail->GetString("mailView")=="unreadAll"&&
      gmail->GetList("items")->GetSize()==3&&gmail->GetList("items")->GetDictionary(1)->GetString("title")=="Owned updates thread");
  // No unread mail in the last week: the card stays empty instead of listing read mail.
  Record(s,"background_gmail_no_unread_is_empty",gmail_recent&&gmail_recent->GetString("status")=="ready"&&
      gmail_recent->GetString("mailView")=="unreadAll"&&gmail_recent->GetList("items")->GetSize()==0);
  const auto meetings = snapshot->GetList("meetings");
  const auto meeting = meetings && meetings->GetSize() == 2 && meetings->GetDictionary(1)->GetBool("tileOnly") ? meetings->GetDictionary(0) : nullptr;
  Record(s, "calendar_meeting_cached", calendar && calendar->GetList("items")->GetDictionary(0)->HasKey("startAt"));
  Record(s, "calendar_favorite_reminder", meeting && meeting->GetString("title") == "Owned meeting" &&
      meeting->GetDouble("end") - meeting->GetDouble("start") == 75 * 60000 &&
      !meeting->HasKey("join") && calendar && calendar->GetInt("revision") == meeting->GetInt("revision"));
  Record(s,"background_calendar_while_unloaded",calendar_unloaded&&calendar&&calendar->GetString("status")=="ready"&&
      calendar->GetList("items")->GetSize()==3&&calendar->GetList("items")->GetDictionary(0)->GetInt("startMinute")==600);
  if (calendar && calendar->GetString("status")=="ready") CheckJoin(s);
}
}
CefRefPtr<CefResourceRequestHandler> IntegrationFixtureResource(const std::shared_ptr<State>& state,const std::string& url) {
  if (state && state->probe && state->sidebar_peek_probe && state->profile.filename()==L"profile" &&
      state->profile.parent_path().parent_path().filename()==L"artifacts") {
    if (url=="https://www.figma.com/files" || url==CommandDocumentUrl("newFigmaDesign"))
      return new Fixture("<!doctype html><title>Owned Figma navigation fixture</title>");
    const auto badge = StartupBadgeFor(url, false);
    if (badge == StartupBadgeSite::X || url=="https://x.com/notifications")
      return new Fixture("<!doctype html><title>(4) Home / X</title>");
    if (badge == StartupBadgeSite::WhatsApp || url=="https://web.whatsapp.com/send") return new Fixture(kWhatsAppHtml);
  }
  // Live Folders probe: a pull request tab opened from a row loads this instead of github.com.
  if (state && state->probe && state->live_folders_probe && state->profile.filename()==L"profile" &&
      state->profile.parent_path().parent_path().filename()==L"artifacts" && url.starts_with("https://github.com/"))
    return new Fixture("<!doctype html><title>Owned GitHub pull request fixture</title>");
  if(!Enabled(state))return nullptr;
  if(url.substr(0,url.find('#'))==std::string(kMail).substr(0,std::string(kMail).find('#')))return new Fixture(kMailHtml);
  const auto document=url.substr(0,url.find('#'));
  const auto same_document=[&](std::string_view page) { return document==page.substr(0,page.find('#')); };
  if(same_document(kReadMail)||same_document(kSecondInbox))return new Fixture(kReadMailHtml);
  if(same_document(kEmptySearch))return new Fixture(kEmptySearchHtml);
  if(same_document(kRecentSearch)||same_document(kRecentSearchDefault))return new Fixture(kRecentSearchHtml);
  if(url.substr(0,url.find('#'))==std::string(kSearchMail).substr(0,std::string(kSearchMail).find('#')))return new Fixture(kSearchMailHtml);
  if(url==kOwnedMeeting)return new Fixture("<!doctype html><title>Owned meeting destination</title>");
  if(url==kNotionHome || url==kNotionPage || url==kNotionEditor)
    return new Fixture("<!doctype html><title>Owned Notion document</title>");
  if(url==kEditor)return new Fixture("<!doctype html><title>Owned Calendar editor</title>");
  if(url==kCalendar || url==kAgenda || url==std::string(kAgenda)+"/day")return new Fixture(kCalendarHtml);
  return nullptr;
}
std::string GmailFeedFixture(const std::shared_ptr<State>& state, const std::string& feed_url) {
  if (!Enabled(state)) return {};
  const auto iso = [](long long ago_seconds) {
    FILETIME now{}; GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER t{}; t.LowPart = now.dwLowDateTime; t.HighPart = now.dwHighDateTime;
    t.QuadPart -= static_cast<ULONGLONG>(ago_seconds) * 10000000ULL;
    FILETIME then{}; then.dwLowDateTime = t.LowPart; then.dwHighDateTime = t.HighPart;
    SYSTEMTIME s{}; FileTimeToSystemTime(&then, &s);
    char text[32]; std::snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02uZ", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
    return std::string(text);
  };
  const auto entry = [&](const char* title, const char* sender, const char* id, long long ago) {
    return std::string("<entry><title>") + title + "</title><summary>Private preview excluded</summary>"
        "<link rel=\"alternate\" href=\"https://mail.google.com/mail/u/0?account_id=owner@example.test&amp;message_id=" + id +
        "&amp;view=conv&amp;extsrc=atom\" type=\"text/html\"/><issued>" + iso(ago) + "</issued><author><name>" + sender +
        "</name><email>owner@example.test</email></author></entry>";
  };
  const std::string head = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><feed version=\"0.3\" xmlns=\"http://purl.org/atom/ns#\">"
      "<title>Gmail - Inbox</title><fullcount>";
  if (feed_url == "https://mail.google.com/mail/u/0/feed/atom")
    return head + "4</fullcount>" + entry("Owned primary thread", "Owned sender", "1234567890abcd01", 3600) +
        entry("Owned updates thread", "Owned updates", "1234567890abcd02", 7200) +
        entry("Owned promotions &amp; offers thread", "Owned promotions", "1234567890abcd03", 10800) +
        entry("Owned month-old thread", "Owned sender", "1234567890abcd04", 30LL * 86400) + "</feed>";
  if (feed_url == "https://mail.google.com/mail/u/1/feed/atom")
    return head + "1</fullcount>" + entry("Owned old thread", "Owned sender", "1234567890abcd05", 30LL * 86400) + "</feed>";
  return {};
}
std::string PreviewFixtureUrl(const std::shared_ptr<State>& state, const std::string& canonical) {
  if (!Enabled(state)) return {};
  if (canonical == "https://mail.google.com/mail/u/0/#inbox") return kReadMail;
  if (canonical == "https://mail.google.com/mail/u/1/#inbox") return kSecondInbox;
  if (canonical == GmailInboxSearch("https://mail.google.com/mail/u/0/#inbox",true)) return kSearchMail;
  if (canonical == GmailInboxSearch("https://mail.google.com/mail/u/0/#inbox",false)) return kRecentSearchDefault;
  if (canonical == GmailInboxSearch("https://mail.google.com/mail/u/1/#inbox",true)) return kEmptySearch;
  if (canonical == GmailInboxSearch("https://mail.google.com/mail/u/1/#inbox",false)) return kRecentSearch;
  if (canonical == "https://calendar.google.com/calendar/u/0/r" || canonical == "https://calendar.google.com/calendar/u/0/r/day") return kCalendar;
  return {};
}
void ProbeRecentDocuments(const std::shared_ptr<State>& state) {
  if (!Enabled(state) || !state->initial_url.starts_with("http://127.0.0.1:")) return;
  const auto port = state->initial_url.substr(17, state->initial_url.find('/', 17) - 17);
  if (port.empty() || port.find_first_not_of("0123456789") != std::string::npos) return;
  const auto profile = state->workspace->ProfileForNode("");
  if (!profile) return;
  for (const std::string host : {"www.figma.com", "app.notion.com"}) {
    auto& reader = profile->recent_documents[host];
    reader = std::make_shared<RecentDocuments>(host, profile->integration_cache);
    reader->fixture_origin_ = "http://127.0.0.1:" + port;
    const bool figma = host == "www.figma.com";
    reader->Read(profile->context, false, [weak = std::weak_ptr<State>(state), figma]
        (const std::string& status, CefRefPtr<CefListValue> rows) {
      if (const auto owner = weak.lock()) {
        const auto first = rows->GetSize() ? rows->GetDictionary(0) : nullptr;
        Record(owner, figma ? "figma_account" : "notion_account", status == "account" &&
            rows->GetSize() == 2 && first && first->GetString("title") == "Newest" &&
            first->GetDouble("visitedAt") > 0 && first->GetString("url") ==
            (figma ? "https://www.figma.com/file/abc" : "https://app.notion.com/11111111111141118111111111111111"));
      }
    });
    if (figma) reader->Read(profile->context, false, [weak = std::weak_ptr<State>(state)]
        (const std::string& status, CefRefPtr<CefListValue> rows) {
      const auto owner = weak.lock();
      if (!owner) return;
      Record(owner, "figma_coalesced", status == "account" && rows->GetSize() == 2);
      const auto profile = owner->workspace->ProfileForNode("");
      if (!profile) return;
      const auto reader = profile->recent_documents.at("www.figma.com");
      reader->Read(profile->context, false, [weak](const std::string& source, CefRefPtr<CefListValue> saved) {
        if (const auto s = weak.lock()) Record(s, "figma_cached", source == "account" && saved->GetSize() == 2);
      });
      reader->Complete("unavailable");
      reader->updated_ -= std::chrono::minutes(2);
      const auto stale = reader->Cached();
      Record(owner, "figma_stale_snapshot", stale && stale->GetSize() == 2);
      reader->Read(profile->context, false, [weak](const std::string& source, CefRefPtr<CefListValue> cleared) {
        const auto s = weak.lock();
        if (!s) return;
        Record(s, "figma_signed_out", source == "signedOut" && !cleared->GetSize());
        const auto profile = s->workspace->ProfileForNode("");
        if (!profile) return;
        profile->recent_documents.at("www.figma.com")->Read(profile->context, true,
            [weak](const std::string& status, CefRefPtr<CefListValue> rows) {
          if (const auto owner = weak.lock()) Record(owner, "figma_invalid_response", status == "unavailable" && !rows->GetSize());
        });
      });
    });
  }
}
void OnGoogleIntegrationsProbeLoad(const std::shared_ptr<State>& state,CefRefPtr<CefBrowser> browser) {
  if(!Enabled(state)||!state->workspace)return;
  const auto url=browser->GetMainFrame()->GetURL().ToString();
  if (url == kNotionHome || url == kNotionPage || url == kNotionEditor) {
    const auto id = state->workspace->ActiveNode();
    const auto weak = std::weak_ptr<State>(state);
    const auto profile = state->workspace->ProfileForNode(id);
    if (!profile || !profile->recent_documents.contains("app.notion.com")) return;
    if (url == kNotionHome) {
      Pin(state, id, [weak, id](int code, const std::string&, CefRefPtr<CefDictionaryValue>) {
        if (!code) CefPostDelayedTask(TID_UI, base::BindOnce(&ShowNotionCard, weak, id), 500);
      });
    } else {
      const auto node = state->workspace->DetachedSeed(id);
      const auto active = state->workspace->LiveBrowser(id);
      // DetachedSeed carries the live document. The tree preserves the pin's home.
      const auto snapshot = state->workspace->Snapshot();
      const auto nodes = snapshot->GetList("nodes");
      bool same_home = false;
      for (size_t i = 0; nodes && i < nodes->GetSize(); ++i) {
        const auto tab = nodes->GetDictionary(i);
        if (tab->GetString("id") == id) same_home = tab->GetString("url") == kNotionHome;
      }
      const bool pinned = same_home && node && node->pinned && node->url == url && active && active->IsSame(browser);
      Record(state, url == kNotionPage ? "notion_open_in_pin" : "notion_create_in_pin", pinned);
      if (pinned) CefPostDelayedTask(TID_UI, base::BindOnce(&ShowNotionCard, weak, id), 1600);
    }
    return;
  }
  if (url == kEditor) {
    const auto id = state->workspace->ActiveNode();
    const auto node = state->workspace->DetachedSeed(id);
    const auto active = state->workspace->LiveBrowser(id);
    const auto snapshot = state->workspace->Snapshot();
    const auto meetings = snapshot->GetList("meetings");
    Record(state, "calendar_create_in_original_favorite", node && node->favorite && active &&
        active->IsSame(browser) && state->workspace->SavedPreview(id) == kAgenda &&
        meetings && meetings->GetSize() == 2 && meetings->GetDictionary(0)->GetString("id") == id &&
        meetings->GetDictionary(1)->GetBool("tileOnly"));
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
      if (const auto s = weak.lock()) s->workspace->OpenLink(kNotionHome, true);
    }, std::weak_ptr<State>(state)), 1600);
    return;
  }
  if (url == kOwnedMeeting) {
    // Navigation entry titles can arrive after OnLoadEnd.
    CheckDestination(state, browser->GetIdentifier(), 20);
    return;
  }
  if(state->google_integrations_phase==0 && url==state->initial_url) {
    ProbeRecentDocuments(state);
    state->google_integrations_phase=1;state->workspace->OpenLink(kMail,true);return;
  }
  const bool mail=state->google_integrations_phase==1&&url==kMail;
  const bool calendar=state->google_integrations_phase==2&&url==kCalendar;
  if (state->google_integrations_phase==2&&url==kSecondInbox) {
    const auto node=state->workspace->ActiveNode();
    Pin(state,node,[weak=std::weak_ptr<State>(state),node](int code,const std::string&,CefRefPtr<CefDictionaryValue>){
      const auto s=weak.lock();
      if(!s)return;
      if(code){s->workspace->OpenLink(kCalendar,true);return;}
      s->workspace->Close(node,false,[weak](int,const std::string&,CefRefPtr<CefDictionaryValue>){
        if(const auto s=weak.lock())s->workspace->OpenLink(kCalendar,true);
      });
    });
    return;
  }
  if(!mail&&!calendar)return;
  ++state->google_integrations_phase;
  const auto provider=GoogleIntegration(url);if(!provider)return;
  Hold(LiveRead::Start(browser,*provider,url,[weak=std::weak_ptr<State>(state),browser,mail](CefRefPtr<CefDictionaryValue> value){
    const auto state=weak.lock();if(!state)return;
    const auto items=value?value->GetList("items"):nullptr;
    bool passed=value&&value->GetString("status")=="ready"&&items&&items->GetSize()==(mail?1u:3u);
    if(passed && mail)passed=items->GetDictionary(0)->GetString("title")=="Owned unread thread" && items->GetDictionary(0)->GetString("token")=="1234567890abcdef"&&
        items->GetDictionary(0)->GetString("displayTime")=="10:00"&&value->GetBool("composeAvailable");
    if(passed && !mail)passed=items->GetDictionary(0)->GetString("join")=="https://meet.google.com/abc-defg-hij"&&
        items->GetDictionary(0)->GetString("title")=="Owned meeting"&&items->GetDictionary(0)->GetInt("startMinute")==600&&
        items->GetDictionary(0)->GetInt("endMinute")==675&&!items->GetDictionary(1)->HasKey("join")&&
        !items->GetDictionary(1)->HasKey("startMinute")&&items->GetDictionary(2)->GetInt("startMinute")==1110&&
        items->GetDictionary(2)->GetInt("endMinute")==1155;
    auto details=CefDictionaryValue::Create();details->SetBool("passed",passed);details->SetInt("rows",items?static_cast<int>(items->GetSize()):0);
    state->Record(mail?"google_mail_reader":"google_calendar_reader",details);
    if(mail){
      state->google_integrations_checks=passed;
      Pin(state,state->workspace->ActiveNode(),[weak,browser](int code,const std::string&,CefRefPtr<CefDictionaryValue>){
        const auto s=weak.lock();if(!s)return;
        Record(s,"background_fixture_pinned",!code);
        if(!code)browser->GetMainFrame()->LoadURL(s->initial_url+"?away=mail");
        s->workspace->OpenLink(kSecondInbox,true);
      });
    }
    else {
      state->google_integrations_checks=state->google_integrations_checks&&passed;
      const auto current=browser->GetMainFrame()->GetURL().ToString();const auto provider=GoogleIntegration(current);
      Hold(LiveRead::Start(browser,*provider,current+"#changed",[weak](CefRefPtr<CefDictionaryValue> stale){
        if(const auto state=weak.lock()){
          Record(state,"google_stale_reader",!stale);
          const auto node=state->workspace->ActiveNode();
          auto favorite = CefDictionaryValue::Create();
          favorite->SetString("method", "tree.place"); favorite->SetString("id", node);
          favorite->SetString("section", "favorites"); favorite->SetString("parentId", "");
          favorite->SetInt("position", -1);
          favorite->SetDouble("expectedRevision", state->workspace->Snapshot()->GetDouble("treeRevision"));
          state->workspace->Handle(favorite,[weak,node](int code,const std::string&,CefRefPtr<CefDictionaryValue>){
            const auto s=weak.lock();if(!s)return;
            Record(s,"calendar_favorite_placed",!code);
            if(code)return;
            // The Favorite is read in the background once its tab is closed.
            s->workspace->Close(node,false,[weak](int code,const std::string&,CefRefPtr<CefDictionaryValue>){
              if(!code)CheckBackground(weak,35);
            });
          });
        }
      }));
    }
  }));
}
}
