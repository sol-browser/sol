import { useCallback, useEffect, useRef, type KeyboardEvent, type PointerEvent, type WheelEvent } from 'react';
import type { PageCard } from './easel-model';
import { nextPress, queued, readLiveFrame, type LiveEvent, type LiveState, type Press } from './easel-live';
import { nativeQuery } from './native-query';

const QUIET_AFTER = 1000, QUIET_STEP = 100;  // A still page is asked less often, until it or the person moves.
const held = (event: { shiftKey: boolean; ctrlKey: boolean; altKey: boolean }) => (event.shiftKey ? 1 : 0) | (event.ctrlKey ? 2 : 0) | (event.altKey ? 4 : 0);

/** The picture of a live page card: draws its frames and sends the pointer and keys to the page (docs/easels.md). */
export function LiveView({ live, card, height, interactive, onState }: {
  live: number; card: PageCard; height: number; interactive: boolean; onState: (state?: LiveState) => void }) {
  const canvas = useRef<HTMLCanvasElement>(null), keys = useRef<HTMLTextAreaElement>(null);
  const waiting = useRef<LiveEvent[]>([]), sending = useRef(0), stirred = useRef(performance.now()), press = useRef<Press>(undefined);
  const report = useRef(onState); report.current = onState;

  const send = useCallback((event: LiveEvent) => {
    waiting.current = queued(waiting.current, event); stirred.current = performance.now();
    sending.current ||= requestAnimationFrame(() => {
      sending.current = 0;
      const events = waiting.current; waiting.current = [];
      void nativeQuery({ method: 'easel.liveInput', live, events }).catch(() => {});
    });
  }, [live]);

  useEffect(() => {
    let open = true, timer = 0, frame = 0, seen = 0, said = '';
    const next = () => {
      if (!open) return;
      const quiet = performance.now() - stirred.current > QUIET_AFTER || document.visibilityState !== 'visible';
      if (quiet) timer = window.setTimeout(() => void ask(), QUIET_STEP); else frame = requestAnimationFrame(() => void ask());
    };
    const ask = async () => {
      if (document.visibilityState !== 'visible') { next(); return; }  // Native code sees that nobody asks, and pauses the page.
      try {
        const response = await fetch(`sol://ui/easel-frame/${live}/${seen}`);
        if (!open) return;
        if (!response.ok) { report.current(undefined); return; }
        const { state, pixels } = readLiveFrame(await response.arrayBuffer());
        if (!open) return;
        if (state.ended) { report.current(undefined); return; }
        if (pixels && canvas.current) {
          if (canvas.current.width !== state.width || canvas.current.height !== state.height) { canvas.current.width = state.width; canvas.current.height = state.height; }
          canvas.current.getContext('2d')?.putImageData(new ImageData(pixels, state.width, state.height), 0, 0);
          canvas.current.dataset.painted = ''; canvas.current.dataset.frames = String(state.seq);
          seen = state.seq; stirred.current = performance.now();
        }
        const { seq: _seq, ...rest } = state, text = JSON.stringify(rest);
        if (text !== said) { said = text; report.current(state); }
        next();
      } catch { if (open) report.current(undefined); }
    };
    void ask();
    return () => { open = false; clearTimeout(timer); cancelAnimationFrame(frame); cancelAnimationFrame(sending.current); sending.current = 0; };
  }, [live]);

  const at = (event: { clientX: number; clientY: number }) => {
    const box = canvas.current!.getBoundingClientRect();
    return { x: (event.clientX - box.left) / box.width * card.region.w, y: (event.clientY - box.top) / box.height * card.region.h };
  };
  const point = (k: 'move' | 'leave' | 'down' | 'up') => (event: PointerEvent) => {
    if (!interactive || event.button > 1) return;
    event.stopPropagation();
    if (k === 'down') { event.preventDefault(); press.current = nextPress(press.current, event.clientX, event.clientY, event.timeStamp); canvas.current?.setPointerCapture(event.pointerId); keys.current?.focus({ preventScroll: true }); }
    send({ k, ...at(event), m: held(event), h: event.buttons, ...(k === 'down' || k === 'up' ? { b: event.button, c: press.current?.count ?? 1 } : {}) });
  };
  const key = (down: boolean) => (event: KeyboardEvent) => {
    event.stopPropagation();
    if (event.nativeEvent.isComposing || event.keyCode === 229) return;
    event.preventDefault();
    if (down && event.key === 'Escape' && event.shiftKey) { keys.current?.blur(); return; }  // The way out by keyboard.
    send({ k: 'key', down, code: event.keyCode, key: event.key, m: held(event) });
  };
  return <div className="easel-live" style={{ height }} data-interactive={interactive || undefined}>
    <canvas ref={canvas} onPointerDown={point('down')} onPointerMove={point('move')} onPointerUp={point('up')} onPointerLeave={point('leave')}
      onDoubleClick={event => { if (interactive) event.stopPropagation(); }}
      onWheel={(event: WheelEvent) => { if (!interactive || event.ctrlKey) return; event.stopPropagation();
        send({ k: 'wheel', ...at(event), dx: event.deltaX, dy: event.deltaY, m: held(event), h: event.buttons }); }} />
    <textarea ref={keys} aria-label={card.title} spellCheck={false} onKeyDown={key(true)} onKeyUp={key(false)} onPointerDown={event => event.stopPropagation()}
      onFocus={() => send({ k: 'focus', on: true })} onBlur={() => send({ k: 'focus', on: false })}
      onInput={event => {  // Text that no key wrote: the emoji panel, dictation. Keys are sent as they are, above.
        const text = event.currentTarget.value;
        if ((event.nativeEvent as InputEvent).isComposing || !text) return;
        send({ k: 'text', s: text }); event.currentTarget.value = ''; }}
      onCompositionEnd={event => { send({ k: 'text', s: event.data }); event.currentTarget.value = ''; }} />
  </div>;
}
