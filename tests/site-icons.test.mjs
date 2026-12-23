import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { bundledSiteId, displayedAddress } from '../apps/browser-ui/src/site-icon-model.ts';

test('every native welcome destination and Help link has a matching offline icon', () => {
  const header = readFileSync(new URL('../apps/desktop/src/storage/tree_store.h', import.meta.url), 'utf8');
  const catalog = header.split('kWelcomeSites[] = {')[1].split('};')[0];
  const entries = [...catalog.matchAll(/\{"([^"]+)", "[^"]+", "([^"]+)"\}/g)];
  assert.equal(entries.length, 9);
  for (const [, id, url] of entries) assert.equal(bundledSiteId(url), id);
  assert.equal(bundledSiteId('https://sol-browser.app/help/#save-tabs'), 'sol');
});

test('live navigation follows the visible page and rejects lookalike destinations', () => {
  const node = { url: 'https://github.com/', currentUrl: 'https://example.org/', live: false };
  assert.equal(bundledSiteId(displayedAddress(node)), 'github');
  assert.equal(bundledSiteId(displayedAddress({ ...node, live: true })), undefined);
  assert.equal(bundledSiteId(displayedAddress({ ...node, live: true, currentUrl: 'about:blank' })), 'github');
  for (const address of ['https://github.com.example.org/', 'http://github.com/',
    'https://github.com:8443/', 'https://guest@github.com/', 'https://github.com@example.org/', 'https://']) {
    assert.equal(bundledSiteId(address), undefined);
  }
});
