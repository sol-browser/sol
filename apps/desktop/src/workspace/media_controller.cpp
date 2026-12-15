#include "workspace/controller.h"
#include "integrations/protected_media_host.h"
#include "web_url.h"
#include "app/session.h"
#include "windows/auto_pip.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/cef_image.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace red {
namespace {
// The page's main media element: playing first, then the longest. Read-only
// summary plus the Media Session metadata the page publishes (the title and
// artist Windows' own media overlay shows). Silent elements (muted or volume
// 0, e.g. YouTube's hover previews) are skipped: they would keep the player
// alive and show as playing. YouTube's preview players are skipped even with
// sound (a feed preview the user unmuted). Tab mute is separate and does not
// affect this.
std::string Pick() {
  return std::string("const pick=()=>[...document.querySelectorAll('video,audio')].filter(m=>(m.currentSrc||m.srcObject)&&"
                     "!m.muted&&m.volume>0&&!m.closest('") + kVideoPreviewSelector + "'))"
         ".sort((a,b)=>(a.paused-b.paused)||((b.duration||0)-(a.duration||0)))[0];";
}
// YouTube Music's own player (the YouTube player API on #movie_player). Signed in, its gapless
// playback keeps several tracks in one element whose duration grows with the buffer, so only
// the site's player knows the track (docs/media-player.md, "Gapless tracks").
constexpr char kSitePlayer[] =
    "const sitePlayer=()=>{const p=location.host==='music.youtube.com'&&document.getElementById('movie_player');"
    "return p&&typeof p.getDuration==='function'&&typeof p.getCurrentTime==='function'&&typeof p.seekTo==='function'?p:null;};";
constexpr char kRead[] =
    "(()=>{const m=pick();const d=navigator.mediaSession&&navigator.mediaSession.metadata;"
    "let st=-1,sd=-1;try{const p=sitePlayer();if(p){const a=+p.getCurrentTime(),"
    "bar=document.querySelector('ytmusic-player-bar #progress-bar')||document.querySelector('#progress-bar'),"
    "shown=bar?+bar.getAttribute('aria-valuemax'):0,b=shown>0?shown:+p.getDuration();"
    "if(isFinite(a)&&isFinite(b)&&a>=0&&b>0){st=a;sd=b;}}}catch(e){}"
    "return {has:!!m,paused:m?m.paused:true,time:m?m.currentTime:0,"
    "duration:m&&isFinite(m.duration)?m.duration:0,src:m?String(m.currentSrc||'').slice(0,256):'',video:!!(m&&m.tagName==='VIDEO'&&m.videoWidth>0),"
    "siteTime:st,siteDuration:sd,"
    "title:String(d&&d.title||'').slice(0,240),artist:String(d&&d.artist||'').slice(0,240)};})()";
// Players shown at once (a stack in the sidebar).
constexpr size_t kMaxPlayers = 3;

class MediaObserver final : public CefDevToolsMessageObserver {
 public:
  explicit MediaObserver(std::weak_ptr<WorkspaceController> owner) : owner_(std::move(owner)) {}
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int id, bool success, const void* data, size_t size) override {
    std::string result; if (success && size && size <= 65536) result.assign(static_cast<const char*>(data), size);
    CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak, int browser, int id, std::string json) {
      if (const auto self = weak.lock()) self->OnMediaResult(browser, id, json);
    }, owner_, browser->GetIdentifier(), id, std::move(result)));
  }
 private:
  std::weak_ptr<WorkspaceController> owner_;
  IMPLEMENT_REFCOUNTING(MediaObserver);
};
}  // namespace

void WorkspaceController::OnMediaSession(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> info) {
  if (!browser || shutting_down_) return;
  const int id = browser->GetIdentifier();
  auto& session = media_sessions_[id];
  session.active = info && info->GetSize() > 0;
  session.playing = session.active && info->GetBool("playing");
  session.title = session.active ? info->GetString("title").ToString().substr(0, 240) : "";
  session.artist = session.active ? info->GetString("artist").ToString().substr(0, 240) : "";
  for (auto& [node, media] : media_)
    if (media.browser == id && media.session_only) {
      media.paused = !session.playing; media.title = session.title; media.artist = session.artist;
    }
  // The position as the page published it (setPositionState), or the element's (patch 09).
  session.position = {};
  if (const auto position = session.active ? info->GetDictionary("position") : nullptr) {
    const auto number = [&](const char* key) {
      return position->GetType(key) == VTYPE_INT ? double(position->GetInt(key)) : position->GetDouble(key);
    };
    const double duration = number("duration"), at = number("position"), rate = number("rate"), taken = number("time");
    if (std::isfinite(duration) && std::isfinite(at) && std::isfinite(rate) && std::isfinite(taken) && at >= 0 && duration <= 1e7)
      session.position = {true, std::max(duration, -1.), std::min(at, 1e7), std::clamp(rate, 0., 16.), taken};
  }
  const auto actions = info ? info->GetList("actions") : nullptr;
  session.previous = session.next = false;
  for (size_t i = 0; actions && i < actions->GetSize(); ++i) {
    const auto action = actions->GetString(i).ToString();
    session.previous = session.previous || action == "previoustrack";
    session.next = session.next || action == "nexttrack";
  }
  // The session's artwork is not fetched: the player shows the site's icon (user, 2026-12-07).
  Publish();
}

// Arc/Zen-style sidebar players: the tabs that played sound most recently
// (up to three, newest first), shown while not on screen. Each keeps its
// player while its page still has media (paused counts) until dismissed.
// Their state is polled once a second while any player exists.
void WorkspaceController::UpdateMedia() {
  const auto state = state_.lock(); if (!state || shutting_down_) return;
  const auto now = GetTickCount64();
  const bool spotify = BrowserIntegrationEnabled(state, "spotify");
  const auto allowed = [&](const std::string& id) {
    if (spotify) return true;
    const auto page = LiveBrowser(id);
    const auto frame = page ? page->GetMainFrame() : nullptr;
    return !frame || IntegrationForUrl(frame->GetURL().ToString()) != "spotify";
  };
  std::set<std::string> audible;
  for (const auto& [browser, frames] : state->audible_frames)
    if (const auto node = browser_nodes_.find(browser); node != browser_nodes_.end()) {
      if (!allowed(node->second)) continue;
      audible.insert(node->second);
      // A dismissed player returns only when its tab starts playing again
      // after silence (it is still audible for a moment after dismissing).
      if (media_dismissed_.contains(node->second)) {
        if (media_audible_.contains(node->second)) continue;
        media_dismissed_.erase(node->second);
      }
      // Order is by when a tab started playing, so pausing never reshuffles.
      if (!media_heard_.contains(node->second)) media_started_[node->second] = now;
      media_heard_[node->second] = now;
    }
  media_audible_ = std::move(audible);
  std::erase_if(media_heard_, [&](const auto& entry) {
    return !sessions_.contains(entry.first) || IsPeekPage(entry.first) || media_dismissed_.contains(entry.first) || !allowed(entry.first);
  });
  std::erase_if(media_started_, [&](const auto& entry) { return !media_heard_.contains(entry.first); });
  std::erase_if(media_, [&](const auto& entry) {
    return !media_heard_.contains(entry.first) || (entry.second.polled && !entry.second.has);
  });
  std::vector<std::pair<unsigned long long, std::string>> order;
  for (const auto& [node, tick] : media_heard_) order.emplace_back(media_started_[node], node);
  std::sort(order.rbegin(), order.rend());
  media_nodes_.clear();
  for (const auto& [tick, node] : order) {
    if (media_nodes_.size() == kMaxPlayers) break;
    // A tab whose page no longer has media drops out until it plays again.
    if (const auto known = media_.find(node); known == media_.end() || !known->second.polled || known->second.has) media_nodes_.push_back(node);
  }
  for (const auto& node : media_nodes_) media_.try_emplace(node);
  std::erase_if(media_, [&](const auto& entry) { return std::find(media_nodes_.begin(), media_nodes_.end(), entry.first) == media_nodes_.end(); });
  if (!media_nodes_.empty() && !media_polling_) { media_polling_ = true; PollMedia(); }
}
void WorkspaceController::PollMedia() {
  if (media_nodes_.empty() || shutting_down_) { media_polling_ = false; return; }
  for (const auto& node : media_nodes_) {
    const auto browser = LiveBrowser(node); auto& entry = media_[node];
    if (!browser) continue;
    if (entry.browser != browser->GetIdentifier()) {
      entry.observer = browser->GetHost()->AddDevToolsMessageObserver(new MediaObserver(weak_from_this()));
      entry.browser = browser->GetIdentifier();
    }
    auto params = CefDictionaryValue::Create();
    params->SetString("expression", "(()=>{" + Pick() + kSitePlayer + "return " + kRead + ";})()");
    params->SetBool("returnByValue", true);
    entry.query = browser->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", params);
  }
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<WorkspaceController> weak) {
    if (const auto self = weak.lock()) self->PollMedia();
  }, weak_from_this()), 1000);
}
void WorkspaceController::OnMediaResult(int browser, int id, const std::string& json) {
  const auto found = std::find_if(media_.begin(), media_.end(), [&](const auto& entry) { return entry.second.browser == browser && entry.second.query == id; });
  if (found == media_.end() || json.empty()) return;
  const auto parsed = CefParseJSON(json, JSON_PARSER_RFC);
  if (!parsed || parsed->GetType() != VTYPE_DICTIONARY) return;
  const auto outer = parsed->GetDictionary()->GetDictionary("result");
  const auto value = outer ? outer->GetDictionary("value") : nullptr;
  if (!value) return;
  // JSON whole numbers (a 20 s duration, a seek to 3 s) arrive as integers.
  const auto number = [&](const char* key) {
    const double v = value->GetType(key) == VTYPE_INT ? value->GetInt(key) : value->GetDouble(key);
    return std::isfinite(v) && v >= 0 ? std::min(v, 1e7) : 0.;
  };
  auto& media = found->second;
  MediaState next;
  next.has = value->GetBool("has"); next.paused = value->GetBool("paused"); next.video = value->GetBool("video");
  next.title = value->GetString("title").ToString().substr(0, 240); next.artist = value->GetString("artist").ToString().substr(0, 240);
  // No audible element in the document (SoundCloud plays from an <audio> it never inserts): the
  // page's Media Session as Chromium sees it (engine patch 09) still names and controls it.
  if (const auto session = media_sessions_.find(media.browser);
      !next.has && session != media_sessions_.end() && session->second.active && (session->second.playing || !session->second.title.empty())) {
    next.has = next.session_only = true; next.video = false; next.paused = !session->second.playing;
    next.title = session->second.title; next.artist = session->second.artist;
  }
  // A gapless player's element holds several tracks; show the current one (media_track.h).
  next.track = media.track;
  // The site's own player when it has one (YouTube Music), else the element (media_track.h).
  const auto site_number = [&](const char* key) {
    const double v = value->GetType(key) == VTYPE_INT ? value->GetInt(key) : value->GetType(key) == VTYPE_DOUBLE ? value->GetDouble(key) : -1;
    return std::isfinite(v) ? std::min(v, 1e7) : -1.;
  };
  const double site_time = site_number("siteTime"), site_duration = site_number("siteDuration");
  next.site_player = next.has && site_time >= 0 && site_duration > 0;
  next.site = media.site;
  const auto track = !next.has || next.session_only ? MediaTrackView{}
      : next.site_player ? HoldSiteTrack(next.site, next.title, site_time, site_duration)
      : AdvanceMediaTrack(next.track, next.title, value->GetString("src").ToString(), number("time"), number("duration"));
  if (!next.has || next.site_player) next.track = {};
  if (!next.site_player) next.site = {};
  next.time = track.time; next.duration = track.duration;
  // The page's own Media Session position when it publishes one, or the only one there is
  // (SoundCloud's detached <audio>); a site player (YouTube Music) comes first (media_track.h).
  if (const auto session = media_sessions_.find(media.browser);
      next.has && !next.site_player && session != media_sessions_.end() &&
      PreferSessionPosition(session->second.position, next.session_only, number("duration"))) {
    const auto now = std::chrono::duration<double, std::milli>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto view = SessionPositionAt(session->second.position, !next.paused, now);
    next.time = view.time; next.duration = view.duration; next.session_position = true; next.track = {};
  }
  next.polled = GetTickCount64(); next.observer = media.observer; next.browser = media.browser; next.query = media.query;
  const bool changed = next.has != media.has || next.paused != media.paused || next.title != media.title || next.artist != media.artist ||
      next.video != media.video || std::abs(next.duration - media.duration) > .5 || std::abs(next.time - media.time) > 1.5 || !media.polled;
  media = next;
  if (!media.has) UpdateMedia();
  if (changed) Publish();
}
CefRefPtr<CefListValue> WorkspaceController::DescribeMedia() const {
  const auto state = state_.lock(); if (!state) return nullptr;
  auto list = CefListValue::Create();
  if (session_ && session_->protected_media) {
    for (auto it = recent_.rbegin(); it != recent_.rend() && list->GetSize() < kMaxPlayers; ++it) {
      const auto& node = *it;
      if (!IsProtectedMedia(node) || media_dismissed_.contains(node)) continue;
      const auto browser = LiveBrowser(node);
      const auto player = browser ? session_->protected_media->Get(browser->GetIdentifier()) : nullptr;
      if (!player || !player->media || !player->child || (IsWindowVisible(player->child) && state->window && !state->window->IsMinimized()) ||
          !BrowserIntegrationEnabled(state, player->service->id)) continue;
      auto result = player->media->Copy(false);
      result->SetString("id", node);
      result->SetBool("muted", player->muted);
      result->SetBool("video", false);
      result->SetBool("seekable", result->GetBool("seek"));
      result->Remove("seek");
      if (result->GetString("title").empty()) result->SetString("title", player->service->title);
      list->SetDictionary(list->GetSize(), result);
    }
  }
  for (const auto& node : media_nodes_) {
    if (list->GetSize() == kMaxPlayers) break;
    const auto entry = media_.find(node); const auto browser = LiveBrowser(node);
    if (entry == media_.end() || !browser || !entry->second.polled || !entry->second.has) continue;
    const auto& media = entry->second;
    // Shown only while its tab is not on screen (as in Arc).
    if (IsWindowVisible(browser->GetHost()->GetWindowHandle()) && state->window && !state->window->IsMinimized()) continue;
    auto result = CefDictionaryValue::Create();
    const auto title = page_titles_.find(node);
    result->SetString("id", node);
    result->SetString("title", !media.title.empty() ? media.title : title != page_titles_.end() ? title->second.text : "");
    result->SetString("artist", media.artist);
    result->SetBool("playing", !media.paused); result->SetBool("video", media.video);
    if (media.video && !SitePipIntegrationEnabled(state, browser)) result->SetBool("pipAvailable", false);
    result->SetBool("muted", browser->GetHost()->IsAudioMuted());
    result->SetDouble("time", media.time); result->SetDouble("duration", media.duration);
    if (const auto session = media_sessions_.find(browser->GetIdentifier()); session != media_sessions_.end()) {
      result->SetBool("previous", session->second.previous); result->SetBool("next", session->second.next);
    }
    list->SetDictionary(list->GetSize(), result);
  }
  return list->GetSize() ? list : nullptr;
}
bool WorkspaceController::HandleMedia(CefRefPtr<CefDictionaryValue> request, Reply done) {
  if (request->GetString("method") != "media.control") return false;
  const auto action = request->GetString("action").ToString();
  const auto id = request->GetType("id") == VTYPE_STRING ? request->GetString("id").ToString() : "";
  const auto browser = LiveBrowser(id);
  const bool protected_tab = IsProtectedMedia(id);
  if (!browser || (!protected_tab && std::find(media_nodes_.begin(), media_nodes_.end(), id) == media_nodes_.end())) {
    done(409, "Nothing is playing", nullptr); return true;
  }
  if (action == "open") {
    TreeCommand command{TreeAction::Activate};
    command.id = id;
    Dispatch(std::move(command), std::move(done), true, true);
    return true;
  }
  if (protected_tab) {
    const auto player = session_ && session_->protected_media ? session_->protected_media->Get(browser->GetIdentifier()) : nullptr;
    if (!player || !player->media || !BrowserIntegrationEnabled(state_.lock(), player->service->id)) {
      done(409, "Nothing is playing", nullptr); return true;
    }
    double position = 0;
    if (action == "seek") {
      const auto type = request->GetType("value");
      position = type == VTYPE_DOUBLE ? request->GetDouble("value") : type == VTYPE_INT ? request->GetInt("value") : -1;
      if (!std::isfinite(position) || position < 0 || position > 1e7 || !player->media->GetBool("seek")) {
        done(400, "Invalid position", nullptr); return true;
      }
    } else if (action == "previous" || action == "next" || action == "shuffle" || action == "repeat") {
      const auto& media = player->media;
      const bool available = action == "shuffle" ? media->GetType("shuffle") == VTYPE_BOOL :
          action == "repeat" ? media->GetType("repeat") == VTYPE_STRING : media->GetBool(action);
      if (!available) { done(409, "This control is unavailable", nullptr); return true; }
    } else if (action != "toggle" && action != "mute" && action != "dismiss") {
      done(400, "Unsupported Protected Media action", nullptr); return true;
    }
    if (!session_->protected_media->Control(browser->GetIdentifier(), action == "dismiss" ? "pause" : action, position)) {
      done(409, "Protected Media is unavailable", nullptr); return true;
    }
    if (action == "dismiss") { media_dismissed_.insert(id); Publish(); }
    done(0, "", Snapshot());
    return true;
  }
  const auto run = [&](const std::string& body, bool gesture) {
    auto params = CefDictionaryValue::Create();
    params->SetString("expression", "(()=>{" + Pick() + "const m=pick();if(!m)return;" + body + "})()");
    params->SetBool("userGesture", gesture);
    browser->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", params);
  };
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
  // A position from the Media Session: seek through it, so the page's own seekto handler runs
  // (Chromium seeks the element when the page has none).
  if (const auto polled = media_.find(id); action == "seek" && polled != media_.end() && polled->second.session_position) {
    const auto type = request->GetType("value");
    const double to = type == VTYPE_DOUBLE ? request->GetDouble("value") : type == VTYPE_INT ? request->GetInt("value") : -1;
    if (!std::isfinite(to) || to < 0 || to > 1e7) { done(400, "Invalid position", nullptr); return true; }
    browser->GetHost()->MediaSessionSeekTo(std::min(to, polled->second.duration));
    UpdateMedia(); Publish(); done(0, "", Snapshot()); return true;
  }
  // A player known only from the Media Session: the page's own play/pause handlers.
  if (const auto polled = media_.find(id); polled != media_.end() && polled->second.session_only &&
      (action == "toggle" || action == "dismiss")) {
    browser->GetHost()->MediaSessionAction(action == "toggle" && polled->second.paused ? "play" : "pause");
    if (action == "dismiss") media_dismissed_.insert(id);
    UpdateMedia(); Publish(); done(0, "", Snapshot()); return true;
  }
#endif
  if (action == "toggle") run("m.paused?m.play().catch(()=>{}):m.pause();", true);
  else if (action == "seek") {
    const auto type = request->GetType("value");
    const double to = type == VTYPE_DOUBLE ? request->GetDouble("value") : type == VTYPE_INT ? request->GetInt("value") : -1;
    if (!std::isfinite(to) || to < 0 || to > 1e7) { done(400, "Invalid position", nullptr); return true; }
    // The position is within the shown track; a gapless element holds earlier tracks before it.
    const auto polled = media_.find(id);
    const bool site = polled != media_.end() && polled->second.site_player;
    const double offset = polled != media_.end() && !site ? polled->second.track.offset : 0.;
    // Through the site's player when it has one: it maps the track's time onto its stream.
    run(std::string(kSitePlayer) + "const p=" + (site ? "sitePlayer()" : "null") + ";const to=" + std::to_string(to) +
        ";if(p)p.seekTo(to,true);else m.currentTime=to+" + std::to_string(offset) + ";", false);
  } else if (action == "mute") browser->GetHost()->SetAudioMuted(!browser->GetHost()->IsAudioMuted());
  else if (action == "dismiss") { run("m.pause();", false); media_dismissed_.insert(id); }
  else if (action == "pip") {
    if (!SitePipIntegrationEnabled(state_.lock(), browser)) { done(409, "Picture-in-picture integration is disabled", nullptr); return true; }
    TogglePictureInPicture(browser);
  }
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
  // The page's own previous/next handlers, as Chrome's media controls press them (engine patch 09).
  else if (action == "previous" || action == "next") browser->GetHost()->MediaSessionAction(action == "previous" ? "previoustrack" : "nexttrack");
#endif
  else { done(400, "Unknown media action", nullptr); return true; }
  UpdateMedia(); Publish(); done(0, "", Snapshot()); return true;
}
}  // namespace red
