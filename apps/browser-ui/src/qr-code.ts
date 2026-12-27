// A QR code (ISO/IEC 18004) of a web address: byte mode, versions 1–25, error
// correction M, or L when the address needs it to stay in a scannable size.
// tests/qr-code.test.mjs reads the codes back.
type Level = 'L' | 'M';
const MAX_VERSION = 25;
const ECC_WORDS: Record<Level, readonly number[]> = {  // Per block, by version.
  L: [7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28, 28, 28, 30, 30, 26],
  M: [10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26, 26, 28, 28, 28, 28],
};
const BLOCKS: Record<Level, readonly number[]> = {
  L: [1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8, 8, 9, 9, 10, 12],
  M: [1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16, 17, 17, 18, 20, 21],
};
const LEVEL_BITS: Record<Level, number> = { L: 1, M: 0 };

// Bits left for data and error correction once the fixed patterns are drawn.
function rawBits(version: number) {
  let bits = (16 * version + 128) * version + 64;
  if (version >= 2) {
    const align = Math.floor(version / 7) + 2;
    bits -= (25 * align - 10) * align - 55;
    if (version >= 7) bits -= 36;
  }
  return bits;
}
const dataWords = (version: number, level: Level) =>
  Math.floor(rawBits(version) / 8) - ECC_WORDS[level][version - 1]! * BLOCKS[level][version - 1]!;

function multiply(a: number, b: number) {  // GF(2^8) modulo 0x11d.
  let result = 0;
  for (let bit = 7; bit >= 0; --bit) result = (result << 1) ^ ((result >>> 7) * 0x11d) ^ (((b >>> bit) & 1) * a);
  return result;
}
function generator(degree: number) {
  const result = new Array<number>(degree).fill(0);
  result[degree - 1] = 1;
  for (let i = 0, root = 1; i < degree; ++i, root = multiply(root, 2))
    for (let j = 0; j < degree; ++j) result[j] = multiply(result[j]!, root) ^ (result[j + 1] ?? 0);
  return result;
}
function correction(data: readonly number[], divisor: readonly number[]) {
  const result = divisor.map(() => 0);
  for (const word of data) {
    const factor = word ^ result.shift()!;
    result.push(0);
    divisor.forEach((value, i) => { result[i] = result[i]! ^ multiply(value, factor); });
  }
  return result;
}

function codewords(bytes: Uint8Array, version: number, level: Level) {
  const bits: number[] = [];
  const push = (value: number, length: number) => { for (let i = length - 1; i >= 0; --i) bits.push((value >>> i) & 1); };
  const capacity = dataWords(version, level) * 8;
  push(4, 4);
  push(bytes.length, version < 10 ? 8 : 16);
  for (const byte of bytes) push(byte, 8);
  push(0, Math.min(4, capacity - bits.length));
  push(0, (8 - bits.length % 8) % 8);
  for (let pad = 0xec; bits.length < capacity; pad ^= 0xec ^ 0x11) push(pad, 8);
  const data = Array.from({ length: bits.length / 8 }, (_, i) => bits.slice(i * 8, i * 8 + 8).reduce((word, bit) => word * 2 + bit, 0));

  // Short blocks first; every block carries the same amount of error correction.
  const count = BLOCKS[level][version - 1]!, ecc = ECC_WORDS[level][version - 1]!;
  const long = data.length % count, size = Math.floor(data.length / count), divisor = generator(ecc);
  const blocks: number[][] = [];
  for (let i = 0, at = 0; i < count; ++i) {
    const length = size + (i >= count - long ? 1 : 0);
    blocks.push(data.slice(at, at += length));
  }
  const checks = blocks.map(block => correction(block, divisor));
  const result: number[] = [];
  for (let i = 0; i <= size; ++i) for (const block of blocks) if (i < block.length) result.push(block[i]!);
  for (let i = 0; i < ecc; ++i) for (const check of checks) result.push(check[i]!);
  return result;
}

function alignment(version: number) {
  if (version === 1) return [];
  const count = Math.floor(version / 7) + 2, last = version * 4 + 10;
  const step = Math.ceil((last - 6) / (count - 1) / 2) * 2;
  return [6, ...Array.from({ length: count - 1 }, (_, i) => last - (count - 2 - i) * step)];
}
const MASKS: readonly ((x: number, y: number) => boolean)[] = [
  (x, y) => (x + y) % 2 === 0, (_, y) => y % 2 === 0, x => x % 3 === 0, (x, y) => (x + y) % 3 === 0,
  (x, y) => (Math.floor(x / 3) + Math.floor(y / 2)) % 2 === 0, (x, y) => (x * y) % 2 + (x * y) % 3 === 0,
  (x, y) => ((x * y) % 2 + (x * y) % 3) % 2 === 0, (x, y) => ((x + y) % 2 + (x * y) % 3) % 2 === 0,
];

// Lower is easier to scan: long runs, 2x2 squares, finder look-alikes and an uneven balance cost points.
function penalty(rows: readonly (readonly boolean[])[]) {
  const size = rows.length;
  let result = 0, dark = 0;
  const lines = [...rows, ...rows.map((_, x) => rows.map(row => row[x]!))];
  for (const line of lines) {
    for (let start = 0, i = 1; i <= size; ++i) if (i === size || line[i] !== line[start]) {
      if (i - start >= 5) result += i - start - 2;
      start = i;
    }
    const text = line.map(Number).join('');
    for (let i = 0; i + 11 <= size; ++i) {
      const part = text.slice(i, i + 11);
      if (part === '10111010000' || part === '00001011101') result += 40;
    }
  }
  for (let y = 0; y < size; ++y) for (let x = 0; x < size; ++x) {
    const module = rows[y]![x]!;
    if (module) ++dark;
    if (x && y && module === rows[y - 1]![x] && module === rows[y]![x - 1] && module === rows[y - 1]![x - 1]) result += 3;
  }
  return result + Math.floor(Math.abs(dark * 20 - size * size * 10) / (size * size)) * 10;
}

/** The dark modules by row, without the quiet zone; undefined when the text is too long. */
export function qrCode(text: string): boolean[][] | undefined {
  const bytes = new TextEncoder().encode(text);
  const fit = (level: Level) => {
    for (let version = 1; version <= MAX_VERSION; ++version)
      if (12 + (version < 10 ? 0 : 8) + bytes.length * 8 <= dataWords(version, level) * 8) return version;
    return undefined;
  };
  // M reads better from a screen; past version 12 smaller codes matter more.
  const medium = fit('M'), level: Level = medium && medium <= 12 ? 'M' : 'L';
  const version = level === 'M' ? medium : fit('L');
  if (!version) return undefined;

  const size = version * 4 + 17;
  const rows = Array.from({ length: size }, () => new Array<boolean>(size).fill(false));
  const fixed = Array.from({ length: size }, () => new Array<boolean>(size).fill(false));
  const set = (x: number, y: number, dark: boolean) => { rows[y]![x] = dark; fixed[y]![x] = true; };
  for (let i = 0; i < size; ++i) { set(6, i, i % 2 === 0); set(i, 6, i % 2 === 0); }
  for (const [cx, cy] of [[3, 3], [size - 4, 3], [3, size - 4]] as const)
    for (let dy = -4; dy <= 4; ++dy) for (let dx = -4; dx <= 4; ++dx) {
      const x = cx + dx, y = cy + dy, ring = Math.max(Math.abs(dx), Math.abs(dy));
      if (x >= 0 && x < size && y >= 0 && y < size) set(x, y, ring !== 2 && ring !== 4);
    }
  const centers = alignment(version), end = centers.length - 1;
  centers.forEach((cx, i) => centers.forEach((cy, j) => {
    if ((i === 0 && j === 0) || (i === 0 && j === end) || (i === end && j === 0)) return;
    for (let dy = -2; dy <= 2; ++dy) for (let dx = -2; dx <= 2; ++dx) set(cx + dx, cy + dy, Math.max(Math.abs(dx), Math.abs(dy)) !== 1);
  }));
  const format = (mask: number) => {
    const data = LEVEL_BITS[level] << 3 | mask;
    let rest = data;
    for (let i = 0; i < 10; ++i) rest = (rest << 1) ^ ((rest >>> 9) * 0x537);
    const bits = (data << 10 | rest) ^ 0x5412, bit = (i: number) => ((bits >>> i) & 1) === 1;
    for (let i = 0; i <= 5; ++i) set(8, i, bit(i));
    set(8, 7, bit(6)); set(8, 8, bit(7)); set(7, 8, bit(8));
    for (let i = 9; i < 15; ++i) set(14 - i, 8, bit(i));
    for (let i = 0; i < 8; ++i) set(size - 1 - i, 8, bit(i));
    for (let i = 8; i < 15; ++i) set(8, size - 15 + i, bit(i));
    set(8, size - 8, true);
  };
  format(0);
  if (version >= 7) {
    let rest = version;
    for (let i = 0; i < 12; ++i) rest = (rest << 1) ^ ((rest >>> 11) * 0x1f25);
    const bits = version << 12 | rest;
    for (let i = 0; i < 18; ++i) {
      const dark = ((bits >>> i) & 1) === 1, a = size - 11 + i % 3, b = Math.floor(i / 3);
      set(a, b, dark); set(b, a, dark);
    }
  }

  // Data runs in two-module columns from the bottom right, up and down in turn.
  const words = codewords(bytes, version, level);
  let at = 0;
  for (let edge = size - 1; edge >= 1; edge -= 2) {
    const right = edge > 6 ? edge : edge - 1;  // The timing column (6) is skipped.
    for (let step = 0; step < size; ++step) for (let j = 0; j < 2; ++j) {
      const x = right - j, y = ((right + 1) & 2) === 0 ? size - 1 - step : step;
      if (fixed[y]![x] || at >= words.length * 8) continue;
      rows[y]![x] = ((words[at >>> 3]! >>> (7 - (at & 7))) & 1) === 1;
      ++at;
    }
  }
  const flip = (mask: number) => {
    for (let y = 0; y < size; ++y) for (let x = 0; x < size; ++x)
      if (!fixed[y]![x] && MASKS[mask]!(x, y)) rows[y]![x] = !rows[y]![x];
  };
  let best = 0, lowest = Infinity;
  for (let mask = 0; mask < 8; ++mask) {
    format(mask); flip(mask);
    const score = penalty(rows);
    if (score < lowest) { lowest = score; best = mask; }
    flip(mask);
  }
  format(best); flip(best);
  return rows;
}

/** An SVG path of the dark modules, one rectangle per horizontal run. */
export function qrPath(rows: readonly (readonly boolean[])[]) {
  let path = '';
  rows.forEach((row, y) => {
    for (let x = 0; x < row.length; ++x) if (row[x]) {
      const start = x;
      while (row[x + 1]) ++x;
      path += `M${start} ${y}h${x - start + 1}v1H${start}z`;
    }
  });
  return path;
}

/** The modules row by row, four to a hexadecimal digit. */
export function qrDigits(rows: readonly (readonly boolean[])[]) {
  const bits = rows.flat().map(Number).join('');
  return Array.from({ length: Math.ceil(bits.length / 4) }, (_, i) => Number.parseInt(bits.slice(i * 4, i * 4 + 4).padEnd(4, '0'), 2).toString(16)).join('');
}

/** Whether only this computer can open the address. */
export function onlyThisComputer(url: string) {
  try {
    const { hostname } = new URL(url);
    return hostname === 'localhost' || hostname.endsWith('.localhost') || hostname === '[::1]' || /^127(?:\.\d+){3}$/.test(hostname);
  } catch { return false; }
}
