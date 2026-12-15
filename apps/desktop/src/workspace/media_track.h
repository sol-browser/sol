#pragma once
#include <algorithm>
#include <cmath>
#include <string>

namespace red {
// The track the sidebar player shows, inside the page's media element. A gapless player
// (YouTube Music) appends the next track to the same element: the element's duration becomes
// the sum of both and its time runs on instead of starting over. The track is then the part of
// the element after |offset|, up to |end| (docs/media-player.md, "Gapless tracks").
struct MediaTrack {
  std::string title, source;
  double offset = 0, end = 0, last_time = 0;
  bool known = false;
};
struct MediaTrackView { double time = 0, duration = 0; };

// One poll of the element (|time|, |duration|, 0 when unknown), its source (currentSrc) and
// the Media Session title. Only one source can hold several tracks: a new source (the page
// rebuilt its stream, e.g. after a seek, or another element) starts a new timeline.
inline MediaTrackView AdvanceMediaTrack(MediaTrack& track, const std::string& title, const std::string& source,
                                        double time, double duration) {
  if (!track.known || source != track.source) {
    track = {title, source, 0, duration, time, true};
  } else if (title != track.title) {
    // The title changed but the element went on (no restart near 0): a gapless change. The
    // boundary is the previous track's end when that is close to the playhead (the title can
    // lag the boundary by a poll), otherwise the playhead itself.
    const bool continued = !track.title.empty() && !title.empty() && time > 3 && time + 1 >= track.last_time;
    const bool end_near = track.end > track.offset && std::abs(time - track.end) < 15;
    track.offset = continued ? std::min(end_near ? track.end : time, time) : 0;
    track.title = title;
    track.end = duration;
  } else if (track.offset > 0 && time + 1 < track.offset) {
    track.offset = 0;  // Back before the boundary: a seek or a reload of the element.
    track.end = duration;
  }
  // The track's end stays as first seen, so a next track appended while this one plays does
  // not stretch it. It moves when it was unknown, the element shrank or the playhead passed it.
  if (!(track.end > 0) || duration < track.end || time + 0.5 >= track.end) track.end = duration;
  track.last_time = time;
  return {std::max(0., time - track.offset), std::max(0., track.end - track.offset)};
}

// A site player's own track numbers (YouTube Music). They are right when a track starts but
// grow near its end, when the next track is appended: the track keeps its first length until its
// title changes. A playhead well past that length with the same title means the first length
// was wrong, and a shorter length is a correction.
struct SiteTrack { std::string title; double end = 0; };
inline MediaTrackView HoldSiteTrack(SiteTrack& track, const std::string& title, double time, double duration) {
  if (title != track.title || !(track.end > 0) || duration < track.end || time > track.end + 2) track.end = duration;
  track.title = title;
  return {std::min(time, track.end), track.end};
}

// The page's Media Session position as Chromium reports it (engine patch 09): the page's own
// setPositionState, or else the single playing element's numbers. |taken_ms| is when it was read
// (milliseconds since the Unix epoch); |duration| is -1 for live media.
struct SessionPosition { bool known = false; double duration = 0, position = 0, rate = 0, taken_ms = 0; };

// The session's position replaces the element's when the page published its own (the session
// and the element disagree on the length by more than a second; otherwise Chromium is only
// repeating the element, and the gapless handling above stays in charge) or when there is no
// element in the document (SoundCloud's detached <audio>). A site player (YouTube Music) is
// checked before this: Chromium follows the element there.
inline bool PreferSessionPosition(const SessionPosition& session, bool session_only, double element_duration) {
  return session.known && session.duration > 0 &&
         (session_only || std::abs(session.duration - element_duration) > 1);
}

// The session's position at |now_ms|: it runs on at its rate while playing.
inline MediaTrackView SessionPositionAt(const SessionPosition& session, bool playing, double now_ms) {
  const double elapsed = playing ? std::max(0., now_ms - session.taken_ms) / 1000 : 0;
  return {std::clamp(session.position + session.rate * elapsed, 0., session.duration), session.duration};
}
}  // namespace red
