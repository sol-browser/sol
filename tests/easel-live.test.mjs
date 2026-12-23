import test from 'node:test';
import assert from 'node:assert/strict';
import { nextPress, queued, readLiveFrame } from '../apps/browser-ui/src/easel-live.ts';

const state = more => ({ seq: 1, width: 2, height: 1, cursor: 'default', title: '', artist: '', session: false, playing: false, previous: false, next: false,
  audible: false, ended: false, ...more });
function body(value, pixels = []) {
  const json = new TextEncoder().encode(JSON.stringify(value)), out = new Uint8Array(4 + json.length + pixels.length);
  new DataView(out.buffer).setUint32(0, json.length, true); out.set(json, 4); out.set(pixels, 4 + json.length);
  return out.buffer;
}

test('a frame is its state, then its pixels', () => {
  const pixels = [1, 2, 3, 255, 4, 5, 6, 255];
  const read = readLiveFrame(body(state({ title: 'Пісня' }), pixels));
  assert.equal(read.state.title, 'Пісня');
  assert.deepEqual([...read.pixels], pixels);
  assert.equal(readLiveFrame(body(state())).pixels, undefined);
});

test('a broken frame is refused', () => {
  for (const bad of [new ArrayBuffer(2), new Uint8Array([255, 255, 0, 0, 1]).buffer, body(state(), [1, 2, 3]), body(state({ width: 'x' })), body(state({ ended: 1 }))])
    assert.throws(() => readLiveFrame(bad));
});

test('moves replace each other, wheel steps add up, clicks keep their order', () => {
  const move = x => ({ k: 'move', x, y: 0, m: 0, h: 0 }), wheel = dy => ({ k: 'wheel', x: 1, y: 1, dx: 0, dy, m: 0, h: 0 }), down = { k: 'down', x: 2, y: 0, m: 0, h: 1, b: 0, c: 1 };
  const events = [move(1), move(2), down, move(3), wheel(10), wheel(5)].reduce(queued, []);
  assert.deepEqual(events, [move(2), down, move(3), wheel(15)]);
});

test('presses close in time and place count as a double and a triple click', () => {
  const at = (last, x, time) => nextPress(last, x, 0, time);
  let press = at(undefined, 0, 0); assert.equal(press.count, 1);
  press = at(press, 2, 200); assert.equal(press.count, 2);
  press = at(press, 2, 400); assert.equal(press.count, 3);
  assert.equal(at(press, 2, 600).count, 1);
  assert.equal(at(press, 40, 500).count, 1);
  assert.equal(at(press, 2, 1200).count, 1);
});
