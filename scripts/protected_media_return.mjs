// Use synthetic HTTP responses in a disposable, signed-out WebView2 profile.
// The production navigation policy runs on each top-level navigation.
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { setTimeout as sleep } from 'node:timers/promises';

const [, , port, mode] = process.argv;
assert.match(port, /^\d{1,5}$/);
const response = await fetch(`http://127.0.0.1:${port}/json/list`, { redirect: 'error' });
const pages = (await response.json()).filter(tab => tab.type === 'page');
assert.equal(pages.length, 1);
assert.equal(new URL(pages[0].url).origin, 'https://open.spotify.com');
const { pathname } = new URL(pages[0].webSocketDebuggerUrl);
assert.match(pathname, /^\/devtools\/page\/[a-z0-9-]+$/i);
const socket = new WebSocket(`ws://127.0.0.1:${port}${pathname}`);
await once(socket, 'open');

const accounts = 'https://accounts.spotify.com';
const entry = accounts + '/uk/login';
const select = accounts + '/uk/login/google';
const google = 'https://accounts.google.com/sol-test-start';
const challenge = 'https://example.test/sol-test-challenge';
const callback = accounts + '/sol-test-callback';
const end = 'https://open.spotify.com/sol-test-return';
const responseBodies = new Map([
  [entry, `<a href="${select}">Select Google</a>`],
  [google, `<a href="${challenge}">Complete simulated challenge</a>`],
  [end, '<p>Returned to Spotify fixture</p>'],
]);
const redirects = new Map([[select, google], [challenge, callback], [callback, end]]);
const seen = [];
const pending = new Map();
let nextId = 0;
let failure;

function call(method, params = {}) {
  const id = ++nextId;
  return new Promise((resolve, reject) => {
    pending.set(id, { resolve, reject });
    socket.send(JSON.stringify({ id, method, params }));
  });
}
socket.addEventListener('message', event => {
  const message = JSON.parse(event.data);
  if (message.id) {
    const reply = pending.get(message.id);
    pending.delete(message.id);
    if (message.error) reply?.reject(new Error(message.error.message));
    else reply?.resolve(message.result);
  } else if (message.method === 'Fetch.requestPaused') {
    const { requestId, request: { url } } = message.params;
    const location = redirects.get(url);
    const body = responseBodies.get(url);
    seen.push(url);
    call('Fetch.fulfillRequest', {
      requestId, responseCode: location ? 303 : 200,
      responseHeaders: location ? [{ name: 'Location', value: location }] :
        [{ name: 'Content-Type', value: 'text/html; charset=utf-8' }],
      body: Buffer.from(body ?? '').toString('base64'),
    }).catch(error => { failure = error; });
  }
});

async function evaluate(expression) {
  const result = await call('Runtime.evaluate', { expression, returnByValue: true });
  return result.result?.value;
}
async function waitFor(check, description) {
  for (let i = 0; i < 50; ++i) {
    if (failure) throw failure;
    const value = await check();
    if (value) return value;
    await sleep(150);
  }
  throw new Error(`Timeout waiting for ${description}`);
}
try {
  await call('Fetch.enable', {
    patterns: [...responseBodies.keys(), ...redirects.keys()].map(urlPattern => ({ urlPattern, resourceType: 'Document' })),
  });
  await call('Page.navigate', { url: entry });
  await waitFor(() => evaluate(`location.href === ${JSON.stringify(entry)} && document.links[0]?.href === ${JSON.stringify(select)}`),
    'Spotify selection link');
  await call('Runtime.evaluate', { expression: 'document.links[0].click()', userGesture: true });
  await waitFor(() => evaluate(`location.href === ${JSON.stringify(google)} && !!document.links[0]`),
    'provider document');
  if (mode === 'pointer') {
    await call('Fetch.disable');
    console.log('Opened the synthetic sign-in page in the original WebView2 tab.');
  } else {
    const continuation = await call('Page.navigate', { url: challenge });
    assert.equal(continuation.errorText, undefined, 'The challenge navigation was blocked');
    await waitFor(() => evaluate(`location.href === ${JSON.stringify(end)} && document.body?.textContent.includes('Returned to Spotify')`),
      'Spotify callback completion');
    assert.deepEqual(seen, [entry, select, google, challenge, callback, end]);
    // A new unrelated navigation cannot reuse the sign-in exception.
    const denied = await call('Page.navigate', { url: challenge });
    assert.ok(denied.errorText, 'The sign-in exception stayed active after the Spotify return');
    // Fetch can see the tentative request even when the host cancels it.
    await waitFor(() => evaluate(`location.href === ${JSON.stringify(end)}`), 'Spotify after the canceled navigation');
    assert.equal(seen.filter(url => url === callback).length, 1);
    console.log('A single WebView2 tab followed the selected provider, an HTTPS challenge and the Spotify callback.');
  }
} catch (error) {
  const titles = new Map([[entry, 'entry'], [select, 'choice'], [google, 'provider'], [challenge, 'challenge'],
    [callback, 'callback'], [end, 'return']]);
  console.error('Fixture requests:', seen.map(url => titles.get(url) ?? 'unknown').join(', '));
  throw error;
} finally {
  socket.close();
}
