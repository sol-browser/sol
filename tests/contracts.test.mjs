import test from 'node:test';
import assert from 'node:assert/strict';
import { isFaviconUrl, parseSnapshot, parseSnapshotUpdate, parseArchive, parseSidebarMenuChoice, parseSettingsSnapshot, parseSelectionTranslation, DEFAULT_THEME } from '../packages/browser-contracts/src/index.ts';
const folder = '11111111-1111-4111-8111-111111111111';
const tab = '22222222-2222-4222-8222-222222222222';
test('loopback icons use versioned keys scoped to the local origin', () => {
  for (const key of ['loopback:http:localhost:3000', 'loopback:http:127.0.0.1:5173', 'loopback:https:ipv6:443', 'google:forms',
    'origin:http:10.10.10.10:8080', 'origin:https:intranet.example:8443'])
    assert.ok(isFaviconUrl(`sol://ui/favicon/${key}/v3`));
  for (const key of ['loopback:file:localhost:0', 'loopback:http:example.com:3000', 'loopback:http:localhost:../', '../localhost',
    'origin:file:10.10.10.10:80', 'origin:http:.x:80', 'origin:http:10.10.10.10:', 'origin:http:a/b:80'])
    assert.ok(!isFaviconUrl(`sol://ui/favicon/${key}/v3`));
});
test('Space actions validate profile and export destinations',()=>{
  for(const [action,targetId] of [['setProfile','default'],['setProfile',tab],['exportSpace',folder],['newProfile',''],['deleteSpace','']])
    assert.equal(parseSidebarMenuChoice(JSON.stringify({action,targetId})).targetId,targetId);
  for(const [action,targetId] of [['setProfile','../escape'],['exportSpace','default'],['newProfile',tab],['deleteSpace',folder]])
    assert.throws(()=>parseSidebarMenuChoice(JSON.stringify({action,targetId})));
});
test('profile settings accept only unique Spaces with known owners',()=>{
  const settings={theme:DEFAULT_THEME,ready:true,spaceName:'Work',spaceId:folder,version:'0.1.5',chromiumVersion:'156.0.8078.48',
    defaultBrowser:{installed:false,registered:false,isDefault:null},preferencesError:'',keyboard:[],activeProfile:'default',
    profiles:[{id:'default',name:'Default'}],spaces:[{id:folder,name:'Work',icon:'',position:0,hue:10,intensity:40,profileId:'default'}]};
  assert.equal(parseSettingsSnapshot(JSON.stringify(settings)).spaces.length,1);
  const unnamed = { ...settings, spaceName: '', spaces: [{ ...settings.spaces[0], name: '' }] };
  assert.equal(parseSettingsSnapshot(JSON.stringify(unnamed)).spaces[0].name, '');
  for(const spaces of [[settings.spaces[0],settings.spaces[0]],[{...settings.spaces[0],profileId:tab}],[{...settings.spaces[0],id:'../escape'}]])
    assert.throws(()=>parseSettingsSnapshot(JSON.stringify({...settings,spaces})));
});
test('theme preview merges only validated theme/revision and retains the existing tree',()=>{
  const previous={revision:20,activeSpace:folder,nodes:[{id:tab}],theme:DEFAULT_THEME};
  const delta={themeOnly:true,revision:21,activeSpace:folder,theme:{...DEFAULT_THEME,hue:42}};
  const next=parseSnapshotUpdate(JSON.stringify(delta),previous);
  assert.equal(next.nodes,previous.nodes);assert.equal(next.theme.hue,42);assert.equal(next.revision,21);
  assert.equal(parseSnapshotUpdate(JSON.stringify({...delta,revision:19}),next),next);
  for(const bad of [{...delta,activeSpace:tab},{...delta,nodes:[]},{...delta,revision:NaN},{...delta,theme:{...delta.theme,hue:360}}])
    assert.throws(()=>parseSnapshotUpdate(JSON.stringify(bad),previous));
  assert.throws(()=>parseSnapshotUpdate(JSON.stringify(delta)));
});
test('live window, sidebar and developer tools resizes merge only the validated layout',()=>{
  const box={x:0,y:0,width:10,height:10};
  const previous={revision:20,activeSpace:folder,nodes:[{id:tab}],theme:DEFAULT_THEME,devTools:{id:7,side:'right',extent:420,header:box,divider:box}};
  const sidebarBackground = {x:6,y:31,width:1100,height:820};
  const contentBounds = {x:308,y:31,width:784,height:781};
  const delta={layoutOnly:true,revision:21,sidebarWidth:300,sidebarResizing:false,contentBounds,sidebarBackground,devTools:{id:7,side:'right',extent:500,header:box,divider:{...box,x:300}}};
  const next=parseSnapshotUpdate(JSON.stringify(delta),previous);
  assert.equal(next.nodes,previous.nodes);assert.equal(next.devTools.extent,500);assert.equal(next.revision,21);assert.equal(next.sidebarWidth,300);
  assert.deepEqual(next.sidebarBackground, sidebarBackground);
  assert.deepEqual(next.contentBounds, contentBounds);
  assert.throws(() => parseSnapshotUpdate(JSON.stringify({...delta,sidebarBackground:{...sidebarBackground,width:0}}),previous));
  assert.equal(parseSnapshotUpdate(JSON.stringify({...delta,revision:19}),previous),previous);
  assert.equal(parseSnapshotUpdate(JSON.stringify({layoutOnly:true,revision:20,sidebarResizing:false}),previous).devTools,undefined);
  for(const bad of [{...delta,nodes:[]},{...delta,revision:-1},{...delta,devTools:{...delta.devTools,side:'top'}},{...delta,devicePreview:{id:1}},{...delta,sidebarWidth:100},{...delta,sidebarResizing:undefined}])
    assert.throws(()=>parseSnapshotUpdate(JSON.stringify(bad),previous));
  assert.throws(()=>parseSnapshotUpdate(JSON.stringify(delta)));
});
test('native sidebar menu choices are a closed, validated action vocabulary', () => {
  assert.deepEqual(parseSidebarMenuChoice(JSON.stringify({ action: 'rename', targetId: '' })), { action: 'rename', targetId: '' });
  assert.deepEqual(parseSidebarMenuChoice(JSON.stringify({ action: 'folder', targetId: tab })), { action: 'folder', targetId: tab });
  assert.deepEqual(parseSidebarMenuChoice(JSON.stringify({ action: 'editTheme', targetId: '' })), { action: 'editTheme', targetId: '' });
  assert.deepEqual(parseSidebarMenuChoice(JSON.stringify({ action: 'disableIntegration', targetId: 'gmail' })), { action: 'disableIntegration', targetId: 'gmail' });
  assert.throws(() => parseSidebarMenuChoice(JSON.stringify({ action: 'enableIntegration', targetId: 'github' })));
  for (const choice of [null, { action: 'eval', targetId: '' }, { action: 'rename', targetId: 'unexpected' },
    { action: 'editTheme', targetId: tab }, { action: 'folder', targetId: '' }, { action: 'folder', targetId: '-'.repeat(36) }, { action: 'cancel', targetId: '', extra: true }, { action: 'close' }])
    assert.throws(() => parseSidebarMenuChoice(JSON.stringify(choice)));
});
const fixture = () => ({ revision: 4, canGoBack: false, canGoForward: false, probeMode: false,
  workspaceEnabled: true, schemaVersion: 2, treeRevision: 3, ready: true, error: '', activeId: tab,
  sidebarVisible: true, sidebarWidth: 256, contentBounds: { x: 264, y: 36, width: 912, height: 736 },
  url: 'https://example.com/', isLoading: false, nodes: [
    { id: folder, parentId: '', kind: 'folder', title: 'Work', url: '', position: 0, pinned: true, expanded: false, live: false, favorite: false, archived: false, currentUrl: '', closing: false },
    { id: tab, parentId: folder, kind: 'tab', title: 'Tab', url: 'https://example.com/', position: 0, pinned: true, expanded: true, live: true, favorite: false, archived: false, currentUrl: 'https://example.com/current', closing: false },
  ] });

test('workspace address placement accepts old snapshots and boolean preferences', () => {
  const read = extra => parseSnapshot(JSON.stringify({ ...fixture(), ...extra })).sidebarAddressBar;
  assert.equal(read({}), undefined);
  for (const flag of [true, false]) assert.equal(read({ sidebarAddressBar: flag }), flag);
  assert.throws(() => read({ sidebarAddressBar: 'true' }), /address bar/);
});

test('a loading workspace can bootstrap before native announces its Spaces', () => {
  const pending = { ...fixture(), ready: false, activeId: '', url: '', nodes: [] };
  const first = parseSnapshot(JSON.stringify(pending));
  assert.equal(first.ready, false);
  assert.equal(first.spaces, undefined);
  const spaces = [{ id: folder, name: 'Work', icon: '', position: 0, hue: 10, intensity: 40 }];
  const ready = { ...fixture(), revision: pending.revision + 1, activeSpace: folder, spaces };
  assert.deepEqual(parseSnapshotUpdate(JSON.stringify(ready), first).spaces, spaces);
  assert.throws(() => parseSnapshot(JSON.stringify({ ...ready, spaces: [] })), /Invalid spaces/);
});

test('a folder glyph is a catalog-shaped name on a folder only', () => {
  const withIcon = icon => { const state = fixture(); state.nodes[0].folderIcon = icon; return state; };
  assert.equal(parseSnapshot(JSON.stringify(withIcon('gamepad-2'))).nodes[0].folderIcon, 'gamepad-2');
  for (const bad of ['', 'Gamepad', 'a--b', 'x-', '<svg>', 'a'.repeat(33), 7])
    assert.throws(() => parseSnapshot(JSON.stringify(withIcon(bad))), String(bad));
  const onTab = fixture(); onTab.nodes[1].folderIcon = 'star';
  assert.throws(() => parseSnapshot(JSON.stringify(onTab)));
  assert.deepEqual(parseSidebarMenuChoice(JSON.stringify({ action: 'folderIcon', targetId: '' })), { action: 'folderIcon', targetId: '' });
  assert.throws(() => parseSidebarMenuChoice(JSON.stringify({ action: 'folderIcon', targetId: folder })));
});

test('calendar reminders reference a bounded event on a specific revision', () => {
  const meeting = { id: tab, revision: 123, index: 0, start: 100, end: 200, expires: 150, title: 'Call' };
  const read = extra => parseSnapshot(JSON.stringify({ ...fixture(), meetings: [{ ...meeting, ...extra }] }));
  assert.deepEqual(read({}).meetings, [meeting]);
  for (const bad of [{ index: 8 }, { index: -1 }, { id: 'other' }, { start: 200 }, { expires: null },
    { revision: -1 }, { title: 'a'.repeat(401) }]) assert.throws(() => read(bad), /Invalid calendar reminders/);
});

test('a GitHub Live Folder carries checked rows on its reserved glyph only', () => {
  const pull = (number, group = 'review', extra = {}) => ({ key: `https://github.com/sol-browser/sol/pull/${number}`,
    url: `https://github.com/sol-browser/sol/pull/${number}`, group, title: `PR ${number}`, repo: 'sol-browser/sol', number, ...extra });
  const withLive = (live, icon = 'live-github', node = 0) => { const state = fixture(); state.nodes[node].folderIcon = icon; state.nodes[node].liveFolder = live; return state; };
  const live = { source: 'github', status: 'ready', loading: false, updatedAt: 1765700000000, reviewCount: 1,
    rows: [pull(12, 'review', { isNew: true, author: 'alex', comments: 0, status: 'In review', checks: 'pending' }), pull(7, 'mine', { draft: true, tabId: tab })] };
  assert.equal(parseSnapshot(JSON.stringify(withLive(live))).nodes[0].liveFolder.rows.length, 2);
  for (const bad of [
    ...[{ comments: -1 }, { comments: 1.5 }, { checks: 'approved' }, { author: 'a'.repeat(81) },
      { status: 42 }].map(props => ({ ...live, rows: [pull(12, 'review', props)] })),
    { ...live, source: 'gitlab' }, { ...live, status: 'odd' }, { ...live, reviewCount: 2 }, { ...live, rows: 'x' },
    { ...live, rows: [pull(12), pull(12)], reviewCount: 2 },
    { ...live, rows: [{ ...pull(12), url: 'https://example.com/a/b/pull/12', key: 'https://example.com/a/b/pull/12' }] },
    { ...live, rows: [{ ...pull(12), key: 'other' }] }, { ...live, rows: [{ ...pull(12), number: 13 }] },
    { ...live, rows: [{ ...pull(12), repo: 'other/repo' }] }, { ...live, rows: [{ ...pull(12), title: '' }] },
    { ...live, rows: [{ ...pull(12), tabId: 'short' }] }, { ...live, rows: [{ ...pull(12), draft: false }] },
    { ...live, rows: [{ ...pull(12), url: 'https://github.com/a/b/pull/12/files', key: 'https://github.com/a/b/pull/12/files', repo: 'a/b' }] },
  ]) assert.throws(() => parseSnapshot(JSON.stringify(withLive(bad))), /Invalid Live Folder/);
  assert.throws(() => parseSnapshot(JSON.stringify(withLive(live, 'star'))), /Invalid Live Folder/);
  assert.throws(() => parseSnapshot(JSON.stringify(withLive(live, undefined, 1))));
  for (const action of ['newLiveFolder', 'refreshLive', 'convertLive', 'newEasel'])
    assert.deepEqual(parseSidebarMenuChoice(JSON.stringify({ action, targetId: '' })), { action, targetId: '' });
});

test('only a non-private standalone window can expose Little Sol destinations', () => {
  const littleWindow = { preferredSpace: folder, destinations: [{ id: folder, name: 'Work', sameProfile: true }] };
  const state = { ...fixture(), windowKind: 'standalone', sidebarVisible: false, littleWindow };
  assert.deepEqual(parseSnapshot(JSON.stringify(state)).littleWindow, littleWindow);
  for (const bad of [{ ...state, windowKind: 'workspace' }, { ...state, privateWindow: true },
    { ...state, littleWindow: { ...littleWindow, destinations: [{ id: 'missing', name: 'Work', sameProfile: true }] } },
    { ...state, littleWindow: { ...littleWindow, destinations: [{ id: folder, name: 'Work', sameProfile: 'yes' }] } }]) {
    assert.throws(() => parseSnapshot(JSON.stringify(bad)), /Little Sol destinations/);
  }
});

test('browsing profiles validate identities and Space references', () => {
  const state = {...fixture(), activeProfile:tab, profiles:[{id:'default',name:'Default'},{id:tab,name:'Work'}],
    activeSpace:folder, spaces:[{id:folder,name:'Work',icon:'',position:0,hue:0,intensity:40,profileId:tab}]};
  assert.equal(parseSnapshot(JSON.stringify(state)).spaces[0].profileId,tab);
  for (const profiles of [[],[{id:'../escape',name:'Bad'}],[{id:'default',name:''}],
    [{id:'default',name:'Default'},{id:'default',name:'Duplicate'}], [{id:'default',name:'x'.repeat(41)}]])
    assert.throws(()=>parseSnapshot(JSON.stringify({...state,profiles})));
  assert.throws(()=>parseSnapshot(JSON.stringify({...state,activeProfile:'unknown'})));
  assert.throws(()=>parseSnapshot(JSON.stringify({...state,spaces:[{...state.spaces[0],profileId:'unknown'}]})));
});
test('detached inspector retains placement controls and validates device geometry', () => {
  const bounds = { x: 264, y: 36, width: 912, height: 28 };
  const devTools = { id: 5, side: 'window', extent: 0, header: bounds, divider: { x: 0, y: 0, width: 0, height: 0 } };
  assert.equal(parseSnapshot(JSON.stringify({ ...fixture(), devTools })).devTools.side, 'window');
  assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), devTools: { ...devTools, side: 'arbitrary' } })));
  const devicePreview = { id: 5, enabled: true, width: 50, height: 9999, dpr: 3, scale: 2, effectiveScale: .05, mobile: true, touch: true, pending: false, error: '', toolbar: bounds, viewport: bounds, area: bounds };
  assert.equal(parseSnapshot(JSON.stringify({ ...fixture(), devicePreview })).devicePreview.height, 9999);
  for (const bad of [{ width: 49 }, { height: 10000 }, { width: 50.5 }, { scale: 2.1 }, { effectiveScale: 0 }, { touch: 1 }])
    assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), devicePreview: { ...devicePreview, ...bad } })));
});
test('a ready update is a bounded version string', () => {
  assert.equal(parseSnapshot(JSON.stringify({ ...fixture(), updateReady: '0.1.1' })).updateReady, '0.1.1');
  assert.equal(parseSnapshot(JSON.stringify({ ...fixture(), updateReady: '1.0.0-beta.2' })).updateReady, '1.0.0-beta.2');
  for (const bad of [1, '', 'v0.1.1', '0.1', '0.1.1 <b>', '1.0.0-' + 'x'.repeat(40)])
    assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), updateReady: bad })));
});
test('a Library glide carries the page edge, duration and curve the page card plays', () => {
  const glide = { id: 7, from: 264, to: 464, duration: 420, easing: [0.4, 0, 0.2, 1] };
  assert.deepEqual(parseSnapshot(JSON.stringify({ ...fixture(), libraryGlide: glide })).libraryGlide, glide);
  for (const bad of [{ ...glide, id: 1.5 }, { ...glide, from: '264' }, { ...glide, duration: 5000 }, { ...glide, easing: [0.4, 0, 0.2] },
    { ...glide, easing: [1.4, 0, 0.2, 1] }, { ...glide, easing: [0.4, 0, 0.2, 'x'] }, { ...glide, to: undefined }])
    assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), libraryGlide: bad })));
});
test('accepts native tree with collapsed parent and live active descendant', () => assert.equal(parseSnapshot(JSON.stringify(fixture())).activeId, tab));
test('Peek has a transient identity, bounded geometry and explicit lifecycle flags', () => {
  const peek = { id:tab, url:'https://example.com/preview', title:'Preview',
    bounds:{x:300,y:70,width:700,height:600}, area:{x:264,y:31,width:912,height:736},
    loading:true, closing:false, crashed:false, canGoBack:false, canGoForward:false };
  assert.equal(parseSnapshot(JSON.stringify({...fixture(),linkPeek:peek})).linkPeek.id,tab);
  for (const bad of [{...peek,id:'bad'},{...peek,closing:1},{...peek,url:'x'.repeat(4097)},
    {...peek,bounds:{...peek.bounds,width:-1}}, {...peek,crashed:undefined}])
    assert.throws(() => parseSnapshot(JSON.stringify({...fixture(),linkPeek:bad})));
  assert.equal(parseSnapshot(JSON.stringify({...fixture(),linkPeek:{...peek,composed:true,opening:false,returning:true,canSplit:false}})).linkPeek.returning,true);
  for (const field of ['composed','opening','returning','canSplit'])
    assert.throws(() => parseSnapshot(JSON.stringify({...fixture(),linkPeek:{...peek,[field]:1}})));
});
const download = () => ({ id: 3, name: 'report.pdf', origin: 'example.com', state: 'in_progress', received: 3221225472, total: 4294967296, speed: 1048576 });
test('accepts downloads with large byte counts and unknown totals', () => {
  const value = { ...fixture(), downloadsStarted: 2, downloads: [download(), { ...download(), id: 4, state: 'complete', total: -1 }] };
  assert.equal(parseSnapshot(JSON.stringify(value)).downloads[0].received, 3221225472);
});
for (const [name, change] of [
  ['empty name', d => { d.name = ''; }],
  ['unknown download state', d => { d.state = 'running'; }],
  ['negative received bytes', d => { d.received = -5; }],
  ['fractional speed', d => { d.speed = 1.5; }],
  ['oversized name', d => { d.name = 'x'.repeat(261); }],
]) test(`rejects download with ${name}`, () => { const d = download(); change(d); assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), downloads: [d] }))); });
test('rejects duplicate download IDs and more than thirty entries', () => {
  assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), downloads: [download(), download()] })));
  assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), downloads: Array.from({ length: 31 }, (_, id) => ({ ...download(), id })) })));
});
test('split navigation state belongs to each pane and requires boolean flags', () => {
  const pane = id => ({ id, bounds: { x: 10, y: 40, width: 400, height: 500 }, canGoBack: false, canGoForward: false, loading: false, borderColor:'#aabbcc' });
  const splitView = { anchor:tab, focused:tab, expanded:'', resizing:false, linked:false, layout:'h(5000*0,5000*1)', canAdd:true, presets:['columns','rows'],
    panes:[{ ...pane(tab), canGoBack:true }, { ...pane(folder), loading:true }],
    dividers:[{ path:[], index:0, axis:'h', cross:false, share:50, bounds:{ x:410, y:40, width:8, height:500 } }] };
  const value = { ...fixture(), splitView };
  const parsed = parseSnapshot(JSON.stringify(value)).splitView;
  assert.equal(parsed.panes[0].canGoBack,true);
  assert.equal(parsed.panes[1].canGoBack,false);
  assert.equal(parsed.panes[0].loading,false);
  assert.equal(parsed.panes[1].loading,true);
  const docked = structuredClone(value);
  const left = docked.splitView.panes[0];
  left.devTools = { id: 22, side: 'right', extent: 230, header: left.bounds, divider: left.bounds };
  assert.equal(parseSnapshot(JSON.stringify(docked)).splitView.panes[0].devTools.id, 22);
  left.devicePreview = { enabled: true };
  assert.throws(() => parseSnapshot(JSON.stringify(docked)));
  delete left.devicePreview;
  left.devTools.side = 'invalid';
  assert.throws(() => parseSnapshot(JSON.stringify(docked)));
  for (const key of ['canGoBack','canGoForward','loading']) {
    const malformed = structuredClone(value); malformed.splitView.panes[1][key] = 'false';
    assert.throws(() => parseSnapshot(JSON.stringify(malformed)));
  }
  const malformed = structuredClone(value); malformed.splitView.panes[0].borderColor = 'url(https://example.com/)';
  assert.throws(() => parseSnapshot(JSON.stringify(malformed)));
});
test('split view describes two to four distinct panes and dividers addressed by a short path', () => {
  const id = n => `${n}${n}${n}${n}${n}${n}${n}${n}-${n}${n}${n}${n}-4${n}${n}${n}-8${n}${n}${n}-${n.repeat(12)}`;
  const pane = (n, x) => ({ id: id(n), bounds: { x, y: 40, width: 200, height: 300 }, canGoBack: false, canGoForward: false, loading: false, borderColor: '#aabbcc' });
  const divider = (path, index, cross = false) => ({ path, index, axis: 'h', cross, share: 50, bounds: { x: 1, y: 2, width: 8, height: 300 } });
  const view = { anchor: id('1'), focused: id('3'), expanded: '', resizing: false, linked: true, layout: 'v(5000*h(5000*0,5000*1),5000*h(5000*2,5000*3))',
    canAdd: false, presets: ['grid', 'columns', 'main-left'], panes: [pane('1', 0), pane('2', 210), pane('3', 420), pane('4', 630)],
    dividers: [divider([], 0, true), divider([], 0), divider([0], 0), divider([1], 0)] };
  const parsed = parseSnapshot(JSON.stringify({ ...fixture(), splitView: view })).splitView;
  assert.equal(parsed.panes.length, 4);
  assert.equal(parsed.dividers[0].cross, true);
  const bad = [
    { ...view, panes: view.panes.slice(0, 1) },
    { ...view, panes: [...view.panes, pane('5', 840)] },
    { ...view, panes: [pane('1', 0), pane('1', 10)] },
    { ...view, presets: ['diagonal'] },
    { ...view, layout: 'h(5000*0,5000*1);alert(1)' },
    { ...view, dividers: [divider([9], 0)] },
    { ...view, dividers: [divider([0, 0, 0, 0], 0)] },
    { ...view, dividers: [{ ...divider([], 0), axis: 'x' }] },
    { ...view, dividers: [{ ...divider([], 0), share: 140 }] },
    { ...view, expanded: 'not-a-pane' },
    { ...view, other: undefined, linked: undefined },
  ];
  for (const splitView of bad) assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), splitView })), JSON.stringify(splitView).slice(0, 80));
});

test('accepts live page title and cached favicon address', () => {
  const value = fixture(); value.nodes[1].pageTitle = 'Example Domain'; value.nodes[1].favicon = 'sol://ui/favicon/example.com/v3';
  assert.equal(parseSnapshot(JSON.stringify(value)).nodes[1].pageTitle, 'Example Domain');
});
test('the address bar zoom badge: native percent reaches the UI, absent at 100%, bounded', () => {
  // Native sends zoom only when the active page is not at 100% (PageZoomBadge, page_zoom_test).
  assert.equal(parseSnapshot(JSON.stringify({ ...fixture(), zoom: 125 })).zoom, 125);
  assert.equal(parseSnapshot(JSON.stringify({ ...fixture(), zoom: 25 })).zoom, 25);
  assert.equal('zoom' in parseSnapshot(JSON.stringify(fixture())), false);
  for (const zoom of [0, 1001, 110.5, '125'])
    assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), zoom })), /Invalid zoom/);
});
test('accepts native notice and unavailable shell extension check', () => {
  const value = { ...fixture(), notice: 'An extension tried to open a page Sol does not support, so it was blocked.', noticeId: 2, shellExtensions: -1 };
  assert.equal(parseSnapshot(JSON.stringify(value)).noticeId, 2);
});
for (const [name, change] of [
  ['unknown schema', s => { s.schemaVersion = 999; }],
  ['invalid crash state', s => { s.activeCrashed = 'failed'; }],
  ['invalid window close state', s => { s.windowClosing = 1; }],
  ['invalid node crash state', s => { s.nodes[1].crashed = 'yes'; }],
  ['invalid lifecycle mode', s => { s.lifecycleMode = ['full']; }],
  ['invalid lifecycle counter', s => { s.windowCloseCancelled = -1; }],
  ['invalid address focus request', s => { s.addressRequest = -1; }],
  ['invalid popup count', s => { s.popupCount = 'one'; }],
  ['untyped sidebar visibility', s => { s.sidebarVisible = 'hidden'; }],
  ['invalid content bounds', s => { s.contentBounds.width = -1; }],
  ['invalid sidebar width', s => { s.sidebarWidth = 999; }],
  ['fractional sidebar width', s => { s.sidebarWidth = 256.5; }],
  ['invalid custom title', s => { s.nodes[1].customTitle = 'true'; }],
  ['cycle', s => { s.nodes[0].parentId = folder; }],
  ['unknown parent', s => { s.nodes[1].parentId = 'foreign'; }],
  ['tab used as parent', s => { s.nodes[0].parentId = tab; }],
  ['duplicate node', s => { s.nodes.push({ ...s.nodes[1] }); }],
  ['folder active', s => { s.activeId = folder; }],
  ['fractional revision', s => { s.revision = 1.2; }],
  ['invalid flag', s => { s.nodes[1].pinned = 1; }],
  ['array kind', s => { s.nodes[1].kind = ['tab']; }],
  ['Today inside folder', s => { s.nodes[1].pinned = false; }],
  ['folder favorite', s => { s.nodes[0].favorite = true; }],
  ['archived active tab', s => { s.nodes[1].archived = true; }],
  ['untyped current URL', s => { s.nodes[1].currentUrl = 3; }],
  ['notice without id', s => { s.notice = 'x'; }],
  ['oversized notice', s => { s.notice = 'x'.repeat(241); s.noticeId = 1; }],
  ['invalid shell extension count', s => { s.shellExtensions = -2; }],
  ['untyped window state', s => { s.windowMaximized = 'yes'; }],
  ['negative archive time', s => { s.nodes[1].archivedAt = -1; }],
  ['fractional archive time', s => { s.nodes[1].archivedAt = 1.5; }],
  ['string camera state', s => { s.nodes[1].mediaCamera = 'yes'; }],
  ['numeric microphone state', s => { s.nodes[1].mediaMicrophone = 1; }],
  ['unknown protected media service', s => { s.nodes[1].mediaService = 'gmail'; }],
  ['remote favicon', s => { s.nodes[1].favicon = 'https://tracker.example/icon.png'; }],
  ['script favicon', s => { s.nodes[1].favicon = 'data:image/svg+xml;base64,PHN2Zz4='; }],
  ['inline PNG favicon (now served by address)', s => { s.nodes[1].favicon = 'data:image/png;base64,iVBORw0KGgo='; }],
  ['favicon path traversal', s => { s.nodes[1].favicon = 'sol://ui/favicon/../v1'; }],
  ['oversized page title', s => { s.nodes[1].pageTitle = 'x'.repeat(241); }],
]) test(`rejects ${name}`, () => { const value = fixture(); change(value); assert.throws(() => parseSnapshot(JSON.stringify(value))); });
// Netflix was rejected as a media service and the sidebar stopped updating (2026-11-23).
test('accepts every protected media service on a tab', () => {
  for (const service of ['spotify', 'netflix', 'hbomax', 'primevideo', 'tidal']) {
    const value = fixture(); value.nodes[1].mediaService = service; value.nodes[1].mediaPlaying = true;
    assert.equal(parseSnapshot(JSON.stringify(value)).nodes[1].mediaService, service);
  }
});
test('accepts a native theme and rejects out-of-range or unknown values', () => {
  const theme = { hue: 145, intensity: 120, mode: 'system', noise: 35, dark: true };
  assert.deepEqual(parseSnapshot(JSON.stringify({ ...fixture(), theme })).theme, theme);
  for (const bad of [{ ...theme, hue: 360 }, { ...theme, hue: -1 }, { ...theme, intensity: 161 }, { ...theme, intensity: 1.5 },
    { ...theme, mode: 'sepia' }, { ...theme, noise: 101 }, { ...theme, dark: 'yes' }, null, 'purple'])
    assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), theme: bad })));
});
test('accepts spaces and rejects invalid ones or an unknown active space', () => {
  const work = '33333333-3333-4333-8333-333333333333';
  const spaces = [{ id: work, name: 'Work', icon: '💼', position: 0, hue: 30, intensity: 110 }];
  const ok = parseSnapshot(JSON.stringify({ ...fixture(), spaces, activeSpace: work }));
  assert.equal(ok.activeSpace, work);
  const unnamed = [{ ...spaces[0], name: '' }];
  assert.equal(parseSnapshot(JSON.stringify({ ...fixture(), spaces: unnamed, activeSpace: work })).spaces[0].name, '');
  for (const bad of [[], [{ ...spaces[0], name: ' ' }], [{ ...spaces[0], hue: 400 }], [{ ...spaces[0], id: 'short' }], [spaces[0], spaces[0]]])
    assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), spaces: bad, activeSpace: work })));
  assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), spaces, activeSpace: tab })));
  const nodes = fixture().nodes.map(n => ({ ...n, space: 'not-a-space-id' }));
  assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), nodes })));
});

test('translation offers carry a document token and a valid language pair', () => {
  const offer = { id: 7, from: 'zh_hant', to: 'en', phase: 'offer', toolbar: true, automatic: true };
  const withOffer = translationOffer => parseSnapshot(JSON.stringify({ ...fixture(), translationOffer }));
  assert.deepEqual(withOffer(offer).translationOffer, offer);
  const download = { id: 7, from: 'zh_hant', to: 'en', phase: 'working', toolbar: true, download: 34 };
  assert.deepEqual(withOffer(download).translationOffer, download);
  for (const invalid of [null, { ...offer, id: 0 }, { ...offer, id: '7' }, { ...offer, from: 'en' }, { ...offer, to: 'http' },
    { ...download, download: 101 }, { ...download, download: 0.6 }, { ...offer, toolbar: 1 },
    { ...offer, toolbar: false }, { ...download, automatic: true }])
    assert.throws(() => withOffer(invalid), /Invalid page translation offer/);
});
test('a pending language check keeps the globe without a document offer', () => {
  const snapshot = { ...fixture(), translationPending: true };
  assert.equal(parseSnapshot(JSON.stringify(snapshot)).translationPending, true);
  assert.throws(() => parseSnapshot(JSON.stringify({ ...snapshot, translationPending: 'de' })), /Invalid translation check/);
});
test('selection translation payloads carry bounded plain text and progress', () => {
  const pending = { phase: 'working', from: '', to: 'en', text: '', download: 28 };
  const done = { phase: 'translated', from: 'de', to: 'en', text: '<b>Snow</b>' };
  assert.deepEqual(parseSelectionTranslation(pending), pending);
  assert.deepEqual(parseSelectionTranslation(done), done);
  for (const invalid of [{ ...pending, download: -1 }, { ...done, text: '' }, { ...done, text: 'a'.repeat(22001) }, { ...done, phase: 'offer' }])
    assert.throws(() => parseSelectionTranslation(invalid), /Invalid selection translation/);
});

test('the shared archive accepts only archived tabs in the node format', () => {
  const row = { id: tab, parentId: '', kind: 'tab', title: 'Closed', url: 'https://example.com/', position: 3, pinned: false, expanded: true,
    live: false, favorite: false, archived: true, archivedAt: 1700000000000, currentUrl: 'https://example.com/', closing: false,
    space: folder, pageTitle: 'Closed page', customTitle: false, favicon: 'sol://ui/favicon/example.com/v1' };
  assert.deepEqual(parseArchive([row]), [row]);
  assert.deepEqual(parseArchive([]), []);
  const second = { ...row, id: folder, splitAnchor: tab, splitPanes: [tab, folder], splitTitle: '', splitHidden: true };
  assert.equal(parseArchive([row, second]).length, 2);
  for (const bad of [{ ...second, splitPanes: [tab] }, { ...second, splitPanes: [folder, folder] }, { ...second, splitPanes: [folder, 'short'] },
    { ...second, splitPanes: undefined }, { ...second, splitAnchor: undefined }, { ...second, splitPanes: [folder, '33333333-3333-4333-8333-333333333333'] }])
    assert.throws(() => parseArchive([row, bad]), 'split rows name 2-4 distinct pages including the anchor');
  for (const bad of [{ ...row, archived: false }, { ...row, live: true }, { ...row, pinned: true }, { ...row, favorite: true }, { ...row, kind: 'folder' },
    { ...row, parentId: folder }, { ...row, id: 'short' }, { ...row, archivedAt: -1 }, { ...row, archivedAt: undefined }, { ...row, space: 'nowhere' },
    { ...row, favicon: 'https://evil.example/icon.png' }, { ...row, title: 'x'.repeat(241) }, { ...row, splitAnchor: 'short' }])
    assert.throws(() => parseArchive([bad]));
  assert.throws(() => parseArchive([row, row]));
  assert.throws(() => parseArchive({ nodes: [row] }));
  assert.throws(() => parseArchive(undefined));
});
test('a snapshot no longer needs archived tabs: the active tree validates without them', () => {
  const snapshot = fixture();
  assert.equal(parseSnapshot(JSON.stringify(snapshot)).nodes.some(n => n.archived), false);
});

test('mail indicators are bounded and refer to tab ids', () => {
  const read = mailUnread => parseSnapshot(JSON.stringify({ ...fixture(), mailUnread }));
  assert.deepEqual(read([tab]).mailUnread, [tab]);
  for (const bad of ['gmail', ['invalid'], [42], Array(97).fill(tab)]) assert.throws(() => read(bad));
});
test('native unread counts are bounded non-negative integers', () => {
  for (const field of ['xUnread', 'whatsappUnread', 'redditUnread']) {
    assert.equal(parseSnapshot(JSON.stringify({ ...fixture(), [field]: 2 }))[field], 2, field);
    for (const bad of [-1, 1.5, '2', 1000000]) assert.throws(() => parseSnapshot(JSON.stringify({ ...fixture(), [field]: bad })), `${field} ${bad}`);
  }
});

test('a backdrop tint comes only with a backdrop, 20-90 in steps of 5', () => {
  const state = { ...fixture(), backdrop: 'acrylic', backdropTint: 35 };
  assert.equal(parseSnapshot(JSON.stringify(state)).backdropTint, 35);
  for (const bad of [{ ...state, backdrop: undefined }, { ...state, backdropTint: 15 }, { ...state, backdropTint: 95 },
    { ...state, backdropTint: 42 }, { ...state, backdropTint: '60' }])
    assert.throws(() => parseSnapshot(JSON.stringify(bad)), /backdrop tint/);
});
