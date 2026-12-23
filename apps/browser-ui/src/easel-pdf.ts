// One PDF page with the board's picture and its links. Pure, no DOM.

export type PdfLink = { x: number; y: number; w: number; h: number; url: string };
const MAX_POINTS = 14400;  // The largest page side PDF readers take.

/** The PNG's own compressed rows: PDF reads the same format. Only opaque 8-bit RGB, as an opaque canvas writes it. */
function rows(png: Uint8Array): { width: number; height: number; data: Uint8Array[] } {
  const view = new DataView(png.buffer, png.byteOffset, png.byteLength), data: Uint8Array[] = [];
  if (png.length < 33 || view.getUint32(0) !== 0x89504e47 || view.getUint32(12) !== 0x49484452) throw new Error('Not a PNG');
  if (png[24] !== 8 || png[25] !== 2 || png[28] !== 0) throw new Error('Unexpected PNG format');
  for (let at = 8; at + 12 <= png.length;) {
    const length = view.getUint32(at);
    if (at + 12 + length > png.length) throw new Error('Not a PNG');
    if (view.getUint32(at + 4) === 0x49444154) data.push(png.subarray(at + 8, at + 8 + length));
    at += 12 + length;
  }
  return { width: view.getUint32(16), height: view.getUint32(20), data };
}

/** |size| is the board's area in CSS pixels, links are placed in it from its top left corner. */
export function boardPdf(png: Uint8Array, size: { w: number; h: number }, links: readonly PdfLink[]): Uint8Array<ArrayBuffer> {
  const picture = rows(png), scale = Math.min(0.75, MAX_POINTS / size.w, MAX_POINTS / size.h);
  const n = (value: number) => (value * scale).toFixed(2), text = new TextEncoder();
  const length = picture.data.reduce((sum, part) => sum + part.length, 0);
  const paint = `q ${n(size.w)} 0 0 ${n(size.h)} 0 0 cm /P Do Q`;
  // An address as URL writes it is ASCII; only the string's own signs need an escape.
  const address = (url: string) => new URL(url).href.replace(/[\\()]/g, '\\$&');
  const notes = links.map(link => `<</Type/Annot/Subtype/Link/Border[0 0 0]/Rect[${n(link.x)} ${n(size.h - link.y - link.h)} ${n(link.x + link.w)} ${n(size.h - link.y)}]` +
    `/A<</S/URI/URI(${address(link.url)})>>>>`);
  const objects: (string | Uint8Array)[][] = [
    ['<</Type/Catalog/Pages 2 0 R>>'],
    ['<</Type/Pages/Kids[3 0 R]/Count 1>>'],
    [`<</Type/Page/Parent 2 0 R/MediaBox[0 0 ${n(size.w)} ${n(size.h)}]/Resources<</XObject<</P 5 0 R>>>>/Contents 4 0 R/Annots[${notes.join('')}]>>`],
    [`<</Length ${paint.length}>>stream\n${paint}\nendstream`],
    [`<</Type/XObject/Subtype/Image/Width ${picture.width}/Height ${picture.height}/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/FlateDecode` +
      `/DecodeParms<</Predictor 15/Colors 3/BitsPerComponent 8/Columns ${picture.width}>>/Length ${length}>>stream\n`, ...picture.data, '\nendstream'],
  ];
  const parts: Uint8Array[] = [], offsets: number[] = [];
  let at = 0;
  const write = (part: string | Uint8Array) => { const bytes = typeof part === 'string' ? text.encode(part) : part; parts.push(bytes); at += bytes.length; };
  write('%PDF-1.7\n');
  objects.forEach((object, i) => { offsets.push(at); write(`${i + 1} 0 obj\n`); object.forEach(write); write('\nendobj\n'); });
  const table = at;
  write(`xref\n0 ${objects.length + 1}\n0000000000 65535 f \n${offsets.map(offset => `${String(offset).padStart(10, '0')} 00000 n \n`).join('')}`);
  write(`trailer\n<</Size ${objects.length + 1}/Root 1 0 R>>\nstartxref\n${table}\n%%EOF\n`);
  const out = new Uint8Array(at);
  let end = 0;
  for (const part of parts) { out.set(part, end); end += part.length; }
  return out;
}
