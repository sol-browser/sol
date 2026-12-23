import test from 'node:test';
import assert from 'node:assert/strict';
import { deflateSync } from 'node:zlib';
import { boardPdf } from '../apps/browser-ui/src/easel-pdf.ts';

function png(width, height, type = 2) {
  const chunk = (name, data) => { const out = Buffer.alloc(12 + data.length); out.writeUInt32BE(data.length); out.write(name, 4, 'latin1'); data.copy(out, 8); return out; };
  const header = Buffer.alloc(13); header.writeUInt32BE(width); header.writeUInt32BE(height, 4); header[8] = 8; header[9] = type;
  const body = deflateSync(Buffer.alloc(height * (1 + width * 3), 7)), half = body.length >> 1;
  return new Uint8Array(Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 13, 10, 26, 10]), chunk('IHDR', header),
    chunk('IDAT', body.subarray(0, half)), chunk('IDAT', body.subarray(half)), chunk('IEND', Buffer.alloc(0))]));
}

test('the page has the picture, its links and a table that points at every object', () => {
  const file = Buffer.from(boardPdf(png(20, 10), { w: 200, h: 100 }, [{ x: 10, y: 20, w: 30, h: 40, url: 'https://example.com/a(b)?q=ї' }])).toString('latin1');
  assert.ok(file.startsWith('%PDF-1.7'));
  assert.match(file, /MediaBox\[0 0 150\.00 75\.00\]/);
  assert.match(file, /Rect\[7\.50 30\.00 30\.00 60\.00\]/);
  assert.ok(file.includes('/URI(https://example.com/a\\(b\\)?q=%D1%97)'));
  const table = Number(file.match(/startxref\n(\d+)/)[1]);
  assert.ok(file.slice(table).startsWith('xref'));
  [...file.slice(table).matchAll(/(\d{10}) 00000 n/g)].forEach(([, at], i) => assert.ok(file.slice(Number(at)).startsWith(`${i + 1} 0 obj`)));
  const stream = file.match(/\/Length (\d+)>>stream\n(?=x)/);
  assert.ok(file.slice(stream.index + stream[0].length + Number(stream[1])).startsWith('\nendstream'));
});

test('a very large board fits the largest page', () => {
  const file = Buffer.from(boardPdf(png(4, 1), { w: 40000, h: 10000 }, [])).toString('latin1');
  assert.match(file, /MediaBox\[0 0 14400\.00 3600\.00\]/);
});

test('only an opaque PNG is taken', () => {
  assert.throws(() => boardPdf(png(2, 2, 6), { w: 2, h: 2 }, []));
  assert.throws(() => boardPdf(new Uint8Array(50), { w: 2, h: 2 }, []));
});
