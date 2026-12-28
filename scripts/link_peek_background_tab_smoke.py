"""A tab opened in the background from inside Link Peek, and closing it.

A pinned tab on localhost links to 127.0.0.1 (another site): a plain click opens
Link Peek. Ctrl+click on a link in the preview opens a background tab. It must
never show over or behind the preview, and closing it must keep the preview.
Closing the source tab still closes its preview. Clicks are DevTools input
events (no real mouse or keyboard). Evidence: peek_tab_step from native code.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import threading
from smoke import run

LINK = ("<!doctype html><title>{0}</title><a href='{1}' style='position:fixed;left:0;top:0;width:200px;"
        "height:200px;display:block;background:#ccc'>link</a>")
WANT = {  # step: (peek, peek_focused, tabs, on_screen)
    'opened': (True, True, 0, 0),
    'background': (True, True, 1, 0),
    'tab_closed': (True, True, 0, 0),
    'source_closed': (False, False, 0, 0),
}


def main():
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_): pass

        def do_GET(self):
            port = self.server.server_port
            if self.path == '/set?peek-tab':
                self.send_response(302); self.send_header('Location', f'http://localhost:{port}/source?peek-tab'); self.end_headers(); return
            if self.path.startswith('/source'): body = LINK.format('Source', f'http://127.0.0.1:{port}/target')
            elif self.path == '/target': body = LINK.format('Target', f'http://127.0.0.1:{port}/other')
            else: body = '<!doctype html><title>Page</title><body style="background:#123">page</body>'
            body = body.encode()
            self.send_response(200); self.send_header('Content-Type', 'text/html'); self.send_header('Content-Length', str(len(body)))
            self.end_headers(); self.wfile.write(body)

    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        directory, rows = run(f'http://127.0.0.1:{server.server_port}/set?peek-tab', ['--probe-link-headers'], allow_failure=True)
    finally:
        server.shutdown(); server.server_close()
    steps = {d['step']: (d['peek'], d['peek_focused'], d['tabs'], d['on_screen'])
             for d in (r['details'] for r in rows if r['event'] == 'peek_tab_step')}
    wrong = {step: {'got': steps.get(step), 'want': want} for step, want in WANT.items() if steps.get(step) != want}
    print(json.dumps({'passed': not wrong, 'steps': steps, 'wrong': wrong, 'report': str(directory)}, indent=2))
    if wrong: raise SystemExit('Background tab opened from Link Peek is handled wrongly')


if __name__ == '__main__':
    main()
