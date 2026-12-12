// One signed-out test profile per click. Stop at the provider origin:
// no provider DOM access, account data, consent or OAuth query logging.
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { setTimeout as sleep } from 'node:timers/promises';

const [, , port, name] = process.argv;
const expected = { google: 'https://accounts.google.com', facebook: 'https://www.facebook.com', apple: 'https://appleid.apple.com' };
assert.match(port, /^\d{1,5}$/);
assert.ok(Object.hasOwn(expected, name));
async function page() {
  const response = await fetch(`http://127.0.0.1:${port}/json/list`, { redirect: 'error' });
  const pages = (await response.json()).filter(t => t.type === 'page');
  assert.equal(pages.length, 1, 'Expected one isolated WebView2 tab');
  return pages[0];
}
async function origin() {
  // WebView2 briefly reports an empty URL while swapping renderer processes.
  return URL.parse((await page()).url)?.origin;
}
const player = await page();
assert.equal(new URL(player.url).origin, 'https://open.spotify.com');
const { pathname } = new URL(player.webSocketDebuggerUrl);
assert.match(pathname, /^\/devtools\/page\/[a-z0-9-]+$/i);
const socket = new WebSocket(`ws://127.0.0.1:${port}${pathname}`);
await once(socket, 'open');
let id = 0;
async function call(method, params) {
  const reply = once(socket, 'message');
  socket.send(JSON.stringify({ id: ++id, method, params }));
  const output = JSON.parse((await reply)[0].data);
  assert.equal(output.id, id);
  assert.ok(!output.error, method);
  return output.result;
}
try {
  await call('Page.bringToFront');
  await call('Page.navigate', { url: 'https://accounts.spotify.com/uk/login' });
  let point;
  for (let i = 0; !point && i < 70; ++i) {
    await sleep(300);
    if (await origin() !== 'https://accounts.spotify.com') continue;
    const result = await call('Runtime.evaluate', { returnByValue: true, expression: `(() => {
      if (location.origin !== 'https://accounts.spotify.com') return;
      const button = Array.from(document.links).find(a => a.origin === location.origin && a.pathname.endsWith('/login/${name}'));
      if (!button) return;
      button.scrollIntoView({block:'center', behavior:'instant'});
      const box = button.getBoundingClientRect();
      const x = box.x + box.width / 2, y = box.y + box.height / 2;
      if (button.contains(document.elementFromPoint(x,y))) return { x, y };
    })()` });
    point = result.result?.value;
  }
  assert.ok(point, `No visible Spotify ${name} login button`);
  for (const type of ['mousePressed', 'mouseReleased'])
    await call('Input.dispatchMouseEvent', { type, ...point, button: 'left', clickCount: 1 });
} finally {
  socket.close();
}
for (let i = 0; i < 40; ++i) {
  await sleep(300);
  if (await origin() === expected[name]) break;
}
await sleep(1200);
assert.equal(await origin(), expected[name]);
console.log(`Spotify opened ${expected[name]} in WebView2. No sign-in attempted.`);
