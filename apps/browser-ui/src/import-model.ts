// Settings → Import: shapes of the native "import.*" replies and per-browser
// choices. Native code owns all reading/decrypting; this UI only ever sees
// names and counts, never paths, cookie values or passwords.
import type { MessageId, Translate } from './i18n.ts';

export type ImportSourceId = 'zen' | 'chrome' | 'edge' | 'arc';
export type DataType = 'tabs' | 'bookmarks' | 'history' | 'cookies' | 'passwords';
export type ImportProfile = { id: string; name: string };
export type ImportSource = { id: ImportSourceId; name: string; profiles: ImportProfile[] };
export type PasswordCounts = { found: number; ready: number; appBound: number; unreadable: number; skipped: number };
/** Native text, or something this UI words itself. */
export type ImportNote = string | { id: 'arcSkipped' | 'arcArchive' | 'arcNoSidebar'; count: number };
export type ImportExtension = { id: string; name: string };
export type ImportPreview = {
  label: string; tabs: number; bookmarks: number; spaces: number; history: number; cookies: number;
  folders: number; favorites: number; splits: number; archived: number; favicons: number;
  passwords: PasswordCounts; notes: ImportNote[]; extensions: ImportExtension[]; needsPrimaryPassword: boolean; wrongPrimaryPassword: boolean;
};
export type ImportReport = {
  label: string; tabs?: number; bookmarks?: number; spaces?: number; history?: number;
  folders: number; favorites: number; splits: number; archived: number; favicons: number;
  cookies?: { written: number; kept: number; failed: number };
  passwords: { added: number; existing: number; failed: number }; errors: string[];
};

export const SOURCE_IDS: readonly ImportSourceId[] = ['zen', 'chrome', 'edge', 'arc'];
// What each browser offers. Chromium cookies are app-bound since Chrome 127
// and Zen's tabs/Spaces/bookmarks come as one workspace, hence the differences.
export const DATA_TYPES: Record<ImportSourceId, readonly { type: DataType; label: string; hint: string }[]> = {
  zen: [
    { type: 'tabs', label: 'Tabs, Spaces and bookmarks', hint: 'Open and pinned tabs, folders, Essentials and bookmarks' },
    { type: 'history', label: 'History', hint: 'The last 90 days' },
    { type: 'cookies', label: 'Cookies and sign-ins', hint: 'Keeps you signed in on many sites' },
    { type: 'passwords', label: 'Saved passwords', hint: '' },
  ],
  chrome: chromium('Chrome'), edge: chromium('Edge'),
  arc: [
    { type: 'tabs', label: 'Spaces and sidebar tabs', hint: 'All Spaces, Favorites, folders, Pinned and Today tabs, Split Views and archived tabs' },
    ...chromium('Arc').filter(item => item.type !== 'tabs'),
  ],
};
function chromium(name: string) {
  return [
    { type: 'tabs', label: 'Open and pinned tabs', hint: `From ${name}'s last session` },
    { type: 'bookmarks', label: 'Bookmarks', hint: 'Added as a folder in a new Space' },
    { type: 'history', label: 'History', hint: 'The last 90 days' },
    { type: 'passwords', label: 'Saved passwords', hint: '' },
  ] as const;
}
export function importTypeText(source: ImportSourceId, type: DataType, t: Translate, name: string) {
  switch (type) {
    case 'tabs':
      if (source === 'zen') return { label: t('import.data.tabs.zen'), hint: t('import.data.tabs.zenHint') };
      if (source === 'arc') return { label: t('import.data.tabs.arc'), hint: t('import.data.tabs.arcHint') };
      return { label: t('import.data.tabs.chromium'), hint: t('import.data.tabs.chromiumHint', { name }) };
    case 'history': return { label: t('history.title'), hint: t('import.data.historyHint') };
    case 'bookmarks': return { label: t('import.data.bookmarks'), hint: t('import.data.bookmarksHint') };
    case 'cookies': return { label: t('import.data.cookies'), hint: t('import.data.cookiesHint') };
    case 'passwords': return { label: t('settings.password.saved'), hint: '' };
  }
}
export function defaultTypes(source: ImportSourceId): Record<DataType, boolean> {
  const on = new Set(DATA_TYPES[source].map(item => item.type));
  return { tabs: on.has('tabs'), bookmarks: on.has('bookmarks'), history: on.has('history'), cookies: on.has('cookies'), passwords: on.has('passwords') };
}

const isObject = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const count = (v: unknown) => typeof v === 'number' && Number.isInteger(v) && v >= 0 ? v : 0;
const text = (v: unknown, max = 400) => typeof v === 'string' ? v.slice(0, max) : '';

export function parseSources(raw: string): ImportSource[] {
  const value: unknown = JSON.parse(raw);
  if (!isObject(value) || !Array.isArray(value.sources)) throw new Error('Invalid import sources');
  return value.sources.flatMap(item => {
    if (!isObject(item) || !SOURCE_IDS.includes(item.id as ImportSourceId) || !Array.isArray(item.profiles)) return [];
    const profiles = item.profiles.flatMap(p => isObject(p) && typeof p.id === 'string' && /^\d{1,3}$/.test(p.id) ? [{ id: p.id, name: text(p.name, 120) || 'Profile' }] : []);
    return [{ id: item.id as ImportSourceId, name: text(item.name, 40), profiles }];
  });
}
export function parseProfile(raw: string): ImportProfile | null {
  const value: unknown = JSON.parse(raw);
  if (!isObject(value) || !isObject(value.profile)) return null;
  const p = value.profile;
  return typeof p.id === 'string' && /^\d{1,3}$/.test(p.id) ? { id: p.id, name: text(p.name, 120) || 'Profile' } : null;
}
const NOTE_IDS = ['arcSkipped', 'arcArchive', 'arcNoSidebar'] as const;
function parseNotes(value: unknown): ImportNote[] {
  if (!Array.isArray(value)) return [];
  return value.slice(0, 12).flatMap((item): ImportNote[] => {
    if (isObject(item)) {
      const id = NOTE_IDS.find(known => known === item.id);
      return id ? [{ id, count: count(item.count) }] : [];
    }
    const line = text(item);
    return line ? [line] : [];
  });
}
function parseExtensions(value: unknown): ImportExtension[] {
  if (!Array.isArray(value)) return [];
  return value.slice(0, 40).flatMap(item => isObject(item) && typeof item.id === 'string' && /^[a-p]{32}$/.test(item.id) && text(item.name, 120)
    ? [{ id: item.id, name: text(item.name, 120) }] : []);
}
export function noteText(note: ImportNote, t: Translate): string {
  if (typeof note === 'string') return note;
  if (note.id === 'arcSkipped') return t('import.note.arcSkipped', { count: note.count });
  return t(note.id === 'arcArchive' ? 'import.note.arcArchive' : 'import.note.arcNoSidebar');
}
/** Where each Chromium browser exports its passwords: a page address, or a path through its menus. */
export function passwordExportPlace(source: ImportSourceId, t: Translate): string {
  if (source === 'edge') return t('import.passwords.edgePlace');
  return source === 'arc' ? 'arc://password-manager/settings' : 'chrome://password-manager/settings';
}
export function parsePreview(raw: string): ImportPreview | null {
  const v: unknown = JSON.parse(raw);
  if (!isObject(v) || !('label' in v)) return null;  // "{}": the person closed the picker.
  const p = isObject(v.passwords) ? v.passwords : {};
  return {
    label: text(v.label, 40), tabs: count(v.tabs), bookmarks: count(v.bookmarks), spaces: count(v.spaces), history: count(v.history), cookies: count(v.cookies),
    folders: count(v.folders), favorites: count(v.favorites), splits: count(v.splits), archived: count(v.archived), favicons: count(v.favicons),
    passwords: { found: count(p.found), ready: count(p.ready), appBound: count(p.appBound), unreadable: count(p.unreadable), skipped: count(p.skipped) },
    notes: parseNotes(v.notes), extensions: parseExtensions(v.extensions),
    needsPrimaryPassword: v.needsPrimaryPassword === true, wrongPrimaryPassword: v.wrongPrimaryPassword === true,
  };
}
export function parseReport(raw: string): ImportReport {
  const v: unknown = JSON.parse(raw);
  if (!isObject(v)) throw new Error('Invalid import report');
  const optional = (x: unknown) => typeof x === 'number' && Number.isInteger(x) ? x : undefined;
  const p = isObject(v.passwords) ? v.passwords : {}, c = isObject(v.cookies) ? v.cookies : null;
  return {
    label: text(v.label, 40), tabs: optional(v.tabs), bookmarks: optional(v.bookmarks), spaces: optional(v.spaces), history: optional(v.history),
    folders: count(v.folders), favorites: count(v.favorites), splits: count(v.splits), archived: count(v.archived), favicons: count(v.favicons),
    cookies: c ? { written: count(c.written), kept: count(c.kept), failed: count(c.failed) } : undefined,
    passwords: { added: count(p.added), existing: count(p.existing), failed: count(p.failed) },
    errors: Array.isArray(v.errors) ? v.errors.slice(0, 12).map(e => text(e)).filter(Boolean) : [],
  };
}
const plural = (n: number, one: string, many = `${one}s`) => `${n.toLocaleString('en')} ${n === 1 ? one : many}`;
const itemLine = (t: Translate | undefined, id: MessageId, count: number, name: string, added = false) =>
  t?.(id, { count }) ?? `${plural(count, name)}${added ? ' added' : ''}`;
// Preview lines, only for data that was found.
export function previewLines(p: ImportPreview, t?: Translate): string[] {
  const lines: string[] = [];
  if (p.spaces) lines.push(itemLine(t, 'import.preview.spaces', p.spaces, 'Space'));
  if (p.tabs) lines.push(itemLine(t, 'import.preview.tabs', p.tabs, 'tab'));
  if (p.folders) lines.push(itemLine(t, 'import.preview.folders', p.folders, 'folder'));
  if (p.favorites) lines.push(itemLine(t, 'import.preview.favorites', p.favorites, 'Favorite'));
  if (p.splits) lines.push(itemLine(t, 'import.preview.splits', p.splits, 'Split View'));
  if (p.archived) lines.push(itemLine(t, 'import.preview.archived', p.archived, 'archived tab'));
  if (p.bookmarks) lines.push(itemLine(t, 'import.preview.bookmarks', p.bookmarks, 'bookmark'));
  if (p.favicons) lines.push(itemLine(t, 'import.preview.favicons', p.favicons, 'site icon'));
  if (p.history) lines.push(itemLine(t, 'import.preview.history', p.history, 'history visit'));
  if (p.cookies) lines.push(itemLine(t, 'import.preview.cookies', p.cookies, 'cookie'));
  if (p.passwords.ready) lines.push(itemLine(t, 'import.preview.passwords', p.passwords.ready, 'saved password'));
  return lines;
}
export function reportLines(r: ImportReport, t?: Translate): string[] {
  const lines: string[] = [];
  if (r.spaces) lines.push(itemLine(t, 'import.report.spaces', r.spaces, 'Space', true));
  if (r.tabs) lines.push(itemLine(t, 'import.report.tabs', r.tabs, 'tab', true));
  if (r.bookmarks) lines.push(itemLine(t, 'import.report.bookmarks', r.bookmarks, 'bookmark', true));
  if (r.folders) lines.push(itemLine(t, 'import.report.folders', r.folders, 'folder', true));
  if (r.favorites) lines.push(itemLine(t, 'import.report.favorites', r.favorites, 'Favorite', true));
  if (r.splits) lines.push(itemLine(t, 'import.report.splits', r.splits, 'Split View', true));
  if (r.archived) lines.push(itemLine(t, 'import.report.archived', r.archived, 'archived tab', true));
  if (r.favicons) lines.push(itemLine(t, 'import.report.favicons', r.favicons, 'site icon', true));
  if (r.history !== undefined) lines.push(itemLine(t, 'import.report.history', r.history, 'history visit', true));
  if (r.cookies) lines.push(t?.('import.report.cookies', { count: r.cookies.written, kept: r.cookies.kept }) ??
    `${plural(r.cookies.written, 'cookie')} added, ${r.cookies.kept.toLocaleString('en')} already in Sol`);
  const pw = r.passwords;
  if (pw.added || pw.existing || pw.failed)
    lines.push(t?.('import.report.passwords', { count: pw.added, existing: pw.existing, failed: pw.failed }) ??
      `${plural(pw.added, 'password')} saved${pw.existing ? `, ${pw.existing.toLocaleString('en')} already saved` : ''}${pw.failed ? `, ${pw.failed.toLocaleString('en')} not saved` : ''}`);
  return lines;
}
