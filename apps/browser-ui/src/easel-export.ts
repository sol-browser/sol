import { arrowPath, bounds, CARD_STRIP, linkHost, strokePath, type Board, type Item, type Text } from './easel-model';
import { boardPdf } from './easel-pdf';

/** The largest side of an exported picture, below Chromium's canvas limits. */
const MAX_SIDE = 8000, MARGIN = 48;
const TEXT_FONT = '"Segoe UI Variable Text", "Segoe UI", system-ui, sans-serif';
const LINE_HEIGHT = 1.35;  // As .easel-text in easel.css.

function textLines(context: CanvasRenderingContext2D, item: Text): string[] {
  const lines: string[] = [];
  for (const paragraph of item.text.split('\n')) {
    let line = '';
    // One pixel of slack: the item's width was rounded from this same text.
    for (const word of paragraph.split(/(?<=\s)/)) {
      if (line && context.measureText((line + word).trimEnd()).width > item.w + 1) { lines.push(line); line = word; } else line += word;
    }
    lines.push(line);
  }
  return lines;
}

async function loaded(source: string): Promise<HTMLImageElement | undefined> {
  const image = new Image();
  image.src = source;
  try { await image.decode(); return image; } catch { return undefined; }
}

function draw(context: CanvasRenderingContext2D, item: Item, color: (name: string) => string, picture?: HTMLImageElement) {
  context.save();
  context.translate(item.x, item.y);
  context.lineCap = context.lineJoin = 'round';
  if (item.type !== 'picture' && item.type !== 'link' && item.type !== 'page') {
    context.strokeStyle = context.fillStyle = color(item.color);
    if (item.type !== 'text') context.lineWidth = item.width;
  }
  switch (item.type) {
    case 'stroke': context.stroke(new Path2D(strokePath(item))); break;
    case 'arrow': context.stroke(new Path2D(arrowPath(item))); break;
    case 'rect': context.beginPath(); context.roundRect(0, 0, item.w, item.h, 6); context.stroke(); break;
    case 'ellipse': context.beginPath(); context.ellipse(item.w / 2, item.h / 2, item.w / 2, item.h / 2, 0, 0, Math.PI * 2); context.stroke(); break;
    case 'picture': if (picture) context.drawImage(picture, 0, 0, item.w, item.h); break;
    case 'text':
      context.font = `${item.size}px ${TEXT_FONT}`; context.textBaseline = 'middle';
      textLines(context, item).forEach((line, i) => context.fillText(line, 0, (i + 0.5) * item.size * LINE_HEIGHT));
      break;
    case 'page':
      context.beginPath(); context.roundRect(0, 0, item.w, item.h, 12); context.fillStyle = color('panel'); context.fill(); context.clip();
      if (picture) context.drawImage(picture, 0, 0, item.w, item.h - CARD_STRIP);
      context.textBaseline = 'middle'; context.fillStyle = color('text'); context.font = `600 13px ${TEXT_FONT}`;
      context.fillText(item.title || linkHost(item.url), 14, item.h - CARD_STRIP / 2);
      break;
    case 'link':
      context.fillStyle = color('panel'); context.beginPath(); context.roundRect(0, 0, item.w, item.h, 12); context.fill();
      context.beginPath(); context.rect(0, 0, item.w - 12, item.h); context.clip();
      context.textBaseline = 'middle'; context.fillStyle = color('text'); context.font = `600 14px ${TEXT_FONT}`;
      context.fillText(linkHost(item.url), 16, item.h / 2 - 9);
      context.fillStyle = color('muted'); context.font = `12px ${TEXT_FONT}`; context.fillText(item.url, 16, item.h / 2 + 11);
      break;
  }
  context.restore();
}

export type ExportKind = 'png' | 'pdf';
/** The whole board as a file, or undefined when it is empty. Colors come from |root|'s CSS variables. */
export async function boardFile(kind: ExportKind, board: Board, pictureUrl: (id: string) => string, root: HTMLElement): Promise<Blob | undefined> {
  const area = bounds(board.items);
  if (!area) return undefined;
  const width = area.w + MARGIN * 2, height = area.h + MARGIN * 2;
  const scale = Math.min(2, MAX_SIDE / width, MAX_SIDE / height);
  const canvas = document.createElement('canvas');
  canvas.width = Math.max(1, Math.round(width * scale)); canvas.height = Math.max(1, Math.round(height * scale));
  const context = canvas.getContext('2d', { alpha: false });  // boardPdf takes only an opaque picture.
  if (!context) return undefined;
  const style = getComputedStyle(root);
  const color = (name: string) => style.getPropertyValue(`--easel-${name === 'auto' ? 'text' : name}`).trim();
  context.fillStyle = color('paper'); context.fillRect(0, 0, canvas.width, canvas.height);
  context.scale(scale, scale); context.translate(MARGIN - area.x, MARGIN - area.y);
  const pictures = new Map<string, HTMLImageElement>();
  for (const item of board.items) if ((item.type === 'picture' || item.type === 'page') && !pictures.has(item.picture)) {
    const image = await loaded(pictureUrl(item.picture));
    if (image) pictures.set(item.picture, image);
  }
  for (const item of board.items) draw(context, item, color, item.type === 'picture' || item.type === 'page' ? pictures.get(item.picture) : undefined);
  const png = await new Promise<Blob | null>(resolve => canvas.toBlob(resolve));
  if (!png) throw new Error('Could not draw the board');
  if (kind === 'png') return png;
  const links = board.items.flatMap(item => item.type === 'link' || item.type === 'page'
    ? [{ x: item.x - area.x + MARGIN, y: item.y - area.y + MARGIN, w: item.w, h: item.h, url: item.url }] : []);
  return new Blob([boardPdf(new Uint8Array(await png.arrayBuffer()), { w: width, h: height }, links)], { type: 'application/pdf' });
}
