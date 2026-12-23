import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { formatBytes, statusLine, extensionLabel, fraction, overallProgress, fileKind, hasPreview, downloadIconUrl, firstPictureStage, nextPictureStage, filePictureKey } from '../apps/browser-ui/src/downloads-model.ts';

const item = (patch = {}) => ({ id: 1, name: 'report.pdf', origin: 'example.com', state: 'in_progress', received: 0, total: -1, speed: 0, ...patch });

test('formats byte counts compactly', () => {
  assert.equal(formatBytes(0), '0 B');
  assert.equal(formatBytes(900), '900 B');
  assert.equal(formatBytes(1536), '1.5 KB');
  assert.equal(formatBytes(12 * 1024 * 1024), '12 MB');
  assert.equal(formatBytes(4.25 * 1024 ** 3), '4.3 GB');
  assert.equal(formatBytes(-1), '');
});
test('describes each download state', () => {
  assert.equal(statusLine(item({ received: 4.2 * 1024 ** 2, total: 12 * 1024 ** 2, speed: 2 * 1024 ** 2 })), '4.2 MB / 12 MB · 2.0 MB/s · 4 s');
  assert.equal(statusLine(item({ received: 3 * 1024 ** 2, speed: 0 })), '3.0 MB');
  assert.equal(statusLine(item({ state: 'paused', received: 1024 ** 2, total: 4 * 1024 ** 2 })), 'Paused · 1.0 MB / 4.0 MB');
  assert.equal(statusLine(item({ state: 'complete', received: 12 * 1024 ** 2, total: 12 * 1024 ** 2 })), '12 MB · example.com');
  assert.equal(statusLine(item({ state: 'canceled' })), 'Canceled');
  assert.match(statusLine(item({ state: 'interrupted' })), /^Failed/);
  assert.equal(statusLine(item({ received: 10, total: 100 * 1024 ** 2, speed: 1024 ** 2 })), '10 B / 100 MB · 1.0 MB/s · 2 min');
});
test('labels files by a short extension only', () => {
  assert.equal(extensionLabel('report.pdf'), 'PDF');
  assert.equal(extensionLabel('archive.tar.gz'), 'GZ');
  assert.equal(extensionLabel('README'), 'FILE');
  assert.equal(extensionLabel('.hidden'), 'FILE');
  assert.equal(extensionLabel('weird.extension-name'), 'FILE');
});
test('computes per-item and overall progress', () => {
  assert.equal(fraction(item({ received: 50, total: 200 })), 0.25);
  assert.equal(fraction(item({ received: 50 })), undefined);
  assert.equal(fraction(item({ state: 'complete', total: -1 })), 1);
  const overall = overallProgress([item({ received: 50, total: 100 }), item({ id: 2, received: 150, total: 300 }),
    item({ id: 3, received: 10 }), item({ id: 4, state: 'complete', received: 9, total: 9 })]);
  assert.equal(overall.active, 3);
  assert.equal(overall.fraction, 0.5);
});

test('groups files for Library filters by extension', () => {
  assert.equal(fileKind('Photo.JPG'), 'image');
  assert.equal(fileKind('clip.webm'), 'video');
  assert.equal(fileKind('song.flac'), 'audio');
  assert.equal(fileKind('report.pdf'), 'document');
  assert.equal(fileKind('backup.tar.gz'), 'archive');
  assert.equal(fileKind('SolSetup.exe'), 'app');
  assert.equal(fileKind('README'), 'other');
  assert.equal(fileKind('.png'), 'other');
  assert.equal(fileKind('data.unknownext'), 'other');
});
test('shows previews only for kinds Windows draws pictures of', () => {
  assert.equal(hasPreview('a.png'), true);
  assert.equal(hasPreview('a.mp4'), true);
  assert.equal(hasPreview('a.pdf'), true);
  assert.equal(hasPreview('a.svg'), false);
  assert.equal(hasPreview('a.exe'), false);
  assert.equal(hasPreview('a.docx'), false);
});
test('builds native icon addresses the shell accepts', () => {
  assert.equal(downloadIconUrl('r', 12, 32, 1.5), 'sol://ui/download-icon/r12/48');
  assert.equal(downloadIconUrl('s', 7, 112, 3, 'done'), 'sol://ui/download-icon/s7/256/done');
  assert.equal(downloadIconUrl('s', 7, 4, 1), 'sol://ui/download-icon/s7/16');
  assert.equal(downloadIconUrl('r', 3, 32, NaN, '../x'), 'sol://ui/download-icon/r3/32');
});

test('a download picture falls back from preview to icon to badge', () => {
  assert.equal(firstPictureStage(true, true), 'preview');
  assert.equal(firstPictureStage(false, true), 'icon');
  assert.equal(firstPictureStage(true), 'icon');
  assert.equal(nextPictureStage('preview'), 'icon');
  assert.equal(nextPictureStage('icon'), 'badge');
  assert.equal(nextPictureStage('badge'), 'badge');
  // Finishing, another size or a preview are other pictures: each starts over.
  const keys = new Set([filePictureKey('r', 7, 32, false), filePictureKey('r', 7, 32, true), filePictureKey('r', 7, 32, true, true),
    filePictureKey('r', 7, 38, true), filePictureKey('s', 7, 32, true), filePictureKey('r', 8, 32, true)]);
  assert.equal(keys.size, 6);
  assert.equal(filePictureKey('r', 7, 32, true), filePictureKey('r', 7, 32, true));
});
test('a download picture is reset by remounting, never by an effect after paint', () => {
  // The Library re-requests every icon when a filter or section changes, and
  // the native cache can answer before an effect runs: a reset there hid a
  // loaded picture behind its badge.
  const component = readFileSync(new URL('../apps/browser-ui/src/FileIcon.tsx', import.meta.url), 'utf8');
  assert.doesNotMatch(component, /useEffect|useLayoutEffect/);
  assert.match(component, /<FilePicture key=\{filePictureKey\(/);
  assert.match(component, /src === loadedSrc/);
});

// The "download started" flight (download-flight-model.ts).
import { flightPath, pointOnPath, flightKeyframes, flightDuration, travel, noteArrivals, randomVariation, MAX_FLIGHTS } from '../apps/browser-ui/src/download-flight-model.ts';
const page = { left: 264, top: 44, right: 1272, bottom: 792 };
const insidePage = p => p.x > page.left && p.x < page.right && p.y > page.top && p.y < page.bottom;
test('a flight leaves the page edge that faces the Downloads button', () => {
  // Top bar over a docked sidebar, or the sidebar header: the button is left of the page.
  const left = flightPath(page, { left: 60, top: 10, right: 84, bottom: 34 });
  assert.equal(left.edge, 'left');
  assert.ok(!insidePage(left.from), 'never starts under the page (it would be hidden by it)');
  assert.ok(left.from.x + 17 < page.left && page.left - left.from.x < 30 && left.from.y > 72 + 100, 'whole, just outside the left edge, well below the button');
  assert.equal(left.startScale, 1);
  assert.deepEqual(left.to, { x: 72, y: 22 });
  // Top bar over a hidden sidebar: the button is above the page.
  const top = flightPath({ ...page, left: 8 }, { left: 60, top: 10, right: 84, bottom: 34 });
  assert.equal(top.edge, 'top');
  assert.ok(top.from.y + 17 * top.startScale < page.top && top.from.x > 72 + 150, 'whole, in the bar above the page, right of the button');
  assert.ok(top.startScale === 1 && top.from.y - 17 >= 0, 'a full-size icon fits a normal bar');
  const low = flightPath({ ...page, left: 8, top: 31 }, { left: 60, top: 4, right: 84, bottom: 28 });
  assert.ok(low.startScale < 1 && low.from.y - 17 * low.startScale >= 0 && low.from.y + 17 * low.startScale < 31, 'a low bar gets a smaller icon that still fits');
  // The floating sidebar's window: the page lies past its right edge.
  const floating = flightPath({ left: 280, top: 0, right: 760, bottom: 800 }, { left: 60, top: 12, right: 84, bottom: 36 });
  assert.equal(floating.edge, 'left');
  assert.ok(floating.from.x + 17 < 280 && floating.from.x > 240, 'appears at the window edge that borders the page');
});
test('a flight bows away from the page and stays inside the window', () => {
  for (const [box, target] of [[page, { left: 60, top: 10, right: 84, bottom: 34 }], [{ ...page, left: 8 }, { left: 60, top: 6, right: 84, bottom: 30 }], [{ ...page, left: 8, top: 31 }, { left: 60, top: 4, right: 84, bottom: 28 }],
    [{ left: 280, top: 0, right: 760, bottom: 800 }, { left: 200, top: 12, right: 224, bottom: 36 }]]) {
    const path = flightPath(box, target);
    for (let i = 1; i < 20; ++i) {
      const p = pointOnPath(path, i / 20);
      assert.ok(p.y >= 9.9 && p.x >= 9.9, `stays in the window at ${i}: ${JSON.stringify(p)}`);
    }
    // The whole arc runs over the chrome: no point of it (icon edge included) under the page.
    const half = 17 * path.startScale;
    const under = p => p.x + half > box.left && p.x - half < box.right && p.y + half > box.top && p.y - half < box.bottom;
    for (let i = 0; i <= 20; ++i) assert.ok(!under(pointOnPath(path, i / 20)), `visible at ${i}: ${JSON.stringify(pointOnPath(path, i / 20))}`);
    assert.deepEqual(pointOnPath(path, 0), path.from);
    assert.deepEqual(pointOnPath(path, 1), path.to);
  }
});
test('every flight differs a little, and every variation keeps the rules', () => {
  const layouts = [[page, { left: 60, top: 10, right: 84, bottom: 34 }], [{ ...page, left: 8 }, { left: 60, top: 10, right: 84, bottom: 34 }],
    [{ ...page, left: 8, top: 31 }, { left: 60, top: 4, right: 84, bottom: 28 }], [{ left: 280, top: 0, right: 760, bottom: 800 }, { left: 200, top: 12, right: 224, bottom: 36 }]];
  const corners = [-1, -.5, 0, .5, 1];
  for (const [box, target] of layouts) {
    const starts = new Set(), controls = new Set();
    for (const along of corners) for (const bow of corners) for (const lean of [-1, 1]) {
      const path = flightPath(box, target, { along, bow, lean });
      starts.add(`${path.from.x},${path.from.y}`); controls.add(`${path.control.x.toFixed(1)},${path.control.y.toFixed(1)}`);
      const half = 17 * path.startScale;
      for (let i = 0; i <= 24; ++i) {
        const p = pointOnPath(path, i / 24);
        assert.ok(!(p.x + half > box.left && p.x - half < box.right && p.y + half > box.top && p.y - half < box.bottom), `under the page: ${JSON.stringify({ along, bow, i, p })}`);
        assert.ok(p.x >= 9.9 && p.y >= Math.min(9.9, half), `outside the window: ${JSON.stringify({ along, bow, i, p })}`);
      }
      // The icon always travels towards the button side, leaning 5.4–12.6°.
      assert.ok(Math.abs(path.lean) >= 5.4 - 1e-9 && Math.abs(path.lean) <= 12.6 + 1e-9);
      if (path.edge === 'top') assert.ok(path.from.x >= path.to.x + 120, 'starts right of the button');
    }
    assert.ok(starts.size >= 3 && controls.size >= 10, `varied: ${starts.size} starts, ${controls.size} arcs`);
  }
  // Random variations stay in range.
  let seed = 7; const random = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
  for (let i = 0; i < 50; ++i) { const v = randomVariation(random); assert.ok([v.along, v.bow, v.lean].every(x => x >= -1 && x <= 1)); }
});
test('a flight is quick, eased, shrinks into the button and fades as it lands', () => {
  const path = flightPath(page, { left: 60, top: 10, right: 84, bottom: 34 });
  const duration = flightDuration(path);
  assert.ok(duration >= 480 && duration <= 680, String(duration));
  assert.ok(Math.abs(travel(0)) < 1e-6 && Math.abs(travel(1) - 1) < 1e-6);
  assert.ok(travel(.2) > .1 && travel(.5) > .7, 'leaves the page decisively');
  assert.ok(travel(.1) < .1 && travel(.9) > .99, 'eases in and lands softly');
  const frames = flightKeyframes(path, 15);
  assert.equal(frames[0].offset, 0); assert.equal(frames.at(-1).offset, 1);
  assert.ok(frames.every((f, i) => i === 0 || f.offset > frames[i - 1].offset));
  assert.equal(frames[0].opacity, 0); assert.equal(frames.at(-1).opacity, 0);
  assert.ok(frames.some(f => f.opacity === 1));
  const scale = f => Number(/scale\(([\d.]+)\)/.exec(f.transform)[1]);
  assert.ok(Math.abs(scale(frames.at(-1)) - 15 / 34) < .01, 'lands at the glyph size');
  assert.match(frames.at(-1).transform, /^translate\(55\.0px, 5\.0px\) rotate\(0\.00deg\)/, 'centred on the button');
});
test('only downloads started after the first look fly, newest batch capped', () => {
  const row = (id, name = `file${id}.zip`) => ({ id, name, origin: '', state: 'in_progress', received: 0, total: -1, speed: 0 });
  // A document that opens late (the floating sidebar) only records.
  let step = noteArrivals(undefined, 4, [row(4), row(3)]);
  assert.deepEqual(step.arrivals, []);
  // Progress updates without a new start: nothing.
  step = noteArrivals(step.state, 4, [row(4), row(3)]);
  assert.deepEqual(step.arrivals, []);
  // Two at once (the list is newest first): they fly in the order they started.
  step = noteArrivals(step.state, 6, [row(6, 'b.pdf'), row(5, 'a.png'), row(4), row(3)]);
  assert.deepEqual(step.arrivals, [{ id: 5, name: 'a.png' }, { id: 6, name: 'b.pdf' }]);
  // The same snapshot again does not replay them.
  assert.deepEqual(noteArrivals(step.state, 6, [row(6), row(5)]).arrivals, []);
  // A rise without a new row (the list is capped) still flies a generic file.
  assert.deepEqual(noteArrivals(step.state, 7, [row(6), row(5)]).arrivals, [{}]);
  // Ten at once: three flights.
  const many = Array.from({ length: 10 }, (_, i) => row(20 - i));
  assert.equal(noteArrivals(step.state, 16, many).arrivals.length, MAX_FLIGHTS);
  // The session's first download, from a document that saw zero.
  assert.deepEqual(noteArrivals(noteArrivals(undefined, 0, []).state, 1, [row(1, 'setup.exe')]).arrivals, [{ id: 1, name: 'setup.exe' }]);
});
