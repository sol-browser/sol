import assert from 'node:assert/strict';
import { webcrypto } from 'node:crypto';
import { readFileSync } from 'node:fs';
import test from 'node:test';

// Exercise the installed, patched manager with deterministic storage timing.
const source = readFileSync(new URL('../third_party/ublock/js/storage.js', import.meta.url), 'utf8').replace(/\r\n/g, '\n');
const start = source.indexOf("    const prefix = 'selfie/staticSol1/';");
const end = source.indexOf('\n    };\n}', source.indexOf('    µb.selfieManager = {', start));
assert.ok(start >= 0 && end > start, 'Fetch the patched uBlock dependency before running this test');
const createManager = new Function('µb', 'io', 'webext', 'vAPI', 'crypto', 'ubolog',
    'staticNetFilteringEngine', 'staticExtFilteringEngine',
    source.slice(start, end) + '\n    };\nreturn µb.selfieManager;');

const prefix = 'selfie/staticSol1/';
const fixture = () => ({ markers: {}, records: new Map(), rules: '||old.invalid^', versions: [[1, 2]],
    settings: { importedLists: [], userFiltersTrusted: false } });

function boot(data, beforeWrite = async () => {}) {
    const engine = { toSelfie: () => ({ filter: data.rules }), fromSelfie: value => value.filter === data.rules };
    const config = {
        selectedFilterLists: ['list'], hiddenSettings: { selfieDelayInSeconds: 53 },
        userSettings: data.settings, systemSettings: { selfieMagic: 1072001 },
        availableFilterLists: { list: {} }, selfieIsInvalid: false, inMemoryFilters: [], userFiltersPath: 'user-filters',
        loadRedirectResources: async () => true,
    };
    return createManager(config, {
        get: async () => ({ content: data.rules }),
        filterCacheVersions: async () => data.versions,
        toCache: async (key, value) => {
            await beforeWrite(key);
            data.records.set(key, structuredClone(value));
        },
        fromCache: async key => data.records.get(key),
        remove: async () => data.records.clear(),
        flushAssetCacheRegistry: async () => {},
    }, { storage: { local: {
        get: async key => ({ [key]: data.markers[key] }),
        set: async values => Object.assign(data.markers, values),
    } } }, { alarms: { create() {}, clear() {} }, defer: { create: () => ({ off() {}, offon() {}, onidle() {} }) } },
    webcrypto, () => {}, engine, engine);
}

test('restart accepts a complete snapshot and rejects an older or missing part', async () => {
    const data = fixture();
    const writer = boot(data);
    writer.finishBuild(writer.beginBuild());
    await writer.create();
    assert.equal(await boot(data).load(), true);
    const network = data.records.get(prefix + 'network');
    data.records.set(prefix + 'network', { ...network, token: 'old-generation' });
    assert.equal(await boot(data).load(), false);
    data.records.delete(prefix + 'network');
    assert.equal(await boot(data).load(), false);
});

test('a header written after a rule change cannot restore the old rules', async () => {
    const data = fixture();
    const reached = Promise.withResolvers();
    const release = Promise.withResolvers();
    const writer = boot(data, async key => {
        if (key === prefix + 'header') {
            reached.resolve();
            await release.promise;
        }
    });
    writer.finishBuild(writer.beginBuild());
    const writing = writer.create();
    await reached.promise;
    await writer.invalidate();
    data.rules = '||new.invalid^';
    release.resolve();
    await writing;
    assert.ok(data.records.has(prefix + 'header'));
    assert.equal(data.markers.solStaticCacheEpoch, null);
    assert.equal(await boot(data).load(), false);
});

test('restart checks user rules and list versions even if the marker is stale', async () => {
    const data = fixture();
    const writer = boot(data);
    writer.finishBuild(writer.beginBuild());
    await writer.create();
    data.rules = '||new.invalid^';
    assert.equal(await boot(data).load(), false);
    data.rules = '||old.invalid^';
    data.versions = [[3, 4]];
    assert.equal(await boot(data).load(), false);
});

test('settings changed during or after the rebuild cannot label the old engine as current', async () => {
    const data = fixture();
    const writer = boot(data);
    const build = writer.beginBuild();
    data.settings.userFiltersTrusted = true;
    writer.finishBuild(build);
    await writer.create();
    assert.equal(data.records.size, 0);
    writer.finishBuild(writer.beginBuild());
    data.settings.userFiltersTrusted = false;
    await writer.create();
    assert.equal(data.records.size, 0);
});
