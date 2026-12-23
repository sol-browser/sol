import test from 'node:test';
import assert from 'node:assert/strict';
import { integrationCatalog, recentIntegration, googleIntegration, hoverIntegration, pinnedIntegration, integrationJoinUrl, panelIntegration, parseIntegrationCard, pullStatusKey, integrationUnread, redditInboxPin, redditCountUnread, xHomePin, xCountUnread, whatsAppHomePin, whatsAppCountUnread } from '../apps/browser-ui/src/integrations.ts';
import { parseSettingsSnapshot } from '../packages/browser-contracts/src/index.ts';
import { integrationEnabled, integrationSettingsCatalog, unlistedIntegrations, validIntegrationSettings } from '../packages/browser-contracts/src/integration-settings.ts';
// Arc's 17 services plus Reddit, minus Outlook Mail and Outlook Calendar (removed 2026-12-21).
test("catalog covers Arc's services without Outlook, plus Reddit, with four recent-page providers", () => {
  assert.equal(integrationCatalog.length, 16);
  assert.equal(new Set(integrationCatalog.map(p => p.id)).size, 16);
  assert.ok(!integrationCatalog.some(p => p.id.startsWith('outlook')));
  assert.equal(integrationCatalog.filter(p => p.kind === 'recent').length, 4);
});
test('recent providers require HTTPS, authentic hosts and their normal port', () => {
  assert.equal(recentIntegration('https://www.figma.com/files'),'figma');
  for (const url of ['http://figma.com/','https://figma.com.evil.test/','https://figma.com@evil.test/','https://user:secret@figma.com/','https://linear.app:444/','https://atlassian.net/wiki/','https://team.atlassian.net/wiki-other']) assert.equal(recentIntegration(url),undefined);
});
test('Figma reads the account directly and rejects the old prompt and local history', () => {
  const card = {node:'11111111-1111-4111-8111-111111111111',service:'figma',name:'Figma',loading:false,source:'account',items:[]};
  assert.deepEqual(parseIntegrationCard(card),card);
  assert.throws(() => parseIntegrationCard({...card, source:'history'}));
  assert.throws(() => parseIntegrationCard({...card, source:'connect'}));
});
test('the GitHub card uses the visible folder and rejects remote avatar URLs', () => {
  const row = {key:'https://github.com/sol-browser/sol/pull/42',title:'Original title'};
  const folder = {id:'f',expanded:true,liveFolder:{rows:[row]}};
  const input = {node:'f',service:'github',pull:row.key,avatar:'https://example.org/test.png',title:'Wrong'};
  const snapshot = {nodes:[folder]};
  const card = panelIntegration(input, snapshot);
  assert.equal(card.pull.title, row.title);
  assert.equal(card.avatar, undefined);
  const avatar='data:image/png;base64,iVBORw0KGgo=';
  assert.equal(panelIntegration({...input,avatar},snapshot).avatar, avatar);
  assert.throws(() => panelIntegration(input,{...snapshot,privateWindow:true}));
  assert.throws(() => panelIntegration({...input,pull:'forged'},snapshot));
  assert.throws(() => panelIntegration(input,{nodes:[{...folder,expanded:false}]}));
});
test('Notion account recents are confined to workspace hosts and signed-out cards carry no data', () => {
  for (const host of ['notion.so', 'www.notion.so', 'app.notion.com']) assert.equal(pinnedIntegration('https://' + host), 'notion');
  for (const host of ['team.notion.site', 'app.notion.com.evil', 'www.notion.com']) assert.equal(hoverIntegration('https://' + host), undefined);
  const card = {node:'11111111-1111-4111-8111-111111111111',service:'notion',name:'Notion',loading:false,source:'account',
    items:[{title:'Draft',url:'https://app.notion.com/12345678123456781234567812345678',visitedAt:123456}]};
  assert.deepEqual(parseIntegrationCard(card), card);
  assert.throws(() => parseIntegrationCard({...card, source:'signedOut'}));
  assert.throws(() => parseIntegrationCard({...card, source:'unknown'}));
  assert.throws(() => parseIntegrationCard(card, {notion:false}));
});
test('paused cards are not requested or accepted for existing pins', () => {
  const node = '11111111-1111-4111-8111-111111111111';
  for (const [service, url] of [
    ['linear','https://linear.app/team'], ['confluence','https://team.atlassian.net/wiki/spaces/A']]) {
    assert.equal(pinnedIntegration(url), undefined);
    assert.equal(pinnedIntegration(url, undefined, {[service]:true}), undefined);
    assert.equal(hoverIntegration(url), undefined);
    assert.equal(integrationEnabled({[service]:true}, service), false);
    assert.equal(validIntegrationSettings({[service]:true}), false);
    assert.throws(() => parseIntegrationCard({node,service,name:service,loading:false,items:[]}, {[service]:true}));
  }
});
test('Spotify and YouTube stay readable but are not offered in Settings', () => {
  assert.deepEqual([...unlistedIntegrations].sort(), ['spotify', 'youtube']);
  assert.equal(validIntegrationSettings({youtube:false, spotify:true}), true);
  assert.equal(integrationSettingsCatalog.filter(p => !unlistedIntegrations.includes(p.id)).length, 10);
});
test('available providers can be switched off and on', () => {
  assert.equal(integrationSettingsCatalog.length, 12);
  // Native drops the retired Outlook value from saved preferences before the UI sees them.
  assert.equal(validIntegrationSettings({outlookMail:true}), false);
  assert.equal(integrationEnabled(undefined, 'gmail'), true);
  assert.equal(integrationEnabled(undefined, 'linear'), false);
  assert.equal(validIntegrationSettings({github:true}), false);
  assert.equal(validIntegrationSettings({figma:'false'}), false);
  assert.equal(pinnedIntegration('https://mail.google.com/mail/', undefined, {gmail:false}), undefined);
  const card = {node:'11111111-1111-4111-8111-111111111111',service:'figma',name:'Figma',loading:false,
    items:[{title:'Owned file',url:'https://figma.com/file/123'}]};
  assert.deepEqual(parseIntegrationCard(card,{figma:true}),card);
  assert.throws(()=>parseIntegrationCard(card,{figma:false}));
});
test('cards bound their data and reject executable/cross-provider addresses', () => {
  const card={node:'11111111-1111-4111-8111-111111111111',service:'figma',name:'Figma',loading:false,items:[{title:'<script>plain text</script>',url:'https://www.figma.com/design/owned/Fixture'}]};
  assert.deepEqual(parseIntegrationCard(card),card);
  const visited={...card,items:[{...card.items[0],visitedAt:1780000000000}]};
  assert.deepEqual(parseIntegrationCard(visited),visited);
  assert.throws(()=>parseIntegrationCard({...visited,items:[{...visited.items[0],visitedAt:8.7e15}]}));
  for(const url of ['javascript:alert(1)','https://evil.test/design/owned','https://linear.app/team/issue/ID-1'])assert.throws(()=>parseIntegrationCard({...card,items:[{title:'no',url}]}));
  assert.throws(()=>parseIntegrationCard({...card,items:Array(9).fill(card.items[0])}));
  assert.throws(()=>parseIntegrationCard({...card,loading:'false'}));
  assert.throws(()=>parseIntegrationCard({...card,service:'gmail'}));
});
test('notification badges use explicit site counts and authentic origins only', () => {
  const whatsapp = 'https://web.whatsapp.com/', x = 'https://x.com/home', twitter = 'https://twitter.com/';
  assert.equal(integrationUnread(whatsapp,'(7) WhatsApp',whatsapp),'whatsapp');
  assert.equal(integrationUnread(whatsapp,'WhatsApp',whatsapp),undefined);
  assert.equal(integrationUnread(whatsapp,'(7) WhatsApp','https://example.test/'),undefined);
  assert.equal(integrationUnread(x,'(1000) Home / X',twitter),'x');
  assert.equal(integrationUnread(x,'(20+) Notifications / X',x),'x');
  assert.equal(integrationUnread(x,'(2) Home / X',x,true),undefined);
  assert.equal(integrationUnread(x,'(2) Home / X','https://example.test/'),undefined);
  for(const [url,title] of [[x,'(0) X'],[x,'(0+) X'],['https://x.com.evil.test/','(2) X'],['https://user@x.com/','(2) X'],['https://x.com:444/','(2) X'],['https://example.test/','(2) Example'],[twitter,'Twitter (2026)']])assert.equal(integrationUnread(url,title,x),undefined);
});
test('Notes provider preserves older settings and validates the new optional preference', () => {
  const settings={ready:true,spaceName:'Personal',spaceId:'11111111-1111-4111-8111-111111111111',version:'0.9.1',chromiumVersion:'156.0.8078.48',
    theme:{hue:32,intensity:70,mode:'dark',noise:0,dark:true},defaultBrowser:{installed:true,registered:true,isDefault:null},preferencesError:'',keyboard:[],
    preferences:{schema:1,searchEngine:'google',downloadDirectory:'',askDownload:false,startup:'restore',homepage:'https://example.test/',shortcuts:{}}};
  assert.equal(parseSettingsSnapshot(JSON.stringify(settings)).preferences.notesProvider,undefined);
  for(const provider of ['googleDocs','word'])assert.equal(parseSettingsSnapshot(JSON.stringify({...settings,preferences:{...settings.preferences,notesProvider:provider}})).preferences.notesProvider,provider);
  for(const provider of ['https://evil.test/',null,['word'],5])assert.throws(()=>parseSettingsSnapshot(JSON.stringify({...settings,preferences:{...settings.preferences,notesProvider:provider}})));
});
test('Google hover cards require explicit account routes and safe identities', () => {
  assert.deepEqual(googleIntegration('https://mail.google.com/mail/u/1/#inbox'),{id:'gmail',base:'https://mail.google.com/mail/u/1/'});
  assert.equal(hoverIntegration('https://calendar.google.com/calendar/u/0/r'),'googleCalendar');
  for(const url of ['https://mail.google.com/mail/','https://mail.google.com.evil.test/mail/u/0/','https://user@mail.google.com/mail/u/0/','https://mail.google.com/mail/u/other/'])assert.equal(googleIntegration(url),undefined);
});
test('live cards cannot provide arbitrary navigation URLs or cross-service meeting links', () => {
  const card={node:'11111111-1111-4111-8111-111111111111',service:'gmail',name:'Gmail',kind:'mail',status:'ready',loading:false,revision:2,composeAvailable:true,items:[{title:'Owned mail',detail:'Sender',token:'1234567890abcdef'}]};
  assert.deepEqual(parseIntegrationCard(card),card);
  for (const mailView of ['unreadAll','recentAll']) {
    const inbox = {...card,mailView};
    assert.deepEqual(parseIntegrationCard(inbox),inbox);
    assert.throws(() => parseIntegrationCard({...inbox,service:'outlookMail'}));
  }
  for(const item of [{...card.items[0],url:'https://evil.test/'},{...card.items[0],token:'javascript:alert(1)'},{...card.items[0],join:'https://meet.google.com/abc-defg-hij'}])assert.throws(()=>parseIntegrationCard({...card,items:[item]}));
  assert.throws(()=>parseIntegrationCard({...card,revision:-1}));
  assert.throws(()=>parseIntegrationCard({...card,status:'connected'}));
  assert.ok(integrationJoinUrl('https://meet.google.com/abc-defg-hij'));
  assert.ok(!integrationJoinUrl('https://meet.google.com.evil.test/abc'));
  assert.ok(!integrationJoinUrl('https://user:pass@zoom.us/j/123'));
  const calendar={...card,service:'googleCalendar',name:'Google Calendar',kind:'calendar',composeAvailable:false,items:[{title:'Owned event',token:'event_1',join:'https://meet.google.com/abc-defg-hij'}]};
  assert.deepEqual(parseIntegrationCard(calendar),calendar);
  const timed={...calendar,items:[{...calendar.items[0],startMinute:600,endMinute:675}]};
  assert.deepEqual(parseIntegrationCard(timed),timed);
  for(const timing of [{startMinute:1440},{startMinute:7.5},{endMinute:675},{startMinute:600,endMinute:599},{displayTime:'10:00'}])
    assert.throws(()=>parseIntegrationCard({...calendar,items:[{...calendar.items[0],...timing}]}));
  assert.throws(()=>parseIntegrationCard({...card,items:[{...card.items[0],startMinute:600}]}));
});
test('known GitHub review statuses are translated; unknown ones stay as GitHub wrote them', () => {
  assert.equal(pullStatusKey('In review'), 'sidebar.live.statusInReview');
  assert.equal(pullStatusKey(' approved '), 'sidebar.live.statusApproved');
  assert.equal(pullStatusKey('Changes requested'), 'sidebar.live.statusChangesRequested');
  assert.equal(pullStatusKey('Review required'), 'sidebar.live.statusReviewRequired');
  assert.equal(pullStatusKey('Merge queued'), undefined);
  assert.equal(pullStatusKey('constructor'), undefined);
});
test('Outlook Mail is gone: no hover card, no card shape, no sign-in state', () => {
  for (const url of ['https://outlook.live.com/mail/0/inbox', 'https://outlook.live.com/mail/', 'https://outlook.office.com/mail/'])
    assert.equal(hoverIntegration(url), undefined);
  const card = {node:'11111111-1111-4111-8111-111111111111',service:'outlookMail',name:'Outlook Mail',
    kind:'mail',status:'ready',loading:false,revision:2,composeAvailable:true,items:[{title:'Owned unread',token:'AAMk/Owned+Row=='}]};
  assert.throws(() => parseIntegrationCard(card));
  const gmail = {...card, service:'gmail', name:'Gmail', status:'signInRequired', composeAvailable:false, items:[]};
  assert.throws(() => parseIntegrationCard(gmail));
});
test('mailbox preview uses the saved pin even if the active page is a different site or account', () => {
  assert.equal(pinnedIntegration('https://mail.google.com/','https://docs.google.com/document/d/owned'), 'gmail');
  assert.equal(pinnedIntegration('https://outlook.live.com/mail/1/inbox','https://mail.google.com/mail/u/0/#inbox'), undefined);
  assert.equal(pinnedIntegration('https://docs.google.com/document/d/owned','https://mail.google.com/mail/u/0/#inbox'), undefined);
  assert.equal(pinnedIntegration('https://mail.google.com.evil.test/mail/u/0/'), undefined);
  assert.equal(pinnedIntegration('https://calendar.google.com/calendar/u/0/r'), 'googleCalendar');
  assert.equal(pinnedIntegration('https://calendar.google.com/calendar/','https://docs.google.com/document/d/owned'), 'googleCalendar');
});

test('the X counter decides the dot on X home pins, loaded or not', () => {
  for (const url of ['https://x.com/', 'https://x.com/home', 'https://twitter.com/home/', 'https://www.x.com/'])
    assert.equal(xHomePin(url), true, url);
  for (const url of ['https://x.com/notifications', 'https://x.com/home?tab=following', 'https://x.com/#a', 'https://x.com.evil.test/', 'http://x.com/', 'https://x.com:444/'])
    assert.equal(xHomePin(url), false, url);
  assert.equal(xCountUnread('https://x.com/home', 3), 'x');
  assert.equal(xCountUnread('https://x.com/home', 0), undefined);
  assert.equal(xCountUnread('https://x.com/home', 3, true), null);  // the pin's dot is hidden
  assert.equal(xCountUnread('https://x.com/home', undefined), null);  // unknown: the title decides
  assert.equal(xCountUnread('https://x.com/notifications', 3), null);
});

test('an unloaded WhatsApp home pin shows the hidden check; a loaded one its title', () => {
  assert.equal(whatsAppHomePin('https://web.whatsapp.com/'), true);
  for (const url of ['https://web.whatsapp.com/send', 'https://web.whatsapp.com/?phone=1', 'https://web.whatsapp.com.evil.test/', 'http://web.whatsapp.com/'])
    assert.equal(whatsAppHomePin(url), false, url);
  assert.equal(whatsAppCountUnread('https://web.whatsapp.com/', 3, false), 'whatsapp');
  assert.equal(whatsAppCountUnread('https://web.whatsapp.com/', 0, false), undefined);
  assert.equal(whatsAppCountUnread('https://web.whatsapp.com/', 3, true), null);       // loaded: the title decides
  assert.equal(whatsAppCountUnread('https://web.whatsapp.com/', undefined, false), null);
  assert.equal(whatsAppCountUnread('https://web.whatsapp.com/send', 3, false), null);
});

test("Reddit's unread count decides the dot on Reddit front-page and inbox pins, loaded or not", () => {
  assert.equal(integrationCatalog.find(p => p.id === 'reddit')?.kind, 'badge');
  assert.equal(validIntegrationSettings({reddit:false}), true);
  assert.equal(integrationEnabled({reddit:false}, 'reddit'), false);
  assert.equal(integrationEnabled(undefined, 'reddit'), true);
  for (const url of ['https://www.reddit.com/', 'https://www.reddit.com', 'https://reddit.com/', 'https://old.reddit.com/', 'https://sh.reddit.com/',
      'https://www.reddit.com/notifications', 'https://www.reddit.com/notifications/', 'https://www.reddit.com/message/inbox/',
      'https://old.reddit.com/message/unread', 'https://www.reddit.com/message/messages', 'https://www.reddit.com/chat', 'https://chat.reddit.com/', 'https://chat.reddit.com/room/abc'])
    assert.equal(redditInboxPin(url), true, url);
  for (const url of ['https://www.reddit.com/r/rust/', 'https://www.reddit.com/r/movies/comments/abc123/x/', 'https://www.reddit.com/user/someone/',
      'https://www.reddit.com/?feed=home', 'https://www.reddit.com/#top', 'https://www.reddit.com.evil.test/', 'https://user@www.reddit.com/',
      'https://www.reddit.com:444/', 'http://www.reddit.com/', 'https://redd.it/abc', 'https://notreddit.com/'])
    assert.equal(redditInboxPin(url), false, url);
  assert.equal(redditCountUnread('https://www.reddit.com/', 2), 'reddit');
  assert.equal(redditCountUnread('https://www.reddit.com/', 0), undefined);
  assert.equal(redditCountUnread('https://www.reddit.com/', undefined), null);   // unknown (signed out, error): no dot
  assert.equal(redditCountUnread('https://www.reddit.com/r/rust/', 2), null);    // ordinary Reddit pin
  // Reddit's titles carry no count, so a title never sets a Reddit dot.
  assert.equal(integrationUnread('https://www.reddit.com/', '(3) Reddit', 'https://www.reddit.com/'), undefined);
  assert.equal(pinnedIntegration('https://www.reddit.com/'), undefined);  // a badge only: no hover card
});
