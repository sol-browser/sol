import test from 'node:test';
import assert from 'node:assert/strict';
import { parseDownloadsPage, groupDownloads, savedStatus, matches, parseScreenshotsPage, mergeLibraryFiles, downloadedWithin, downloadDate } from '../apps/browser-ui/src/downloads-page-model.ts';

const saved = (patch = {}) => ({ id: 1, name: 'report.pdf', origin: 'example.com', state: 'complete', total: 1200, finishedAt: Date.now(), exists: true, ...patch });
const active = (patch = {}) => ({ id: 7, name: 'big.zip', origin: 'example.com', state: 'in_progress', received: 10, total: -1, speed: 5, ...patch });

test('parses native downloads page replies', () => {
  const page = parseDownloadsPage(JSON.stringify({ active: [active()], items: [saved()], more: false }));
  assert.equal(page.active.length, 1); assert.equal(page.items[0].name, 'report.pdf');
});

test('rejects malformed rows and paths', () => {
  for (const [name, value] of [
    ['path field is just extra, but bad state rejects', { active: [], items: [saved({ state: 'in_progress' })], more: false }],
    ['saved id 0', { active: [], items: [saved({ id: 0 })], more: false }],
    ['fractional size', { active: [], items: [saved({ total: 1.5 })], more: false }],
    ['active completed', { active: [active({ state: 'complete' })], items: [], more: false }],
    ['missing exists', { active: [], items: [{ ...saved(), exists: undefined }], more: false }],
    ['more not boolean', { active: [], items: [], more: 1 }],
  ]) assert.throws(() => parseDownloadsPage(JSON.stringify(value)), undefined, name);
});

test('status, grouping and search', () => {
  assert.equal(savedStatus(saved({ exists: false })), 'Deleted or moved');
  assert.equal(savedStatus(saved({ state: 'canceled', exists: false })), 'Canceled');
  assert.equal(savedStatus(saved()), '');
  const now = new Date(2026, 9, 22, 15).getTime();
  const groups = groupDownloads([saved({ finishedAt: now }), saved({ id: 2, finishedAt: now - 86_400_000 })], now);
  assert.deepEqual(groups.map(g => g.label), ['Today', 'Yesterday']);
  assert.ok(matches(saved(), 'REPORT') && matches(saved(), 'example') && !matches(saved(), 'zip'));
});

test('parses native screenshot pages strictly', () => {
  const page = parseScreenshotsPage(JSON.stringify({ items: [{ id: 3, name: 'Screenshot 1.png', total: 2048, finishedAt: 1000 }], more: false, folder: true }));
  assert.deepEqual(page, { items: [{ id: 3, name: 'Screenshot 1.png', total: 2048, finishedAt: 1000 }], more: false, folder: true, consent: 'show' });
  // Not asked yet (or declined): nothing listed, and a listed file without consent is refused.
  assert.deepEqual(parseScreenshotsPage(JSON.stringify({ items: [], more: false, folder: false, consent: 'ask' })),
    { items: [], more: false, folder: false, consent: 'ask' });
  assert.equal(parseScreenshotsPage(JSON.stringify({ items: [], more: false, folder: false, consent: 'hide' })).consent, 'hide');
  for (const bad of [{ items: [], more: false, folder: false, consent: 'maybe' },
    { items: [{ id: 3, name: 'a.png', total: 1, finishedAt: 1 }], more: false, folder: true, consent: 'ask' }])
    assert.throws(() => parseScreenshotsPage(JSON.stringify(bad)));
  for (const bad of [{ items: [], more: false }, { items: [{ id: 0, name: 'a.png', total: 1, finishedAt: 1 }], more: false, folder: true },
    { items: [{ id: 1, name: '', total: 1, finishedAt: 1 }], more: false, folder: true },
    { items: [{ id: 1, name: 'a.png', total: -1, finishedAt: 1 }], more: false, folder: true },
    { items: [{ id: 1, name: 'a.png', total: 1.5, finishedAt: 1 }], more: false, folder: true }])
    assert.throws(() => parseScreenshotsPage(JSON.stringify(bad)));
});
test('merges screenshots with saved downloads by time', () => {
  const downloads = [saved({ id: 1, finishedAt: 500 }), saved({ id: 2, finishedAt: 300 })];
  const shots = [{ id: 9, name: 'Screenshot.png', total: 10, finishedAt: 400 }, { id: 8, name: 'Old.png', total: 10, finishedAt: 100 }];
  const all = mergeLibraryFiles(downloads, false, shots, false);
  assert.deepEqual(all.map(file => `${file.source}${file.id}`), ['r1', 'w9', 'r2', 'w8']);
  assert.equal(all[1].state, 'complete'); assert.equal(all[1].exists, true); assert.equal(all[1].origin, '');
  // Downloads still have older pages: nothing older than the last loaded download shows yet.
  assert.deepEqual(mergeLibraryFiles(downloads, true, shots, false).map(file => `${file.source}${file.id}`), ['r1', 'w9', 'r2']);
  assert.deepEqual(mergeLibraryFiles(downloads, false, shots, true).map(file => `${file.source}${file.id}`), ['r1', 'w9', 'r2', 'w8']);
  assert.deepEqual(mergeLibraryFiles([], false, [], false), []);
});

test('filters downloads by local calendar periods', () => {
  const now = new Date(2026, 10, 30, 15, 0).getTime();  // Monday 30 Nov 2026.
  const at = (d, h = 12) => new Date(2026, 10, d, h).getTime();
  assert.equal(downloadedWithin('today', at(30, 1), now), true);
  assert.equal(downloadedWithin('today', at(29, 23), now), false);
  assert.equal(downloadedWithin('week', at(30, 1), now, 1), true);
  assert.equal(downloadedWithin('week', at(29), now, 1), false, 'Monday starts the week');
  assert.equal(downloadedWithin('week', at(29), now, 7), true, 'Sunday starts the week');
  assert.equal(downloadedWithin('month', at(1, 0), now), true);
  assert.equal(downloadedWithin('month', new Date(2026, 9, 31, 23).getTime(), now), false);
});
test('dates a row only when it is not from today', () => {
  const now = new Date(2026, 10, 30, 15, 0).getTime();
  assert.equal(downloadDate(new Date(2026, 10, 30, 9).getTime(), now, 'en-US'), '');
  assert.equal(downloadDate(new Date(2026, 9, 19, 9).getTime(), now, 'en-US'), 'October 19');
  assert.match(downloadDate(new Date(2025, 9, 19, 9).getTime(), now, 'en-US'), /2025/);
});
test('accepts the optional link flag only as a boolean', () => {
  const ok = { active: [], items: [{ id: 1, name: 'a.zip', origin: 'x.test', state: 'complete', total: 1, finishedAt: 1, exists: true, link: true }], more: false };
  assert.equal(parseDownloadsPage(JSON.stringify(ok)).items[0].link, true);
  assert.throws(() => parseDownloadsPage(JSON.stringify({ ...ok, items: [{ ...ok.items[0], link: 'https://x.test/a.zip' }] })));
});
