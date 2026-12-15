#include "workspace/media_track.h"
#include <cmath>
#include <cstdio>

// The sidebar player's track inside a media element (workspace/media_track.h).
namespace {
int failures = 0;
void Expect(red::MediaTrackView got, double time, double duration, const char* what) {
  if (std::abs(got.time - time) > .01 || std::abs(got.duration - duration) > .01) {
    std::printf("FAIL %s: got %.2f / %.2f, want %.2f / %.2f\n", what, got.time, got.duration, time, duration);
    ++failures;
  }
}
}  // namespace

int main() {
  {
    // Gapless (YouTube Music): track A is 200 s; B (180 s) is appended near A's end.
    red::MediaTrack track;
    Expect(red::AdvanceMediaTrack(track, "A", "blob:1", 1, 200), 1, 200, "first track as the element reports it");
    Expect(red::AdvanceMediaTrack(track, "A", "blob:1", 195, 380), 195, 200, "B appended: A keeps its own length");
    Expect(red::AdvanceMediaTrack(track, "B", "blob:1", 201, 380), 1, 180, "title changed, time ran on: B from A's end");
    Expect(red::AdvanceMediaTrack(track, "B", "blob:1", 260, 380), 60, 180, "B plays on");
    Expect(red::AdvanceMediaTrack(track, "B", "blob:1", 375, 600), 175, 180, "C appended: B keeps its length");
    Expect(red::AdvanceMediaTrack(track, "C", "blob:1", 382, 600), 2, 220, "a second gapless change");
    Expect(red::AdvanceMediaTrack(track, "C", "blob:1", 100, 600), 100, 600, "back before the boundary: the element again");
  }
  {
    // The title lags: B's metadata arrives after the playhead passed A's end by a few seconds.
    red::MediaTrack track;
    red::AdvanceMediaTrack(track, "A", "blob:1", 10, 200);
    red::AdvanceMediaTrack(track, "A", "blob:1", 199, 380);
    Expect(red::AdvanceMediaTrack(track, "B", "blob:1", 203, 380), 3, 180, "boundary at A's end, not at the playhead");
  }
  {
    // B is appended only after its title arrives.
    red::MediaTrack track;
    red::AdvanceMediaTrack(track, "A", "blob:1", 10, 200);
    red::AdvanceMediaTrack(track, "B", "blob:1", 200.2, 200);
    Expect(red::AdvanceMediaTrack(track, "B", "blob:1", 201, 380), 1, 180, "B's length once it is appended");
  }
  {
    // A normal player: each track starts the element over.
    red::MediaTrack track;
    red::AdvanceMediaTrack(track, "A", "blob:1", 150, 200);
    Expect(red::AdvanceMediaTrack(track, "B", "blob:1", 0.5, 180), 0.5, 180, "a restart is not a gapless change");
    Expect(red::AdvanceMediaTrack(track, "B", "blob:1", 2, 180), 2, 180, "and the element is shown as is");
  }
  {
    // No Media Session title, or a duration that is learned late or grows (a stream).
    red::MediaTrack track;
    Expect(red::AdvanceMediaTrack(track, "", "blob:1", 0, 0), 0, 0, "unknown duration");
    Expect(red::AdvanceMediaTrack(track, "", "blob:1", 1, 120), 1, 120, "duration learned");
    Expect(red::AdvanceMediaTrack(track, "", "blob:1", 119.8, 120), 119.8, 120, "near the end");
    Expect(red::AdvanceMediaTrack(track, "", "blob:1", 121, 240), 121, 240, "a growing element past its end");
  }
  {
    // A new video on the same page (YouTube): title changes, the element restarts.
    red::MediaTrack track;
    red::AdvanceMediaTrack(track, "Video 1", "blob:1", 300, 600);
    Expect(red::AdvanceMediaTrack(track, "Video 2", "blob:1", 0, 600), 0, 600, "first poll may still show the old length");
    Expect(red::AdvanceMediaTrack(track, "Video 2", "blob:1", 1, 90), 1, 90, "the new length once loaded");
  }
  {
    // After a seek the page rebuilds its stream: a new source starts at the track's own time.
    red::MediaTrack track;
    red::AdvanceMediaTrack(track, "A", "blob:1", 10, 200);
    red::AdvanceMediaTrack(track, "B", "blob:1", 201, 440);
    Expect(red::AdvanceMediaTrack(track, "B", "blob:1", 230, 440), 30, 240, "B within the shared stream");
    Expect(red::AdvanceMediaTrack(track, "B", "blob:2", 225, 240), 225, 240, "seek near B's end: a new stream of B alone");
    Expect(red::AdvanceMediaTrack(track, "B", "blob:2", 239, 240), 239, 240, "and B plays to its end");
    Expect(red::AdvanceMediaTrack(track, "C", "blob:2", 241, 450), 1, 210, "the next gapless track on that stream");
  }
  {
    // YouTube Music's own numbers: right at the start, growing near the end (next track appended).
    red::SiteTrack site;
    Expect(red::HoldSiteTrack(site, "A", 1, 221), 1, 221, "site length at the start");
    Expect(red::HoldSiteTrack(site, "A", 215, 281), 215, 221, "growth near the end is ignored");
    Expect(red::HoldSiteTrack(site, "A", 222, 341), 221, 221, "the playhead past the end is held at it");
    Expect(red::HoldSiteTrack(site, "B", 1, 190), 1, 190, "the next track's own length");
    Expect(red::HoldSiteTrack(site, "B", 40, 188), 40, 188, "a shorter length is a correction");
    Expect(red::HoldSiteTrack(site, "B", 195, 300), 195, 300, "well past the end with the same title: the first length was wrong");
  }
  {
    // The Media Session position (engine patch 09): Chromium reports the page's setPositionState,
    // or the element's numbers when the page publishes none.
    const red::SessionPosition published{true, 240, 30, 1, 1000};
    const auto check = [](bool got, bool want, const char* what) {
      if (got != want) { std::printf("FAIL %s\n", what); ++failures; }
    };
    check(red::PreferSessionPosition(published, false, 1200), true, "the page's own length differs from the element's");
    check(red::PreferSessionPosition({true, 380, 201, 1, 0}, false, 380), false, "Chromium repeating the element: gapless handling stays");
    check(red::PreferSessionPosition(published, true, 0), true, "no element in the document (SoundCloud)");
    check(red::PreferSessionPosition({true, -1, 5, 1, 0}, true, 0), false, "live media has no length");
    check(red::PreferSessionPosition({}, true, 0), false, "no position reported");
    Expect(red::SessionPositionAt(published, true, 3500), 32.5, 240, "runs on at its rate while playing");
    Expect(red::SessionPositionAt(published, false, 3500), 30, 240, "held while paused");
    Expect(red::SessionPositionAt({true, 240, 30, 2, 1000}, true, 2000), 32, 240, "a faster rate");
    Expect(red::SessionPositionAt(published, true, 1e9), 240, 240, "never past the end");
    Expect(red::SessionPositionAt(published, true, 0), 30, 240, "a clock behind the report does not run back");
  }
  if (failures == 0) std::printf("media_track: all checks passed\n");
  return failures == 0 ? 0 : 1;
}
