import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import en from '../apps/browser-ui/src/locales/en.json' with { type: 'json' };
import { pageTitles, sectionOf, settingsCatalog, settingsSections } from '../apps/browser-ui/src/settings-catalog.ts';
import { markMatches, searchSettings } from '../apps/browser-ui/src/settings-search.ts';
import { SettingsChanges } from '../apps/browser-ui/src/settings-changes.ts';

const later = () => new Promise(resolve => setTimeout(resolve));

test('every setting has a page, texts and a row', () => {
  const pages = settingsSections.flatMap(section => section.pages);
  assert.deepEqual([...pages].sort(), Object.keys(pageTitles).sort());
  assert.equal(new Set(settingsCatalog.map(entry => entry.id)).size, settingsCatalog.length);
  for (const { id, page, title, detail, group, words } of settingsCatalog) {
    assert.ok(pages.includes(page) && sectionOf(page), id);
    for (const text of [typeof title === 'string' ? title : undefined, detail, group]) if (text) assert.ok(en[text], `${id}: ${text}`);
    assert.ok(words.trim(), `${id} has search words`);
  }
});
test('a setting that a form shows is marked there, so the search can jump to it', () => {
  const read = name => readFileSync(new URL(`../apps/browser-ui/src/${name}`, import.meta.url), 'utf8');
  const forms = ['SiteSearchSettings', 'BlockerSettings', 'ProfilesSettings', 'SyncSettings', 'ImportSettings',
    'ProtectedMediaSettings', 'KeyboardSettings', 'LittleSolShortcut'].map(name => read(`${name}.tsx`)).join('\n');
  for (const { id, elsewhere } of settingsCatalog) if (elsewhere) assert.match(forms, new RegExp(`(data-setting|\\bid)=("|\\{[^}]*')${id}["']`, 'u'), id);
});
test('search finds by word starts, forgives one slip and marks what matched', () => {
  const items = [
    { id: 'language', fields: [{ text: 'Interface language Мова інтерфейсу', weight: 10 }] },
    { id: 'downloads', fields: [{ text: 'Download folder Папка завантажень', weight: 10 }] },
    { id: 'ask', fields: [{ text: 'Ask where to save', weight: 10 }, { text: 'download', weight: 4 }] },
  ];
  assert.deepEqual(searchSettings(items, 'мова'), ['language']);
  assert.deepEqual(searchSettings(items, 'downl'), ['downloads', 'ask']);
  assert.deepEqual(searchSettings(items, 'langauge'), ['language']);
  assert.deepEqual(searchSettings(items, 'zzzzzz'), []);
  assert.deepEqual(searchSettings(items, '  '), []);
  const pieces = markMatches('Download folder', 'down');
  assert.equal(pieces.map(piece => piece.text).join(''), 'Download folder');
  assert.ok(pieces[0].match);
});
test('changes save one by one, the last value wins, and a failure goes back', async () => {
  const sent = [], failed = []; let answer = [];
  const changes = new SettingsChanges(command => { sent.push(command.value); return new Promise((resolve, reject) => answer.push({ resolve, reject })); },
    { saved: () => {}, failed: id => failed.push(id), changed: () => {} });
  const put = value => changes.set({ id: 'tint', command: { value }, apply: current => ({ ...current, tint: value }) });
  put(1); await later(); put(2); put(3);
  assert.deepEqual(sent, [1]);
  assert.equal(changes.overlay({ tint: 0 }).tint, 3);
  answer.shift().resolve({}); await later();
  assert.deepEqual(sent, [1, 3]);
  answer.shift().reject(new Error('disk')); await later();
  assert.deepEqual(failed, ['tint']);
  assert.equal(changes.overlay({ tint: 1 }).tint, 1);
});
