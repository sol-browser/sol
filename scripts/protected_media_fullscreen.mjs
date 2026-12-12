// Only for protected_media_smoke.py's signed-out disposable WebView2 profile.
import assert from 'node:assert/strict';
import { once } from 'node:events';

const [, , port, mode, localPort] = process.argv;
assert.match(port, /^\d{1,5}$/);
assert.ok(['enter', 'exit', 'link', 'form', 'form-result'].includes(mode));
const response = await fetch(`http://127.0.0.1:${port}/json/list`, { redirect: 'error' });
const isTestForm = mode === 'form' || mode === 'form-result';
const pages = (await response.json()).filter(t => t.type === 'page' && (isTestForm ?
  t.url === 'https://accounts.google.com/sol-test-start' : t.url.startsWith('https://open.spotify.com/')));
assert.equal(pages.length, 1);
const { pathname } = new URL(pages[0].webSocketDebuggerUrl);
assert.match(pathname, /^\/devtools\/page\/[a-z0-9-]+$/i);
const socket = new WebSocket(`ws://127.0.0.1:${port}${pathname}`);
await once(socket, 'open');
async function call(id, method, params = {}) {
  const reply = once(socket, 'message');
  socket.send(JSON.stringify({ id, method, params }));
  const output = JSON.parse((await reply)[0].data);
  assert.equal(output.id, id);
  return output;
}
try {
  await call(1, 'Page.bringToFront');
  const state = await call(2, 'Runtime.evaluate', {
    expression: '({enabled:document.fullscreenEnabled,focused:document.hasFocus(),visible:document.visibilityState})',
    returnByValue: true,
  });
  if (mode !== 'form' && mode !== 'form-result') console.log(mode, state.result.result.value);
  if (mode === 'link') assert.match(localPort, /^\d{1,5}$/);
  const expression = mode === 'form' ? `(() => {
    document.querySelector('#sol-pointer-fixture')?.remove();
    const form = document.createElement('form');
    form.id = 'sol-pointer-fixture';
    form.style.cssText = 'position:fixed;inset:0;z-index:2147483647;background:white;color:black;display:grid;place-content:center';
    form.innerHTML = '<label>Test value <input type="password" value="sample-test-only"></label><button type="submit">Next</button>';
    document.documentElement.append(form);
    form.dataset.clicks = form.dataset.submits = '0';
    const button = form.querySelector('button');
    button.addEventListener('click', e => { if (e.isTrusted) form.dataset.clicks++; });
    form.addEventListener('submit', e => { e.preventDefault(); form.dataset.submits++; });
    form.querySelector('input').focus();
    const box = button.getBoundingClientRect();
    return { x: box.x + box.width / 2, y: box.y + box.height / 2, scale: devicePixelRatio };
  })()` : mode === 'form-result' ? `(() => {
    const {clicks, submits} = document.querySelector('#sol-pointer-fixture').dataset;
    return { clicks: Number(clicks), submits: Number(submits) };
  })()` : mode === 'link' ? `void window.open('http://127.0.0.1:${localPort}/', '_blank')` :
    mode === 'enter' ? 'document.documentElement.requestFullscreen()' : 'document.exitFullscreen()';
  const output = await call(3, 'Runtime.evaluate', { expression, userGesture: true, awaitPromise: true, returnByValue: true });
  const failure = output.error?.message ?? output.result?.exceptionDetails?.exception?.description;
  assert.ok(output.result && !output.result.exceptionDetails, `WebView2 ${mode} failed: ${failure?.split('\n')[0]}`);
  if (mode === 'form' || mode === 'form-result') console.log(JSON.stringify(output.result.result.value));
} finally {
  socket.close();
}
