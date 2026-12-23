import { useCallback, useEffect, useMemo, useRef, useState, type ClipboardEvent, type DragEvent, type PointerEvent, type ReactNode, type WheelEvent } from 'react';
import { ArrowUpRight, BringToFront, Circle, Copy, Download, ExternalLink, Hand, ImagePlus, Maximize, Minus, MousePointer2, Pencil, Plus,
  Redo2, RefreshCw, SendToBack, Square, Timer, TimerOff, Trash2, Type, Undo2 } from 'lucide-react';
import * as easel from './easel-model';
import type { Board, Box, Camera, Color, Edit, Item, PageCard, Point, Text } from './easel-model';
import { EaselItem, type CardActions, type CardState } from './EaselItem';
import type { LiveState } from './easel-live';
import { boardFile, type ExportKind } from './easel-export';
import { useMessages, type MessageId } from './i18n';
import { nativeQuery } from './native-query';
import './easel.css';

// sol://ui/easel/<id>.html in a workspace tab (trusted UI profile). Native code takes the board's id
// from this address, never from a message, and accepts only easel.* commands here (docs/easels.md).

type Tool = 'select' | 'hand' | 'pen' | 'text' | 'rect' | 'ellipse' | 'arrow';
type Drag =
  | { kind: 'pan'; from: Point; camera: Camera }
  | { kind: 'draw'; path: Point[] }
  | { kind: 'shape'; from: Point; to: Point }
  | { kind: 'marquee'; from: Point; to: Point; keep: ReadonlySet<string> }
  | { kind: 'move'; from: Point; to: Point }
  | { kind: 'resize'; from: Point; to: Point; id: string; free: boolean };
type Status = 'saved' | 'saving' | 'failed' | 'conflict';
type Writing = { id: string; at: Point; text: string; color: Color; size: number; existing: boolean };

const TOOLS: { tool: Tool; key: string; label: MessageId; icon: ReactNode }[] = [
  { tool: 'select', key: 'V', label: 'easel.tool.select', icon: <MousePointer2 size={18} /> },
  { tool: 'hand', key: 'H', label: 'easel.tool.hand', icon: <Hand size={18} /> },
  { tool: 'pen', key: 'P', label: 'easel.tool.pen', icon: <Pencil size={18} /> },
  { tool: 'text', key: 'T', label: 'easel.tool.text', icon: <Type size={18} /> },
  { tool: 'rect', key: 'R', label: 'easel.tool.rect', icon: <Square size={18} /> },
  { tool: 'ellipse', key: 'O', label: 'easel.tool.ellipse', icon: <Circle size={18} /> },
  { tool: 'arrow', key: 'A', label: 'easel.tool.arrow', icon: <ArrowUpRight size={18} /> },
];
const WIDTH_LABELS: MessageId[] = ['easel.width.thin', 'easel.width.medium', 'easel.width.thick'];
const SIZE_LABELS: MessageId[] = ['easel.textSize.small', 'easel.textSize.medium', 'easel.textSize.large'];
const STATUS: Record<Status, MessageId> = { saved: 'easel.saved', saving: 'easel.saving', failed: 'easel.saveFailed', conflict: 'easel.conflict' };
const COPY_TYPE = 'application/x-sol-easel';
const SAVE_DELAY = 500, RETRY_DELAY = 4000;
const MAX_LIVE = 3, SLEEP_AFTER = 60_000;
const playing = (page?: LiveState) => page !== undefined && (page.playing || page.audible);
const NONE: ReadonlySet<string> = new Set();
const boardId = location.pathname.slice('/easel/'.length, -'.html'.length);
const pictureUrl = (id: string) => `sol://ui/easel-picture/${boardId}/${id}`;
const failureCode = (error: unknown) => Number.parseInt(error instanceof Error ? error.message : '', 10);
const drawsShape = (tool: Tool) => tool === 'rect' || tool === 'ellipse' || tool === 'arrow';
const typing = (target: EventTarget | null) => target instanceof HTMLInputElement || target instanceof HTMLTextAreaElement;
const itemAt = (target: EventTarget | null) => target instanceof Element ? target.closest('[data-item]')?.getAttribute('data-item') : undefined;

/** The items as a move or a resize in progress leaves them. */
function dragItems(items: readonly Item[], selected: ReadonlySet<string>, drag?: Drag): Item[] {
  if (drag?.kind === 'move') return easel.moveBy(selected, drag.to.x - drag.from.x, drag.to.y - drag.from.y)(items);
  if (drag?.kind === 'resize') return items.map(i => i.id === drag.id ? easel.resized(i, drag.to.x - drag.from.x, drag.to.y - drag.from.y, drag.free) : i);
  return [...items];
}
function readFile(file: Blob): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(String(reader.result));
    reader.onerror = () => reject(reader.error ?? new Error('Unreadable file'));
    reader.readAsDataURL(file);
  });
}
async function pictureSize(source: string) {
  const image = new Image(); image.src = source; await image.decode();
  return { w: image.naturalWidth, h: image.naturalHeight };
}

export function EaselPage() {
  const t = useMessages();
  const [loaded, setLoaded] = useState<{ title: string; revision: number; board: Board }>();
  const [problem, setProblem] = useState('');
  const load = useCallback(async () => {
    try {
      const reply = JSON.parse(await nativeQuery({ method: 'easel.load' })) as { title: string; revision: number; document: string };
      setLoaded({ title: reply.title, revision: reply.revision, board: easel.parseBoard(reply.document) }); setProblem('');
    } catch (error) {
      const code = failureCode(error);
      setProblem(code === 404 ? t('easel.missing') : code === 403 ? t('easel.unavailable') : String(error));
    }
  }, [t]);
  useEffect(() => { void load(); }, [load]);
  if (problem) return <main className="easel-page easel-problem" data-paper="graphite"><p role="alert">{problem}</p>
    <button type="button" onClick={() => void nativeQuery({ method: 'easel.showAll' })}>{t('easel.showAll')}</button></main>;
  if (!loaded) return <main className="easel-page" data-paper="graphite" aria-busy="true" />;
  return <EaselBoard key={loaded.revision} {...loaded} reload={load} />;
}

/** Page cards: takes those the capture window left, and keeps their pictures up to date while the board is on screen. */
function useCards(history: easel.History, setHistory: (change: (history: easel.History) => easel.History) => void, center: () => Point, notify: (id: MessageId) => void) {
  const [states, setStates] = useState<ReadonlyMap<string, CardState>>(new Map());
  const [minute, setMinute] = useState(() => Date.now() / 60_000);
  const items = useRef(history.now.items); items.current = history.now.items;
  const busy = useRef(false), tried = useRef(new Map<string, number>());
  const settled = useRef<object[]>([]);  // What to tell native code once the board is saved with the change in it.
  const middle = useRef(center); middle.current = center;
  // Cards whose website runs now: native code's number for each, oldest first, and what the page says.
  const [live, setLive] = useState<ReadonlyMap<string, number>>(new Map());
  const lives = useRef(live), pages = useRef(new Map<string, LiveState>());
  const [pagesShown, showPages] = useState<ReadonlyMap<string, LiveState>>(new Map());
  const putLive = useCallback((next: Map<string, number>) => {
    lives.current = next; setLive(next);
    for (const id of pages.current.keys()) if (!next.has(id)) pages.current.delete(id);
    showPages(new Map(pages.current));
  }, []);
  const show = useCallback((id: string, state?: CardState) => setStates(old => {
    const next = new Map(old); if (state) next.set(id, state); else next.delete(id); return next;
  }), []);
  const renew = useCallback((id: string, reply: string, played = false) => {
    const card = items.current.find(i => i.id === id);
    if (card?.type !== 'page') return;
    const news = JSON.parse(reply) as Pick<PageCard, 'picture' | 'title' | 'capturedAt' | 'media'>;
    setHistory(h => easel.withCard(h, id, { ...news, title: news.title || card.title, media: played ? news.media : card.media }));
    settled.current.push({ method: 'easel.dropPicture', picture: card.picture });
  }, [setHistory]);

  /** Ends a live card; its last frame becomes its picture. */
  const sleep = useCallback(async (id: string) => {
    const number = lives.current.get(id);
    if (number === undefined) return;
    try { renew(id, await nativeQuery({ method: 'easel.liveStop', live: number }), true); } catch { /* It keeps the picture it had. */ }
    if (lives.current.get(id) === number) { const next = new Map(lives.current); next.delete(id); putLive(next); }
  }, [putLive, renew]);
  const wake = useCallback(async (card: PageCard) => {
    if (lives.current.has(card.id)) return;
    if (lives.current.size >= MAX_LIVE) {
      const idle = [...lives.current.keys()].find(id => !playing(pages.current.get(id)));
      if (!idle) { notify('easel.card.tooMany'); return; }
      await sleep(idle);
    }
    show(card.id);
    try {
      const { url, profile, view, scroll, region, media } = card;
      const { live: number } = JSON.parse(await nativeQuery({ method: 'easel.liveStart', url, profile, view, scroll, region, media })) as { live: number };
      putLive(new Map(lives.current).set(card.id, number));
    } catch { show(card.id, 'failed'); }
  }, [notify, putLive, show, sleep]);
  const actions = useMemo<CardActions>(() => ({
    open: url => void nativeQuery({ method: 'easel.openLink', url }).catch(() => {}),
    wake: card => void wake(card), sleep: id => void sleep(id),
    media: (id, action) => { const number = lives.current.get(id); if (number !== undefined) void nativeQuery({ method: 'easel.liveMedia', live: number, action }).catch(() => {}); },
    said: (id, state) => {
      if (state) { pages.current.set(id, state); showPages(new Map(pages.current)); return; }
      const next = new Map(lives.current); if (next.delete(id)) putLive(next);  // It ended by itself: the picture stays.
    },
  }), [putLive, sleep, wake]);
  // A card taken off the board ends; a board out of sight keeps only what plays.
  useEffect(() => {
    const here = new Set(history.now.items.map(i => i.id)), next = new Map(lives.current);
    for (const [id, number] of lives.current) if (!here.has(id)) { next.delete(id); void nativeQuery({ method: 'easel.liveStop', live: number }).catch(() => {}); }
    if (next.size !== lives.current.size) putLive(next);
  }, [history.now.items, putLive]);
  useEffect(() => {
    let timer = 0;
    const seen = () => {
      clearInterval(timer);
      if (document.visibilityState === 'hidden') timer = window.setInterval(() => { for (const id of lives.current.keys()) if (!playing(pages.current.get(id))) void sleep(id); }, SLEEP_AFTER);
    };
    document.addEventListener('visibilitychange', seen);
    return () => { clearInterval(timer); document.removeEventListener('visibilitychange', seen); };
  }, [sleep]);

  const refresh = useCallback(async (card: PageCard) => {
    if (busy.current) return;
    busy.current = true; tried.current.set(card.id, Date.now());
    show(card.id, 'updating');
    try {
      const { url, profile, view, scroll, region } = card;
      renew(card.id, await nativeQuery({ method: 'easel.refreshCard', url, profile, view, scroll, region }));
      show(card.id);
    } catch (error) { show(card.id, failureCode(error) === 409 ? 'moved' : 'failed'); }
    busy.current = false;
  }, [renew, show]);

  useEffect(() => {
    let open = true;
    const take = async () => {
      const { cards } = JSON.parse(await nativeQuery({ method: 'easel.cards' })) as { cards: string[] };
      const arrived = open ? cards.map((source, i) => { const c = middle.current(); return easel.arrivedCard(source, { x: c.x + i * 32, y: c.y + i * 32 }); }).filter(c => c !== undefined) : [];
      const fresh = arrived.filter(card => !settled.current.some(s => 'picture' in s && s.picture === card.picture));
      if (!fresh.length) return;
      for (const card of fresh) settled.current.push({ method: 'easel.cardSaved', picture: card.picture });
      setHistory(h => {
        const known = new Set(h.now.items.map(i => i.id)), added = fresh.filter(c => !known.has(c.id));
        // A new board object even when nothing is new: it is saved again, and the waiting card is dropped.
        return easel.commit(h, { ...h.now, items: [...h.now.items, ...added] });
      });
    };
    // One stale card after another, as long as the board is on screen.
    const update = async () => {
      setMinute(Date.now() / 60_000);
      for (let tries = 0; open && !busy.current && document.visibilityState === 'visible' && tries < easel.MAX_ITEMS; ++tries) {
        const card = easel.staleCard(items.current.filter(i => !lives.current.has(i.id)), tried.current, Date.now());
        if (!card) break;
        await refresh(card);
      }
    };
    const arrive = () => void take().catch(() => {});
    const shown = () => { if (document.visibilityState === 'visible') { arrive(); void update(); } };
    arrive();
    const first = setTimeout(() => void update(), 4000), checks = setInterval(() => void update(), 60_000);
    window.addEventListener('sol-easel-cards', arrive); document.addEventListener('visibilitychange', shown);
    return () => { open = false; clearTimeout(first); clearInterval(checks);
      window.removeEventListener('sol-easel-cards', arrive); document.removeEventListener('visibilitychange', shown); };
  }, [refresh, setHistory]);

  /** Called as a save begins; what it returns, when that save is written. */
  const saving = useCallback(() => {
    const now = settled.current; settled.current = [];
    return () => { for (const command of now) void nativeQuery(command).catch(() => {}); };
  }, []);
  return { states, minute, refresh, saving, live, pages: pagesShown, actions };
}

/** Writes the board a moment after each change, one write at a time, each on top of the one before. */
function useSaving(title: string, board: Board, revision: number, saved: () => (() => void)) {
  const [status, setStatus] = useState<Status>('saved');
  const state = useRef({ title, board, revision, saved: board, savedTitle: title, busy: false, stopped: false, timer: 0 });
  const save = useCallback(async () => {
    const s = state.current;
    clearTimeout(s.timer);
    if (s.busy || s.stopped || (s.board === s.saved && s.title === s.savedTitle)) return;
    const { board: writing, title: name } = s;
    s.busy = true; setStatus('saving');
    const done = saved();
    let next = SAVE_DELAY;
    try {
      const reply = JSON.parse(await nativeQuery({ method: 'easel.save', title: name, revision: s.revision, document: JSON.stringify(writing) })) as { revision: number };
      s.revision = reply.revision; s.saved = writing; s.savedTitle = name; setStatus('saved'); done();
    } catch (error) {
      s.stopped = failureCode(error) === 409; next = RETRY_DELAY; setStatus(s.stopped ? 'conflict' : 'failed');
    }
    s.busy = false;
    if (!s.stopped && (s.board !== s.saved || s.title !== s.savedTitle)) s.timer = window.setTimeout(() => void save(), next);
  }, [saved]);
  useEffect(() => {
    const s = state.current;
    s.board = board; s.title = title;
    if (board === s.saved && title === s.savedTitle) return;
    clearTimeout(s.timer); s.timer = window.setTimeout(() => void save(), SAVE_DELAY);
  }, [board, title, save]);
  useEffect(() => {
    const leave = () => void save();
    const hidden = () => { if (document.visibilityState === 'hidden') leave(); };
    document.addEventListener('visibilitychange', hidden); window.addEventListener('pagehide', leave);
    return () => { document.removeEventListener('visibilitychange', hidden); window.removeEventListener('pagehide', leave); clearTimeout(state.current.timer); };
  }, [save]);
  return status;
}

function EaselBoard({ title: firstTitle, revision, board: firstBoard, reload }: { title: string; revision: number; board: Board; reload: () => Promise<void> }) {
  const t = useMessages();
  const root = useRef<HTMLElement>(null), view = useRef<HTMLDivElement>(null), picker = useRef<HTMLInputElement>(null), writer = useRef<HTMLTextAreaElement>(null);
  const [history, setHistory] = useState(() => easel.startHistory(firstBoard));
  const [title, setTitle] = useState(firstTitle);
  const [camera, setCamera] = useState<Camera>(() => easel.fit(easel.bounds(firstBoard.items), { w: window.innerWidth, h: window.innerHeight }));
  const [tool, setTool] = useState<Tool>('select');
  const [color, setColor] = useState<Color>('auto');
  const [width, setWidth] = useState<number>(easel.WIDTHS[1]);
  const [size, setSize] = useState<number>(easel.TEXT_SIZES[1]);
  const [selected, setSelected] = useState(NONE);
  // Pointer events can arrive faster than renders: handlers read and write |live|, the state draws it.
  const [drag, showDrag] = useState<Drag>();
  const live = useRef<Drag | undefined>(undefined), written = useRef('');  // |written|: the last text finished.
  const setDrag = (next?: Drag) => { live.current = next; showDrag(next); };
  const [writing, setWriting] = useState<Writing>();
  const [menu, setMenu] = useState<'paper' | 'export' | 'every'>();
  const [notice, setNotice] = useState('');
  const [space, setSpace] = useState(false);
  const pointer = useRef<Point | undefined>(undefined);  // The last pointer position over the board: where a paste lands.
  const board = history.now;
  const middle = (): Point => { const box = view.current?.getBoundingClientRect(); return { x: (box?.width ?? 0) / 2, y: (box?.height ?? 0) / 2 }; };
  const notify = useCallback((id: MessageId) => setNotice(t(id)), [t]);
  const cards = useCards(history, setHistory, () => easel.toBoard(camera, middle()), notify);
  const status = useSaving(title, board, revision, cards.saving);

  useEffect(() => { document.title = title.trim() || t('easel.untitled'); }, [title, t]);
  useEffect(() => { if (!notice) return; const timer = setTimeout(() => setNotice(''), 6000); return () => clearTimeout(timer); }, [notice]);
  useEffect(() => { if (writing) writer.current?.focus(); }, [writing?.id]);

  const change = useCallback((edit: Edit) => setHistory(h => easel.commit(h, { ...h.now, items: edit(h.now.items) })), []);
  const add = useCallback((items: Item[]) => {
    if (!items.length) return;
    change(old => [...old, ...items].slice(0, easel.MAX_ITEMS)); setSelected(new Set(items.map(i => i.id))); setTool('select');
  }, [change]);
  const local = (event: { clientX: number; clientY: number }): Point => {
    const box = view.current!.getBoundingClientRect(); return { x: event.clientX - box.left, y: event.clientY - box.top };
  };
  const landing = () => easel.toBoard(camera, pointer.current ?? middle());
  const zoomTo = (zoom: number, at = middle()) => setCamera(c => easel.zoomAt(c, at, zoom));
  const showAll = () => { const box = view.current!.getBoundingClientRect(); setCamera(easel.fit(easel.bounds(board.items), { w: box.width, h: box.height })); };
  const openLink = (url: string) => void nativeQuery({ method: 'easel.openLink', url }).catch(error => setNotice(String(error)));

  // What the board looks like while something is dragged; committed once, when the pointer lets go.
  const dragged = useMemo(() => dragItems(board.items, selected, drag), [board.items, drag, selected]);
  const chosen = dragged.filter(i => selected.has(i.id));
  const frame = easel.bounds(chosen);

  function finishWriting() {
    // A click on the board ends the text and also takes its focus: only the first of the two counts.
    if (!writing || written.current === writing.id) return;
    written.current = writing.id;
    const area = writer.current, text = writing.text.trimEnd();
    setWriting(undefined);
    if (!text.trim() || !area) { if (writing.existing) change(easel.remove(new Set([writing.id]))); return; }
    const item: Text = { type: 'text', id: writing.id, x: writing.at.x, y: writing.at.y, w: area.offsetWidth, h: area.offsetHeight, text, color: writing.color, size: writing.size };
    if (!writing.existing) { add([item]); return; }
    const before = board.items.find(i => i.id === writing.id);
    if (before?.type === 'text' && before.text === text && before.color === item.color && before.size === item.size) return;
    change(items => items.map(i => i.id === item.id ? item : i));
  }
  const write = (at: Point, text = '') => { setSelected(NONE); setWriting({ id: easel.newId(), at, text, color, size, existing: false }); };

  function shapeItem(from: Point, to: Point): Item | undefined {
    const box = easel.boxFrom(from, to);
    if (Math.max(box.w, box.h) < easel.MIN_SIZE) return undefined;
    const base = { id: easel.newId(), ...box, color, width };
    if (tool === 'arrow') return { ...base, type: 'arrow', flipX: to.x < from.x, flipY: to.y < from.y };
    return { ...base, w: Math.max(easel.MIN_SIZE, box.w), h: Math.max(easel.MIN_SIZE, box.h), type: tool === 'ellipse' ? 'ellipse' : 'rect' };
  }

  function pressItem(id: string, from: Point, extend: boolean) {
    if (extend) { const next = new Set(selected); if (!next.delete(id)) next.add(id); setSelected(next); return; }
    if (!selected.has(id)) setSelected(new Set([id]));
    setDrag({ kind: 'move', from, to: from });
  }
  function press(event: PointerEvent<HTMLDivElement>) {
    if (event.button > 1 || live.current) return;
    if (writing) { finishWriting(); if (tool === 'text') return; }
    setMenu(undefined);
    const at = local(event), from = easel.toBoard(camera, at);
    event.currentTarget.setPointerCapture(event.pointerId); event.currentTarget.focus({ preventScroll: true });
    if (event.button === 1 || tool === 'hand' || space) { event.preventDefault(); setDrag({ kind: 'pan', from: at, camera }); return; }
    if (tool === 'pen') { setDrag({ kind: 'draw', path: [from] }); return; }
    if (drawsShape(tool)) { setDrag({ kind: 'shape', from, to: from }); return; }
    if (tool === 'text') { event.preventDefault(); write({ x: from.x, y: from.y - size * 0.7 }); setTool('select'); return; }
    if (chosen.length === 1 && (event.target as Element).closest('[data-resize]')) { setDrag({ kind: 'resize', from, to: from, id: chosen[0].id, free: event.shiftKey }); return; }
    const id = itemAt(event.target);
    if (id) { pressItem(id, from, event.shiftKey); return; }
    const keep = event.shiftKey ? selected : NONE;
    setSelected(keep); setDrag({ kind: 'marquee', from, to: from, keep });
  }
  function moved(event: PointerEvent<HTMLDivElement>) {
    const at = local(event), drag = live.current; pointer.current = at;
    if (!drag) return;
    if (drag.kind === 'pan') {
      setCamera({ ...drag.camera, x: drag.camera.x - (at.x - drag.from.x) / drag.camera.zoom, y: drag.camera.y - (at.y - drag.from.y) / drag.camera.zoom }); return;
    }
    const to = easel.toBoard(camera, at);
    if (drag.kind === 'draw') {
      // Every position the pen reported since the last event, not just the newest one.
      const steps = event.nativeEvent.getCoalescedEvents().map(e => easel.toBoard(camera, local(e)));
      setDrag({ kind: 'draw', path: [...drag.path, ...(steps.length ? steps : [to])] }); return;
    }
    setDrag(drag.kind === 'resize' ? { ...drag, to, free: event.shiftKey } : { ...drag, to });
    if (drag.kind === 'marquee') {
      const area = easel.boxFrom(drag.from, to);
      setSelected(new Set([...drag.keep, ...board.items.filter(i => easel.touches(area, i)).map(i => i.id)]));
    }
  }
  function release() {
    const drag = live.current;
    if (!drag) return;
    setDrag(undefined);
    if (drag.kind === 'draw') { const stroke = easel.strokeItem(drag.path, color, width, 1.2 / camera.zoom); if (stroke) change(items => [...items, stroke]); }
    else if (drag.kind === 'shape') { const shape = shapeItem(drag.from, drag.to); if (shape) add([shape]); }
    else if ((drag.kind === 'move' || drag.kind === 'resize') && (drag.to.x !== drag.from.x || drag.to.y !== drag.from.y)) change(items => dragItems(items, selected, drag));
  }
  function open(id: string | null | undefined) {
    const item = board.items.find(i => i.id === id);
    if (item?.type === 'text') { written.current = ''; setSelected(NONE); setWriting({ id: item.id, at: item, text: item.text, color: item.color, size: item.size, existing: true }); }
    else if (item?.type === 'link') openLink(item.url);
    else if (item?.type === 'page') cards.actions.wake(item);
  }
  function wheel(event: WheelEvent) {
    if (event.ctrlKey) { zoomTo(camera.zoom * Math.exp(-event.deltaY * 0.0022), local(event)); return; }
    const [dx, dy] = event.shiftKey && !event.deltaX ? [event.deltaY, 0] : [event.deltaX, event.deltaY];
    setCamera(c => ({ ...c, x: c.x + dx / c.zoom, y: c.y + dy / c.zoom }));
  }

  async function addPictures(files: Iterable<File>, center: Point) {
    let step = 0;
    for (const file of files) {
      try {
        const source = await readFile(file), box = easel.placedPicture(await pictureSize(source), { x: center.x + step, y: center.y + step });
        const { id } = JSON.parse(await nativeQuery({ method: 'easel.addPicture', data: source.slice(source.indexOf(',') + 1) })) as { id: string };
        add([{ type: 'picture', id: easel.newId(), picture: id, ...box }]); step += 32;
      } catch { setNotice(t('easel.pictureFailed')); }
    }
  }
  /** Files, copied items, a web address or text, from the clipboard or a drop. */
  function take(data: DataTransfer, at: Point) {
    const files = [...data.files].filter(f => f.type.startsWith('image/'));
    if (files.length) { void addPictures(files, at); return; }
    const copied = data.getData(COPY_TYPE);
    if (copied) {
      try { const items = easel.parseBoard(copied).items; add(easel.duplicated(items, new Set(items.map(i => i.id)))); return; } catch { /* Not a board: taken as text below. */ }
    }
    const text = data.getData('text/uri-list').split('\n')[0] || data.getData('text/plain'), url = easel.webAddress(text);
    if (url) add([{ type: 'link', id: easel.newId(), url, ...easel.LINK_SIZE, x: at.x - easel.LINK_SIZE.w / 2, y: at.y - easel.LINK_SIZE.h / 2 }]);
    else if (text.trim()) write(at, text.replace(/\r\n?/g, '\n').slice(0, 20000));
  }
  function copy(event: ClipboardEvent, cut: boolean) {
    if (typing(event.target) || !selected.size) return;
    event.preventDefault();
    const items = board.items.filter(i => selected.has(i.id));
    event.clipboardData.setData(COPY_TYPE, JSON.stringify({ version: 1, items }));
    event.clipboardData.setData('text/plain', items.map(i => i.type === 'text' ? i.text : i.type === 'link' || i.type === 'page' ? i.url : '').filter(Boolean).join('\n'));
    if (cut) { change(easel.remove(selected)); setSelected(NONE); }
  }

  // Letters are matched by the key's place, so shortcuts work in every keyboard layout.
  function chord(event: KeyboardEvent) {
    if (event.code === 'KeyZ') { setHistory(event.shiftKey ? easel.redo : easel.undo); setSelected(NONE); }
    else if (event.code === 'KeyY') { setHistory(easel.redo); setSelected(NONE); }
    else if (event.code === 'KeyA') { setTool('select'); setSelected(new Set(board.items.map(i => i.id))); }
    else return false;
    return true;
  }
  function plainKey(event: KeyboardEvent) {
    const { key } = event, step = event.shiftKey ? 20 : 2;
    if ((key === 'Delete' || key === 'Backspace') && selected.size) { change(easel.remove(selected)); setSelected(NONE); }
    else if (key === 'Escape') { setSelected(NONE); setTool('select'); setMenu(undefined); }
    else if (key === 'Enter' && chosen.length === 1) open(chosen[0].id);
    else if (key === ' ') setSpace(true);
    else if (key.startsWith('Arrow') && selected.size)
      change(easel.moveBy(selected, key === 'ArrowLeft' ? -step : key === 'ArrowRight' ? step : 0, key === 'ArrowUp' ? -step : key === 'ArrowDown' ? step : 0));
    else {
      const found = TOOLS.find(entry => event.code === `Key${entry.key}`);
      if (!found || event.repeat) return false;
      setTool(found.tool); setSelected(NONE);
    }
    return true;
  }
  const keys = useRef((_event: KeyboardEvent) => {});
  keys.current = event => {
    if (typing(event.target) || event.altKey || event.metaKey) return;
    if (event.target instanceof HTMLButtonElement && (event.key === ' ' || event.key === 'Enter')) return;
    if (event.ctrlKey ? chord(event) : plainKey(event)) event.preventDefault();
  };
  useEffect(() => {
    // Shift pressed or let go during a resize counts at once, without waiting for the pointer to move.
    const shift = (event: KeyboardEvent) => { if (event.key === 'Shift' && live.current?.kind === 'resize') setDrag({ ...live.current, free: event.type === 'keydown' }); };
    const down = (event: KeyboardEvent) => { shift(event); keys.current(event); }, up = (event: KeyboardEvent) => { shift(event); if (event.key === ' ') setSpace(false); };
    const blur = () => setSpace(false);
    window.addEventListener('keydown', down); window.addEventListener('keyup', up); window.addEventListener('blur', blur);
    return () => { window.removeEventListener('keydown', down); window.removeEventListener('keyup', up); window.removeEventListener('blur', blur); };
  }, []);

  async function save(kind: ExportKind) {
    setMenu(undefined);
    try {
      const file = await boardFile(kind, board, pictureUrl, root.current!);
      if (file) await nativeQuery({ method: 'easel.export', data: (await readFile(file)).split(',', 2)[1] }); else setNotice(t('easel.exportEmpty'));
    } catch (error) { setNotice(String(error)); }
  }
  /** A color, width or text size: for what is chosen, and for what is drawn next. */
  function restyle(style: { color?: Color; width?: number; size?: number }) {
    if (style.color) setColor(style.color);
    if (style.width) setWidth(style.width);
    if (style.size) setSize(style.size);
    if (writing) { setWriting({ ...writing, color: style.color ?? writing.color, size: style.size ?? writing.size }); writer.current?.focus(); }
    if (selected.size) change(items => items.map(item => {
      if (!selected.has(item.id) || item.type === 'picture' || item.type === 'link' || item.type === 'page') return item;
      const next = { ...item, color: style.color ?? item.color };
      if (next.type !== 'text') return { ...next, width: style.width ?? next.width };
      if (!style.size) return next;
      const scale = style.size / next.size; return { ...next, size: style.size, w: next.w * scale, h: next.h * scale };
    }));
  }

  const card = chosen.length === 1 && chosen[0].type === 'page' ? chosen[0] : undefined;
  const styled = chosen.filter(i => i.type !== 'picture' && i.type !== 'link' && i.type !== 'page');
  const colors = tool === 'pen' || tool === 'text' || drawsShape(tool) || writing !== undefined || styled.length > 0;
  const widths = tool === 'pen' || drawsShape(tool) || styled.some(i => i.type !== 'text');
  const sizes = tool === 'text' || writing !== undefined || styled.some(i => i.type === 'text');
  const first = styled[0];
  const shownColor = writing?.color ?? first?.color ?? color;
  const shownWidth = first && first.type !== 'text' ? first.width : width;
  const shownSize = writing?.size ?? (first?.type === 'text' ? first.size : size);
  const preview = drag?.kind === 'draw' ? easel.strokeItem(drag.path, color, width, 1.2 / camera.zoom) : drag?.kind === 'shape' ? shapeItem(drag.from, drag.to) : undefined;
  const marquee: Box | undefined = drag?.kind === 'marquee' ? easel.boxFrom(drag.from, drag.to) : undefined;
  const screen = (box: Box, pad = 0) => ({ left: (box.x - camera.x) * camera.zoom - pad, top: (box.y - camera.y) * camera.zoom - pad,
    width: box.w * camera.zoom + pad * 2, height: box.h * camera.zoom + pad * 2 });
  const cursor = drag?.kind === 'pan' ? 'grabbing' : tool === 'hand' || space ? 'grab' : tool === 'select' ? 'default' : tool === 'text' ? 'text' : 'crosshair';

  return <main ref={root} className="easel-page" data-paper={board.paper} onCopy={e => copy(e, false)} onCut={e => copy(e, true)}
    onPaste={event => { if (typing(event.target)) return; event.preventDefault(); take(event.clipboardData, landing()); }}>
    <div ref={view} className="easel-view" role="application" aria-label={t('easel.board')} tabIndex={0} data-cursor={cursor}
      onPointerDown={press} onPointerMove={moved} onPointerUp={release} onPointerCancel={() => setDrag(undefined)} onPointerLeave={() => { pointer.current = undefined; }}
      onDoubleClick={event => { if (tool === 'select') open(itemAt(event.target)); }} onWheel={wheel} onDragOver={(event: DragEvent) => event.preventDefault()}
      onDrop={(event: DragEvent) => { event.preventDefault(); take(event.dataTransfer, easel.toBoard(camera, local(event))); }}>
      <div className="easel-layer" style={{ transform: `scale(${camera.zoom}) translate(${-camera.x}px, ${-camera.y}px)` }}>
        {dragged.map(item => item.id === writing?.id ? null : item.type === 'page'
          ? <EaselItem key={item.id} item={item} pictureUrl={pictureUrl} card={cards.states.get(item.id)} minute={cards.minute} actions={cards.actions}
              live={cards.live.get(item.id)} page={cards.pages.get(item.id)} interactive={tool === 'select' && !space} />
          : <EaselItem key={item.id} item={item} pictureUrl={pictureUrl} />)}
        {preview && <EaselItem item={preview} pictureUrl={pictureUrl} />}
        {writing && <textarea ref={writer} className="easel-text easel-writer" data-color={writing.color} aria-label={t('easel.textItem')} value={writing.text} spellCheck={false}
          style={{ left: writing.at.x, top: writing.at.y, fontSize: writing.size, maxWidth: Math.max(480, writing.size * 26) }} maxLength={20000}
          onPointerDown={event => event.stopPropagation()} onChange={event => setWriting({ ...writing, text: event.target.value })}
          onBlur={event => { if (!(event.relatedTarget instanceof Element && event.relatedTarget.closest('.easel-tools'))) finishWriting(); }}
          onKeyDown={event => { if (event.key === 'Escape' || (event.key === 'Enter' && event.ctrlKey)) { event.preventDefault(); view.current?.focus(); } }} />}
      </div>
      {marquee && <div className="easel-marquee" style={screen(marquee)} />}
      {frame && tool === 'select' && drag?.kind !== 'marquee' && <div className="easel-selection" style={screen(frame, 5)}>
        {chosen.length === 1 && <span className="easel-handle" data-resize="" />}</div>}
      {!board.items.length && !writing && !drag && <p className="easel-hint">{t('easel.hint')}</p>}
    </div>
    {frame && tool === 'select' && !drag && <div className="easel-actions" style={{ left: screen(frame).left + screen(frame).width / 2, top: Math.max(92, screen(frame).top - 56) }}>
      {chosen.length === 1 && chosen[0].type === 'link' && <Action label={t('easel.openLink')} onClick={() => open(chosen[0].id)}><ExternalLink size={16} /></Action>}
      {card && <Action label={t('easel.card.refresh')} disabled={cards.states.get(card.id) === 'updating' || cards.live.has(card.id)} onClick={() => void cards.refresh(card)}><RefreshCw size={16} /></Action>}
      {card && <Action label={`${t('easel.card.auto')}: ${t(`easel.card.every${card.every}`)}`} pressed={menu === 'every'} onClick={() => setMenu(menu === 'every' ? undefined : 'every')}>
        {card.every ? <Timer size={16} /> : <TimerOff size={16} />}</Action>}
      {card && menu === 'every' && <div className="easel-bar easel-every" role="group" aria-label={t('easel.card.auto')}>
        {easel.EVERY.map(every => <button key={every} type="button" className="easel-kind" aria-pressed={card.every === every}
          onClick={() => { setMenu(undefined); if (card.every !== every) change(items => items.map(i => i.id === card.id && i.type === 'page' ? { ...i, every } : i)); }}>{t(`easel.card.every${every}`)}</button>)}</div>}
      <Action label={t('easel.duplicate')} onClick={() => add(easel.duplicated(board.items, selected))}><Copy size={16} /></Action>
      <Action label={t('easel.front')} onClick={() => change(easel.toFront(selected))}><BringToFront size={16} /></Action>
      <Action label={t('easel.back')} onClick={() => change(easel.toBack(selected))}><SendToBack size={16} /></Action>
      <Action label={t('easel.deleteItems')} onClick={() => { change(easel.remove(selected)); setSelected(NONE); }}><Trash2 size={16} /></Action>
    </div>}
    <header className="easel-top">
      <div className="easel-heading">
        <input className="easel-name" value={title} aria-label={t('easel.name')} placeholder={t('easel.untitled')} maxLength={60} spellCheck={false}
          onChange={event => setTitle(event.target.value)} onKeyDown={event => { if (event.key === 'Enter' || event.key === 'Escape') view.current?.focus(); }} />
        <div><span className="easel-status" role="status" data-status={status}>{t(STATUS[status])}</span>
          {status === 'conflict' && <button type="button" className="easel-reload" onClick={() => void reload()}>{t('easel.reload')}</button>}</div>
      </div>
      <div className="easel-bar">
        <Action label={t('easel.undo')} disabled={!history.past.length} onClick={() => { setHistory(easel.undo); setSelected(NONE); }}><Undo2 size={17} /></Action>
        <Action label={t('easel.redo')} disabled={!history.future.length} onClick={() => { setHistory(easel.redo); setSelected(NONE); }}><Redo2 size={17} /></Action>
        <span className="easel-split" />
        <Action label={t('easel.paper')} pressed={menu === 'paper'} onClick={() => setMenu(menu === 'paper' ? undefined : 'paper')}><span className="easel-paper-now" /></Action>
        <Action label={t('easel.export')} pressed={menu === 'export'} onClick={() => setMenu(menu === 'export' ? undefined : 'export')}><Download size={17} /></Action>
      </div>
      {menu === 'export' && <div className="easel-bar easel-papers" role="group" aria-label={t('easel.export')}>
        {(['png', 'pdf'] as const).map(kind => <button key={kind} type="button" className="easel-kind" onClick={() => void save(kind)}>{t(`easel.export.${kind}`)}</button>)}
      </div>}
      {menu === 'paper' && <div className="easel-bar easel-papers" role="group" aria-label={t('easel.paper')}>
        {easel.PAPERS.map(paper => <Action key={paper} label={t(`easel.paper.${paper}`)} pressed={board.paper === paper}
          onClick={() => setHistory(h => h.now.paper === paper ? h : easel.commit(h, { ...h.now, paper }))}><span className="easel-swatch" data-paper={paper} /></Action>)}
      </div>}
    </header>
    <div className="easel-tools" role="toolbar" aria-label={t('easel.tools')}>
      {(colors || widths || sizes) && <div className="easel-bar easel-style">
        {colors && <div role="group" aria-label={t('easel.color')}>{easel.COLORS.map(name => <Action key={name} label={t(`easel.color.${name}`)} pressed={shownColor === name}
          onClick={() => restyle({ color: name })}><span className="easel-swatch" data-color={name} /></Action>)}</div>}
        {widths && <div role="group" aria-label={t('easel.width')}>{easel.WIDTHS.map((value, i) => <Action key={value} label={t(WIDTH_LABELS[i])} pressed={shownWidth === value}
          onClick={() => restyle({ width: value })}><span className="easel-line" data-width={value} /></Action>)}</div>}
        {sizes && <div role="group" aria-label={t('easel.textSize')}>{easel.TEXT_SIZES.map((value, i) => <Action key={value} label={t(SIZE_LABELS[i])} pressed={shownSize === value}
          onClick={() => restyle({ size: value })}><Type size={12 + i * 4} /></Action>)}</div>}
      </div>}
      <div className="easel-bar">
        {TOOLS.map(entry => <Action key={entry.tool} label={`${t(entry.label)} (${entry.key})`} pressed={tool === entry.tool}
          onClick={() => { setTool(entry.tool); if (entry.tool !== 'select') setSelected(NONE); }}>{entry.icon}</Action>)}
        <span className="easel-split" />
        <Action label={t('easel.tool.picture')} onClick={() => picker.current?.click()}><ImagePlus size={18} /></Action>
        <input ref={picker} type="file" accept="image/png,image/jpeg,image/webp,image/gif" multiple hidden
          onChange={event => { void addPictures([...event.target.files ?? []], easel.toBoard(camera, middle())); event.target.value = ''; }} />
      </div>
    </div>
    <div className="easel-bar easel-zoom">
      <Action label={t('easel.zoomOut')} onClick={() => zoomTo(camera.zoom / 1.25)}><Minus size={16} /></Action>
      <button type="button" className="easel-percent" onClick={() => zoomTo(1)}>{Math.round(camera.zoom * 100)}%</button>
      <Action label={t('easel.zoomIn')} onClick={() => zoomTo(camera.zoom * 1.25)}><Plus size={16} /></Action>
      <Action label={t('easel.zoomFit')} onClick={showAll}><Maximize size={16} /></Action>
    </div>
    {notice && <p className="easel-notice" role="alert">{notice}</p>}
  </main>;
}

function Action({ label, pressed, disabled, onClick, children }: { label: string; pressed?: boolean; disabled?: boolean; onClick: () => void; children: ReactNode }) {
  return <button type="button" className="easel-action" title={label} aria-label={label} aria-pressed={pressed} disabled={disabled} onClick={onClick}>{children}</button>;
}
