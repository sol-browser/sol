// Boost editor model (Zen's Boosts: named Boosts per site, one active). Native code
// (site/boost_store.cpp) turns a Boost into CSS and validates everything again; the font grid must
// stay in step with its kFonts table.
export type BoostLook = { hue: number; tint: number; hue2: number; tint2: number; brightness: number; contrast: number; saturation: number; dark: number;
  font: number; size: number; caps: number };
/** zapLabels[i] names zaps[i] (the element's own words, may be empty); labels never reach the CSS. Same for focus. */
export type Boost = { color: boolean; css: string; look: BoostLook; zaps: string[]; zapLabels: string[]; focus: string[]; focusLabels: string[] };
export type PickMode = 'zap' | 'focus' | 'css';
/** The edited Boost: |saved| is false for a new one until it changes something (Zen keeps it only then). */
export type BoostState = { host: string; id: string; name: string; saved: boolean; boost: Boost; picking: '' | PickMode; picked?: string; page: boolean; code: boolean };
export const NEUTRAL_LOOK: BoostLook = { hue: 0, tint: 0, hue2: 0, tint2: 0, brightness: 0, contrast: 0, saturation: 0, dark: 0, font: 0, size: 0, caps: 0 };
export const MAX_BOOST_CSS = 64 * 1024;
/** The font grid, four rows of five after Zen's editor: the font a slot is meant for, look-alikes, a generic family. */
export const FONTS: { label: string; stack: string }[] = [
  { label: 'Default', stack: 'inherit' },
  { label: 'System', stack: 'system-ui' },
  { label: 'Helvetica', stack: "'Helvetica Neue', 'Segoe UI', 'Noto Sans', 'Liberation Sans', sans-serif" },
  { label: 'Avenir', stack: "Avenir, Nunito, 'Century Gothic', 'URW Gothic', sans-serif" },
  { label: 'Futura', stack: "Futura, Jost, 'Century Gothic', 'Trebuchet MS', sans-serif" },
  { label: 'DIN', stack: "'DIN Alternate', Bahnschrift, 'Roboto Condensed', 'Arial Narrow', sans-serif" },
  { label: 'Rounded', stack: "'Arial Rounded MT Bold', 'Varela Round', Nunito, Verdana, sans-serif" },
  { label: 'Mono', stack: "'PT Mono', Consolas, 'DejaVu Sans Mono', 'Liberation Mono', monospace" },
  { label: 'Courier', stack: "Courier, 'Courier New', 'Liberation Mono', monospace" },
  { label: 'Times', stack: "'Times New Roman', 'Liberation Serif', Tinos, serif" },
  { label: 'Charter', stack: "Charter, 'Bitstream Charter', 'Charis SIL', Georgia, serif" },
  { label: 'Baskerville', stack: "Baskerville, 'Libre Baskerville', 'Book Antiqua', Georgia, serif" },
  { label: 'Garamond', stack: "'Hoefler Text', 'EB Garamond', Garamond, Cambria, serif" },
  { label: 'Palatino', stack: "Palatino, 'Palatino Linotype', 'Book Antiqua', P052, serif" },
  { label: 'Comic', stack: "Chalkboard, 'Comic Neue', 'Comic Sans MS', 'Segoe Print', cursive" },
  { label: 'Brush', stack: "SignPainter, 'Segoe Script', 'Brush Script MT', 'URW Chancery L', cursive" },
  { label: 'Script', stack: "'Snell Roundhand', 'Edwardian Script ITC', 'Monotype Corsiva', Z003, cursive" },
  { label: 'Papyrus', stack: "Papyrus, 'Segoe Script', cursive" },
  { label: 'Chancery', stack: "'Apple Chancery', 'Monotype Corsiva', 'URW Chancery L', Z003, cursive" },
  { label: 'Blackletter', stack: "Luminari, Algerian, 'Old English Text MT', Cinzel, fantasy" },
  { label: 'Symbols', stack: 'Wingdings, Dingbats, Symbola, fantasy' },
];
export const CASES = ['As is', 'UPPERCASE', 'lowercase', 'Title Case'] as const;
/** Zen's size button: each press goes to the next step (percent change of the page size). */
export const SIZES = [0, 10, 25, 50, -10] as const;
export const nextSize = (size: number) => SIZES[(Math.max(0, SIZES.indexOf(size as typeof SIZES[number])) + 1) % SIZES.length];
export const isNeutral = (look: BoostLook) => (Object.keys(NEUTRAL_LOOK) as (keyof BoostLook)[]).every(key => key === 'hue' || key === 'hue2' || !look[key]);
export const EMPTY_BOOST: Boost = { color: true, css: '', look: NEUTRAL_LOOK, zaps: [], zapLabels: [], focus: [], focusLabels: [] };
export const isEmpty = (boost: Boost) => !boost.css && isNeutral(boost.look) && !boost.zaps.length && !boost.focus.length;
export const hasColor = (look: BoostLook) => !!(look.tint || look.tint2 || look.dark || look.brightness || look.contrast || look.saturation);

const int = (value: unknown, min: number, max: number) => typeof value === 'number' && Number.isInteger(value) && value >= min && value <= max;
const RANGES: Record<keyof BoostLook, [number, number]> = { hue: [0, 359], tint: [0, 100], hue2: [0, 359], tint2: [0, 100], brightness: [-50, 50], contrast: [-50, 50],
  saturation: [-50, 50], dark: [0, 1], font: [0, FONTS.length - 1], size: [-30, 50], caps: [0, 3] };
export function parseLook(value: unknown): BoostLook {
  const v = value as Record<string, unknown> | null;
  if (typeof v !== 'object' || !v) throw new Error('Invalid Boost settings');
  const look = { ...NEUTRAL_LOOK };
  for (const key of Object.keys(RANGES) as (keyof BoostLook)[]) {
    if (!int(v[key], ...RANGES[key])) throw new Error('Invalid Boost settings');
    look[key] = v[key] as number;
  }
  return look;
}
const strings = (value: unknown, max: number) => Array.isArray(value) && value.length <= 100 && value.every(item => typeof item === 'string' && item.length <= max);
const labelsFor = (labels: unknown, picks: string[]) => picks.map((_, i) => Array.isArray(labels) && typeof labels[i] === 'string' ? (labels[i] as string).slice(0, 200) : '');
export function parseBoostState(raw: string): BoostState {
  const v = JSON.parse(raw) as Record<string, unknown>;
  const b = v.boost as Record<string, unknown> | undefined;
  if (typeof v.host !== 'string' || !/^[a-z0-9.-]{0,253}$/.test(v.host) || typeof v.id !== 'string' || !/^([0-9a-f]{16})?$/.test(v.id) ||
      typeof v.name !== 'string' || v.name.length > 200 || typeof v.saved !== 'boolean' || typeof v.page !== 'boolean' || typeof v.code !== 'boolean' ||
      !['', 'zap', 'focus', 'css'].includes(v.picking as string) || (v.picked !== undefined && (typeof v.picked !== 'string' || v.picked.length > 400)) ||
      typeof b !== 'object' || !b || typeof b.color !== 'boolean' || typeof b.css !== 'string' || b.css.length > MAX_BOOST_CSS ||
      !strings(b.zaps, 400) || !strings(b.focus, 400))
    throw new Error('Invalid Boost');
  // Labels are optional and only describe: anything odd becomes an empty label, one per pick.
  const zaps = b.zaps as string[], focus = b.focus as string[];
  return { host: v.host, id: v.id, name: v.name, saved: v.saved, page: v.page, code: v.code, picking: v.picking as BoostState['picking'],
    ...(typeof v.picked === 'string' ? { picked: v.picked } : {}),
    boost: { color: b.color, css: b.css, look: parseLook(b.look), zaps, zapLabels: labelsFor(b.zapLabels, zaps), focus, focusLabels: labelsFor(b.focusLabels, focus) } };
}

/** What the editor calls a picked element: its label, else the last step of its selector without positions. */
export function pickName(selector: string, label = ''): string {
  const own = label.replace(/\s+/g, ' ').trim();
  if (own) return own;
  const last = selector.split(' > ').pop()!.replace(/:nth-of-type\(\d+\)/g, '').trim();
  return last || selector;
}
/** The Boost without Zap |index| (its label goes with it). */
export const withoutZap = (boost: Boost, index: number): Boost =>
  ({ ...boost, zaps: boost.zaps.filter((_, i) => i !== index), zapLabels: boost.zapLabels.filter((_, i) => i !== index) });
/** Zen's shuffle: a random font, invert on or off, random sliders and a random colour with its accent. */
export function shuffled(look: BoostLook, random = Math.random): BoostLook {
  const hue = Math.floor(random() * 360), tint = 35 + Math.floor(random() * 50);
  const slider = () => Math.round((random() - .5) * 60);
  return { ...look, font: 1 + Math.floor(random() * (FONTS.length - 1)), dark: random() > .5 ? 1 : 0, brightness: slider(), contrast: slider(), saturation: slider(),
    hue, tint, hue2: (hue + 180) % 360, tint2: Math.max(30, Math.round(tint * .7)) };
}
/** The code editor's picker: the element's selector as an empty rule at the end of the CSS. */
export const withRule = (css: string, selector: string) => `${css.replace(/\s+$/, '')}${css.trim() ? '\n\n' : ''}${selector} {\n  \n}\n`;

/** Pad position (-1..1 on both axes from the centre): angle is the hue, distance the strength. */
export function dotPosition(look: Pick<BoostLook, 'hue' | 'tint'>) {
  const angle = look.hue * Math.PI / 180, radius = look.tint / 100;
  return { x: Math.sin(angle) * radius, y: -Math.cos(angle) * radius };
}
/** The accent (small dot) as hue/tint, for dotPosition. */
export const accentDot = (look: BoostLook) => ({ hue: look.hue2, tint: look.tint2 });
/**
 * The two dots always lie on one line through the centre, on opposite sides (complementary hues);
 * each keeps its own distance. Moving either dot turns the other to face it. A first tint gets an
 * accent at 70% of its strength (at least 30).
 */
export function moveDot(look: BoostLook, dot: 'tint' | 'accent', next: Pick<BoostLook, 'hue' | 'tint'>): Partial<BoostLook> {
  const opposite = (next.hue + 180) % 360;
  if (dot === 'accent') return { hue: opposite, hue2: next.hue, tint2: next.tint };
  return { ...next, hue2: opposite, tint2: look.tint2 || (next.tint ? Math.round(Math.max(30, next.tint * .7)) : 0) };
}
export function fromPadPoint(x: number, y: number): Pick<BoostLook, 'hue' | 'tint'> {
  const radius = Math.min(1, Math.hypot(x, y));
  const hue = (Math.round(Math.atan2(x, -y) * 180 / Math.PI) + 360) % 360;
  return { hue, tint: Math.round(radius * 100) };
}
/** CSS colour of the tint shown on the pad's dot. */
export const tintColor = (dot: Pick<BoostLook, 'hue' | 'tint'>) => dot.tint ? `hsl(${dot.hue} ${Math.max(35, dot.tint)}% 58%)` : '#c4c4c8';
