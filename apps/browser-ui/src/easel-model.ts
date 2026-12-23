// The document of an Easel board (docs/easels.md): items in drawing order, and the operations on them.
// Pure, no DOM. Native code stores the document as text and checks only its outline, so everything read
// from disk goes through parseBoard.

export const PAPERS = ['graphite', 'paper', 'sand', 'night', 'moss'] as const;
export type Paper = typeof PAPERS[number];
export const COLORS = ['auto', 'red', 'orange', 'yellow', 'green', 'blue', 'violet'] as const;
export type Color = typeof COLORS[number];
export const WIDTHS = [2, 4, 9] as const;
export const TEXT_SIZES = [16, 24, 44] as const;

export type Point = { x: number; y: number };
export type Box = { x: number; y: number; w: number; h: number };
type Base = Box & { id: string };
/** Points are x, y pairs relative to the item's corner, in the size the item was drawn at (pw x ph). */
export type Stroke = Base & { type: 'stroke'; points: number[]; pw: number; ph: number; color: Color; width: number };
export type Shape = Base & { type: 'rect' | 'ellipse'; color: Color; width: number };
/** From one corner of the box to the opposite one; the flips say which. */
export type Arrow = Base & { type: 'arrow'; flipX: boolean; flipY: boolean; color: Color; width: number };
export type Text = Base & { type: 'text'; text: string; color: Color; size: number };
export type Picture = Base & { type: 'picture'; picture: string };
export type Link = Base & { type: 'link'; url: string };
/** A region of a web page as a picture (docs/easels.md): CSS pixels, |region| inside a |view| scrolled to |scroll|. */
/** Where the page's player was when the card went to sleep, in seconds. */
export type MediaPlace = { at: number; duration: number };
export type PageCard = Base & { type: 'page'; url: string; title: string; profile: string; picture: string; capturedAt: number; every: Every;
  view: { w: number; h: number }; scroll: Point; region: Box; media?: MediaPlace };
/** Minutes between a card's updates while its board is on screen; 0: only by hand. */
export const EVERY = [5, 15, 60, 0] as const;
export type Every = typeof EVERY[number];
export type Item = Stroke | Shape | Arrow | Text | Picture | Link | PageCard;
export type Board = { version: 1; paper: Paper; items: Item[] };
export type Camera = { x: number; y: number; zoom: number };

export const MIN_ZOOM = 0.1, MAX_ZOOM = 4, MAX_ITEMS = 5000, MIN_SIZE = 8;
export const LINK_SIZE = { w: 280, h: 64 };
/** The strip under a page card's picture: its title, when it was taken, and the way to the page. */
export const CARD_STRIP = 40;
const MAX_COORDINATE = 1e6, MAX_POINTS = 40000, MAX_TEXT = 20000;

export const emptyBoard = (): Board => ({ version: 1, paper: 'graphite', items: [] });
export const newId = () => crypto.randomUUID();

const record = (value: unknown): value is Record<string, unknown> => typeof value === 'object' && value !== null && !Array.isArray(value);
const coordinate = (value: unknown): value is number => typeof value === 'number' && Number.isFinite(value) && Math.abs(value) <= MAX_COORDINATE;
const oneOf = <T extends string | number>(values: readonly T[], value: unknown, fallback: T): T => values.includes(value as T) ? value as T : fallback;

/** An http(s) address as typed or pasted, or undefined. */
export function webAddress(text: string): string | undefined {
  const value = text.trim();
  if (!/^https?:\/\/\S+$/i.test(value) || value.length > 4096) return undefined;
  try { const url = new URL(value); return url.username || url.password ? undefined : url.href; } catch { return undefined; }
}
export function linkHost(url: string): string {
  try { return new URL(url).hostname.replace(/^www\./, ''); } catch { return url; }
}

function parseItem(value: unknown, seen: Set<string>): Item | undefined {
  if (!record(value)) return undefined;
  const { id, x, y, w, h } = value;
  if (typeof id !== 'string' || !id || id.length > 64 || seen.has(id)) return undefined;
  if (!coordinate(x) || !coordinate(y) || !coordinate(w) || !coordinate(h) || w < 0 || h < 0) return undefined;
  const base = { id, x, y, w, h };
  const color = oneOf(COLORS, value.color, 'auto');
  const width = typeof value.width === 'number' && value.width > 0 && value.width <= 64 ? value.width : WIDTHS[1];
  switch (value.type) {
    case 'stroke': {
      const { points, pw, ph } = value;
      if (!Array.isArray(points) || points.length < 2 || points.length % 2 || points.length > MAX_POINTS || !points.every(coordinate)) return undefined;
      if (!coordinate(pw) || !coordinate(ph) || pw < 0 || ph < 0) return undefined;
      return { ...base, type: 'stroke', points, pw, ph, color, width };
    }
    case 'rect': case 'ellipse': return { ...base, type: value.type, color, width };
    case 'arrow': return { ...base, type: 'arrow', flipX: value.flipX === true, flipY: value.flipY === true, color, width };
    case 'text':
      if (typeof value.text !== 'string' || !value.text.trim()) return undefined;
      return { ...base, type: 'text', text: value.text.slice(0, MAX_TEXT), color,
        size: typeof value.size === 'number' && value.size >= 8 && value.size <= 200 ? value.size : TEXT_SIZES[0] };
    case 'picture':
      return typeof value.picture === 'string' && /^[0-9a-f]{32}$/.test(value.picture) ? { ...base, type: 'picture', picture: value.picture } : undefined;
    case 'link': {
      const url = typeof value.url === 'string' ? webAddress(value.url) : undefined;
      return url ? { ...base, type: 'link', url } : undefined;
    }
    case 'page': return parseCard(value, base);
    default: return undefined;
  }
}

function parseCard(value: Record<string, unknown>, base: Base): PageCard | undefined {
  const { view, scroll, region, picture, profile, capturedAt, media } = value;
  const url = typeof value.url === 'string' ? webAddress(value.url) : undefined;
  const size = (n: unknown): n is number => coordinate(n) && n > 0, place = (n: unknown): n is number => coordinate(n) && n >= 0;
  if (!url || typeof picture !== 'string' || !/^[0-9a-f]{32}$/.test(picture) || typeof profile !== 'string' || !profile || !place0(capturedAt)) return undefined;
  if (!record(view) || !size(view.w) || !size(view.h) || !record(scroll) || !place(scroll.x) || !place(scroll.y)) return undefined;
  if (!record(region) || !place(region.x) || !place(region.y) || !size(region.w) || !size(region.h)) return undefined;
  return { ...base, type: 'page', url, picture, profile, capturedAt, every: oneOf(EVERY, value.every, value.auto === false ? 0 : 60), title: typeof value.title === 'string' ? value.title.slice(0, 300) : '',
    view: { w: view.w, h: view.h }, scroll: { x: scroll.x, y: scroll.y }, region: { x: region.x, y: region.y, w: region.w, h: region.h },
    ...(record(media) && size(media.at) && size(media.duration) && media.at < media.duration ? { media: { at: media.at, duration: media.duration } } : {}) };
}
const place0 = (value: unknown): value is number => typeof value === 'number' && Number.isFinite(value) && value >= 0;

const cardHeight = (region: Box, w: number) => w * region.h / region.w + CARD_STRIP;
/** A card left by the capture window (its JSON), centred on a point. Its id comes from the picture, so taking it twice
 *  adds it once; not the whole of it, as native code keeps every picture whose full id is in the document. */
export function arrivedCard(source: string, center: Point): PageCard | undefined {
  let value: unknown;
  try { value = JSON.parse(source); } catch { return undefined; }
  if (!record(value)) return undefined;
  const card = parseCard(value, { id: `card-${String(value.picture).slice(0, 24)}`, x: 0, y: 0, w: 1, h: 1 });
  if (!card) return undefined;
  const w = Math.min(640, Math.max(180, card.region.w)), h = cardHeight(card.region, w);
  return { ...card, x: center.x - w / 2, y: center.y - h / 2, w, h };
}

/** The card to bring up to date next: the longest overdue, counted from its picture or its last try. */
export function staleCard(items: readonly Item[], tried: ReadonlyMap<string, number>, now: number): PageCard | undefined {
  const late = (card: PageCard) => now - Math.max(card.capturedAt, tried.get(card.id) ?? 0) - card.every * 60_000;
  return items.filter((i): i is PageCard => i.type === 'page' && i.every > 0 && late(i) >= 0).sort((a, b) => late(b) - late(a))[0];
}

/** A saved document. Unreadable items are left out; an empty text is a new board. Throws if it is no board at all. */
export function parseBoard(source: string): Board {
  if (!source.trim()) return emptyBoard();
  const value: unknown = JSON.parse(source);
  if (!record(value) || value.version !== 1 || !Array.isArray(value.items)) throw new Error('Not an Easel document');
  const seen = new Set<string>();
  const items: Item[] = [];
  for (const raw of value.items.slice(0, MAX_ITEMS)) {
    const item = parseItem(raw, seen);
    if (item) { seen.add(item.id); items.push(item); }
  }
  return { version: 1, paper: oneOf(PAPERS, value.paper, 'graphite'), items };
}

export const clampZoom = (zoom: number) => Math.min(MAX_ZOOM, Math.max(MIN_ZOOM, zoom));
export const toBoard = (camera: Camera, p: Point): Point => ({ x: camera.x + p.x / camera.zoom, y: camera.y + p.y / camera.zoom });
/** Zoom around a point of the view: what is under it stays under it. */
export function zoomAt(camera: Camera, at: Point, zoom: number): Camera {
  const next = clampZoom(zoom), p = toBoard(camera, at);
  return { zoom: next, x: p.x - at.x / next, y: p.y - at.y / next };
}
export function bounds(boxes: readonly Box[]): Box | undefined {
  if (!boxes.length) return undefined;
  let left = Infinity, top = Infinity, right = -Infinity, bottom = -Infinity;
  for (const b of boxes) {
    left = Math.min(left, b.x); top = Math.min(top, b.y); right = Math.max(right, b.x + b.w); bottom = Math.max(bottom, b.y + b.h);
  }
  return { x: left, y: top, w: right - left, h: bottom - top };
}
/** The camera that shows |box| whole and centred, never closer than 100 %. */
export function fit(box: Box | undefined, view: { w: number; h: number }, margin = 100): Camera {
  if (!box) return { x: -view.w / 2, y: -view.h / 2, zoom: 1 };
  const zoom = clampZoom(Math.min(1, (view.w - margin * 2) / Math.max(1, box.w), (view.h - margin * 2) / Math.max(1, box.h)));
  return { zoom, x: box.x + box.w / 2 - view.w / 2 / zoom, y: box.y + box.h / 2 - view.h / 2 / zoom };
}
export const boxFrom = (a: Point, b: Point): Box => ({ x: Math.min(a.x, b.x), y: Math.min(a.y, b.y), w: Math.abs(a.x - b.x), h: Math.abs(a.y - b.y) });
export const touches = (a: Box, b: Box) => a.x <= b.x + b.w && b.x <= a.x + a.w && a.y <= b.y + b.h && b.y <= a.y + a.h;

/** A finished pen line as an item: thinned to points at least |step| apart, two decimals. */
export function strokeItem(path: readonly Point[], color: Color, width: number, step = 1.2): Stroke | undefined {
  if (!path.length) return undefined;
  const kept: Point[] = [path[0]];
  for (const p of path.slice(1)) {
    const last = kept[kept.length - 1];
    if (Math.hypot(p.x - last.x, p.y - last.y) >= step) kept.push(p);
  }
  const box = bounds(kept.slice(0, MAX_POINTS / 2).map(p => ({ ...p, w: 0, h: 0 })))!;
  const round = (n: number) => Math.round(n * 100) / 100;
  return { type: 'stroke', id: newId(), x: round(box.x), y: round(box.y), w: round(box.w), h: round(box.h), pw: round(box.w), ph: round(box.h), color, width,
    points: kept.slice(0, MAX_POINTS / 2).flatMap(p => [round(p.x - box.x), round(p.y - box.y)]) };
}
/** SVG path data of a stroke in its item's current size: a smooth line through the middles of its points. */
export function strokePath(item: Pick<Stroke, 'points' | 'pw' | 'ph' | 'w' | 'h'>): string {
  const sx = item.pw ? item.w / item.pw : 1, sy = item.ph ? item.h / item.ph : 1;
  const at = (i: number) => ({ x: item.points[i * 2] * sx, y: item.points[i * 2 + 1] * sy });
  const count = item.points.length / 2, f = (n: number) => String(Math.round(n * 100) / 100);
  const first = at(0);
  if (count === 1) return `M${f(first.x)} ${f(first.y)}l0.01 0`;
  let path = `M${f(first.x)} ${f(first.y)}`;
  for (let i = 1; i < count - 1; ++i) {
    const a = at(i), b = at(i + 1);
    path += `Q${f(a.x)} ${f(a.y)} ${f((a.x + b.x) / 2)} ${f((a.y + b.y) / 2)}`;
  }
  const last = at(count - 1);
  return `${path}L${f(last.x)} ${f(last.y)}`;
}
/** Shaft and head of an arrow inside its box. */
export function arrowPath(item: Pick<Arrow, 'w' | 'h' | 'flipX' | 'flipY' | 'width'>): string {
  const from = { x: item.flipX ? item.w : 0, y: item.flipY ? item.h : 0 }, to = { x: item.flipX ? 0 : item.w, y: item.flipY ? 0 : item.h };
  const angle = Math.atan2(to.y - from.y, to.x - from.x), head = Math.min(10 + item.width * 2.5, Math.hypot(item.w, item.h) * 0.6);
  const f = (n: number) => String(Math.round(n * 100) / 100);
  const wing = (turn: number) => `${f(to.x - head * Math.cos(angle + turn))} ${f(to.y - head * Math.sin(angle + turn))}`;
  return `M${f(from.x)} ${f(from.y)}L${f(to.x)} ${f(to.y)}M${wing(0.5)}L${f(to.x)} ${f(to.y)}L${wing(-0.5)}`;
}

export type Edit = (items: readonly Item[]) => Item[];
export const moveBy = (ids: ReadonlySet<string>, dx: number, dy: number): Edit => items =>
  items.map(item => ids.has(item.id) ? { ...item, x: item.x + dx, y: item.y + dy } : item);
export const remove = (ids: ReadonlySet<string>): Edit => items => items.filter(item => !ids.has(item.id));
export const toFront = (ids: ReadonlySet<string>): Edit => items => [...items.filter(i => !ids.has(i.id)), ...items.filter(i => ids.has(i.id))];
export const toBack = (ids: ReadonlySet<string>): Edit => items => [...items.filter(i => ids.has(i.id)), ...items.filter(i => !ids.has(i.id))];
/** Copies of the chosen items on top, a little lower and to the right. */
export function duplicated(items: readonly Item[], ids: ReadonlySet<string>, offset = 24): Item[] {
  return items.filter(item => ids.has(item.id)).map(item => ({ ...item, id: newId(), x: item.x + offset, y: item.y + offset }));
}
/** One item stretched by its lower right corner, in its own proportions unless |free| (Shift). Text always keeps
 *  them, as its letters grow with it; a link sets its own height, a page card follows its region. */
export function resized(item: Item, dx: number, dy: number, free = false): Item {
  if (item.type === 'link') return { ...item, w: Math.max(160, item.w + dx) };
  if (item.type === 'page') { const w = Math.max(180, item.w + dx); return { ...item, w, h: cardHeight(item.region, w) }; }
  if (free && item.type !== 'text') return { ...item, w: Math.max(MIN_SIZE, item.w + dx), h: Math.max(MIN_SIZE, item.h + dy) };
  // The pointer's place along the item's diagonal: works for a flat line too, where one side is 0.
  const along = 1 + (dx * item.w + dy * item.h) / Math.max(1, item.w ** 2 + item.h ** 2);
  const short = Math.min(item.w, item.h), least = MIN_SIZE / (short >= MIN_SIZE ? short : Math.max(MIN_SIZE, item.w, item.h));
  const scale = Math.max(least, along);
  if (item.type === 'text') {
    const size = Math.min(200, Math.max(8, item.size * scale)), used = size / item.size;
    return { ...item, size, w: item.w * used, h: item.h * used };
  }
  return { ...item, w: item.w * scale, h: item.h * scale };
}
/** Where a picture of this size lands: at its own size, but at most |limit| on its longer side. */
export function placedPicture(size: { w: number; h: number }, center: Point, limit = 640): Box {
  const scale = Math.min(1, limit / Math.max(size.w, size.h, 1));
  const w = Math.max(MIN_SIZE, size.w * scale), h = Math.max(MIN_SIZE, size.h * scale);
  return { x: center.x - w / 2, y: center.y - h / 2, w, h };
}

/** Undo: whole boards, which share their unchanged items. */
export type History = { past: Board[]; now: Board; future: Board[] };
const MAX_UNDO = 200;
export const startHistory = (board: Board): History => ({ past: [], now: board, future: [] });
export const commit = (history: History, board: Board): History =>
  board === history.now ? history : { past: [...history.past, history.now].slice(-MAX_UNDO), now: board, future: [] };
export const undo = ({ past, now, future }: History): History =>
  past.length ? { past: past.slice(0, -1), now: past[past.length - 1], future: [now, ...future] } : { past, now, future };
export const redo = ({ past, now, future }: History): History =>
  future.length ? { past: [...past, now], now: future[0], future: future.slice(1) } : { past, now, future };
/** A card's new picture, in every step of the history: an update is not something to undo. */
export function withCard(history: History, id: string, news: Pick<PageCard, 'picture' | 'title' | 'capturedAt' | 'media'>): History {
  const apply = (board: Board): Board => board.items.some(i => i.id === id && i.type === 'page')
    ? { ...board, items: board.items.map(i => i.id === id && i.type === 'page' ? { ...i, ...news } : i) } : board;
  return { past: history.past.map(apply), now: apply(history.now), future: history.future.map(apply) };
}
