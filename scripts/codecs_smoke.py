"""Proprietary codec acceptance through actual CEF (our codecs build).

Checks that H.264/AAC/HEVC are reported for <video> and MSE, and that AAC
really decodes: WebCodecs encodes a 440 Hz tone to AAC and decodes it back
(the official CEF rejects AAC). H.264 decode through WebCodecs is not used as
evidence because GPU decoding also succeeds in the official build.

The same AAC frames are also written to a small MP4 file and passed to Web
Audio decodeAudioData(), which uses a separate in-renderer FFmpeg path. That
result is a known limitation (docs/cef-patches.md) unless
--require-web-audio-aac is given. A muted <audio> element plays the same file
as a fixture control.
"""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import threading
from urllib.parse import unquote
from smoke import run

TYPES = ['video/mp4; codecs="avc1.64001f"', 'video/mp4; codecs="avc1.640029, mp4a.40.5"',
         'audio/mp4; codecs="mp4a.40.2"', 'video/mp4; codecs="hev1.1.6.L93.B0"',
         'video/webm; codecs="vp9, opus"', 'video/mp4; codecs="av01.0.05M.08"']
PAGE = """<!doctype html><title>Codecs</title><script>
const types = %s; const video = document.createElement('video'); const out = { types: {} };
for (const t of types) out.types[t] = { mse: MediaSource.isTypeSupported(t), canPlay: video.canPlayType(t) };
(async () => {
  try {
    const chunks = []; let config;
    const encoder = new AudioEncoder({ output: (c, m) => { if (m && m.decoderConfig) config = m.decoderConfig; chunks.push(c); },
      error: e => out.aacError = String(e) });
    encoder.configure({ codec: 'mp4a.40.2', sampleRate: 48000, numberOfChannels: 1, bitrate: 128000 });
    const n = 48128; const pcm = new Float32Array(n);
    for (let i = 0; i < n; i++) pcm[i] = 0.5 * Math.sin(2 * Math.PI * 440 * i / 48000);
    for (let o = 0; o < n; o += 1024) {
      const d = new AudioData({ format: 'f32-planar', sampleRate: 48000, numberOfFrames: 1024, numberOfChannels: 1,
        timestamp: o * 1e6 / 48000, data: pcm.subarray(o, o + 1024) });
      encoder.encode(d); d.close();
    }
    await encoder.flush();
    let samples = 0, peak = 0;
    const decoder = new AudioDecoder({ output: d => { const b = new Float32Array(d.numberOfFrames);
        d.copyTo(b, { planeIndex: 0, format: 'f32-planar' }); samples += d.numberOfFrames;
        for (const v of b) peak = Math.max(peak, Math.abs(v)); d.close(); },
      error: e => out.aacError = String(e) });
    decoder.configure(config); for (const c of chunks) decoder.decode(c); await decoder.flush();
    out.aac = { samples, peak };
    await webAudioAac(chunks, config);
  } catch (e) { out.aacError = String(e); }
  fetch('/report?' + encodeURIComponent(JSON.stringify(out)));
})();

// The same AAC frames in a plain MP4 file. Sol's FFmpeg has the MP4 demuxer
// but no AAC demuxer or decoder, so raw ADTS would fail before decoding.
function box(type, ...parts) {
  const size = 8 + parts.reduce((n, p) => n + p.length, 0);
  const out = new Uint8Array(size); const view = new DataView(out.buffer);
  view.setUint32(0, size); for (let i = 0; i < 4; i++) out[4 + i] = type.charCodeAt(i);
  let at = 8; for (const p of parts) { out.set(p, at); at += p.length; }
  return out;
}
function fields(...values) {  // [bytes, value] pairs, big-endian.
  const size = values.reduce((n, [b]) => n + b, 0);
  const out = new Uint8Array(size); const view = new DataView(out.buffer); let at = 0;
  for (const [bytes, value] of values) {
    if (bytes === 1) view.setUint8(at, value); else if (bytes === 2) view.setUint16(at, value);
    else if (bytes === 4) view.setUint32(at, value); else out.fill(0, at, at + bytes);
    at += bytes;
  }
  return out;
}
const matrix = () => fields([4, 0x10000], [4, 0], [4, 0], [4, 0], [4, 0x10000], [4, 0], [4, 0], [4, 0], [4, 0x40000000]);
function descriptor(tag, ...parts) {
  const body = parts.reduce((all, p) => { const n = new Uint8Array(all.length + p.length); n.set(all); n.set(p, all.length); return n; }, new Uint8Array());
  return new Uint8Array([tag, body.length, ...body]);
}
function aacMp4(frames, asc, rate) {
  const duration = frames.length * 1024;
  const esds = box('esds', fields([4, 0]), descriptor(3, fields([2, 1], [1, 0]),
    descriptor(4, fields([1, 0x40], [1, 0x15], [3, 0], [4, 128000], [4, 128000]), descriptor(5, asc)),
    descriptor(6, new Uint8Array([2]))));
  const mp4a = box('mp4a', fields([6, 0], [2, 1], [8, 0], [2, 1], [2, 16], [4, 0], [4, rate * 65536]), esds);
  const moov = offset => box('moov',
    box('mvhd', fields([4, 0], [4, 0], [4, 0], [4, rate], [4, duration], [4, 0x10000], [2, 0x100], [10, 0]), matrix(), fields([24, 0], [4, 2])),
    box('trak',
      box('tkhd', fields([4, 3], [4, 0], [4, 0], [4, 1], [4, 0], [4, duration], [8, 0], [2, 0], [2, 0], [2, 0x100], [2, 0]), matrix(), fields([4, 0], [4, 0])),
      box('mdia',
        box('mdhd', fields([4, 0], [4, 0], [4, 0], [4, rate], [4, duration], [2, 0x55c4], [2, 0])),
        box('hdlr', fields([4, 0], [4, 0]), new TextEncoder().encode('soun'), fields([12, 0], [1, 0])),
        box('minf', box('smhd', fields([4, 0], [4, 0])),
          box('dinf', box('dref', fields([4, 0], [4, 1]), box('url ', fields([4, 1])))),
          box('stbl', box('stsd', fields([4, 0], [4, 1]), mp4a),
            box('stts', fields([4, 0], [4, 1], [4, frames.length], [4, 1024])),
            box('stsc', fields([4, 0], [4, 1], [4, 1], [4, frames.length], [4, 1])),
            box('stsz', fields([4, 0], [4, 0], [4, frames.length], ...frames.map(f => [4, f.length]))),
            box('stco', fields([4, 0], [4, 1], [4, offset])))))));
  const ftyp = box('ftyp', new TextEncoder().encode('M4A '), fields([4, 0]), new TextEncoder().encode('M4A isommp42'));
  const mdat = box('mdat', ...frames);
  const header = ftyp.length + moov(0).length;
  return new Blob([ftyp, moov(header + 8), mdat], { type: 'audio/mp4' });
}
async function webAudioAac(chunks, config) {
  // AAC-LC, 48 kHz, mono when the encoder gives no AudioSpecificConfig.
  const d = config && config.description;
  const asc = !d ? new Uint8Array([0x11, 0x88]) :
    ArrayBuffer.isView(d) ? new Uint8Array(d.buffer, d.byteOffset, d.byteLength) : new Uint8Array(d);
  const frames = chunks.map(c => { const b = new Uint8Array(c.byteLength); c.copyTo(b); return b; });
  const file = aacMp4(frames, asc, 48000);
  out.webAudioAac = { bytes: file.size };
  // Control: the media element reads the same file's metadata. It does not
  // play: a playing page starts Sol's media features and delays probe shutdown.
  const url = URL.createObjectURL(file); const element = new Audio(); element.preload = 'metadata';
  out.webAudioAac.element = await new Promise(resolve => {
    const done = value => { clearTimeout(timer); resolve(value); };
    const timer = setTimeout(() => done({ error: 'timeout', readyState: element.readyState }), 8000);
    element.onerror = () => done({ error: String(element.error && element.error.message || element.error && element.error.code) });
    element.onloadedmetadata = () => done({ duration: element.duration });
    element.src = url;
  });
  element.removeAttribute('src'); element.load(); URL.revokeObjectURL(url);
  try {
    const decoded = await new OfflineAudioContext(1, 48000, 48000).decodeAudioData(await file.arrayBuffer());
    let peak = 0; for (const v of decoded.getChannelData(0)) peak = Math.max(peak, Math.abs(v));
    out.webAudioAac.decoded = { seconds: decoded.duration, peak };
  } catch (e) { out.webAudioAac.decodeError = String(e); }
}
</script>""" % json.dumps(TYPES)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--require-web-audio-aac', action='store_true',
                        help='Fail unless decodeAudioData() decodes AAC in MP4 (engine patch candidate)')
    args = parser.parse_args()
    got = {}
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args): pass
        def do_GET(self):
            if self.path.startswith('/report?'): got.update(json.loads(unquote(self.path[8:])))
            body = PAGE.encode()
            self.send_response(200)
            self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers(); self.wfile.write(body)
    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        directory, _ = run(f'http://127.0.0.1:{server.server_port}/codecs', allow_failure=True)
    finally:
        server.shutdown(); server.server_close()
    types = got.get('types', {})
    aac = got.get('aac', {})
    checks = {
        'all_types_supported': len(types) == len(TYPES) and all(v['mse'] and v['canPlay'] == 'probably' for v in types.values()),
        'aac_decoded': aac.get('samples') == 48128 and 0.45 < aac.get('peak', 0) < 0.6,
    }
    web_audio = got.get('webAudioAac', {})
    decoded = web_audio.get('decoded', {})
    # docs/cef-patches.md: decodeAudioData() has no AAC decoder in the pinned
    # engine. Reported until an engine with the fix makes it a requirement.
    limitations = {
        'web_audio_aac_decoded': 0.95 < decoded.get('seconds', 0) < 1.1 and 0.45 < decoded.get('peak', 0) < 0.6,
    }
    if args.require_web_audio_aac:
        checks.update(limitations)
    result = {'passed': all(checks.values()), 'checks': checks, 'known_limitations': limitations, 'observed': got}
    (directory / 'codecs.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2), flush=True)
    if not result['passed']: raise RuntimeError('Proprietary codecs are not available')


if __name__ == '__main__': main()
