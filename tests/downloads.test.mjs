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
