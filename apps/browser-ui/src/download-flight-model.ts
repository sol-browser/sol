import type { DownloadItem } from '../../../packages/browser-contracts/src';

/** The "download started" flight: a file icon leaves the page and lands in the
 * Downloads button (top bar or sidebar header). Pure geometry and bookkeeping;
 * DownloadFlight.tsx plays it with the Web Animations API.
 *
 * The page is a native window above Sol's chrome document, so the chrome can
 * draw only around it; anything drawn where the page is goes under it. A flight
 * therefore appears whole just outside the page's edge that faces the button,
 * popping out as if thrown from the page, and bows away from the page, so the
 * whole path stays in the chrome. (The first version started under the page
 * and slid out; in Sol it read as the icon falling under the page, user 2026-12-21.) */

export type Point = { x: number; y: number };
export type Box = { left: number; top: number; right: number; bottom: number };
export type FlightPath = { from: Point; control: Point; to: Point; edge: 'left' | 'top' | 'right' | 'none';
  /** Start size as a share of FLIGHT_ICON: less where the gap above the page is lower than the icon. */
  startScale: number;
  /** Most lean (degrees) mid-flight, signed by the direction of travel. */
  lean: number };

/** Per-flight variety, each in -1..1 (0 = the plain path): where along the page
 * edge the icon appears, how strongly the arc bows, how far it leans. The UI
 * draws them at random, so no two flights look alike; tests pass fixed ones. */
export type FlightVariation = { along: number; bow: number; lean: number };
export const PLAIN_FLIGHT: FlightVariation = { along: 0, bow: 0, lean: 0 };
export function randomVariation(random: () => number = Math.random): FlightVariation {
  const spread = () => random() * 2 - 1;
  return { along: spread(), bow: spread(), lean: spread() };
}

/** Icon size in CSS px at the start of the flight (as the popover's rows). */
export const FLIGHT_ICON = 34;
/** At most this many flights per batch: a page that starts ten downloads at once shows three. */
export const MAX_FLIGHTS = 3;
/** Later flights of one batch leave this much later, so they read as a short queue. */
export const FLIGHT_STAGGER_MS = 110;
const GAP = 4;      // the icon starts this far outside the page edge
const MARGIN = 10;  // keep the curve this far from the window's top and left edges

const clamp = (value: number, min: number, max: number) => Math.min(Math.max(value, min), Math.max(min, max));

/** Where the flight starts and how it bows; |page| is where the page shows
 * (the shell's .web-slot), or for the floating sidebar a box just past the
 * viewport's right edge. */
export function flightPath(page: Box, target: Box, variation: FlightVariation = PLAIN_FLIGHT): FlightPath {
  const to = { x: (target.left + target.right) / 2, y: (target.top + target.bottom) / 2 };
  const along = clamp(variation.along, -1, 1), bowing = clamp(variation.bow, -1, 1);
  const width = page.right - page.left, height = page.bottom - page.top;
  let from: Point, away: Point, edge: FlightPath['edge'], startScale = 1;
  const half = FLIGHT_ICON / 2;
  if (to.x <= page.left) {
    // The button is left of the page (the sidebar header, or the top bar over a docked sidebar):
    // beside the left edge, below the button, so the icon rises into it.
    from = { x: page.left - GAP - half, y: clamp(Math.max(to.y + 150, page.top + height * .36) + along * 90, page.top + 40, page.bottom - 40) };
    away = { x: -1, y: 0 }; edge = 'left';
  } else if (to.x >= page.right) {
    from = { x: page.right + GAP + half, y: clamp(Math.max(to.y + 150, page.top + height * .36) + along * 90, page.top + 40, page.bottom - 40) };
    away = { x: 1, y: 0 }; edge = 'right';
  } else if (to.y <= page.top) {
    // The top bar over a hidden sidebar: in the bar just above the page, right of
    // the button, so the icon glides along the bar into it. A low bar gets a smaller icon.
    const size = clamp(page.top - 2 * GAP, FLIGHT_ICON / 2, FLIGHT_ICON);
    startScale = size / FLIGHT_ICON;
    from = { x: clamp(Math.max(to.x + 180, page.left + width * .42) + along * 120, Math.max(page.left + 40, to.x + 120), page.right - 40), y: page.top - GAP - size / 2 };
    away = { x: 0, y: -1 }; edge = 'top';
  } else {
    // The button over the page (should not happen): a short hop from just below it.
    from = { x: to.x + 60, y: to.y + 90 };
    away = { x: 0, y: -1 }; edge = 'none';
  }
  const dx = to.x - from.x, dy = to.y - from.y;
  const length = Math.hypot(dx, dy) || 1;
  // The chord's normal that points away from the page.
  let normal = { x: -dy / length, y: dx / length };
  if (normal.x * away.x + normal.y * away.y < 0) normal = { x: -normal.x, y: -normal.y };
  const mid = { x: (from.x + to.x) / 2, y: (from.y + to.y) / 2 };
  // Flatten the bow until the curve stays inside the window (above and left of
  // it there is nothing to draw on; a button that sits nearer the edge sets the limit).
  const limit = { x: Math.min(MARGIN, to.x, from.x), y: Math.min(edge === 'top' ? half * startScale + 2 : MARGIN, to.y, from.y) };
  const lean = (to.x < from.x ? -1 : to.x > from.x ? 1 : 0) * 9 * (1 + clamp(variation.lean, -1, 1) * .4);
  let path: FlightPath = { from, to, edge, startScale, lean, control: mid };
  for (let bow = length * .28 * (1 + bowing * .4), tries = 0; tries < 24; bow *= .85, ++tries) {
    const candidate = { from, to, edge, startScale, lean, control: { x: mid.x + normal.x * bow, y: mid.y + normal.y * bow } };
    if (extreme(candidate, 'x') >= limit.x - 1e-6 && extreme(candidate, 'y') >= limit.y - 1e-6) { path = candidate; break; }
  }
  return path;
}

/** The smallest coordinate the curve reaches on one axis. */
function extreme(path: FlightPath, axis: 'x' | 'y') {
  const a = path.from[axis], b = path.control[axis], c = path.to[axis];
  const denominator = a - 2 * b + c;
  const t = Math.abs(denominator) < 1e-9 ? 0 : clamp((a - b) / denominator, 0, 1);
  const u = 1 - t;
  return Math.min(a, c, u * u * a + 2 * u * t * b + t * t * c);
}

export function pointOnPath(path: FlightPath, t: number): Point {
  const u = 1 - t;
  return {
    x: u * u * path.from.x + 2 * u * t * path.control.x + t * t * path.to.x,
    y: u * u * path.from.y + 2 * u * t * path.control.y + t * t * path.to.y,
  };
}

/** CSS-style cubic-bezier(x1, y1, x2, y2) easing (x solved by bisection: exact enough for keyframes). */
export function cubicBezier(x1: number, y1: number, x2: number, y2: number) {
  const curve = (a: number, b: number, s: number) => 3 * a * s * (1 - s) ** 2 + 3 * b * s * s * (1 - s) + s ** 3;
  return (t: number) => {
    const x = clamp(t, 0, 1);
    let low = 0, high = 1;
    for (let i = 0; i < 40; ++i) { const mid = (low + high) / 2; if (curve(x1, x2, mid) < x) low = mid; else high = mid; }
    return curve(y1, y2, (low + high) / 2);
  };
}
/** Leaves the page decisively (it starts hidden under it), long soft landing in the button. */
export const travel = cubicBezier(.4, 0, .2, 1);
/** The button takes the file as it fades into it, a little before the flight ends. */
export const CATCH_AT = .86;

/** 480–680 ms: longer paths take a little longer, never sluggish. */
export function flightDuration(path: FlightPath) {
  const length = Math.hypot(path.to.x - path.from.x, path.to.y - path.from.y);
  return Math.round(clamp(440 + length * .32, 480, 680));
}

const POP = .24;
/** Ease-out with a slight overshoot (peaks near 1.1). */
function backOut(x: number) {
  const c1 = 1.2, c3 = c1 + 1;
  return 1 + c3 * (x - 1) ** 3 + c1 * (x - 1) ** 2;
}

export type FlightFrame = { offset: number; transform: string; opacity: number };
/** Sampled keyframes (the Web Animations API cannot follow a curve itself).
 * The element is FLIGHT_ICON square and positioned at the viewport's origin. */
export function flightKeyframes(path: FlightPath, landing: number, samples = 32): FlightFrame[] {
  const endScale = clamp(landing / FLIGHT_ICON, .25, 1);
  // Lean into the direction of travel, then straighten as it lands.
  const lean = path.lean;
  const frames: FlightFrame[] = [];
  for (let i = 0; i <= samples; ++i) {
    const t = i / samples;
    const p = travel(t);
    const point = pointOnPath(path, p);
    // Pops out of the page edge (a small overshoot), then shrinks towards the button.
    const pop = t < POP ? .5 + .5 * backOut(t / POP) : 1;
    const scale = pop * (path.startScale + (endScale - path.startScale) * p * p);
    const tilt = lean * Math.sin(Math.PI * p);
    const rotate = Math.abs(tilt) < .005 ? 0 : tilt;
    const opacity = t < .08 ? t / .08 : t > .84 ? Math.max(0, (1 - t) / .16) : 1;
    frames.push({
      offset: Math.round(t * 1e4) / 1e4,
      transform: `translate(${(point.x - FLIGHT_ICON / 2).toFixed(1)}px, ${(point.y - FLIGHT_ICON / 2).toFixed(1)}px) rotate(${rotate.toFixed(2)}deg) scale(${scale.toFixed(3)})`,
      opacity: Math.round(opacity * 1000) / 1000,
    });
  }
  return frames;
}

/** Which downloads are new since this document last looked. The first look
 * only records (a document that opens late must not replay old downloads);
 * later, the counter going up means downloads started, the ids not seen
 * before name them. A rise without a new row still flies a generic file. */
export type ArrivalState = { started: number; ids: number[] } | undefined;
export type Arrival = { id?: number; name?: string };
export function noteArrivals(state: ArrivalState, started: number, items: DownloadItem[]): { state: ArrivalState; arrivals: Arrival[] } {
  const ids = items.map(item => item.id);
  if (!state) return { state: { started, ids }, arrivals: [] };
  const known = new Set(state.ids);
  const next = { started: Math.max(state.started, started), ids: [...new Set([...state.ids, ...ids])].slice(-200) };
  const count = Math.min(started - state.started, MAX_FLIGHTS);
  if (count <= 0) return { state: next, arrivals: [] };
  // The list is newest first; fly in the order they started.
  const fresh = items.filter(item => !known.has(item.id)).slice(0, count).reverse();
  const arrivals: Arrival[] = fresh.map(item => ({ id: item.id, name: item.name }));
  if (!arrivals.length) arrivals.push({});
  return { state: next, arrivals };
}
