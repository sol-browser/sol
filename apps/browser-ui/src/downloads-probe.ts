import { request, type Command, type Snapshot } from './bridge';
import type { DownloadItem } from '../../../packages/browser-contracts/src';
import { nativeQuery } from './native-query';

// Probe-only acceptance (--probe-downloads): real downloads from the owned
// loopback fixture through the actual native manager and the rendered panel.
const delay = (ms: number) => new Promise(resolve => setTimeout(resolve, ms));
async function waitFor(test: (s: Snapshot) => boolean, what: string) {
  for (let i = 0; i < 400; ++i) { const s = await request({ method: 'browser.getSnapshot' }); if (test(s)) return s; await delay(50); }
  throw new Error(`Downloads probe timed out: ${what}`);
}
const named = (s: Snapshot, name: string) => (s.downloads ?? []).find(d => d.name === name);
async function rejects(command: unknown, code: number) {
  try { await request(command as Command); } catch (error) { if (error instanceof Error && error.message.startsWith(`${code}:`)) return; throw error; }
  throw new Error(`Expected ${code} for ${JSON.stringify(command)}`);
}
async function download(origin: string, path: string, name: string, state: DownloadItem['state'] = 'complete') {
  await request({ method: 'navigation.load', url: `${origin}${path}` });
  return waitFor(s => named(s, name)?.state === state, `${name} ${state}`);
}

export async function downloadsProbe() {
  const first = await request({ method: 'browser.getSnapshot' });
  const origin = new URL(first.url!).origin, page = first.url!;
  // Ordinary attachment, then the same name again: never overwritten.
  let s = await download(origin, '/download/report.pdf', 'report.pdf');
  if (named(s, 'report.pdf')!.received !== 65536 || named(s, 'report.pdf')!.origin !== '127.0.0.1') throw new Error('Unexpected completed download');
  s = await download(origin, '/download/report.pdf', 'report (1).pdf');
  // A hostile suggested name ("..\..\CON.txt") stays a single, non-device file
  // name. Chromium may pre-clean it before our own sanitizer; accept any safe name.
  await request({ method: 'navigation.load', url: `${origin}/download/evil` });
  s = await waitFor(t => (t.downloads ?? []).length === 3 && t.downloads!.every(d => d.state === 'complete'), 'hostile name');
  const hostile = s.downloads!.find(d => !d.name.startsWith('report'))!.name;
  if (/[\\/:]/.test(hostile) || /^(con|prn|aux|nul|com\d|lpt\d)(\.|$)/i.test(hostile)) throw new Error(`Unsafe download name ${hostile}`);
  if (s.url !== page) throw new Error('A download navigated the page away');
  // The real top-bar button opens the native Downloads popover; its rendered rows
  // are recorded natively (panel_rendered) and checked by downloads_smoke.py.
  document.querySelector<HTMLButtonElement>('[data-action="downloads"]')!.click();
  await delay(800);
  // Slow transfer: pause, resume, cancel through the native control path.
  s = await download(origin, '/download/slow.bin', 'slow.bin', 'in_progress');
  const slow = named(s, 'slow.bin')!;
  await waitFor(t => (named(t, 'slow.bin')?.received ?? 0) > 0, 'slow progress');
  if (!document.querySelector('[data-action="downloads"] .downloads-ring')) throw new Error('Progress ring missing while downloading');
  await request({ method: 'downloads.control', id: slow.id, action: 'pause' });
  await waitFor(t => named(t, 'slow.bin')?.state === 'paused', 'paused');
  await request({ method: 'downloads.control', id: slow.id, action: 'resume' });
  await waitFor(t => named(t, 'slow.bin')?.state === 'in_progress', 'resumed');
  await request({ method: 'downloads.control', id: slow.id, action: 'cancel' });
  s = await waitFor(t => named(t, 'slow.bin')?.state === 'canceled', 'canceled');
  // Closed command vocabulary and native state checks.
  await rejects({ method: 'downloads.control', id: slow.id, action: 'delete' }, 400);
  await rejects({ method: 'downloads.control', id: String(slow.id), action: 'cancel' }, 400);
  await rejects({ method: 'downloads.control', id: slow.id, action: 'cancel', path: 'C:\\x' }, 400);
  await rejects({ method: 'downloads.control', id: 999999, action: 'open' }, 404);
  await rejects({ method: 'downloads.control', id: slow.id, action: 'open' }, 409);
  await rejects({ method: 'downloads.control', id: slow.id, action: 'resume' }, 409);
  await rejects({ method: 'downloads.clear', all: true }, 400);
  // Removing and clearing only touches the list, never files.
  await request({ method: 'downloads.control', id: slow.id, action: 'remove' });
  s = await waitFor(t => !named(t, 'slow.bin'), 'removed');
  await request({ method: 'downloads.clear' });
  await waitFor(t => (t.downloads ?? []).length === 0, 'cleared');
  await libraryDownloads(origin);
  console.info('RED_DOWNLOADS:pass');
}

async function element<T>(find: () => T | undefined | null | false, what: string, tries = 200): Promise<T> {
  for (let i = 0; i < tries; ++i) { const found = find(); if (found) return found; await delay(50); }
  throw new Error(`Library downloads probe timed out: ${what}`);
}
const tile = (name: string) => [...document.querySelectorAll<HTMLElement>('.library-download')].find(li => li.querySelector('.library-row-text strong')?.textContent === name);
const picture = (li: HTMLElement) => li.querySelector<HTMLElement>('.file-icon');

// Library > Downloads in the real shell: saved downloads and the probe's
// disposable Screenshots folder (--probe-screenshots-dir) as tiles with
// Windows pictures, the type filter, Ctrl+J, and the shell-only IPC gate.
async function libraryDownloads(origin: string) {
  const report: Record<string, unknown> = {};
  await download(origin, '/download/photo.png', 'photo.png');
  // A canceled download stays in the list (no file, its type's icon, where it came from).
  await request({ method: 'navigation.load', url: `${origin}/download/slow.bin` });
  let pending = await waitFor(t => (t.downloads ?? []).some(d => d.state === 'in_progress' && d.name.startsWith('slow')), 'second slow download');
  const second = pending.downloads!.find(d => d.state === 'in_progress' && d.name.startsWith('slow'))!;
  // Controllable once Chromium reports progress (as for the first slow file).
  await waitFor(t => ((t.downloads ?? []).find(d => d.id === second.id)?.received ?? 0) > 0, 'second slow progress');
  await request({ method: 'downloads.control', id: second.id, action: 'cancel' });
  pending = await waitFor(t => (t.downloads ?? []).some(d => d.id === second.id && d.state === 'canceled'), 'second slow canceled');
  // Closed Library: the section's commands are refused.
  await rejects({ method: 'screenshots.page', before: 0 }, 409);
  await rejects({ method: 'downloads.page', before: 0 }, 409);
  // Ctrl+J opens Library on Downloads.
  await request({ method: 'browser.shortcut', action: 'downloads' });
  let s = await waitFor(t => !!t.libraryOpen && t.librarySection === 'downloads', 'Ctrl+J opened Library Downloads');
  await rejects({ method: 'screenshots.page', before: 0, extra: 1 }, 400);
  // Not asked yet: the folder is not read, files are refused, and Library offers it once.
  const asked = JSON.parse(await nativeQuery({ method: 'screenshots.page', before: 0 })) as { items: unknown[]; consent?: string };
  if (asked.consent !== 'ask' || asked.items.length) throw new Error(`Screenshots read before asking: ${JSON.stringify(asked)}`);
  await rejects({ method: 'screenshots.file', id: 1, action: 'open' }, 409);
  await rejects({ method: 'screenshots.consent', value: 'maybe' }, 400);
  const offer = await element(() => document.querySelector<HTMLElement>('.library-shots-offer'), 'screenshots offer');
  if (document.querySelector('.library-download[data-source="w"]')) throw new Error('Screenshot tiles before the answer');
  offer.querySelector<HTMLButtonElement>('.library-primary')!.click();
  await element(() => !document.querySelector('.library-shots-offer') && document.body, 'screenshots offer answered');
  report.screenshotsAskedFirst = true;
  await rejects({ method: 'screenshots.file', id: 1, action: 'delete' }, 400);
  await rejects({ method: 'screenshots.file', id: 999999, action: 'open' }, 404);
  const shots = JSON.parse(await nativeQuery({ method: 'screenshots.page', before: 0 })) as { items: { id: number; name: string }[]; folder: boolean };
  report.screenshotsListed = shots.items.map(item => item.name);
  if (!shots.folder || !shots.items.some(item => item.name === 'Screenshot fixture.png')) throw new Error('Probe screenshot not listed');
  // Tiles: the downloaded picture and the screenshot show Windows previews.
  const photo = await element(() => tile('photo.png'), 'photo tile');
  const shot = await element(() => tile('Screenshot fixture.png'), 'screenshot tile');
  const report1 = await element(() => tile('report.pdf'), 'report tile');
  const canceled = await element(() => tile(second.name), 'canceled row');
  const canceledIcon = await element(() => { const p = picture(canceled); return p?.dataset.shown !== 'loading' && p; }, 'canceled icon');
  report.canceled = { state: canceled.dataset.state, missing: canceled.dataset.missing, icon: canceledIcon.dataset.shown,
    meta: canceled.querySelector('.library-row-text small')?.textContent };
  if (canceled.dataset.state !== 'canceled' || canceled.dataset.missing !== 'false' || canceledIcon.dataset.shown !== 'loaded' ||
      !canceled.querySelector('.library-row-text small')?.textContent?.includes('127.0.0.1')) throw new Error(`Canceled row: ${JSON.stringify(report.canceled)}`);
  for (const [label, li] of [['photo', photo], ['screenshot', shot]] as const) {
    const icon = await element(() => { const p = picture(li); return p?.dataset.shown !== 'loading' && p; }, `${label} picture`);
    const img = icon.querySelector('img');
    report[label] = { shown: icon.dataset.shown, cover: icon.dataset.cover, source: li.dataset.source, width: img?.naturalWidth ?? 0, height: img?.naturalHeight ?? 0 };
    if (icon.dataset.shown !== 'loaded' || icon.dataset.cover !== 'true' || !img?.naturalWidth) throw new Error(`${label} preview did not load`);
  }
  if (shot.dataset.source !== 'w' || photo.dataset.source !== 'r') throw new Error('Tile sources are wrong');
  const pdf = await element(() => { const p = picture(report1); return p?.dataset.shown !== 'loading' && p; }, 'report picture');
  report.pdf = { shown: pdf.dataset.shown, cover: pdf.dataset.cover, width: pdf.querySelector('img')?.naturalWidth ?? 0 };
  // The fixture's PDF is not a real document: no preview, so its icon, fitted (not stretched).
  if (pdf.dataset.cover === 'true') throw new Error('A file without a preview was drawn as one');
  // The picture resource itself: a PNG for a listed id, nothing for an unknown one.
  const own = await fetch(photo.querySelector('img')!.src).then(r => ({ status: r.status, type: r.headers.get('content-type') }), e => ({ error: String(e) }));
  const unknown = await fetch('sol://ui/download-icon/r999999/64').then(r => ({ status: r.status }), e => ({ error: String(e) }));
  report.fetch = { own, unknown };
  if (!('status' in own) || own.status !== 200 || own.type !== 'image/png') throw new Error(`Icon resource: ${JSON.stringify(own)}`);
  if ('status' in unknown && unknown.status === 200) throw new Error('Unknown icon id was served');
  report.tiles = [...document.querySelectorAll<HTMLElement>('.library-download')].map(li => li.dataset.source + ':' + li.querySelector('.library-row-text strong')?.textContent);
  // A download from a web link offers Retry; a screenshot does not.
  if (!photo.querySelector('[data-action="retry-download"]') || shot.querySelector('[data-action="retry-download"]')) throw new Error('Retry offered on the wrong rows');
  const saved = JSON.parse(await nativeQuery({ method: 'downloads.page', before: 0 })) as { items: { id: number; name: string; link?: boolean }[] };
  const photoId = saved.items.find(item => item.name === 'photo.png')?.id;
  if (!photoId || !saved.items.find(item => item.id === photoId)?.link) throw new Error('photo.png has no saved link');
  await nativeQuery({ method: 'downloads.file', id: photoId, action: 'copyLink' });
  // Evidence picture of the section.
  await delay(500);
  console.info('RED_LIBRARY_PREVIEW:downloads');
  await delay(700);
  // Retry downloads the same link again through a background tab, which closes itself.
  const tabsBefore = (await request({ method: 'browser.getSnapshot' })).nodes?.length ?? 0;
  photo.querySelector<HTMLButtonElement>('[data-action="retry-download"]')!.click();
  s = await waitFor(t => named(t, 'photo (1).png')?.state === 'complete', 'retried photo');
  s = await waitFor(t => (t.nodes?.length ?? 0) <= tabsBefore, 'retry tab closed');
  report.retry = { file: named(s, 'photo (1).png')?.name, tabsBefore, tabsAfter: s.nodes?.length ?? 0 };
  await element(() => tile('photo (1).png'), 'retried row');
  // Filter panel: the Screenshots chip leaves only screenshots, then Today keeps them.
  document.querySelector<HTMLButtonElement>('.library-filter-button')!.click();
  const chips = await element(() => { const all = document.querySelectorAll<HTMLButtonElement>('.library-filter-panel .library-chips:first-of-type .library-chip'); return all.length ? all : undefined; }, 'filter chips');
  chips[chips.length - 1].click();
  await element(() => { const all = [...document.querySelectorAll<HTMLElement>('.library-download')]; return all.length > 0 && all.every(li => li.dataset.source === 'w'); }, 'screenshots filter');
  report.screenshotsFilter = document.querySelectorAll('.library-download').length;
  const periods = document.querySelectorAll<HTMLButtonElement>('.library-filter-panel .library-chips')[1]?.querySelectorAll<HTMLButtonElement>('.library-chip');
  periods?.[0]?.click();
  await delay(200);
  report.todayFilter = document.querySelectorAll('.library-download').length;
  // The panel stands in for the search row while it is open.
  if (document.querySelector('.library-search')) throw new Error('Search row shown beside the filter panel');
  console.info('RED_LIBRARY_PREVIEW:downloads-filter');
  await delay(700);
  document.querySelector<HTMLButtonElement>('.library-filter-done')!.click();
  report.filterCount = (await element(() => document.querySelector('.library-filter-count'), 'filter count')).textContent;
  if (document.activeElement !== document.querySelector('.library-filter-button')) throw new Error('Done did not return focus to Filter');
  document.querySelector<HTMLButtonElement>('.library-filter-button')!.click();
  (await element(() => document.querySelector<HTMLButtonElement>('.library-filter-reset'), 'reset')).click();
  document.querySelector<HTMLButtonElement>('.library-filter-done')!.click();
  // The row menu of the downloaded photo.
  const row = await element(() => tile('photo.png'), 'photo row again');
  row.querySelector<HTMLButtonElement>('.library-download-menu')!.click();
  const menu = await element(() => document.querySelectorAll('.library-popover-choice').length ? document.querySelectorAll<HTMLElement>('.library-popover-choice') : undefined, 'row menu');
  report.menu = [...menu].map(choice => (choice.getAttribute('aria-disabled') ? '-' : '+') + choice.textContent);
  console.info('RED_LIBRARY_PREVIEW:downloads-menu');
  await delay(700);
  document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }));
  document.body.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
  // Ctrl+J again closes Library; the section's commands are refused again.
  await request({ method: 'browser.shortcut', action: 'downloads' });
  s = await waitFor(t => !t.libraryOpen, 'Ctrl+J closed Library');
  await rejects({ method: 'screenshots.page', before: 0 }, 409);
  report.closed = !s.libraryOpen;
  console.info('RED_LIBRARY_DOWNLOADS:' + JSON.stringify(report));
}
