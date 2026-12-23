// What a live page card says about itself, with a frame of its region when there is a new one
// (native code: easels/easel_live.h, EaselLiveFrame). Pure, no DOM.

export type LiveState = { seq: number; width: number; height: number; cursor: string; title: string; artist: string;
  session: boolean; playing: boolean; previous: boolean; next: boolean; audible: boolean; ended: boolean };

/** Pointer, wheel, key and text events, in the region's CSS pixels. |m|: shift 1, ctrl 2, alt 4; |h|: the buttons held. */
export type LiveEvent =
  | { k: 'move' | 'leave' | 'down' | 'up'; x: number; y: number; m: number; h: number; b?: number; c?: number }
  | { k: 'wheel'; x: number; y: number; dx: number; dy: number; m: number; h: number }
  | { k: 'key'; down: boolean; code: number; key: string; m: number }
  | { k: 'text'; s: string }
  | { k: 'focus'; on: boolean };

const TEXTS = ['cursor', 'title', 'artist'] as const, NUMBERS = ['seq', 'width', 'height'] as const;
const FLAGS = ['session', 'playing', 'previous', 'next', 'audible', 'ended'] as const;

/** A length, that many bytes of JSON, then width x height RGBA pixels or nothing. */
export function readLiveFrame(body: ArrayBuffer): { state: LiveState; pixels?: Uint8ClampedArray<ArrayBuffer> } {
  if (body.byteLength < 4) throw new Error('Invalid frame');
  const length = new DataView(body).getUint32(0, true);
  if (length > body.byteLength - 4) throw new Error('Invalid frame');
  const state = JSON.parse(new TextDecoder().decode(new Uint8Array(body, 4, length))) as LiveState;
  if (NUMBERS.some(key => !Number.isInteger(state[key]) || state[key] < 0) || TEXTS.some(key => typeof state[key] !== 'string') ||
      FLAGS.some(key => typeof state[key] !== 'boolean')) throw new Error('Invalid frame');
  const rest = body.byteLength - 4 - length;
  if (!rest) return { state };
  if (rest !== state.width * state.height * 4) throw new Error('Invalid frame');
  return { state, pixels: new Uint8ClampedArray(body, 4 + length, rest) };
}

export type Press = { x: number; y: number; at: number; count: number };
/** Pointer events do not say which click of a double or triple click they are. */
export function nextPress(last: Press | undefined, x: number, y: number, at: number): Press {
  const again = last && at - last.at < 500 && Math.abs(x - last.x) < 5 && Math.abs(y - last.y) < 5;
  return { x, y, at, count: again ? last.count % 3 + 1 : 1 };
}

/** Adds an event to those waiting to be sent: moves replace a move just before them, wheel steps add up. */
export function queued(events: readonly LiveEvent[], event: LiveEvent): LiveEvent[] {
  const last = events.at(-1);
  if (last?.k === 'move' && event.k === 'move') return [...events.slice(0, -1), event];
  if (last?.k === 'wheel' && event.k === 'wheel') return [...events.slice(0, -1), { ...event, dx: event.dx + last.dx, dy: event.dy + last.dy }];
  return [...events, event];
}
