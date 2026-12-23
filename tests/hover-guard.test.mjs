import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

// The fake native bridge: answers workspace.pointerGuard with what |answers| says next.
function bridge(answers) {
  const asked = [];
  globalThis.window = {
    cefQuery({ request, onSuccess }) { asked.push(JSON.parse(request)); const answer = answers.shift() ?? 'true'; setTimeout(() => onSuccess(answer)); return asked.length; },
    cefQueryCancel() {},
  };
  return asked;
}
const pointer = (type, init = {}) => Object.assign(new Event(type), { pointerType: 'mouse', relatedTarget: null, ...init });
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));

test('the hover guard asks native while the pointer is in the chrome and stops once it is away', async t => {
  const asked = bridge(['true', 'false']);
  t.after(() => { delete globalThis.window; });
  const { installHoverGuard, HOVER_GUARD_INTERVAL } = await import('../apps/browser-ui/src/hover-guard.ts');
  const target = new EventTarget();
  const remove = installHoverGuard(target);
  // Touch never starts it (no hover to get stuck).
  target.dispatchEvent(pointer('pointerover', { pointerType: 'touch' }));
  await wait(HOVER_GUARD_INTERVAL + 60);
  assert.equal(asked.length, 0);
  // A mouse over the chrome: one watch, however many elements it crosses.
  target.dispatchEvent(pointer('pointerover'));
  target.dispatchEvent(pointer('pointerover'));
  await wait(2 * HOVER_GUARD_INTERVAL + 120);
  assert.equal(asked.length, 2, 'asked until native said the pointer is away');
  assert.deepEqual(asked[0], { method: 'workspace.pointerGuard' }, 'no coordinates are sent');
  await wait(HOVER_GUARD_INTERVAL + 60);
  assert.equal(asked.length, 2, 'stopped after "false" (native sent the missed leave)');
  // The pointer comes back: a new watch.
  target.dispatchEvent(pointer('pointerover'));
  await wait(HOVER_GUARD_INTERVAL + 60);
  assert.equal(asked.length, 3);
  // A DOM leave that does arrive ends the watch at once.
  target.dispatchEvent(pointer('pointerout'));
  await wait(2 * HOVER_GUARD_INTERVAL + 60);
  assert.equal(asked.length, 3);
  // Moving between elements (a related target) does not end it.
  target.dispatchEvent(pointer('pointerover'));
  target.dispatchEvent(pointer('pointerout', { relatedTarget: {} }));
  await wait(HOVER_GUARD_INTERVAL + 60);
  assert.equal(asked.length, 4);
  remove();
  await wait(2 * HOVER_GUARD_INTERVAL + 60);
  assert.equal(asked.length, 4, 'removed: nothing more is asked');
});

test('a mouse press does not leave a row\'s buttons shown; keyboard focus still does', () => {
  const css = readFileSync(new URL('../apps/browser-ui/src/style.css', import.meta.url), 'utf8');
  for (const [row, part] of [['tree-row', 'row-action'], ['sidebar-heading', 'space-edit'], ['today-divider', 'today-clear']]) {
    assert.doesNotMatch(css, new RegExp(`\\.${row}:focus-within \\.${part}`), `${row}: focus-within shows ${part} after a right-click`);
    assert.match(css, new RegExp(`\\.${row}:has\\(:focus-visible\\) \\.${part}`), `${row}: keyboard focus shows ${part}`);
  }
});

test('both chrome documents install the hover guard; native answers it in the shared sidebar actions', () => {
  const source = path => readFileSync(new URL(path, import.meta.url), 'utf8');
  assert.match(source('../apps/browser-ui/src/main.tsx'), /useHoverGuard\(snapshot\?\.workspaceEnabled === true\)/);
  assert.match(source('../apps/browser-ui/src/Peek.tsx'), /useHoverGuard\(true\)/);
  const actions = source('../apps/desktop/src/windows/sidebar_actions.cpp');
  assert.match(actions, /method == "workspace\.pointerGuard"/);
  assert.match(actions, /SendMouseMoveEvent\(away, true\)/);
  // Passive in the shell: routed before anything that raises the page stack.
  const shell = source('../apps/desktop/src/app/shell_queries.cpp');
  assert.ok(shell.indexOf('"workspace.pointerGuard"') < shell.indexOf('RestoreContentStack(state_)'));
});
