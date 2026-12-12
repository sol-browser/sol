import test from 'node:test';
import assert from 'node:assert/strict';
import { developerLocation } from '../apps/browser-ui/src/development-page.ts';
import { sidebarToolbar } from '../apps/browser-ui/src/sidebar-presentation.ts';
import { parseSiteInfo } from '../apps/browser-ui/src/site-model.ts';
import en from '../apps/browser-ui/src/locales/en.json' with { type: 'json' };
import uk from '../apps/browser-ui/src/locales/uk.json' with { type: 'json' };

// Which pages are in developer mode is native's (windows/developer_mode.h, tests/native/development_page_test.cpp).
test('the toolbar preserves scheme and fragment, and tab labels disambiguate ports', () => {
  for (const [address, label] of [
    ['http://localhost:3000/a?q=1#hello', 'localhost:3000'],
    ['https://www.example.test:8443/?key=%2F#%20', 'example.test:8443'],
    ['http://[::1]:5173/', '[::1]:5173'],
  ]) assert.deepEqual(developerLocation(address), { address, label });
  for (const address of ['http://user:pass@localhost/', 'javascript:alert(1)', 'sol://ui/', 'file:///x', 'bad'])
    assert.equal(developerLocation(address), undefined);
});

for (const host of ['docked', 'floating']) {
  test(`the ${host} address bar keeps its ordinary controls on developer pages`, () => {
    const snapshot = { ready: true, sidebarAddressBar: true, nodes: [], activeId: 'a', url: 'http://localhost:3000/path?q=1#test' };
    const ordinary = sidebarToolbar(snapshot, host);
    assert.equal(ordinary.url, snapshot.url);
    assert.deepEqual(sidebarToolbar({ ...snapshot, developerPage: true }, host), ordinary);
  });
}

test('the site panel carries the switch only when native sends it', () => {
  const site = extra => ({ origin: 'http://localhost:3000/', media: { camera: false, microphone: false }, permissions: [], ...extra });
  assert.equal(parseSiteInfo(site({ developer: true })).developer, true);
  assert.equal(parseSiteInfo(site({})).developer, undefined);
  assert.throws(() => parseSiteInfo(site({ developer: 'yes' })), /developer/);
});

test('developer mode strings exist in both languages', () => {
  for (const key of ['settings.preference.developerHeading', 'settings.preference.developerMode',
    'settings.preference.developerModeDetail', 'site.developer', 'native.menu.DevConsole', 'native.menu.DevNetwork',
    'native.menu.DevInspect', 'native.menu.DeveloperSite', 'command.action.devConsole', 'command.action.devNetwork',
    'command.action.devInspect', 'command.action.developerSite', 'developer.portrait', 'developer.capture',
    'developer.background', 'developer.padding', 'developer.invalid'])
    for (const catalog of [en, uk]) assert.ok(catalog[key]?.defaultMessage, key);
});
