import type { Theme } from '../../../packages/browser-contracts/src';
import { themeVariables } from './theme-model';
import { watchTexture, isScene, type Texture } from './theme-texture';
import { cachedArt, storeArt } from './texture-cache';
import { MATERIAL_TILE, SCENE_HEIGHT, SCENE_WIDTH, canvasBlob, materialCanvas, sceneBlend, sceneCanvas, type Material, type SceneBlend } from './texture-art';

// The window's themed backgrounds. A palette is a gradient, which CSS cannot
// transition, so on a space switch the old background is laid over the new one
// (their ::before, style.css) and faded out.
const SURFACES = '.workspace, .peek-root';
const BLEND_MS = 450;
function holdBackgrounds(): () => void {
  if (matchMedia('(prefers-reduced-motion: reduce)').matches) return () => undefined;
  const held = [...document.querySelectorAll<HTMLElement>(SURFACES)].map(element => {
    const style = getComputedStyle(element);
    // Every layer property: a palette's field image is stretched (100% 100%, no-repeat).
    return { element, layers: { image: style.backgroundImage, color: style.backgroundColor, size: style.backgroundSize,
      position: style.backgroundPosition, repeat: style.backgroundRepeat, blend: style.backgroundBlendMode } };
  });
  return () => {
    for (const { element, layers } of held) {
      if (!element.isConnected) continue;
      for (const [name, value] of Object.entries(layers)) element.style.setProperty(`--theme-previous-${name}`, value);
      element.animate([{ opacity: 1 }, { opacity: 0 }], { duration: BLEND_MS, easing: 'ease', pseudoElement: '::before' });
    }
  };
}

let applied = '';
let appliedSpace = '';

// Textures (texture-art.ts) are generated once per document and kept as blob
// URLs; the theme's `noise` sets their strength through -webkit-cross-fade.
// Materials and relief scenes are gray, so only cosmos and aurora depend on
// the hue and on light or dark.
type Art = { key: string; kind: Texture; url: string; width: number; height: number; blend: SceneBlend };
const CLEAR = 'url("data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7")';
const GAIN: Record<Texture, number> = { grain: .55, sand: .6, linen: .55, denim: .6, tweed: .6, paper: .6,
  cosmos: 1, aurora: .9, dunes: .8, silk: .8, peaks: 1 };
const tinted = (texture: Texture) => texture === 'cosmos' || texture === 'aurora';
let texture: Texture = 'grain';
let strength = 0, hue = 270, dark = false;
let shown: Art | undefined;
let revision = 0, hueTimer = 0;
const cache = new Map<string, Promise<Art>>();

const pixelRatio = () => Math.min(3, Math.max(1, Math.round(devicePixelRatio * 4) / 4));
function artKey(kind: Texture) {
  if (!isScene(kind)) return `${kind}@${pixelRatio()}`;
  return tinted(kind) ? `${kind}:${Math.round(hue)}:${dark}` : kind;
}
async function generate(key: string, kind: Texture, tint: number, night: boolean): Promise<Art> {
  // Yield first: a space switch paints its palette before the texture is drawn.
  await new Promise(resolve => setTimeout(resolve));
  if (!isScene(kind)) {
    const url = URL.createObjectURL(await canvasBlob(materialCanvas(kind as Material, pixelRatio())));
    return { key, kind, url, width: MATERIAL_TILE[kind as Material], height: MATERIAL_TILE[kind as Material], blend: 'overlay' };
  }
  // Cosmos is a 1280 x 1024 CSS-pixel tile; other scenes are soft, so
  // 1920 px is enough even where the screen is wider.
  const scale = Math.min(1.5, pixelRatio());
  const width = kind === 'cosmos' ? Math.round(SCENE_WIDTH * scale) : Math.min(1920, Math.max(SCENE_WIDTH, Math.round(screen.width * devicePixelRatio)));
  const height = Math.round(width * SCENE_HEIGHT / SCENE_WIDTH);
  const stored = `${key}@${width}`;
  let blob = await cachedArt(stored);
  if (!blob) {
    blob = await canvasBlob(sceneCanvas(kind, tint, night, width, height), 'image/webp');
    void storeArt(stored, blob);
  }
  const url = URL.createObjectURL(blob);
  return kind === 'cosmos' ? { key, kind, url, width: 1280, height: 1024, blend: sceneBlend(kind, night) }
    : { key, kind, url, width, height, blend: sceneBlend(kind, night) };
}
function artFor(kind: Texture): Promise<Art> {
  const key = artKey(kind);
  let art = cache.get(key);
  if (art) cache.delete(key);
  else {
    art = generate(key, kind, hue, dark);
    art.catch(() => { if (cache.get(key) === art) cache.delete(key); });
  }
  cache.set(key, art);
  // Keep a few; an evicted URL may still be fading out, so revoke it later.
  for (const [old, entry] of cache) {
    if (cache.size <= 6) break;
    cache.delete(old);
    void entry.then(({ url }) => setTimeout(() => URL.revokeObjectURL(url), 2000)).catch(() => undefined);
  }
  return art;
}
function show(art: Art | undefined) {
  const root = document.documentElement, style = root.style;
  if (!art || !strength) {
    style.setProperty('--theme-grain', 'none');
    root.removeAttribute('data-scene');
    return;
  }
  const fade = `-webkit-cross-fade(${CLEAR}, url("${art.url}"), ${(strength / 100 * GAIN[art.kind]).toFixed(3)})`;
  style.setProperty('--texture-blend', art.blend);
  if (isScene(art.kind) && art.kind !== 'cosmos') {
    // One picture covers the window; style.css computes the crop ([data-scene]).
    style.setProperty('--scene-aspect', String(art.width / art.height));
    style.setProperty('--theme-grain', `${fade} center / cover no-repeat`);
    root.setAttribute('data-scene', '');
  } else {
    root.removeAttribute('data-scene');
    style.setProperty('--theme-grain', `${fade} 0 0 / ${art.width}px ${art.height}px`);
    style.setProperty('--texture-size', `${art.width}px ${art.height}px`);
  }
}
function paintTexture() {
  clearTimeout(hueTimer);
  if (!strength) { show(undefined); return; }
  const kind = texture, key = artKey(kind);
  const load = () => {
    const mine = ++revision;
    artFor(kind).then(art => {
      if (mine !== revision) return;
      shown = art;
      show(art);
    }, () => { if (mine === revision) show(undefined); });
  };
  // Until the new texture is ready the previous one stays (no flash). Only the
  // hue moved on a tinted scene: redraw once the editor's dial rests.
  show(shown);
  if (shown?.key === key) return;
  if (shown?.kind === kind && tinted(kind) && shown.blend === sceneBlend(kind, dark)) hueTimer = window.setTimeout(load, 160);
  else load();
}
let stopWatching: (()=>void) | undefined;
/** The theme editor's choice, shown here before (or without) a stored space. */
export function previewTexture(value: Texture) {
  texture = value;
  paintTexture();
}
/** Applies the shell theme to this document (every UI window calls it). Colours blend to
 *  the new theme (style.css); |animate| false jumps (a popup about to show). |space|, from
 *  windows that show a space, makes a switch to another space cross-fade the background. */
export function applyTheme(theme: Theme | undefined, animate = true, space = '') {
  // Before the first native snapshot the document already has the theme from
  // sol://ui/theme.css; applying a default here would flash it.
  if (!theme) return;
  const value = theme;
  const key = JSON.stringify(value);
  const switched = !!space && !!appliedSpace && space !== appliedSpace;
  const changedSpace = !!space && space !== appliedSpace;
  if (key === applied && !changedSpace) return;
  applied = key;
  const blend = animate && switched ? holdBackgrounds() : undefined;
  hue = value.hue;
  dark = value.dark;
  strength = value.noise;
  if (changedSpace) {
    stopWatching?.();
    appliedSpace = space;
    stopWatching = watchTexture(space, previewTexture);
  }
  const root = document.documentElement;
  const variables = themeVariables(value);
  for (const name of ['--theme-palette-fill','--theme-palette-gradient','--theme-palette-base','--theme-palette-material-alpha'])
    // Override startup theme.css too: removal would reveal its old palette.
    if (!(name in variables)) root.style.setProperty(name,'initial');
  // The hue animates (style.css @property): go the short way round the wheel (350 -> 10 via 360).
  const current = Number.parseFloat(root.style.getPropertyValue('--theme-hue'));
  if (Number.isFinite(current)) {
    const hue = value.hue + 360 * Math.round((current - value.hue) / 360);
    variables['--theme-hue'] = String(hue);
  }
  if (!animate) root.style.transition = 'none';
  for (const [name, css] of Object.entries(variables)) root.style.setProperty(name, css);
  if (!animate) { getComputedStyle(root).getPropertyValue('--theme-hue'); root.style.transition = ''; }
  paintTexture();
  root.dataset.theme = value.dark ? 'dark' : 'light';
  blend?.();
}

/** The user's tint opacity over Mica/Acrylic (percent); without one, style.css keeps each material's default. */
export function applyBackdropTint(percent: number | undefined) {
  const root = document.documentElement.style;
  if (percent === undefined) root.removeProperty('--backdrop-tint');
  else root.setProperty('--backdrop-tint', String(percent / 100));
}
