"""An Easel board (sol://ui/easel/<id>.html) through actual CEF, with a restart.

First run: a new board opens as a trusted tab, refuses commands of the shell, the history page
and the board list, keeps its address, takes a pasted text, link and picture, and saves them.
Second run, same profile: the board's tab comes back with everything on it, and the list names it.
Third run: the board, pinned, leaves memory behind another tab and opens again.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import threading
from smoke import run


class Page(BaseHTTPRequestHandler):
    def log_message(self, *_args): pass

    def do_GET(self):
        body = b"<!doctype html><html lang='en'><title>Alpha page</title><h1>Alpha</h1>"
        self.send_response(200)
        self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def details(rows, event):
    return next((r['details'] for r in rows if r['event'] == event), {})


def said(rows):
    return dict(r['details']['message'].split(':', 1) for r in rows if r['event'] == 'easel_board_probe')


def main():
    server = ThreadingHTTPServer(('127.0.0.1', 0), Page)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f'http://127.0.0.1:{server.server_port}/alpha'
    try:
        directory, first = run(url, ['--workspace', '--probe-easel-board=first'], allow_failure=True, timeout=60)
        _, again = run(url, ['--workspace', '--probe-easel-board=again'], allow_failure=True, timeout=60, profile=Path(directory) / 'profile')
        _, unload = run(url, ['--workspace', '--probe-easel-board=unload'], allow_failure=True, timeout=60, profile=Path(directory) / 'profile')
    finally:
        server.shutdown()
        server.server_close()
    opened, saved, one, two = details(first, 'easel_board_opened'), details(first, 'easel_board_saved'), said(first), said(again)
    three, reopened = said(unload), details(unload, 'easel_board_opened')
    items = json.loads(saved.get('document') or '{"items":[]}')['items']
    kinds = sorted(item['type'] for item in items)
    checks = {
        'trusted_tab': opened.get('ui_profile') is True and opened.get('registered') is True,
        'other_commands_refused': [one.get(k) for k in ('shell_command', 'history_command', 'list_command')] == ['403'] * 3,
        'bad_input_refused': [one.get(k) for k in ('file_link', 'bad_picture', 'stale_save')] == ['400', '415', '409'],
        'pasted_and_drawn': one.get('drawn') == '1,1,1,1',
        'saved': one.get('status') == 'saved' and saved.get('title') == 'Smoke board' and kinds == ['link', 'picture', 'text'],
        'text_on_one_line': any(item['type'] == 'text' and item['h'] < 40 for item in items),
        'navigation_locked': one.get('locked', '').startswith('sol://ui/easel/'),
        'listed_after_restart': two.get('listed') == 'Smoke board',
        'restored_after_restart': two.get('restored') == '1,1,1,1,Smoke board',
        'left_memory': details(unload, 'easel_board_unloaded').get('closed') is True and details(unload, 'easel_board_gone').get('live') is False,
        'trusted_after_unload': reopened.get('ui_profile') is True and reopened.get('registered') is True,
        'restored_after_unload': three.get('restored') == '1,1,1,1,Smoke board',
        'probes_passed': all(any(r['event'] == 'probe_result' and r['details']['pass'] for r in rows) for rows in (first, again, unload)),
    }
    result = {'passed': all(checks.values()), 'checks': checks, 'first': one, 'again': two, 'unload': three, 'saved': saved}
    (Path(directory) / 'easel_board.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(result, indent=2), flush=True)
    if not result['passed']:
        raise RuntimeError('Easel board smoke failed')


if __name__ == '__main__':
    main()
