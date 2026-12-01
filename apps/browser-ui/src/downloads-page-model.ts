// Downloads page model: strict parsing of native replies and day grouping.
import type { Translate } from './i18n.ts';
import { dayLabel, type CalendarLabels } from './history-model.ts';

export type ActiveDownload = { id: number; name: string; origin: string; state: 'in_progress' | 'paused'; received: number; total: number; speed: number };
export type SavedDownload = { id: number; name: string; origin: string; state: 'complete' | 'canceled' | 'interrupted'; total: number; finishedAt: number; exists: boolean;
  /** Native has the http(s) link it came from (Retry, Copy download link). */
  link?: boolean };
export type DownloadsPageData = { active: ActiveDownload[]; items: SavedDownload[]; more: boolean; hour12?: boolean };

const record = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const text = (v: unknown, max: number) => typeof v === 'string' && v.length <= max;
const whole = (v: unknown, min = 0) => typeof v === 'number' && Number.isSafeInteger(v) && v >= min;

export function parseDownloadsPage(raw: string): DownloadsPageData {
  const value: unknown = JSON.parse(raw);
  if (!record(value) || !Array.isArray(value.active) || !Array.isArray(value.items) || value.active.length > 200 || value.items.length > 100 || typeof value.more !== 'boolean'
    || (value.hour12 !== undefined && typeof value.hour12 !== 'boolean'))
    throw new Error('Invalid downloads page');
  const active = value.active.map(item => {
    if (!record(item) || !whole(item.id) || !text(item.name, 260) || !text(item.origin, 120) || (item.state !== 'in_progress' && item.state !== 'paused')
      || !whole(item.received) || !(whole(item.total) || item.total === -1) || !whole(item.speed)) throw new Error('Invalid active download');
    return item as ActiveDownload;
  });
  const items = value.items.map(item => {
    if (!record(item) || !whole(item.id, 1) || !text(item.name, 260) || !text(item.origin, 120)
      || (item.state !== 'complete' && item.state !== 'canceled' && item.state !== 'interrupted')
      || !(whole(item.total) || item.total === -1) || !whole(item.finishedAt) || typeof item.exists !== 'boolean'
      || (item.link !== undefined && typeof item.link !== 'boolean')) throw new Error('Invalid saved download');
    return item as SavedDownload;
  });
  return { active, items, more: value.more, ...(typeof value.hour12 === 'boolean' ? { hour12: value.hour12 } : {}) };
}

// Saved downloads (newest first) grouped by local day.
export function groupDownloads<T extends { finishedAt: number }>(items: T[], now = Date.now(), calendar?: CalendarLabels) {
  const groups: { label: string; items: T[] }[] = [];
  for (const item of items) {
    const label = dayLabel(item.finishedAt, now, calendar);
    if (groups.at(-1)?.label === label) groups.at(-1)!.items.push(item); else groups.push({ label, items: [item] });
  }
  return groups;
}

export function savedStatus(item: SavedDownload, t?: Translate): string {
  if (item.state === 'canceled') return t?.('downloads.canceled') ?? 'Canceled';
  if (item.state === 'interrupted') return t?.('downloads.failed') ?? 'Failed';
  return item.exists ? '' : (t?.('downloads.missing') ?? 'Deleted or moved');
}

export function matches(item: { name: string; origin: string }, query: string) {
  const q = query.trim().toLowerCase();
  return !q || item.name.toLowerCase().includes(q) || item.origin.toLowerCase().includes(q);
}

/** A picture from Windows' Screenshots folder (Library > Downloads). */
export type Screenshot = { id: number; name: string; total: number; finishedAt: number };
/** consent: "ask" until the person answers Library's offer, then "show" or "hide"; the folder is read only when "show". */
export type ScreenshotsPage = { items: Screenshot[]; more: boolean; folder: boolean; consent: 'ask' | 'show' | 'hide' };

export function parseScreenshotsPage(raw: string): ScreenshotsPage {
  const value: unknown = JSON.parse(raw);
  if (!record(value) || !Array.isArray(value.items) || value.items.length > 400 || typeof value.more !== 'boolean' || typeof value.folder !== 'boolean')
    throw new Error('Invalid screenshots page');
  const items = value.items.map(item => {
    if (!record(item) || !whole(item.id, 1) || typeof item.name !== 'string' || !item.name || item.name.length > 260
      || !whole(item.total) || !whole(item.finishedAt)) throw new Error('Invalid screenshot');
    return { id: item.id, name: item.name, total: item.total, finishedAt: item.finishedAt } as Screenshot;
  });
  const consent = value.consent === undefined ? 'show' : value.consent;
  if (consent !== 'ask' && consent !== 'show' && consent !== 'hide') throw new Error('Invalid screenshots consent');
  if (consent !== 'show' && items.length) throw new Error('Screenshots listed without consent');
  return { items, more: value.more, folder: value.folder, consent };
}

/** One Library tile: a saved download ("r") or a Windows screenshot ("w"). */
export type LibraryFile = SavedDownload & { source: 'r' | 'w' };

/** Saved downloads and screenshots, newest first. While either list has older
 * pages still unread, only files at or after that list's last loaded time are
 * shown, so a day never shows a gap that a later page would fill. */
export function mergeLibraryFiles(downloads: SavedDownload[], downloadsMore: boolean, screenshots: Screenshot[], screenshotsMore: boolean): LibraryFile[] {
  const floor = Math.max(downloadsMore && downloads.length ? downloads.at(-1)!.finishedAt : -Infinity,
    screenshotsMore && screenshots.length ? screenshots.at(-1)!.finishedAt : -Infinity);
  const files: LibraryFile[] = [
    ...downloads.map(item => ({ ...item, source: 'r' as const })),
    ...screenshots.map(item => ({ ...item, origin: '', state: 'complete' as const, exists: true, link: false, source: 'w' as const })),
  ];
  return files.filter(file => file.finishedAt >= floor).sort((a, b) => b.finishedAt - a.finishedAt || (a.source === b.source ? b.id - a.id : a.source === 'w' ? 1 : -1));
}

/** Library's "When was it downloaded?" filter, in local calendar terms. */
export type DownloadedWhen = 'today' | 'week' | 'month';
export function downloadedWithin(when: DownloadedWhen, time: number, now = Date.now(), firstDayOfWeek = 1) {
  const start = new Date(now);
  start.setHours(0, 0, 0, 0);
  if (when === 'week') start.setDate(start.getDate() - ((start.getDay() - (firstDayOfWeek % 7) + 7) % 7));
  if (when === 'month') start.setDate(1);
  return time >= start.getTime() && time <= now + 60_000;
}

/** The date in a row's details: nothing for today, "19 Oct" this year, with the year before that. */
export function downloadDate(time: number, now = Date.now(), locale?: string) {
  const day = new Date(time), today = new Date(now);
  if (day.toDateString() === today.toDateString()) return '';
  return day.toLocaleDateString(locale, day.getFullYear() === today.getFullYear()
    ? { month: 'long', day: 'numeric' } : { month: 'short', day: 'numeric', year: 'numeric' });
}
