import test from 'node:test';
import assert from 'node:assert/strict';
import { parseSiteInfo, isCustomized, siteHost, isSecure, PERMISSIONS, parseReaderSettings } from '../apps/browser-ui/src/site-model.ts';
import { parseLibraryBoosts, filterBoosts, boostParts } from '../apps/browser-ui/src/library-boosts-model.ts';
import { parseBoostState, isEmpty, NEUTRAL_LOOK, EMPTY_BOOST, FONTS, dotPosition, fromPadPoint, moveDot, nextSize, pickName, shuffled, withRule, withoutZap } from '../apps/browser-ui/src/boost-look.ts';

const site = (patch = {}) => ({ origin: 'https://www.example.com/', media: { camera: false, microphone: false },
  permissions: [{ key: 'camera', value: 'ask' }, { key: 'location', value: 'block' }, { key: 'popups', value: 'block' }], ...patch });

test('accepts native site settings and labels the host', () => {
  const info = parseSiteInfo(site());
  assert.equal(info.permissions.length, 3);
  assert.equal(siteHost(info.origin), 'example.com');
  assert.equal(isSecure(info.origin), true);
  assert.equal(isSecure('http://localhost:8080/'), false);
});

test('a browser page has no permissions', () => {
  assert.deepEqual(parseSiteInfo(site({ origin: '', permissions: [] })).permissions, []);
  assert.throws(() => parseSiteInfo(site({ origin: '' })), /without a site/);
});

test('rejects unknown keys, duplicates, impossible values and odd origins', () => {
  for (const [name, patch] of [
    ['unknown key', { permissions: [{ key: 'usb', value: 'allow' }] }],
    ['duplicate key', { permissions: [{ key: 'camera', value: 'ask' }, { key: 'camera', value: 'allow' }] }],
    ['ask for pop-ups', { permissions: [{ key: 'popups', value: 'ask' }] }],
    ['unknown value', { permissions: [{ key: 'camera', value: 'maybe' }] }],
    ['path in origin', { origin: 'https://example.com/path' }],
    ['script origin', { origin: 'javascript:alert(1)' }],
    ['media not boolean', { media: { camera: 'yes', microphone: false } }],
  ]) assert.throws(() => parseSiteInfo(site(patch)), undefined, name);
});

test('customized means different from Chrome defaults (ask; pop-ups blocked)', () => {
  assert.equal(isCustomized(parseSiteInfo(site({ permissions: [{ key: 'camera', value: 'ask' }, { key: 'popups', value: 'block' }] }))), false);
  assert.equal(isCustomized(parseSiteInfo(site())), true);
  assert.equal(isCustomized(parseSiteInfo(site({ permissions: [{ key: 'popups', value: 'allow' }] }))), true);
  assert.deepEqual(PERMISSIONS.popups.values, ['allow', 'block']);
});

test('extensions from the native catalog are validated', async () => {
  const { parseExtensions } = await import('../apps/browser-ui/src/site-model.ts');
  const row = (patch = {}) => ({ id: 'eimadpbcbfnmbkopoojfekhnkhdbieeh', name: 'Dark Reader', icon: 'data:image/png;base64,iVBORw0KGgo=', popup: true, options: false, ...patch });
  assert.equal(parseExtensions([row()])[0].name, 'Dark Reader');
  assert.equal(parseExtensions([row({ icon: '' })])[0].icon, '');
  assert.throws(() => parseExtensions([row({ id: 'not-an-id' })]), /Invalid extension/);
  assert.throws(() => parseExtensions([row(), row()]), /Invalid extension/);
  assert.throws(() => parseExtensions([row({ icon: 'https://evil.example/x.png' })]), /icon/);
  assert.throws(() => parseExtensions([row({ icon: 'data:image/svg+xml;base64,PHN2Zz4=' })]), /icon/);
  assert.throws(() => parseExtensions([row({ icon: 'data:image/png;base64,"><script>' })]), /icon/);
  assert.throws(() => parseExtensions([row({ name: '' })]), /Invalid extension/);
  assert.throws(() => parseExtensions({}), /Invalid extensions/);
});

test('accepts a site\'s Boosts and rejects a malformed list', () => {
  const boosts = [{ id: '000000000000000a', name: 'Reading', active: true }, { id: '000000000000000b', name: 'My Boost', active: false }];
  const info = parseSiteInfo(site({ boost: { host: 'example.com', boosts } }));
  assert.deepEqual(info.boost, { host: 'example.com', boosts });
  assert.deepEqual(parseSiteInfo(site({ boost: { host: 'example.com', boosts: [] } })).boost, { host: 'example.com', boosts: [] });
  assert.equal(parseSiteInfo(site()).boost, undefined);
  for (const boost of [{ host: 'Exa mple', boosts }, { host: 'example.com' }, { host: 'example.com', boosts: [{ ...boosts[0], id: 'x' }] },
    { host: 'example.com', boosts: [{ ...boosts[0], active: 'yes' }] }, { host: 'example.com', boosts: boosts.map(b => ({ ...b, active: true })) }, 'h1{}'])
    assert.throws(() => parseSiteInfo(site({ boost })), /Invalid Boost/, JSON.stringify(boost));
});

const editorState = (boost, patch = {}) => JSON.stringify({ host: 'example.com', id: '000000000000000a', name: 'My Boost', saved: true, page: true, code: false,
  picking: '', boost, ...patch });

test('parses the Boost editor state', () => {
  const look = { hue: 200, tint: 40, hue2: 330, tint2: 60, brightness: -10, contrast: 0, saturation: 5, dark: 1, font: 7, size: 10, caps: 1 };
  const boost = { color: true, css: 'h1{color:red}', look, zaps: ['#ad'], zapLabels: ['Sponsored'], focus: ['main'], focusLabels: ['Article'] };
  const state = parseBoostState(editorState(boost, { picking: 'zap' }));
  assert.deepEqual(state, { host: 'example.com', id: '000000000000000a', name: 'My Boost', saved: true, page: true, code: false, picking: 'zap', boost });
  assert.equal(parseBoostState(editorState(boost, { picking: '', picked: '#main > h1' })).picked, '#main > h1', 'the code picker hands its selector over');
  assert.equal(parseBoostState(editorState(boost, { id: '' , saved: false })).saved, false, 'a new Boost has no id yet on the page side');
  assert.equal(isEmpty({ ...EMPTY_BOOST, look: { ...NEUTRAL_LOOK, hue: 120 } }), true);
  for (const bad of [{ ...look, hue: 360 }, { ...look, font: 21 }, { ...look, tint: 1.5 }, { ...look, dark: 2 }, undefined])
    assert.throws(() => parseBoostState(editorState({ ...boost, look: bad })), /Invalid Boost/);
  for (const patch of [{ picking: 'other' }, { id: 'zzz' }, { saved: 'yes' }, { code: 1 }, { picked: 7 }])
    assert.throws(() => parseBoostState(editorState(boost, patch)), /Invalid Boost/, JSON.stringify(patch));
  for (const bad of [{ zaps: [1] }, { focus: 'main' }, { color: 'yes' }])
    assert.throws(() => parseBoostState(editorState({ ...boost, ...bad })), /Invalid Boost/, JSON.stringify(bad));
  assert.deepEqual(moveDot(NEUTRAL_LOOK, 'tint', { hue: 100, tint: 50 }), { hue: 100, tint: 50, hue2: 280, tint2: 35 });
  assert.deepEqual(moveDot(look, 'tint', { hue: 300, tint: 40 }), { hue: 300, tint: 40, hue2: 120, tint2: 60 });
  assert.deepEqual(moveDot(look, 'accent', { hue: 10, tint: 20 }), { hue: 190, hue2: 10, tint2: 20 });
  const p = dotPosition({ ...look, hue: 90, tint: 100 });
  assert.deepEqual(fromPadPoint(p.x, p.y), { hue: 90, tint: 100 });
});

test('Boost picks: labels are optional, one per pick, and name the element', () => {
  const raw = (boost) => editorState({ color: true, css: '', look: { ...NEUTRAL_LOOK }, zaps: [], focus: [], ...boost });
  // A Boost saved before labels existed: every pick gets an empty label.
  assert.deepEqual(parseBoostState(raw({ zaps: ['#a', '#b'] })).boost.zapLabels, ['', '']);
  // Odd labels never fail the editor; extra ones are dropped, missing ones are empty.
  assert.deepEqual(parseBoostState(raw({ zaps: ['#a', '#b'], zapLabels: ['Ad', 7, 'extra'] })).boost.zapLabels, ['Ad', '']);
  assert.deepEqual(parseBoostState(raw({ focus: ['main', 'aside'], focusLabels: ['Article'] })).boost.focusLabels, ['Article', '']);
  assert.equal(pickName('#feed > div.card:nth-of-type(2)', ''), 'div.card', 'no label: the last step without positions');
  assert.equal(pickName('#feed > div.card:nth-of-type(2)', '  Trending\n now '), 'Trending now');
  assert.equal(pickName('#ad'), '#ad');
  const boost = { ...EMPTY_BOOST, zaps: ['#a', '#b', '#c'], zapLabels: ['A', 'B', 'C'] };
  assert.deepEqual(withoutZap(boost, 1), { ...boost, zaps: ['#a', '#c'], zapLabels: ['A', 'C'] }, 'a label leaves with its Zap');
});

test('Zen\'s editor controls: size steps, shuffle, the code picker\'s rule', () => {
  assert.deepEqual([0, 10, 25, 50, -10].map(nextSize), [10, 25, 50, -10, 0], 'size goes 110, 125, 150, 90, as is');
  assert.equal(nextSize(7), 10, 'an odd size starts the cycle over');
  let n = 0; const random = () => [0.5, 0.9, 0.1, 0.99, 0.6, 0.4, 0.3][n++ % 7];
  const look = shuffled(NEUTRAL_LOOK, random);
  assert.ok(look.font >= 1 && look.font < FONTS.length && [0, 1].includes(look.dark) && look.tint >= 35 && look.hue2 === (look.hue + 180) % 360);
  for (const key of ['brightness', 'contrast', 'saturation']) assert.ok(Math.abs(look[key]) <= 30, key);
  assert.equal(FONTS.length, 21, 'twenty slots and the page\'s own font');
  assert.equal(withRule('', '#ad'), '#ad {\n  \n}\n');
  assert.equal(withRule('h1 { color: red }\n\n', 'main > p'), 'h1 { color: red }\n\nmain > p {\n  \n}\n');
});

test('Library → Boosts: every Boost, searched by name or site, with what it changes', () => {
  const row = (patch = {}) => ({ host: 'github.com', id: '000000000000000a', name: 'Night', active: true, zaps: 2, focus: 0, css: true, color: true, font: false, ...patch });
  const list = parseLibraryBoosts({ boosts: [row(), row({ host: 'news.ycombinator.com', id: '000000000000000b', name: 'Calm', active: false, zaps: 0, css: false, color: false, font: true })] });
  assert.equal(list.length, 2);
  assert.deepEqual(filterBoosts(list, ' night ').map(b => b.name), ['Night'], 'by name, any case');
  assert.deepEqual(filterBoosts(list, 'ycombinator').map(b => b.name), ['Calm'], 'by site');
  assert.equal(filterBoosts(list, '').length, 2);
  assert.deepEqual(boostParts(list[0]), [{ key: 'color' }, { key: 'zaps', count: 2 }, { key: 'css' }]);
  assert.deepEqual(boostParts(list[1]), [{ key: 'font' }]);
  for (const bad of [{ id: 'x' }, { host: 'Exa mple' }, { active: 'yes' }, { zaps: -1 }, { zaps: 1.5 }, { css: 1 }, { name: 'x'.repeat(121) }])
    assert.throws(() => parseLibraryBoosts({ boosts: [row(bad)] }), /Invalid Boosts/, JSON.stringify(bad));
  assert.throws(() => parseLibraryBoosts({}), /Invalid Boosts/);
});

test('the Boost page scripts built in C++ parse as JavaScript', async () => {
  // A raw string's ")JS" end can swallow a script's last parenthesis: every script is parsed here.
  const { readFile } = await import('node:fs/promises');
  const source = (await readFile(new URL('../apps/desktop/src/site/boost_store.cpp', import.meta.url), 'utf8')).replace(/\r\n/g, '\n');
  const scripts = [...source.matchAll(/R"JS\(([\s\S]*?)\)JS"/g)].map(match => match[1]);
  assert.equal(scripts.length, 3, 'picker, scatter and loader');
  const heads = { picker: '(()=>{const g=globalThis,M="zap",B={}', scatter: '(()=>{const E={}', loader: '(()=>{const R=[' };
  const named = { picker: scripts.find(js => js.includes('redBoostPick')), scatter: scripts.find(js => js.includes('webgl2')),
    loader: scripts.find(js => js.includes("const k='__redBoost'")) };
  for (const [name, body] of Object.entries(named)) {
    assert.ok(body, name);
    assert.doesNotThrow(() => new Function(heads[name] + body), `${name} parses`);
  }
});

test('reader mode: the page state and its settings', () => {
  const reading = { font: 'serif', size: 20, width: 'medium', spacing: 'normal', theme: 'sepia' };
  assert.equal(parseSiteInfo(site({ origin: '', permissions: [], reader: true })).reader, true);
  assert.deepEqual(parseReaderSettings(reading), reading);
  for (const patch of [{ font: 'mono' }, { size: 13 }, { size: 33 }, { size: 20.5 }, { width: 'full' }, { spacing: 'double' }, { theme: 'blue' }, { extra: 1 }])
    assert.throws(() => parseReaderSettings({ ...reading, ...patch }), /reader settings/, JSON.stringify(patch));
  assert.throws(() => parseSiteInfo(site({ reader: false })), /reader mode/);
});

test('site volume: a whole percent from 0 to 200, absent when the engine cannot set it', () => {
  assert.equal(parseSiteInfo(site()).volume, undefined);
  for (const volume of [0, 35, 100, 200]) assert.equal(parseSiteInfo(site({ volume })).volume, volume);
  for (const volume of [-5, 201, 50.5, '80', null, Number.NaN])
    assert.throws(() => parseSiteInfo(site({ volume })), /site volume/, String(volume));
});
