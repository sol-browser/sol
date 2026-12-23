// Which texture a space shows: one of the procedural materials or scenes
// (texture-art.ts). The choice is kept per space in this device's UI storage;
// its strength is the theme's `noise` (the dial in the theme editor).
import { materials, scenes, type Material, type Scene } from './texture-art.ts';

export type Texture = Material | Scene;
export const textureKey = (space: string) => 'sol.texture.v1.' + space;

export function isScene(texture: Texture): texture is Scene {
  return (scenes as readonly string[]).includes(texture);
}

/** Unknown or older values (stripes, dots, grid, photos) fall back to grain. */
export function parseTexture(value: string | null): Texture {
  return [...materials, ...scenes].find(kind => kind === value) ?? 'grain';
}

/** A first pick on a theme without texture starts at a visible strength. */
export function startingStrength(texture: Texture) {
  return isScene(texture) ? 70 : 45;
}

export function saveTexture(space: string, texture: Texture) {
  const key = textureKey(space);
  if (texture === 'grain') localStorage.removeItem(key);
  else localStorage.setItem(key, texture);
  window.dispatchEvent(new CustomEvent('sol-texture', { detail: key }));
}

/** Calls |update| now and whenever this or another window changes the space's texture. */
export function watchTexture(space: string, update: (texture: Texture) => void) {
  const key = textureKey(space);
  const read = () => {
    let value = null;
    try { value = localStorage.getItem(key); } catch { /* Storage unavailable: grain. */ }
    update(parseTexture(value));
  };
  const storage = (event: StorageEvent) => { if (!event.key || event.key === key) read(); };
  const local = (event: Event) => { if ((event as CustomEvent).detail === key) read(); };
  window.addEventListener('storage', storage);
  window.addEventListener('sol-texture', local);
  read();
  return () => {
    window.removeEventListener('storage', storage);
    window.removeEventListener('sol-texture', local);
  };
}
