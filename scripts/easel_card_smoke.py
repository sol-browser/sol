"""Page cards of an Easel through actual CEF (docs/easels.md).

A fixture page is scrolled to three colour bands, the capture window adds that area to a new Easel, and the
board shows it. Every later visit is a page without a window: the 2nd paints other colours (the card must
show them), the 3rd leads to another host as an expired sign-in does, the 4th fails. After those two the
card keeps its last good picture. The page also tries a popup, a dialog and a permission prompt.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import threading
from smoke import run

PALETTES = [('#ff0000', '#00ff00', '#0000ff'), ('#ffff00', '#00ffff', '#ff00ff')]
visits = []


class Page(BaseHTTPRequestHandler):
    def log_message(self, *_args): pass

    def do_GET(self):
        if self.path != '/region':
            self.reply(200 if self.path == '/login' else 404, '<!doctype html><title>Sign in</title><body style="background:#000">')
            return
        visits.append({'cookie': 'seen=1' in (self.headers.get('Cookie') or ''), 'host': self.headers.get('Host')})
        count = len(visits)
        if count == 3:
            self.send_response(302)
            self.send_header('Location', f'http://localhost:{self.server.server_port}/login')
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        if count == 4:
            self.reply(500, '<!doctype html><title>Broken</title>')
            return
        bands = ''.join(f'<div style="position:absolute;left:0;width:100%;top:{1400 + i * 100}px;height:100px;background:{c}"></div>'
                        for i, c in enumerate(PALETTES[count - 1]))
        pester = '<script>window.open("/login");Notification.requestPermission();setTimeout(()=>alert(1),50)</script>' if count > 1 else ''
        self.reply(200, f'<!doctype html><html lang="en"><title>Region {count}</title><body style="margin:0;height:4000px">{bands}{pester}')

    def reply(self, code, text):
        body = text.encode()
        self.send_response(code)
        self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.send_header('Set-Cookie', 'seen=1; Path=/')
        self.send_header('Cache-Control', 'no-store')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def main():
    server = ThreadingHTTPServer(('127.0.0.1', 0), Page)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        directory, rows = run(f'http://127.0.0.1:{server.server_port}/region', ['--workspace', '--probe-easel-board=card'],
                              allow_failure=True, timeout=90)
    finally:
        server.shutdown()
        server.server_close()
    said = dict(r['details']['message'].split(':', 1) for r in rows if r['event'] == 'easel_board_probe')
    card = json.loads(next((r['details']['card'] for r in rows if r['event'] == 'easel_card_waiting'), '{}'))
    end = next((r['details'] for r in rows if r['event'] == 'easel_board_saved'), {})
    refreshed = [r['details']['code'] for r in rows if r['event'] == 'easel_card_refreshed']
    checks = {
        'added_from_capture': any(r['event'] == 'easel_card_added' and r['details']['ok'] for r in rows),
        'place_kept': card.get('scroll', {}).get('y') == 1400 and card.get('region', {}).get('h') == 300 and card.get('region', {}).get('y') == 0,
        'captured_colours': said.get('first') == ','.join(PALETTES[0]),
        'refreshed_colours': said.get('second') == ','.join(PALETTES[1]),
        'title_refreshed': said.get('title') == 'Region 2',
        'signed_in_visit': len(visits) == 4 and all(v['cookie'] for v in visits[1:]),
        'moved_keeps_picture': said.get('moved') == 'moved|' + ','.join(PALETTES[1]),
        'error_keeps_picture': said.get('failed') == 'failed|' + ','.join(PALETTES[1]),
        'codes': refreshed == [0, 409, 502],
        'nothing_waits': end.get('waiting') == 0,
        'old_picture_dropped': end.get('pictures') == 1,
        'no_page_left': end.get('windowless') == 0,
        'probe_passed': any(r['event'] == 'probe_result' and r['details']['pass'] for r in rows),
    }
    result = {'passed': all(checks.values()), 'checks': checks, 'said': said, 'card': card, 'visits': visits, 'codes': refreshed,
              'end': {k: v for k, v in end.items() if k != 'document'}}
    (Path(directory) / 'easel_card.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(result, indent=2), flush=True)
    if not result['passed']:
        raise RuntimeError('Easel card smoke failed')


if __name__ == '__main__':
    main()
