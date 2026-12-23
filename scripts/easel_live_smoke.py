"""A live page card of an Easel through actual CEF (docs/easels.md).

The fixture's area goes to a new Easel from the capture window. Its card is woken: the website runs in a page
without a window, the board draws it and sends it a click, keys, text and a wheel. It plays a tone too quiet
to hear (and muted), which the card pauses. Then it goes to sleep with its last frame, is woken again, and a link in it
opens a tab, so the board is out of sight: the page must stop painting while its sound goes on.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import math
from pathlib import Path
import struct
import threading
import time
from urllib.parse import parse_qsl, urlsplit
import wave
from smoke import run

said = []
visits = []

PAGE = """<!doctype html><html lang="en"><meta charset="utf-8"><title>Live %(visit)d</title>
<style>body{margin:0;height:4000px}body>*{position:absolute;box-sizing:border-box;margin:0;border:0}</style>
<button id="b" style="left:100px;top:1400px;width:400px;height:100px;background:#f00"></button>
<a href="/other" target="_blank" style="left:480px;top:1400px;width:20px;height:20px;background:#fff"></a>
<input id="i" style="left:100px;top:1500px;width:400px;height:100px;background:#00f;color:#fff;font-size:40px">
<div id="w" style="left:100px;top:1600px;width:400px;height:100px;overflow:auto"><div id="m" style="height:900px"></div></div>
<audio id="a" src="/tone.wav" loop></audio>
<script>
const say = (k, v) => fetch('/said?visit=%(visit)d&k=' + k + '&v=' + encodeURIComponent(v)).catch(() => {});
let frames = 0; (function step() { frames++; m.style.background = `rgb(${frames %% 256},80,80)`; requestAnimationFrame(step); })();
setInterval(() => say('tick', frames + ',' + a.currentTime.toFixed(2)), 500);
b.onclick = e => { b.style.background = '#0f0'; say('click', e.isTrusted); if (%(visit)d === 2) a.currentTime = 30; a.play();
  navigator.mediaSession.metadata = new MediaMetadata({ title: 'Quiet tone', artist: 'Fixture' }); };
i.oninput = () => say('value', i.value);
document.onselectionchange = () => say('selected', i.value.slice(i.selectionStart, i.selectionEnd));
w.onscroll = () => say('wheel', w.scrollTop);
a.onpause = () => say('pause', a.paused);
a.onplay = () => say('play', !a.paused);
document.onvisibilitychange = () => say('visibility', document.visibilityState);
</script>"""


def tone():
    out = io.BytesIO()
    with wave.open(out, 'wb') as file:
        file.setnchannels(1)
        file.setsampwidth(2)
        file.setframerate(8000)
        file.writeframes(b''.join(struct.pack('<h', round(60 * math.sin(i * 2 * math.pi * 60 / 8000))) for i in range(8000)) * 180)
    return out.getvalue()


TONE = tone()


class Page(BaseHTTPRequestHandler):
    def log_message(self, *_args): pass

    def do_GET(self):
        address = urlsplit(self.path)
        if address.path == '/said':
            row = dict(parse_qsl(address.query, keep_blank_values=True))
            said.append((time.monotonic(), int(row['visit']), row['k'], row.get('v', '')))
            self.reply(b'', 'text/plain')
        elif address.path == '/tone.wav':
            self.tone()
        elif address.path == '/region':
            visits.append(time.monotonic())
            self.reply((PAGE % {'visit': len(visits)}).encode(), 'text/html; charset=utf-8')
        else:
            self.reply(b'<!doctype html><title>Other</title>', 'text/html; charset=utf-8')

    def tone(self):
        start = int((self.headers.get('Range') or 'bytes=0-')[6:].split('-')[0])
        self.send_response(206)
        self.send_header('Content-Type', 'audio/wav')
        self.send_header('Accept-Ranges', 'bytes')
        self.send_header('Content-Range', f'bytes {start}-{len(TONE) - 1}/{len(TONE)}')
        self.send_header('Content-Length', str(len(TONE) - start))
        self.end_headers()
        try:
            self.wfile.write(TONE[start:])
        except ConnectionError:
            pass  # The player has enough, or asks for another part.

    def reply(self, body, kind):
        self.send_response(200)
        self.send_header('Content-Type', kind)
        self.send_header('Cache-Control', 'no-store')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def main():
    server = ThreadingHTTPServer(('127.0.0.1', 0), Page)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        directory, rows = run(f'http://127.0.0.1:{server.server_port}/region', ['--workspace', '--probe-easel-board=live'],
                              allow_failure=True, timeout=90)
    finally:
        server.shutdown()
        server.server_close()
    probe = [r['details'] for r in rows if r['event'] == 'easel_board_probe']
    told = dict(r['message'].split(':', 1) for r in probe)
    pages = {r['message'].split(':', 1)[1]: r['windowless'] for r in probe if 'windowless' in r}
    heard = lambda visit, key: [v for _t, n, k, v in said if n == visit and k == key]
    # Out of sight: the ticks after the page heard that it is hidden.
    hidden = next((t for t, n, k, v in said if n == 3 and k == 'visibility' and v == 'hidden'), None)
    ticks = [tuple(map(float, v.split(','))) for t, n, k, v in said if n == 3 and k == 'tick' and hidden and t > hidden + .2]
    checks = {
        'woken': told.get('woken') == 'true' and told.get('again') == 'true',
        'place': told.get('place') == '#ff0000,#0000ff',
        'other_cards_refused': told.get('foreign') == '404,404,false',
        'click': told.get('clicked') == 'true' and heard(2, 'click') == ['true'],
        'typed': (heard(2, 'value') or [''])[-1] == 'hi\u0457\u2600',
        'double_click_selects': any(heard(2, 'selected')),
        'wheel': any(float(v) > 0 for v in heard(2, 'wheel')),
        'moves': int(told.get('frames', 0)) >= 45,
        'media': told.get('session') == 'true,Quiet tone' and told.get('paused') == 'true' and told.get('resumed') == 'true'
            and heard(2, 'pause') == ['true'] and heard(2, 'play') == ['true', 'true'],
        'last_frame_kept': told.get('asleep') == '#00ff00',
        'page_ended': pages.get('after sleep') == 0,
        'link_is_a_tab': told.get('away') == 'hidden',
        'goes_on_where_it_was': len(ticks) > 1 and 33 <= ticks[0][1] <= 50,
        'rests_out_of_sight': len(ticks) > 1 and ticks[-1][0] - ticks[0][0] <= 2,
        'sound_goes_on': len(ticks) > 1 and ticks[-1][1] - ticks[0][1] > 1 and pages.get('out of sight') == 1,
        'probe_passed': any(r['event'] == 'probe_result' and r['details']['pass'] for r in rows),
        'clean_exit': json.loads((Path(directory) / 'summary.json').read_text())['exit_code'] == 0,
    }
    result = {'passed': all(checks.values()), 'checks': checks, 'told': told, 'pages': pages, 'hidden_ticks': [ticks[0], ticks[-1]] if ticks else [],
              'heard': [(n, k, v) for _t, n, k, v in said if k != 'tick']}
    (Path(directory) / 'easel_live.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(result, indent=2), flush=True)
    if not result['passed']:
        raise RuntimeError('Easel live card smoke failed')


if __name__ == '__main__':
    main()
