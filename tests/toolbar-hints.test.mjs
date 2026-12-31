import test from 'node:test';
import assert from 'node:assert/strict';
import { installToolbarHints, toolbarHover } from '../apps/browser-ui/src/toolbar-hints.ts';

function fixture(t) {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  globalThis.window = globalThis;
  t.after(() => { delete globalThis.window; });
  const messages = [], replies = [];
  const hover = toolbarHover((message, reply) => {
    messages.push(message);
    if (reply) replies.push(reply);
  });
  const button = label => ({
    label, isConnected: true, classList: { contains: () => false },
    matches: selector => selector === ':hover',
    getAttribute(name) { return name === 'aria-label' ? this.label : null; },
    getBoundingClientRect: () => ({ left: 2.5, top: 1, right: 24.5, bottom: 23, width: 22, height: 22 }),
  });
  return { hover, button, messages, replies, tick: ms => t.mock.timers.tick(ms) };
}

test('A → B → A ignores the first A reply even after the second A is visible', t => {
  const { hover, button, messages, replies, tick } = fixture(t);
  const a = button('Copy'), b = button('Close');
  hover.enter(a);
  tick(200);
  hover.enter(b);
  tick(200);
  hover.enter(a);
  hover.enter(a);
  replies[2](3);
  tick(549);
  assert.deepEqual(messages.map(m => m.action), ['arm', 'arm', 'arm']);
  tick(1);
  replies[1](2);
  replies[0](1);
  tick(550);
  assert.deepEqual(messages.slice(3), [{ method: 'toolbar.hint', action: 'show', token: 3,
    kind: 'button', text: 'Copy', x: 3, y: 1, width: 22, height: 22 }]);
  hover.hide();
  assert.deepEqual(messages[4], { method: 'toolbar.hint', action: 'hide', token: 3 });
});

test('short hovers, detached targets and replies after leave never show', t => {
  const { hover, button, messages, replies, tick } = fixture(t);
  const a = button('Copy');
  hover.enter(a);
  replies[0](1);
  tick(549);
  hover.enter(null);
  hover.enter(a);
  tick(551);
  hover.hide();
  replies[1](2);
  hover.enter(a);
  replies[2](3);
  a.isConnected = false;
  tick(550);
  assert.deepEqual(messages.map(m => m.action), ['arm', 'hide', 'arm', 'arm', 'hide']);
});

test('a slow reply reads the latest action and preserves the full private description', t => {
  const { hover, button, messages, replies, tick } = fixture(t);
  const a = button('Stop');
  hover.enter(a);
  tick(550);
  a.label = 'Reload';
  replies[0](1);
  assert.equal(messages.at(-1).text, 'Reload');
  const description = 'Private browsing '.repeat(12).trim();
  hover.enter({ ...button('Private'), classList: { contains: name => name === 'private-badge' },
    getAttribute: name => name === 'aria-description' ? description : null });
  replies[1](2);
  tick(550);
  assert.equal(messages.at(-1).kind, 'information');
  assert.equal(messages.at(-1).text, description);
});

test('delegation skips touch and drags and cancels timers on shell events and teardown', t => {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const messages = [];
  globalThis.document = new EventTarget();
  globalThis.window = Object.assign(new EventTarget(), {
    setTimeout, clearTimeout,
    cefQuery({ request, onSuccess }) {
      messages.push(JSON.parse(request).action);
      onSuccess(String(messages.length));
    },
  });
  globalThis.Element = class extends EventTarget {
    closest() { return this; }
  };
  globalThis.MutationObserver = class { observe() {} disconnect() {} };
  t.after(() => {
    for (const name of ['document', 'window', 'Element', 'MutationObserver']) delete globalThis[name];
  });
  const remove = installToolbarHints();
  const button = new Element();
  const over = (pointerType = 'mouse', buttons = 0) => {
    const event = Object.assign(new Event('pointerover'), { pointerType, buttons });
    Object.defineProperty(event, 'target', { value: button });
    document.dispatchEvent(event);
  };
  over('touch');
  over('mouse', 1);
  assert.deepEqual(messages, []);
  for (const type of ['pointerout', 'pointerdown', 'pointercancel', 'keydown', 'wheel', 'scroll',
    'dragstart', 'visibilitychange', 'blur', 'resize']) {
    over();
    (['blur', 'resize'].includes(type) ? window : document).dispatchEvent(new Event(type));
    t.mock.timers.tick(550);
    assert.deepEqual(messages.splice(0), ['arm', 'hide'], type);
  }
  over();
  remove();
  over();
  t.mock.timers.tick(550);
  assert.deepEqual(messages, ['arm', 'hide']);
});
