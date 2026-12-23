// Small previews for the theme editor's texture buttons: each texture over a
// neutral stone base with the blend the window uses, drawn at twice the button
// size for HiDPI. Gray art is cached; cosmos and aurora follow the hue.
import { MATERIAL_TILE, materialCanvas, materials, preview, sceneBlend, sceneCanvas, scenes, SCENE_WIDTH, type Material, type Scene } from './texture-art';
import type { Texture } from './theme-texture';

// Swatch sizes in CSS pixels: six materials or five pictures in one row.
export const PREVIEW = { material: [44, 44], scene: [54, 44] } as const;
const MAGNIFY: Record<Material, number> = { grain: 2, sand: 2, linen: 1.6, denim: 1.8, tweed: 1.6, paper: 1.3 };
const tiles = new Map<Material, HTMLCanvasElement>();
const reliefs = new Map<Scene, HTMLCanvasElement>();

function sceneArt(kind: Scene, hue: number, dark: boolean) {
  const [w, h] = PREVIEW.scene;
  // Cosmos is a tile: show a larger part of it than one scaled-down tile.
  if (kind === 'cosmos') return sceneCanvas(kind, hue, dark, SCENE_WIDTH * .14);
  if (kind === 'aurora') return sceneCanvas(kind, hue, dark, w * 4, h * 4);
  let art = reliefs.get(kind);
  if (!art) reliefs.set(kind, art = sceneCanvas(kind, hue, dark, w * 4, h * 4));
  return art;
}

export function texturePreviews(hue: number, dark: boolean): Record<Texture, string> {
  const result = {} as Record<Texture, string>;
  const [mw, mh] = PREVIEW.material, [sw, sh] = PREVIEW.scene;
  for (const kind of materials) {
    let tile = tiles.get(kind);
    if (!tile) tiles.set(kind, tile = materialCanvas(kind, 2));
    // Magnified, so a weave or a grain shows in a chip this small.
    result[kind] = preview(tile, 'overlay', dark, mw * 2, mh * 2, MATERIAL_TILE[kind] * 2 * MAGNIFY[kind], 1.4);
  }
  // Light colored over a light palette (cosmos, aurora) is faint in a chip.
  for (const kind of scenes) {
    const passes = !dark && (kind === 'cosmos' || kind === 'aurora') ? 2 : 1.2;
    result[kind] = preview(sceneArt(kind, hue, dark), sceneBlend(kind, dark), dark, sw * 2, sh * 2, 0, passes);
  }
  return result;
}
