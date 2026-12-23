// Procedural theme textures (docs/theme.md#textures-materials-and-scenes-2026-12-20). Nothing here is a
// shipped image: materials and scenes are drawn from fixed seeds, so every UI
// window (main, floating sidebar, popovers, welcome) paints the same picture.
//
// Materials are seamless gray tiles centered on 50% gray for `overlay`: they
// add light and shade without shifting the palette's average brightness.
// Scenes cover the whole window. Light scenes (dunes, silk, peaks) are gray
// light maps for `overlay` too, lit like objects (cast shadows, sheen, mist)
// rather than embossed; aurora is colored light for `screen` on dark themes
// and soft tints for `multiply` on light ones.
import { cosmosTile } from './cosmos.ts';

export const materials = ['grain', 'sand', 'linen', 'denim', 'tweed', 'paper'] as const;
export const scenes = ['cosmos', 'aurora', 'dunes', 'silk', 'peaks'] as const;
export type Material = typeof materials[number];
export type Scene = typeof scenes[number];

type Random = () => number;
export function seeded(seed: number): Random {
  let state = seed >>> 0;
  return () => {
    state = (state + 0x6d2b79f5) >>> 0;
    let t = Math.imul(state ^ (state >>> 15), 1 | state);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

const smooth = (t: number) => t * t * (3 - 2 * t);
const lerp = (a: number, b: number, t: number) => a + (b - a) * t;
const wrap = (i: number, n: number) => ((i % n) + n) % n;

/** Value noise on a lattice that repeats every |px| by |py| cells, in [0, 1]. */
export function lattice(random: Random, px: number, py = px) {
  const grid = Float32Array.from({ length: px * py }, random);
  return (x: number, y: number) => {
    const i = Math.floor(x), j = Math.floor(y);
    const fx = smooth(x - i), fy = smooth(y - j);
    const at = (a: number, b: number) => grid[wrap(a, px) + px * wrap(b, py)];
    return lerp(lerp(at(i, j), at(i + 1, j), fx), lerp(at(i, j + 1), at(i + 1, j + 1), fx), fy);
  };
}

/** Gradient (Perlin) noise repeating every |px| by |py| cells, about [-0.7, 0.7].
 *  Its quintic fade keeps slopes smooth, so lighting a height field built
 *  from it shows no lattice creases the way value noise does. */
function perlin(random: Random, px: number, py = px) {
  const angles = Float32Array.from({ length: px * py }, () => random() * Math.PI * 2);
  const gx = angles.map(Math.cos), gy = angles.map(Math.sin);
  const fade = (t: number) => t * t * t * (t * (t * 6 - 15) + 10);
  return (x: number, y: number) => {
    const i = Math.floor(x), j = Math.floor(y), fx = x - i, fy = y - j;
    const dot = (a: number, b: number, dx: number, dy: number) => {
      const k = wrap(a, px) + px * wrap(b, py);
      return gx[k] * dx + gy[k] * dy;
    };
    const u = fade(fx), v = fade(fy);
    return lerp(lerp(dot(i, j, fx, fy), dot(i + 1, j, fx - 1, fy), u), lerp(dot(i, j + 1, fx, fy - 1), dot(i + 1, j + 1, fx - 1, fy - 1), u), v);
  };
}

/** Seamless fractal gradient noise over the unit square. */
function fbmGradient(random: Random, base: number, octaves: number) {
  const layers = Array.from({ length: octaves }, (_, k) => perlin(random, base << k));
  return (u: number, v: number) => {
    let sum = 0, weight = 0, amplitude = 1;
    layers.forEach((layer, k) => {
      const period = base << k;
      sum += amplitude * layer(u * period, v * period);
      weight += amplitude;
      amplitude *= .5;
    });
    return sum / weight;
  };
}

/** Lambert light on a seamless height field (heights in CSS pixels). */
function litTile(heights: Float32Array, size: number, ratio: number, light: readonly [number, number, number]) {
  const norm = Math.hypot(...light), [lx, ly, lz] = light.map(value => value / norm);
  const shade = new Float32Array(size * size);
  for (let y = 0; y < size; y++) for (let x = 0; x < size; x++) {
    const at = (a: number, b: number) => heights[wrap(a, size) + size * wrap(b, size)];
    const dx = (at(x + 1, y) - at(x - 1, y)) * ratio / 2, dy = (at(x, y + 1) - at(x, y - 1)) * ratio / 2;
    shade[y * size + x] = (-dx * lx - dy * ly + lz) / Math.hypot(dx, dy, 1);
  }
  return shade;
}

/** Writes |values| as gray around 128 with standard deviation |sigma|. */
function grayImage(values: Float32Array, width: number, height: number, sigma: number) {
  let mean = 0;
  for (const value of values) mean += value;
  mean /= values.length;
  let variance = 0;
  for (const value of values) variance += (value - mean) ** 2;
  const scale = sigma / Math.max(1e-6, Math.sqrt(variance / values.length));
  const image = new ImageData(width, height);
  for (let i = 0; i < values.length; i++) {
    const gray = 128 + (values[i] - mean) * scale;
    image.data[i * 4] = image.data[i * 4 + 1] = image.data[i * 4 + 2] = gray;
    image.data[i * 4 + 3] = 255;
  }
  return image;
}

function canvas(width: number, height: number) {
  const element = document.createElement('canvas');
  element.width = Math.max(1, Math.round(width));
  element.height = Math.max(1, Math.round(height));
  const context = element.getContext('2d', { willReadFrequently: true });
  if (!context) throw new Error('Canvas unavailable');
  return { element, context };
}

/** Offsets at which a stroke reaching |reach| around (x, y) must also be
 *  drawn so that it continues across the tile's edges. */
function copies(x: number, y: number, reach: number, size: number) {
  const along = (value: number) => [0, ...(value < reach ? [size] : []), ...(value > size - reach ? [-size] : [])];
  return along(x).flatMap(dx => along(y).map(dy => [dx, dy] as const));
}

// Tile sizes in CSS pixels. Each is drawn at the display's pixel ratio, so
// fibers and grains stay one device pixel sharp on HiDPI screens.
export const MATERIAL_TILE: Record<Material, number> = { grain: 160, sand: 128, linen: 96, denim: 96, tweed: 96, paper: 256 };
const MATERIAL_SIGMA: Record<Material, number> = { grain: 52, sand: 36, linen: 42, denim: 40, tweed: 34, paper: 28 };

export function materialCanvas(kind: Material, ratio = 1): HTMLCanvasElement {
  const tile = MATERIAL_TILE[kind];
  const size = Math.round(tile * ratio);
  const { element, context } = canvas(size, size);
  const random = seeded(0x5017 + materials.indexOf(kind) * 7919);
  const values = new Float32Array(size * size);
  const each = (fn: (x: number, y: number) => number) => {
    for (let y = 0; y < size; y++) for (let x = 0; x < size; x++) values[y * size + x] = fn(x / ratio, y / ratio);
  };
  switch (kind) {
    case 'grain':
      // Triangular noise per device pixel: the classic film grain.
      each(() => random() + random() - 1);
      break;
    case 'sand': {
      // Packed grains about two CSS pixels across, each a small dome lit from
      // the upper left with a tone of its own; a few are glassy quartz or dark
      // mineral specks. Lit relief rather than flat noise is what makes it
      // read as a surface you could touch.
      const cells = 60, cell = tile / cells, count = cells * cells;
      const gx = Float32Array.from({ length: count }, random), gy = Float32Array.from({ length: count }, random);
      const radius = Float32Array.from({ length: count }, () => .72 + random() * .4);
      const tone = Float32Array.from({ length: count }, () => {
        const r = random();
        return r > .97 ? 1.5 : r < .04 ? -1.3 : (random() - .5) * .7;
      });
      const heights = new Float32Array(size * size), tones = new Float32Array(size * size);
      for (let y = 0; y < size; y++) for (let x = 0; x < size; x++) {
        const u = x / ratio / cell, v = y / ratio / cell, ci = Math.floor(u), cj = Math.floor(v);
        let best = Infinity, nearest = 0;
        for (let dj = -1; dj <= 1; dj++) for (let di = -1; di <= 1; di++) {
          const k = wrap(ci + di, cells) + cells * wrap(cj + dj, cells);
          const dx = ci + di + gx[k] - u, dy = cj + dj + gy[k] - v;
          const d = (dx * dx + dy * dy) / (radius[k] * radius[k]);
          if (d < best) { best = d; nearest = k; }
        }
        heights[y * size + x] = Math.sqrt(Math.max(0, 1 - best)) * cell * radius[nearest] * .8;
        tones[y * size + x] = tone[nearest];
      }
      const shade = litTile(heights, size, ratio, [-.55, -.6, .6]);
      for (let i = 0; i < values.length; i++) values[i] = shade[i] + tones[i] * .22 + (random() - .5) * .1;
      break;
    }
    case 'linen': {
      // Seen from arm's length a weave is not a checkerboard: it is fine
      // crossing threads of uneven thickness. Every row and column of one CSS
      // pixel gets its own tone, with slubs (thick spots) along its length.
      const rows = Float32Array.from({ length: tile }, () => random() - .5);
      const columns = Float32Array.from({ length: tile }, () => random() - .5);
      const along = lattice(random, 16, tile), across = lattice(random, 16, tile);
      each((x, y) => {
        const i = Math.floor(x), j = Math.floor(y);
        const weft = rows[j] * .55 + Math.max(0, along(x / tile * 16, j) - .72) * 1.8;
        const warp = columns[i] * .55 + Math.max(0, across(y / tile * 16, i) - .72) * 1.8;
        return weft + warp + (random() - .5) * .45;
      });
      break;
    }
    case 'denim': {
      // 3/1 twill: fine ribs climbing to the right at about 63 degrees, faint
      // vertical streaks from uneven warp yarn, pale weft between the ribs.
      const pitch = 4, streaks = lattice(random, tile, 4);
      each((x, y) => {
        const rib = .5 + .5 * Math.cos(2 * Math.PI * (2 * x + y) / pitch);
        const weft = random() > .94 ? .6 : 0;
        return rib ** 1.6 * 1.3 + (streaks(x, y / tile * 4) - .5) * .5 + weft * (1 - rib) + (random() - .5) * .3;
      });
      break;
    }
    case 'tweed': {
      // A faint herringbone under coarse flecks of differently dyed fibers.
      const band = 12, pitch = 4;
      each((x, y) => {
        const k = Math.floor(x / band), direction = k % 2 ? -1 : 1;
        const line = .5 + .5 * Math.cos(2 * Math.PI * (y + direction * (x - k * band)) / pitch);
        return line * .7 + (random() - .5) * .9;
      });
      break;
    }
    case 'paper': {
      // Cold-pressed watercolor paper: an irregular tooth of soft bumps a few
      // pixels wide under a low light, over the faint cloudiness of the pulp.
      const tooth = fbmGradient(random, 22, 3), pulp = fbmGradient(random, 3, 3);
      const heights = new Float32Array(size * size), clouds = new Float32Array(size * size);
      for (let y = 0; y < size; y++) for (let x = 0; x < size; x++) {
        const u = x / size, v = y / size, t = tooth(u, v);
        // Squaring the peaks flattens the hollows, as pressing does.
        heights[y * size + x] = (t + .35 * Math.max(0, t) ** 2) * 9;
        clouds[y * size + x] = pulp(u, v);
      }
      const shade = litTile(heights, size, ratio, [-.5, -.65, .55]);
      for (let i = 0; i < values.length; i++) values[i] = shade[i] + clouds[i] * .5 + (random() - .5) * .06;
      break;
    }
  }
  context.putImageData(grayImage(values, size, size, MATERIAL_SIGMA[kind]), 0, 0);
  if (kind === 'tweed') {
    const fibers = Array.from({ length: 700 }, () => ({
      x: random() * tile, y: random() * tile, angle: random() * Math.PI * 2,
      length: 2 + random() * 5, bend: random() - .5, width: .6 + random() * .7,
      light: random() < .5, alpha: .18 + random() * .3,
    }));
    context.scale(ratio, ratio);
    context.lineCap = 'round';
    for (const f of fibers) {
      const dx = Math.cos(f.angle) * f.length / 2, dy = Math.sin(f.angle) * f.length / 2;
      context.strokeStyle = f.light ? `rgb(255 255 255 / ${f.alpha})` : `rgb(0 0 0 / ${f.alpha})`;
      context.lineWidth = f.width;
      context.beginPath();
      for (const [ox, oy] of copies(f.x, f.y, f.length / 2 + Math.abs(f.bend) + 2, tile)) {
        context.moveTo(f.x + ox - dx, f.y + oy - dy);
        context.quadraticCurveTo(f.x + ox - dy * f.bend / f.length, f.y + oy + dx * f.bend / f.length, f.x + ox + dx, f.y + oy + dy);
      }
      context.stroke();
    }
  }
  return element;
}

// Scenes are designed on a 1600 x 1000 field and scaled to the requested size.
export const SCENE_WIDTH = 1600, SCENE_HEIGHT = 1000;
export type SceneBlend = 'overlay' | 'screen' | 'multiply';
export function sceneBlend(kind: Scene, dark: boolean): SceneBlend {
  return kind === 'cosmos' || kind === 'aurora' ? (dark ? 'screen' : 'multiply') : 'overlay';
}

/** Breaks up 8-bit banding in smooth gradients: a faint seeded noise tile,
 *  laid over on the GPU instead of touching every pixel in script. */
let noiseTile: HTMLCanvasElement | undefined;
function dither(context: CanvasRenderingContext2D, width: number, height: number, amount: number) {
  if (!noiseTile) {
    const random = seeded(0xd17e), size = 128;
    const tile = canvas(size, size);
    const image = new ImageData(size, size);
    for (let i = 0; i < image.data.length; i += 4) {
      image.data[i] = image.data[i + 1] = image.data[i + 2] = random() * 255;
      image.data[i + 3] = 255;
    }
    tile.context.putImageData(image, 0, 0);
    noiseTile = tile.element;
  }
  const pattern = context.createPattern(noiseTile, 'repeat');
  if (!pattern) return;
  context.save();
  context.setTransform(1, 0, 0, 1, 0, 0);
  context.globalAlpha = amount / 255;
  context.fillStyle = pattern;
  context.fillRect(0, 0, width, height);
  context.restore();
}

/** A light scene is computed on a grid at most 800 px wide, in scene units
 *  (1600 x 1000), and scaled up: it is smooth, and canvas scaling
 *  interpolates it without visible steps. */
function sceneGrid(width: number, height: number) {
  const w = Math.min(800, Math.round(width)), h = Math.max(1, Math.round(w * height / width));
  return { w, h, sx: SCENE_WIDTH / w, sy: SCENE_HEIGHT / h };
}

function sceneFromValues(width: number, height: number, values: Float32Array, w: number, h: number, gain: number) {
  const { element, context } = canvas(width, height);
  const shaded = canvas(w, h);
  shaded.context.putImageData(grayImage(values, w, h, gain), 0, 0);
  context.imageSmoothingQuality = 'high';
  context.drawImage(shaded.element, 0, 0, element.width, element.height);
  dither(context, element.width, element.height, 3);
  return element;
}

function heightField(w: number, h: number, sx: number, sy: number, shape: (x: number, y: number) => number) {
  const field = new Float32Array(w * h);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) field[y * w + x] = shape(x * sx, y * sy);
  return field;
}

/** Height slopes per scene unit at a grid point, clamped at the edges. */
function slopes(field: Float32Array, w: number, h: number, sx: number, sy: number, x: number, y: number) {
  const at = (a: number, b: number) => field[Math.min(h - 1, Math.max(0, b)) * w + Math.min(w - 1, Math.max(0, a))];
  return [(at(x + 1, y) - at(x - 1, y)) / (2 * sx), (at(x, y + 1) - at(x, y - 1)) / (2 * sy)] as const;
}

function dunes(width: number, height: number) {
  // An erg seen from above in low sun, in real proportions: a gentle sunlit
  // windward slope of about ten degrees, rippled by the wind, rises to a
  // sharp crest; the slip face beyond it drops at about thirty and lies in
  // its own shadow. Crests meander, swell and die away, so no two are alike.
  // The cast shadows, not emboss, give the depth.
  const random = seeded(0xd0e5);
  const warp = perlin(random, 128), crest = perlin(random, 128), ripple = perlin(random, 128), swell = perlin(random, 128);
  const windward = .78;
  const profile = (phase: number) => phase < windward
    ? smooth(phase / windward) * .25 + (phase / windward) ** 1.5 * .75
    : (1 - (phase - windward) / (1 - windward)) ** 1.2;
  const { w, h, sx, sy } = sceneGrid(width, height);
  const field = heightField(w, h, sx, sy, (x, y) => {
    const u = x * Math.cos(.32) + y * Math.sin(.32) + 210 * warp(x / 640, y / 520) + 60 * warp(x / 190 + 9, y / 190);
    const length = 210, index = Math.floor(u / length), phase = u / length - index;
    // Each crest has its own height that swells and dies away along it.
    const tall = 46 * Math.max(.08, .5 + 1.5 * crest(index * 1.9, y / 240 + x / 900));
    const wave = phase < windward ? .45 * Math.sin(u / 6 + 6 * ripple(x / 150, y / 150)) * Math.sin(Math.PI * phase / windward) : 0;
    return tall * profile(phase) + wave + 30 * swell(x / 800, y / 800);
  });
  // The sun is low in the west; light runs along each row, so cast shadows
  // are one sweep per row.
  const elevation = 24 * Math.PI / 180, rise = Math.tan(elevation);
  const lx = -Math.cos(elevation), lz = Math.sin(elevation);
  const values = new Float32Array(w * h);
  for (let y = 0; y < h; y++) {
    let horizon = -Infinity;
    for (let x = 0; x < w; x++) {
      const i = y * w + x, z = field[i];
      horizon = Math.max(z, horizon - rise * sx);
      const shadow = Math.min(1, (horizon - z) / 2);
      const [dx, dy] = slopes(field, w, h, sx, sy, x, y);
      const length = Math.hypot(dx, dy, 1);
      const sun = Math.max(0, (-dx * lx + lz) / length);
      // Sky light fills the shadows a little, more on surfaces facing up.
      values[i] = .14 + .12 / length + sun * (1 - .88 * shadow);
    }
  }
  return sceneFromValues(width, height, values, w, h, 40);
}

function silk(width: number, height: number) {
  // Draped satin: long folds with rounded crests and pinched valleys that
  // drift and converge, lit from the upper left. The narrow sheen along the
  // crests is what reads as silk rather than cloth.
  const random = seeded(0x51c4);
  const drift = perlin(random, 64), pinch = perlin(random, 64), sag = perlin(random, 64);
  const angle = .62, ca = Math.cos(angle), sa = Math.sin(angle);
  const { w, h, sx, sy } = sceneGrid(width, height);
  const field = heightField(w, h, sx, sy, (x, y) => {
    const along = x * ca + y * sa, across = -x * sa + y * ca;
    const flow = 240 * drift(x / 950, y / 950) + 60 * drift(x / 320 + 5, y / 320);
    const spacing = 150 + 60 * pinch(along / 700, across / 700);
    const main = Math.abs(Math.sin(Math.PI * (across + flow) / spacing)) ** .85;
    const minor = Math.abs(Math.sin(Math.PI * (across * .9 + along * .22 + flow * .7) / 64));
    return 34 * main + 7 * minor + 70 * sag(x / 1150, y / 1150);
  });
  const light = [-.5, -.62, .6], norm = Math.hypot(...light);
  const [lx, ly, lz] = light.map(value => value / norm);
  const half = [lx, ly, lz + 1], halfNorm = Math.hypot(...half);
  const [hx, hy, hz] = half.map(value => value / halfNorm);
  const values = new Float32Array(w * h);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
    const [dx, dy] = slopes(field, w, h, sx, sy, x, y);
    const length = Math.hypot(dx, dy, 1);
    const diffuse = Math.max(0, (-dx * lx - dy * ly + lz) / length);
    const sheen = Math.max(0, (-dx * hx - dy * hy + hz) / length) ** 36;
    values[y * w + x] = .12 + .55 * diffuse + .8 * sheen;
  }
  return sceneFromValues(width, height, values, w, h, 38);
}

function peaks(width: number, height: number) {
  // Ranges receding into morning haze. Each range is lit from the left: the
  // faces below its skyline are light or shaded by the slope of the ridge
  // above them and fade into the mist pooling in the valley in front, so the
  // next range stands out against it. Far ranges are paler and flatter, as
  // aerial perspective makes them; near ones are taller and broader.
  const random = seeded(0x9ea5);
  const { w, h, sx, sy } = sceneGrid(width, height);
  const layers = 5;
  const ranges = Array.from({ length: layers }, (_, i) => {
    const noise = perlin(random, 256), spur = perlin(random, 256);
    const near = i / (layers - 1);
    const base = (.47 + .48 * near ** 1.15) * SCENE_HEIGHT, tall = (170 + 120 * near) * (.85 + .3 * random());
    const scale = 900 - 380 * near;
    const top = new Float32Array(w + 2), face = new Float32Array(w + 2);
    const ridge = (x: number, octaves: number) => {
      let sum = 0, weight = 0, amplitude = 1;
      for (let k = 0; k < octaves; k++) {
        const n = 1 - Math.min(1, Math.abs(1.4 * noise(x / (scale / 2.1 ** k) + i * 31, k * 7.3)));
        sum += n * n * amplitude;
        weight += amplitude;
        amplitude *= .45;
      }
      return sum / weight;
    };
    for (let x = 0; x < w + 2; x++) {
      const X = (x - 1) * sx;
      top[x] = base - tall * ridge(X, 6);
      // Faces follow the broad shape of the ridge, not every notch in it.
      face[x] = tall * (ridge(X - 14, 3) - ridge(X + 14, 3)) / 28;
    }
    return { top, face, spur, near, tone: .66 - .2 * near, mist: 110 + 130 * near };
  });
  const values = new Float32Array(w * h);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
    const X = x * sx, Y = y * sy;
    // Sky: lighter toward the sun, low on the left.
    let value = .74 - .05 * Y / SCENE_HEIGHT + .08 * Math.exp(-((X - 380) ** 2 + (Y - 360) ** 2) / (2 * 320 ** 2));
    for (let i = layers - 1; i >= 0; i--) {
      const range = ranges[i], top = range.top[x + 1];
      if (Y < top) continue;
      const depth = Y - top;
      // Light catches the faces just under the skyline; lower down the rock
      // is mottled and soon lost in the mist.
      const lit = Math.max(-1, Math.min(1, -range.face[x + 1] * 1.6)) * Math.exp(-depth / 34);
      const mottle = .3 * range.spur(X / 90, Y / 90 + i * 5);
      const rock = range.tone + (.05 + .11 * range.near) * (lit + mottle);
      const haze = Math.min(1, depth / range.mist) ** 1.25;
      value = rock + (range.tone + .1 - rock) * haze;
      break;
    }
    values[y * w + x] = value;
  }
  return sceneFromValues(width, height, values, w, h, 34);
}

function aurora(width: number, height: number, hue: number, dark: boolean) {
  const { element, context } = canvas(width, height);
  const s = element.width / SCENE_WIDTH, w = element.width, h = element.height;
  context.fillStyle = dark ? '#000' : '#fff';
  context.fillRect(0, 0, w, h);
  const random = seeded(0xa0a0);
  if (dark) {
    // A few faint stars above the curtains.
    for (let i = 0; i < 260; i++) {
      context.fillStyle = `rgb(220 230 255 / ${.15 + random() * .45})`;
      context.beginPath();
      context.arc(random() * w, random() * h * .55, (.4 + random() * .7) * s, 0, Math.PI * 2);
      context.fill();
    }
  }
  const rays = canvas(width, height);
  const r = rays.context;
  r.scale(s, s);
  if (dark) r.globalCompositeOperation = 'lighter';
  const light = dark ? 60 : 72;
  for (let c = 0; c < 3; c++) {
    const fold = lattice(random, 64), reach = lattice(random, 64), rays = lattice(random, 256);
    const base = (.42 + c * .13) * SCENE_HEIGHT, amplitude = 60 + random() * 70;
    const f1 = .0022 + random() * .0016, f2 = .006 + random() * .004, p1 = random() * 6, p2 = random() * 6;
    const bottom = hue - 40 + c * 18, top = hue + 50 + c * 12;
    for (let x = -40; x < SCENE_WIDTH + 40; x += 2) {
      const y = base + amplitude * Math.sin(x * f1 + p1) + amplitude * .35 * Math.sin(x * f2 + p2);
      // Broad folds of light, faint vertical rays inside them.
      const glow = (.3 + .7 * fold(x / 170, c)) ** 1.6 * (.7 + .6 * rays(x / 6, c)) * (dark ? .4 : .28);
      const length = 220 + 260 * reach(x / 260, c + 3);
      const ray = r.createLinearGradient(0, y + 24, 0, y - length);
      ray.addColorStop(0, `hsl(${bottom} 90% ${light}% / 0)`);
      ray.addColorStop(.08, `hsl(${bottom} 90% ${light}% / ${glow})`);
      ray.addColorStop(.32, `hsl(${(bottom + top) / 2} 85% ${light}% / ${glow * .6})`);
      ray.addColorStop(.7, `hsl(${top} 80% ${light}% / ${glow * .18})`);
      ray.addColorStop(1, `hsl(${top} 80% ${light}% / 0)`);
      r.fillStyle = ray;
      r.fillRect(x, y - length, 2.6, length + 24);
    }
  }
  if (dark) context.globalCompositeOperation = 'lighter';
  context.filter = `blur(${12 * s}px)`;
  context.drawImage(rays.element, 0, 0);
  context.filter = `blur(${2 * s}px)`;
  context.globalAlpha = .5;
  context.drawImage(rays.element, 0, 0);
  context.globalAlpha = 1;
  context.filter = 'none';
  context.globalCompositeOperation = 'source-over';
  dither(context, w, h, 2);
  return element;
}

/** A scene at |width| x |height| device pixels (cosmos: one 1280 x 1024 tile at that scale). */
export function sceneCanvas(kind: Scene, hue: number, dark: boolean, width = SCENE_WIDTH, height = SCENE_HEIGHT): HTMLCanvasElement {
  switch (kind) {
    case 'cosmos': return cosmosTile(hue, dark, width / SCENE_WIDTH);
    case 'aurora': return aurora(width, height, hue, dark);
    case 'dunes': return dunes(width, height);
    case 'silk': return silk(width, height);
    case 'peaks': return peaks(width, height);
  }
}

/** A small preview over a neutral stone base, as the editor's buttons show
 *  it: the chip shows the texture, not the palette (which can be any color).
 *  |passes| repeats the blend (a fraction is a fainter last pass), to show a
 *  subtle texture clearly in a chip. */
export function preview(art: HTMLCanvasElement, blend: SceneBlend, dark: boolean, width: number, height: number, tile = 0, passes = 1) {
  const { element, context } = canvas(width, height);
  const base = context.createLinearGradient(0, 0, width, height);
  base.addColorStop(0, dark ? 'hsl(225 7% 34%)' : 'hsl(40 9% 80%)');
  base.addColorStop(1, dark ? 'hsl(225 8% 21%)' : 'hsl(35 7% 64%)');
  context.fillStyle = base;
  context.fillRect(0, 0, width, height);
  context.globalCompositeOperation = blend;
  if (tile) {
    const pattern = context.createPattern(art, 'repeat');
    if (pattern) {
      pattern.setTransform(new DOMMatrix().scale(tile / art.width));
      context.fillStyle = pattern;
      for (let left = passes; left > 0; left--) {
        context.globalAlpha = Math.min(1, left);
        context.fillRect(0, 0, width, height);
      }
      context.globalAlpha = 1;
    }
  } else {
    // Cover, as the window does.
    const scale = Math.max(width / art.width, height / art.height);
    const w = art.width * scale, h = art.height * scale;
    for (let left = passes; left > 0; left--) {
      context.globalAlpha = Math.min(1, left);
      context.drawImage(art, (width - w) / 2, (height - h) / 2, w, h);
    }
    context.globalAlpha = 1;
  }
  return element.toDataURL('image/png');
}

/** Tiles stay lossless PNG; large scenes are smooth and encode much faster as WebP. */
export function canvasBlob(element: HTMLCanvasElement, type: 'image/png' | 'image/webp' = 'image/png'): Promise<Blob> {
  return new Promise((resolve, reject) => element.toBlob(blob => blob ? resolve(blob) : reject(new Error('encoding')), type, .94));
}
