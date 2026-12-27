import { useCallback, useEffect, useRef, useState } from 'react';
import { useMessages, type MessageId } from './i18n';
import { ArrowLeft, Ban, Braces, ChevronDown, Crosshair, Lightbulb, Scan, ScanSearch, Share2, Shuffle, SlidersHorizontal, Sparkles, X, Zap } from 'lucide-react';
import { focusOnMount } from './focus-on-mount';
import { CASES, EMPTY_BOOST, FONTS, MAX_BOOST_CSS, accentDot, dotPosition, fromPadPoint, hasColor, isEmpty, moveDot, nextSize, parseBoostState, shuffled,
  tintColor, withRule, type Boost, type BoostLook, type BoostState, type PickMode } from './boost-look.ts';
import './boost.css';

// Picks wait for the person, so they have no timeout; everything else is a quick RPC (file dialogs too wait).
function query(command: object, wait = false): Promise<BoostState> {
  return new Promise((resolve, reject) => {
    if (!window.cefQuery) { reject(new Error('Native bridge unavailable')); return; }
    let id = -1;
    const timeout = wait ? undefined : setTimeout(() => { if (id >= 0) window.cefQueryCancel?.(id); reject(new Error('Boost request timed out')); }, 5000);
    try {
      id = window.cefQuery({ request: JSON.stringify(command), persistent: false,
        onSuccess: raw => { clearTimeout(timeout); try { resolve(parseBoostState(raw)); } catch (error) { reject(error); } },
        onFailure: (code, message) => { clearTimeout(timeout); reject(new Error(`${code}: ${message}`)); } });
    } catch (error) { clearTimeout(timeout); reject(error); }
  });
}

/** The page bar's texts for each picker (Zen's zap bar): no picks yet, with picks, Done, a number's tooltip. */
const BAR: Record<PickMode, [MessageId, MessageId, MessageId, MessageId]> = {
  zap: ['boost.barZap', 'boost.barUnzap', 'boost.barDone', 'boost.unhide'],
  focus: ['boost.barFocus', 'boost.barUnfocus', 'boost.barDone', 'boost.unfocusPart'],
  css: ['boost.barCss', 'boost.barCss', 'boost.barCancel', 'boost.unhide'],
};

/** The Boost editor window (sol://ui/boost.html), laid out after Zen's: one named Boost of one site. */
export function BoostEditor() {
  const t = useMessages();
  const [state, setState] = useState<BoostState>();
  const [boost, setBoost] = useState<Boost>();
  const [name, setName] = useState('');
  const [menu, setMenu] = useState<'' | 'name' | 'controls'>('');
  const [renaming, setRenaming] = useState(false);
  const [error, setError] = useState('');
  const pad = useRef<HTMLDivElement>(null);
  // Which dot the pointer holds.
  const drag = useRef<'tint' | 'accent'>('tint');
  const [dragging, setDragging] = useState(false);
  const pending = useRef<Boost | null>(null), timer = useRef(0), target = useRef({ host: '', id: '' }), nameRef = useRef('');
  // Each pick session has a number; an answer for an older one (Zap replaced by Focus, a stop) is dropped.
  const run = useRef(0);

  const apply = useCallback((next: BoostState) => {
    target.current = { host: next.host, id: next.id }; setState(next);
    if (!pending.current) { setBoost(next.boost); nameRef.current = next.name; setName(next.name); }
  }, []);
  const fail = useCallback((e: unknown) => setError(e instanceof Error ? e.message : String(e)), []);
  const flush = useCallback(() => {
    window.clearTimeout(timer.current);
    const next = pending.current; pending.current = null;
    if (next) query({ method: 'boost.set', ...target.current, name: nameRef.current, boost: next }).then(apply, fail);
  }, [apply, fail]);
  const change = (next: Boost, now = true) => {
    setBoost(next); setError(''); pending.current = next;
    window.clearTimeout(timer.current);
    if (now) flush(); else timer.current = window.setTimeout(flush, 250);
  };
  const look = (patch: Partial<BoostLook>, now = true) => boost && change({ ...boost, look: { ...boost.look, ...patch } }, now);

  useEffect(() => {
    const load = () => { pending.current = null; run.current++; setMenu(''); setRenaming(false); query({ method: 'boost.get' }).then(apply, fail); };
    query({ method: 'boost.ready' }).then(apply, fail);
    addEventListener('red-boost-target', load);
    addEventListener('beforeunload', flush);
    return () => { removeEventListener('red-boost-target', load); removeEventListener('beforeunload', flush); };
  }, [apply, flush, fail]);

  // Zap and Focus keep asking for the next pick until stopped (the page bar lists the picks); the code
  // picker ends after one. Only one picker runs: starting another replaces it here and on the page.
  const pick = async (mode: PickMode) => {
    flush(); setError('');
    const id = ++run.current, text = BAR[mode].map(key => t(key));
    // Native answers only with the first pick, so the button shows the running mode at once.
    setState(current => current && { ...current, picking: mode });
    try {
      for (;;) {
        const next = await query({ method: 'boost.pick', mode, text }, true);
        if (id !== run.current) return;
        pending.current = null; apply(next);
        if (mode === 'css' && next.picked) change({ ...next.boost, css: withRule(next.boost.css, next.picked) });
        if (next.picking !== mode) return;
      }
    } catch (e) {
      if (id !== run.current) return;
      fail(e); query({ method: 'boost.get' }).then(apply, () => setState(current => current && { ...current, picking: '' }));
    }
  };
  const stopPick = () => { run.current++; setState(current => current && { ...current, picking: '' }); return query({ method: 'boost.stopPick' }).then(apply, fail); };
  const close = () => { flush(); void query({ method: 'boost.close' }).catch(() => window.close()); };
  const file = (method: 'boost.export' | 'boost.import') => { flush(); setMenu(''); query({ method, ...target.current }, true).then(apply, fail); };
  const code = (open: boolean) => { flush(); if (!open && state?.picking === 'css') void stopPick(); query({ method: 'boost.code', open }).then(apply, fail); };

  // Esc ends picking, else closes the editor (Zen); Ctrl+W closes it too.
  const keys = useRef<(event: KeyboardEvent) => void>(() => {});
  keys.current = event => {
    if (!state || renaming) return;
    if (event.key === 'Escape') { event.preventDefault(); if (menu) setMenu(''); else if (state.picking) void stopPick(); else close(); }
    else if (event.key.toLowerCase() === 'w' && event.ctrlKey) { event.preventDefault(); close(); }
  };
  useEffect(() => {
    const listener = (event: KeyboardEvent) => keys.current(event);
    addEventListener('keydown', listener);
    return () => removeEventListener('keydown', listener);
  }, []);

  if (!state || !boost) return <main className="boost-app" aria-busy="true">{error && <p className="boost-error" role="alert">{error}</p>}</main>;
  const l = boost.look, dot = dotPosition(l), accent = dotPosition(accentDot(l));
  const zapping = state.picking === 'zap', focusing = state.picking === 'focus';
  const errorLine = error && <p className="boost-error" role="alert">{error}</p>;

  if (state.code) return <main className="boost-app boost-code-view">
    <header className="boost-code-top">
      <button type="button" className="boost-chip" onClick={() => code(false)}><ArrowLeft size={15} aria-hidden="true" />{t('boost.back')}</button>
      <span className="boost-host" title={state.host}>{state.host}</span>
    </header>
    <textarea className="boost-css" spellCheck={false} aria-label={t('boost.css', { host: state.host })} value={boost.css} ref={focusOnMount}
      placeholder={`/* ${t('boost.cssPlaceholder', { host: state.host })} */\nbody {\n  font-size: 110%;\n}`} maxLength={MAX_BOOST_CSS}
      onChange={event => change({ ...boost, css: event.target.value }, false)} onBlur={flush}
      onKeyDown={event => {
        // Tab indents instead of leaving the editor.
        if (event.key !== 'Tab' || event.shiftKey) return;
        event.preventDefault();
        const area = event.currentTarget, at = area.selectionStart;
        change({ ...boost, css: area.value.slice(0, at) + '  ' + area.value.slice(area.selectionEnd) }, false);
        requestAnimationFrame(() => area.setSelectionRange(at + 2, at + 2));
      }} />
    {errorLine}
    <footer className="boost-code-bottom">
      <button type="button" className="boost-wide" aria-pressed={state.picking === 'css'} disabled={!state.page}
        onClick={() => state.picking === 'css' ? void stopPick() : void pick('css')}><span>{t('boost.pickSelector')}</span><Crosshair size={16} aria-hidden="true" /></button>
      <button type="button" className="boost-wide" disabled={!state.page} onClick={() => query({ method: 'boost.inspect' }).then(apply, fail)}>
        <span>{t('boost.inspect')}</span><ScanSearch size={16} aria-hidden="true" /></button>
    </footer>
  </main>;

  const padPoint = (event: React.PointerEvent) => {
    const box = pad.current!.getBoundingClientRect();
    return fromPadPoint(((event.clientX - box.left) / box.width - .5) * 2 / .84, ((event.clientY - box.top) / box.height - .5) * 2 / .84);
  };
  const movePad = (event: React.PointerEvent) => look({ ...moveDot(l, drag.current, padPoint(event)) }, false);
  const grab = (event: React.PointerEvent) => {
    // The small dot is taken when the press lands on it; anywhere else moves the tint (and the accent with it).
    const box = pad.current!.getBoundingClientRect(), radius = box.width / 2 * .84;
    const ax = box.left + box.width / 2 + accent.x * radius, ay = box.top + box.height / 2 + accent.y * radius;
    drag.current = l.tint2 > 0 && Math.hypot(event.clientX - ax, event.clientY - ay) <= 16 ? 'accent' : 'tint';
  };
  const slider = (label: string, key: 'brightness' | 'contrast' | 'saturation') =>
    <label className="boost-slider"><span>{label}</span>
      <input type="range" min={-50} max={50} step={1} value={l[key]} aria-label={label}
        onChange={event => look({ [key]: Number(event.target.value) }, false)} onPointerUp={flush} onDoubleClick={() => look({ [key]: 0 })} />
      <output>{l[key] > 0 ? '+' : ''}{l[key]}</output></label>;
  const saved = state.saved;
  const commitName = (value: string) => {
    setRenaming(false);
    const next = value.trim();
    if (!next || next === state.name) { setName(state.name); return; }
    nameRef.current = next; setName(next); change({ ...boost });
  };
  const item = (label: MessageId, action: () => void, disabled = false, danger = false) =>
    <button type="button" role="menuitem" className="boost-menu-item" data-danger={danger} disabled={disabled} onClick={() => { setMenu(''); action(); }}>{t(label)}</button>;

  return <main className="boost-app" data-color-off={!boost.color}>
    <header className="boost-head">
      <button type="button" className="boost-icon-button" title={t('boost.close')} aria-label={t('boost.close')} onClick={close}><X size={15} /></button>
      {renaming
        ? <input className="boost-name-input" defaultValue={name} maxLength={60} aria-label={t('boost.rename')} ref={focusOnMount}
            onBlur={event => commitName(event.currentTarget.value)}
            onKeyDown={event => { if (event.key === 'Enter') commitName(event.currentTarget.value); if (event.key === 'Escape') { event.stopPropagation(); setRenaming(false); } }} />
        : <button type="button" className="boost-name" aria-haspopup="menu" aria-expanded={menu === 'name'} title={state.host}
            onClick={() => setMenu(menu === 'name' ? '' : 'name')}><span>{name}</span><ChevronDown size={13} aria-hidden="true" /></button>}
      <button type="button" className="boost-icon-button" title={t('boost.shuffle')} aria-label={t('boost.shuffle')}
        onClick={() => change({ ...boost, color: true, look: shuffled(l) })}><Shuffle size={15} /></button>
      {menu === 'name' && <div className="boost-menu" role="menu" aria-label={name}>
        {item('boost.rename', () => setRenaming(true), !saved)}
        {item('boost.shuffle', () => change({ ...boost, color: true, look: shuffled(l) }))}
        {item('boost.reset', () => change({ ...EMPTY_BOOST }), !saved)}
        <hr />
        {item('boost.load', () => file('boost.import'))}
        {item('boost.save', () => file('boost.export'), !saved)}
        <hr />
        {item('boost.delete', () => { flush(); query({ method: 'boost.delete', ...target.current }).then(apply, fail); }, !saved, true)}
      </div>}
    </header>
    {menu === 'name' && <div className="boost-menu-scrim" role="presentation" onClick={() => setMenu('')} />}

    <div ref={pad} className="boost-pad" role="slider" tabIndex={0} aria-label={t('boost.tint')} aria-valuemin={0} aria-valuemax={100} aria-valuenow={l.tint}
      aria-valuetext={`${l.tint ? `Page tint ${l.hue} degrees at ${l.tint}%` : 'No page tint'}, ${l.tint2 ? `accent ${l.hue2} degrees at ${l.tint2}%` : 'no accent'}`}
      onPointerDown={event => { if ((event.target as HTMLElement).closest('button')) return; event.currentTarget.setPointerCapture(event.pointerId); grab(event); setDragging(true);
        if (!boost.color) change({ ...boost, color: true }, false); movePad(event); }}
      onPointerMove={event => event.buttons && event.currentTarget.hasPointerCapture(event.pointerId) && movePad(event)}
      onPointerUp={() => { setDragging(false); flush(); }} onLostPointerCapture={() => setDragging(false)} data-dragging={dragging}
      onKeyDown={event => {
        const turn = event.key === 'ArrowRight' ? 5 : event.key === 'ArrowLeft' ? -5 : 0, power = event.key === 'ArrowUp' ? 5 : event.key === 'ArrowDown' ? -5 : 0;
        if (!turn && !power) return;
        event.preventDefault();
        look(moveDot(l, 'tint', { hue: (l.hue + turn + 360) % 360, tint: Math.max(0, Math.min(100, l.tint + power)) }));
      }}>
      <span className="boost-ring" />
      {!l.tint && !l.tint2 && <span className="boost-dot boost-dot-center" />}
      {l.tint2 > 0 && <span className="boost-dot boost-dot-accent" title={t('boost.accentHint')}
        style={{ left: `${50 + accent.x * 42}%`, top: `${50 + accent.y * 42}%`, background: tintColor(accentDot(l)) }} />}
      <span className="boost-dot boost-dot-main" style={{ left: `${50 + dot.x * 42}%`, top: `${50 + dot.y * 42}%`, background: tintColor(l) }} />
      <button type="button" className="boost-magic" title={t('boost.random')} aria-label={t('boost.random')}
        onClick={() => { const hue = Math.floor(Math.random() * 360);
          change({ ...boost, color: true, look: { ...l, hue, tint: 35 + Math.floor(Math.random() * 45), hue2: (hue + 180) % 360, tint2: 45 + Math.floor(Math.random() * 45) } }); }}><Sparkles size={14} /></button>
    </div>

    {/* Zen's row under the pad: invert (dark mode), the colour sliders, the colour switch. */}
    <div className="boost-row three">
      <button type="button" className="boost-tile" aria-pressed={l.dark === 1} title={t('boost.dark')} aria-label={t('boost.dark')}
        onClick={() => change({ ...boost, color: true, look: { ...l, dark: l.dark ? 0 : 1 } })}><Lightbulb size={17} /></button>
      <button type="button" className="boost-tile" aria-pressed={menu === 'controls'} aria-expanded={menu === 'controls'} title={t('boost.adjustHint')}
        aria-label={t('boost.adjust')} onClick={() => setMenu(menu === 'controls' ? '' : 'controls')}><SlidersHorizontal size={17} /></button>
      <button type="button" className="boost-tile" aria-pressed={!boost.color} title={t(boost.color ? 'boost.colorOff' : 'boost.colorOn')}
        aria-label={t(boost.color ? 'boost.colorOff' : 'boost.colorOn')} disabled={!hasColor(l)}
        onClick={() => change({ ...boost, color: !boost.color })}><Ban size={17} /></button>
    </div>
    {menu === 'controls' && <div className="boost-drawer">
      {slider(t('boost.contrast'), 'contrast')}{slider(t('theme.brightness'), 'brightness')}{slider(t('boost.saturation'), 'saturation')}
    </div>}

    <div className="boost-fonts-box">
      <ul className="boost-fonts" aria-label={t('boost.font')}>{FONTS.slice(1).map((font, index) => <li key={font.label}>
        <button type="button" title={font.label} aria-label={font.label} aria-pressed={l.font === index + 1} style={{ fontFamily: font.stack }}
          onClick={() => look({ font: l.font === index + 1 ? 0 : index + 1 })}>Aa</button></li>)}</ul>
      <span className="boost-font-name">{FONTS[l.font].label}</span>
    </div>

    <div className="boost-row two">
      <button type="button" className="boost-tile text" aria-pressed={l.size !== 0} title={t('boost.sizeHint')} onClick={() => look({ size: nextSize(l.size) })}>
        {t('boost.size')}<small>{100 + l.size}%</small></button>
      <button type="button" className="boost-tile text" aria-pressed={l.caps !== 0} title={t('boost.caseHint', { mode: CASES[l.caps] })}
        onClick={() => look({ caps: (l.caps + 1) % CASES.length })}>{l.caps ? <span className="boost-case">{CASES[l.caps]}</span> : t('boost.case')}</button>
    </div>

    {/* Zap and Focus: one picker at a time; the page's bar numbers the picks and takes them back. */}
    <button type="button" className="boost-wide boost-tool" data-mode="zap" data-picking={zapping} aria-pressed={zapping || boost.zaps.length > 0}
      disabled={!state.page && !zapping} title={t('boost.zapHint')} onClick={() => zapping ? void stopPick() : void pick('zap')}>
      <span>{zapping ? t('boost.stopZap') : t('boost.zap')}</span>
      {boost.zaps.length > 0 ? <small className="boost-count" aria-label={t('boost.zapCount', { count: boost.zaps.length })}>{boost.zaps.length}</small> : <Zap size={17} aria-hidden="true" />}</button>
    <button type="button" className="boost-wide boost-tool" data-mode="focus" data-picking={focusing} aria-pressed={focusing || boost.focus.length > 0}
      disabled={!state.page && !focusing} title={t('boost.focusHint')} onClick={() => focusing ? void stopPick() : void pick('focus')}>
      <span>{focusing ? t('boost.stopFocus') : t('boost.focus')}</span>
      {boost.focus.length > 0 ? <small className="boost-count">{boost.focus.length}</small> : <Scan size={17} aria-hidden="true" />}</button>
    {state.picking && state.picking !== 'css' && <p className="boost-hint boost-live" data-mode={state.picking} role="status">{t(zapping ? 'boost.zapHint' : 'boost.focusHint')}</p>}
    <button type="button" className="boost-wide" aria-pressed={boost.css.trim() !== ''} onClick={() => code(true)}><span>{t('boost.code')}</span><Braces size={17} aria-hidden="true" /></button>

    {errorLine}
    {!state.page && <p className="boost-hint">{t('boost.closed')}</p>}
    <footer className="boost-foot">
      <button type="button" className="boost-share" disabled={isEmpty(boost)} title={t('boost.shareHint')} onClick={() => file('boost.export')}>
        <Share2 size={15} aria-hidden="true" />{t('boost.share')}</button>
    </footer>
  </main>;
}
