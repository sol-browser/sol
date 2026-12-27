import assert from 'node:assert/strict';
import test from 'node:test';
import { onlyThisComputer, qrCode, qrPath } from '../apps/browser-ui/src/qr-code.ts';

const url = length => ('https://example.com/' + 'a1b2-'.repeat(300)).slice(0, length);

test('a QR code grows with the address and stops at a scannable size', () => {
  assert.equal(qrCode('https://sol.app').length, 25);  // 15 bytes: version 2 at level M.
  let previous = 0, drops = 0;
  for (let length = 20; length <= 1273; ++length) {
    const size = qrCode(url(length)).length;
    if (size < previous) ++drops;
    assert.equal((size - 17) % 4, 0);
    previous = size;
  }
  assert.equal(drops, 1);  // Once, where level L takes over past version 12.
  assert.equal(qrCode(url(1273)).length, 117);
  assert.equal(qrCode(url(1274)), undefined);
});

test('the fixed patterns are where a scanner looks for them', () => {
  for (const length of [20, 90, 200, 700]) {
    const rows = qrCode(url(length)), size = rows.length;
    for (const [x, y] of [[0, 0], [size - 7, 0], [0, size - 7]])
      assert.equal(rows.slice(y, y + 7).map(row => row.slice(x, x + 7).map(Number).join('')).join('/'),
        '1111111/1000001/1011101/1011101/1011101/1000001/1111111');
    for (let i = 8; i < size - 8; ++i) { assert.equal(rows[6][i], i % 2 === 0); assert.equal(rows[i][6], i % 2 === 0); }
    assert.equal(rows[size - 8][8], true);
  }
});

// Read back once with the decoder of Chromium's QR library (as were 429 other codes, versions 1 to 25).
const KNOWN = [
  ['https://sol.app', 'd113ea45b99fe4e9'], ['https://uk.wikipedia.org/wiki/Київ', 'e8eaedcdf71be3d1'],
  ['http://localhost:3000/', '081b492098a66f9d'],
  ['https://example.com/' + 'a1b2-'.repeat(50), '79277b886cf8a28f'], ['https://example.com/' + 'a1b2-'.repeat(240), '388c07f99d9c1f29'],
];
test('known codes stay the same', async () => {
  const { createHash } = await import('node:crypto');
  const hash = text => createHash('sha256').update(qrCode(text).map(row => row.map(Number).join('')).join('\n')).digest('hex').slice(0, 16);
  assert.deepEqual(KNOWN.map(([text]) => hash(text)), KNOWN.map(([, value]) => value));
});

test('the drawing covers exactly the dark modules', () => {
  assert.equal(qrPath([[true, true, false], [false, false, true]]), 'M0 0h2v1H0zM2 1h1v1H2z');
});

test('addresses of this computer are told apart', () => {
  for (const local of ['http://localhost:3000/', 'http://app.localhost/', 'http://127.0.0.1:8080/x', 'http://[::1]/']) assert.equal(onlyThisComputer(local), true, local);
  for (const other of ['https://example.com/', 'http://192.168.0.5:3000/', 'https://localhost.example.com/', 'https://127.example.com/', 'x']) assert.equal(onlyThisComputer(other), false, other);
});
