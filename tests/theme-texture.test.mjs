import test from 'node:test';
import assert from 'node:assert/strict';
import { isScene, parseTexture, saveTexture, startingStrength, textureKey, watchTexture } from '../apps/browser-ui/src/theme-texture.ts';
import { lattice, materials, sceneBlend, scenes, seeded } from '../apps/browser-ui/src/texture-art.ts';

test('only built-in materials and scenes are stored; older values fall back to grain', () => {
  for (const kind of [...materials, ...scenes]) assert.equal(parseTexture(kind), kind);
  for (const old of [null, '', 'stripes', 'dots', 'grid', 'screen:1234', 'data:image/webp;base64,YQ==', 'url(https://example.org)'])
    assert.equal(parseTexture(old), 'grain');
  assert.notEqual(textureKey('a'), textureKey('b'));
});

test('scenes start stronger than materials and use the window blend for their art', () => {
  assert.ok(scenes.every(isScene) && !materials.some(isScene));
  assert.ok(startingStrength('dunes') > startingStrength('linen'));
  assert.equal(sceneBlend('aurora', true), 'screen');
  assert.equal(sceneBlend('aurora', false), 'multiply');
  for (const relief of ['dunes', 'silk', 'peaks']) for (const dark of [true, false])
    assert.equal(sceneBlend(relief, dark), 'overlay');
});

test('a choice is saved per space and reaches watchers in this window', t => {
  const store = new Map();
  const listeners = new Map();
  globalThis.localStorage = { getItem: key => store.get(key) ?? null, setItem: (key, value) => store.set(key, value), removeItem: key => store.delete(key) };
  globalThis.window = {
    addEventListener: (type, fn) => listeners.set(type, [...(listeners.get(type) ?? []), fn]),
    removeEventListener: (type, fn) => listeners.set(type, (listeners.get(type) ?? []).filter(f => f !== fn)),
    dispatchEvent: event => { for (const fn of listeners.get(event.type) ?? []) fn(event); return true; },
  };
  t.after(() => { delete globalThis.localStorage; delete globalThis.window; });
  const seen = [];
  const stop = watchTexture('space-1', texture => seen.push(texture));
  saveTexture('space-1', 'peaks');
  saveTexture('space-2', 'denim');
  saveTexture('space-1', 'grain');
  stop();
  saveTexture('space-1', 'sand');
  assert.deepEqual(seen, ['grain', 'peaks', 'grain']);
  assert.equal(store.get(textureKey('space-2')), 'denim');
  assert.equal(store.get(textureKey('space-1')), 'sand');
});

test('art is seeded, so every window draws the same picture', () => {
  const a = seeded(42), b = seeded(42);
  assert.deepEqual(Array.from({ length: 5 }, a), Array.from({ length: 5 }, b));
  assert.ok(Array.from({ length: 1000 }, seeded(7)).every(value => value >= 0 && value < 1));
});

test('material noise repeats exactly at the tile edge (no seams)', () => {
  const noise = lattice(seeded(3), 8, 4);
  for (const [x, y] of [[0, 0], [1.25, .5], [3.7, 2.2], [7.99, 3.99]]) {
    assert.ok(Math.abs(noise(x, y) - noise(x + 8, y)) < 1e-6);
    assert.ok(Math.abs(noise(x, y) - noise(x, y + 4)) < 1e-6);
  }
});
