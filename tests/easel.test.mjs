import assert from 'node:assert/strict';
import test from 'node:test';
import * as easel from '../apps/browser-ui/src/easel-model.ts';

const item = (id, extra = {}) => ({ type: 'rect', id, x: 0, y: 0, w: 100, h: 50, color: 'auto', width: 4, ...extra });

test('a saved board comes back, damaged items are left out', () => {
  const picture = 'a'.repeat(32);
  const good = [item('a'), { type: 'text', id: 'b', x: 1, y: 2, w: 30, h: 20, text: 'Hi', color: 'red', size: 24 },
    { type: 'picture', id: 'c', x: 0, y: 0, w: 5, h: 5, picture }, { type: 'link', id: 'd', x: 0, y: 0, w: 280, h: 64, url: 'https://example.com/' },
    easel.strokeItem([{ x: 5, y: 5 }, { x: 25, y: 45 }], 'blue', 4)];
  const board = { version: 1, paper: 'sand', items: good };
  assert.deepEqual(easel.parseBoard(JSON.stringify(board)), board);
  const bad = [item('a'), item('a'), item('e', { x: null }), item('f', { w: -1 }), item('g', { x: 1e9 }), { type: 'script', id: 'h', x: 0, y: 0, w: 1, h: 1 },
    { type: 'link', id: 'i', x: 0, y: 0, w: 1, h: 1, url: 'javascript:alert(1)' }, { type: 'link', id: 'j', x: 0, y: 0, w: 1, h: 1, url: 'https://user:pass@example.com/' },
    { type: 'picture', id: 'k', x: 0, y: 0, w: 1, h: 1, picture: '../board' }, { type: 'text', id: 'l', x: 0, y: 0, w: 1, h: 1, text: '  ' },
    { type: 'stroke', id: 'm', x: 0, y: 0, w: 1, h: 1, pw: 1, ph: 1, points: [1, 2, 3] }, null, 7];
  assert.deepEqual(easel.parseBoard(JSON.stringify({ version: 1, paper: 'plaid', items: bad })), { version: 1, paper: 'graphite', items: [item('a')] });
  assert.deepEqual(easel.parseBoard(''), easel.emptyBoard());
  for (const broken of ['{}', '[]', '{"version":2,"items":[]}', 'x']) assert.throws(() => easel.parseBoard(broken));
});

test('zoom keeps the point under the cursor', () => {
  const camera = { x: 100, y: -40, zoom: 1 }, at = { x: 320, y: 200 };
  const before = easel.toBoard(camera, at), closer = easel.zoomAt(camera, at, 2.5);
  assert.deepEqual(easel.toBoard(closer, at), before);
  assert.equal(easel.zoomAt(camera, at, 100).zoom, easel.MAX_ZOOM);
  assert.equal(easel.zoomAt(camera, at, 0).zoom, easel.MIN_ZOOM);
});

test('fit shows the whole board', () => {
  const box = { x: -500, y: 200, w: 4000, h: 1000 }, view = { w: 1200, h: 800 }, camera = easel.fit(box, view);
  const a = { x: (box.x - camera.x) * camera.zoom, y: (box.y - camera.y) * camera.zoom };
  assert.ok(a.x >= 79 && a.y >= 79 && a.x + box.w * camera.zoom <= 1121 && a.y + box.h * camera.zoom <= 721);
  assert.equal(easel.fit({ x: 0, y: 0, w: 10, h: 10 }, view).zoom, 1);
  assert.equal(easel.fit(undefined, view).zoom, 1);
});

test('a pen line becomes a stroke that scales with its box', () => {
  const stroke = easel.strokeItem([{ x: 10, y: 10 }, { x: 10.2, y: 10 }, { x: 30, y: 20 }, { x: 50, y: 10 }], 'auto', 4);
  assert.deepEqual([stroke.x, stroke.y, stroke.w, stroke.h, stroke.points], [10, 10, 40, 10, [0, 0, 20, 10, 40, 0]]);
  assert.equal(easel.strokePath(stroke), 'M0 0Q20 10 30 5L40 0');
  assert.equal(easel.strokePath({ ...stroke, w: 80, h: 20 }), 'M0 0Q40 20 60 10L80 0');
  assert.match(easel.strokePath(easel.strokeItem([{ x: 3, y: 3 }], 'auto', 4)), /^M0 0l/);
  assert.equal(easel.strokeItem([], 'auto', 4), undefined);
});

test('items move, resize, reorder and duplicate', () => {
  const items = [item('a'), item('b'), item('c')], only = new Set(['a']);
  assert.deepEqual(easel.moveBy(only, 5, -5)(items).map(i => [i.x, i.y]), [[5, -5], [0, 0], [0, 0]]);
  assert.deepEqual(easel.toFront(only)(items).map(i => i.id), ['b', 'c', 'a']);
  assert.deepEqual(easel.toBack(new Set(['c']))(items).map(i => i.id), ['c', 'a', 'b']);
  assert.deepEqual(easel.remove(only)(items).map(i => i.id), ['b', 'c']);
  const [copy] = easel.duplicated(items, only);
  assert.ok(copy.id !== 'a' && copy.x === 24);
  const size = (...how) => { const { w, h } = easel.resized(...how); return [w, h]; };
  assert.deepEqual(size(item('a'), 10, -500, true), [110, easel.MIN_SIZE]);
  const picture = { type: 'picture', id: 'p', x: 0, y: 0, w: 200, h: 100, picture: 'a'.repeat(32) };
  assert.deepEqual(size(picture, 100, 50), [300, 150]);
  assert.deepEqual(size(picture, 100, -100).map(n => n / size(picture, 100, -100)[1]), [2, 1]);  // Off the diagonal: still in proportion.
  assert.deepEqual(size(picture, -900, -900), [2 * easel.MIN_SIZE, easel.MIN_SIZE]);
  assert.deepEqual(size(picture, 50, 0, true), [250, 100]);
  const flat = { type: 'arrow', id: 'f', x: 0, y: 0, w: 100, h: 0, flipX: false, flipY: false, color: 'auto', width: 4 };
  assert.deepEqual([size(flat, 50, 9), size(flat, -500, 0)], [[150, 0], [easel.MIN_SIZE, 0]]);
  const text = { type: 'text', id: 't', x: 0, y: 0, w: 100, h: 20, text: 'x', color: 'auto', size: 16 };
  for (const free of [false, true]) assert.deepEqual([...size(text, 100, 20, free), easel.resized(text, 100, 20, free).size], [200, 40, 32]);
  assert.deepEqual(easel.placedPicture({ w: 1280, h: 640 }, { x: 0, y: 0 }), { x: -320, y: -160, w: 640, h: 320 });
});

test('undo and redo', () => {
  const first = easel.emptyBoard(), second = { ...first, items: [item('a')] }, third = { ...first, items: [] };
  let history = easel.commit(easel.commit(easel.startHistory(first), second), third);
  assert.equal(easel.commit(history, third), history);
  history = easel.undo(history); assert.equal(history.now, second);
  history = easel.undo(easel.undo(history)); assert.equal(history.now, first);
  history = easel.redo(history); assert.equal(history.now, second);
  assert.equal(easel.redo(easel.commit(history, first)).now, first);
});

const waiting = (picture, more = {}) => JSON.stringify({ url: 'https://example.com/a', title: 'A', profile: 'default', picture, capturedAt: 1000,
  view: { w: 1200, h: 800 }, scroll: { x: 0, y: 300 }, region: { x: 10, y: 20, w: 400, h: 200 }, ...more });

test('a captured region becomes a card, once', () => {
  const card = easel.arrivedCard(waiting('a'.repeat(32)), { x: 0, y: 0 });
  assert.deepEqual([card.type, card.w, card.h, card.every, card.id], ['page', 400, 200 + easel.CARD_STRIP, 60, `card-${'a'.repeat(24)}`]);
  assert.deepEqual(easel.parseBoard(JSON.stringify({ version: 1, items: [card, card] })).items, [card]);
  const wide = easel.resized(card, 400, 0);
  assert.deepEqual([wide.w, wide.h], [800, 400 + easel.CARD_STRIP]);
  for (const bad of ['nonsense', waiting('zz'), waiting('a'.repeat(32), { url: 'file:///c:/x' }), waiting('a'.repeat(32), { region: { x: 0, y: 0, w: 0, h: 5 } }),
    waiting('a'.repeat(32), { profile: '' })]) assert.equal(easel.arrivedCard(bad, { x: 0, y: 0 }), undefined);
});

test('only stale cards are brought up to date, the oldest first', () => {
  const card = (id, capturedAt, more) => ({ ...easel.arrivedCard(waiting('a'.repeat(32)), { x: 0, y: 0 }), id, capturedAt, ...more });
  const hour = 3_600_000, now = 10 * hour, old = now - 2 * hour;
  const items = [item('text'), card('fresh', now - 1000), card('old', old), card('older', old - 1), card('off', 0, { every: 0 })];
  assert.equal(easel.staleCard(items, new Map(), now).id, 'older');
  assert.equal(easel.staleCard(items, new Map([['older', now - 1]]), now).id, 'old');
  assert.equal(easel.staleCard(items, new Map([['older', now], ['old', now]]), now), undefined);
  const quick = card('quick', now - 5 * 60_000, { every: 5 });
  assert.equal(easel.staleCard([quick], new Map(), now - 1), undefined);
  assert.equal(easel.staleCard([quick], new Map(), now).id, 'quick');
  // Boards saved before there was a choice had only a switch.
  const saved = more => easel.parseBoard(JSON.stringify({ version: 1, items: [{ ...quick, every: undefined, ...more }] })).items[0].every;
  assert.deepEqual([saved({ auto: true }), saved({ auto: false }), saved({ every: 15 }), saved({ every: 7 })], [60, 0, 15, 60]);
});

test('a new picture is not a step to undo', () => {
  const card = easel.arrivedCard(waiting('a'.repeat(32)), { x: 0, y: 0 });
  const first = { ...easel.emptyBoard(), items: [card] }, moved = { ...first, items: easel.moveBy(new Set([card.id]), 50, 0)(first.items) };
  let history = easel.withCard(easel.commit(easel.startHistory(first), moved), card.id, { picture: 'b'.repeat(32), title: 'B', capturedAt: 5 });
  assert.deepEqual([history.now.items[0].picture, history.now.items[0].x, history.past.length], ['b'.repeat(32), card.x + 50, 1]);
  history = easel.undo(history);
  assert.deepEqual([history.now.items[0].picture, history.now.items[0].x], ['b'.repeat(32), card.x]);
});

test('only web addresses become links', () => {
  assert.equal(easel.webAddress(' https://Example.com/a b '), undefined);
  assert.equal(easel.webAddress('https://Example.com'), 'https://example.com/');
  for (const text of ['example.com', 'file:///c:/x', 'javascript:1', 'https://u@example.com']) assert.equal(easel.webAddress(text), undefined);
  assert.equal(easel.linkHost('https://www.example.com/x'), 'example.com');
});

test('board addresses are internal pages', async () => {
  const { internalPage, shownAddress } = await import('../apps/browser-ui/src/internal-pages.ts');
  const url = 'sol://ui/easel/00000000-0000-4000-8000-000000000001.html';
  assert.equal(internalPage(url)?.titleId, 'easel.title');
  assert.equal(shownAddress(url), url);
  assert.equal(internalPage('sol://easels')?.url, 'sol://ui/easels.html');
  assert.equal(internalPage('sol://ui/easel/x.html'), undefined);
});

test('a card keeps where its player was, a damaged place is left out', () => {
  const card = media => ({ type: 'page', id: 'p', x: 0, y: 0, w: 400, h: 340, url: 'https://example.com/', title: 'Film', profile: 'default', picture: 'a'.repeat(32),
    capturedAt: 1, every: 60, view: { w: 1200, h: 800 }, scroll: { x: 0, y: 0 }, region: { x: 0, y: 0, w: 400, h: 300 }, ...(media === undefined ? {} : { media }) });
  const read = media => easel.parseBoard(JSON.stringify({ version: 1, paper: 'graphite', items: [card(media)] })).items[0];
  assert.deepEqual(read({ at: 75.5, duration: 634 }).media, { at: 75.5, duration: 634 });
  for (const bad of [undefined, null, 5, {}, { at: 0, duration: 9 }, { at: 9, duration: 9 }, { at: 'x', duration: 9 }, { at: -1, duration: 9 }]) assert.ok(!('media' in read(bad)));
});
