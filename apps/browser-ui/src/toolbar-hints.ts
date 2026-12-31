import type { ToolbarHintRequest } from '../../../packages/browser-contracts/src';

type Send = (message: ToolbarHintRequest, reply?: (token: number) => void) => void;
const send: Send = (message, reply) => {
  window.cefQuery?.({ request: JSON.stringify(message), persistent: false,
    onSuccess: raw => reply?.(Number(raw)), onFailure: () => {} });
};

// NavigationButtons is shared with the sidebar. Only the top hosts opt in.
export const toolbarHintTargets = [
  '.topbar button[aria-label]:not(.address-trigger)',
  '.topbar .private-badge',
  '.top-reveal .caption-button',
  '.developer-toolbar button[data-tool]',
].join(', ');
const target = (node: EventTarget | null) => node instanceof Element ? node.closest<HTMLElement>(toolbarHintTargets) : null;

// Each entry owns its own callback and timer, even when the same DOM node is
// entered twice. Waiting for the token and waiting for the dwell run in parallel.
export function toolbarHover(query: Send) {
  let active: { anchor: HTMLElement; token?: number; ready: boolean; timer: number; shown?: boolean } | undefined;
  const hide = () => {
    const old = active;
    if (!old) return;
    active = undefined;
    window.clearTimeout(old.timer);
    if (old.token) query({ method: 'toolbar.hint', action: 'hide', token: old.token });
  };
  const enter = (anchor: HTMLElement | null) => {
    if (anchor === active?.anchor) return;
    hide();
    if (!anchor) return;
    const hover: NonNullable<typeof active> = { anchor, timer: 0, ready: false };
    active = hover;
    const show = () => {
      if (active !== hover || !hover.ready || !hover.token) return;
      const info = anchor.classList.contains('private-badge');
      const text = anchor.getAttribute(info ? 'aria-description' : 'aria-label')?.trim();
      const r = anchor.getBoundingClientRect();
      if (!text || !anchor.isConnected || !anchor.matches(':hover') || !r.width || !r.height) { hide(); return; }
      const x = Math.round(r.left), y = Math.round(r.top);
      hover.shown = true;
      query({ method: 'toolbar.hint', action: 'show', token: hover.token,
        kind: info ? 'information' : 'button', text, x, y, width: Math.round(r.right) - x, height: Math.round(r.bottom) - y });
    };
    hover.timer = window.setTimeout(() => { hover.ready = true; show(); }, 550);
    query({ method: 'toolbar.hint', action: 'arm' }, token => {
      if (active !== hover || !Number.isSafeInteger(token) || token <= 0) return;
      hover.token = token;
      show();
    });
  };
  return { hide, enter, current: () => active?.anchor, shown: () => active?.shown };
}

// The shell hover guard also supplies pointerout when the mouse crosses into a page HWND.
export function installToolbarHints() {
  const hover = toolbarHover(send);
  const observer = new MutationObserver(records => {
    const anchor = hover.current();
    if (!anchor?.isConnected || !anchor.matches(':hover') || !anchor.getClientRects().length ||
        (hover.shown() && records.some(record => record.type === 'attributes'))) cancel();
  });
  const cancel = () => { observer.disconnect(); hover.hide(); };
  const over = (event: PointerEvent) => {
    if (event.buttons || event.pointerType === 'touch') return;
    const next = target(event.target);
    if (next === hover.current()) return;
    cancel();
    if (!next) return;
    hover.enter(next);
    observer.observe(next, { attributes: true, attributeFilter: ['aria-label', 'aria-description'] });
    // Watch for removal without observing every update in the workspace tree.
    for (let parent = next.parentElement; parent; parent = parent.parentElement)
      observer.observe(parent, { childList: true });
  };
  const out = (event: PointerEvent) => {
    if (hover.current() && target(event.relatedTarget) !== hover.current()) cancel();
  };
  const events = ['pointerdown', 'pointercancel', 'scroll', 'wheel', 'keydown', 'dragstart', 'visibilitychange'] as const;
  const capture = { capture: true };
  document.addEventListener('pointerover', over, capture);
  document.addEventListener('pointerout', out, capture);
  for (const name of events) document.addEventListener(name, cancel, capture);
  window.addEventListener('blur', cancel);
  window.addEventListener('resize', cancel);
  return () => {
    cancel();
    document.removeEventListener('pointerover', over, capture);
    document.removeEventListener('pointerout', out, capture);
    for (const name of events) document.removeEventListener(name, cancel, capture);
    window.removeEventListener('blur', cancel);
    window.removeEventListener('resize', cancel);
  };
}
