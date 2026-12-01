"""Full history page (sol://ui/history.html) through actual CEF.

Visits /alpha and /beta, opens the page with Ctrl+Shift+H's path, checks it
runs as a Chrome-style tab in the trusted UI profile (not the web profile), that a shell
command from it is refused (403), that selecting both visits and "Delete
selected" removes them from the store, and that it cannot navigate away.
A seeded v2 profile exercises literal search, day counts and address suggestions.
"""
from contextlib import closing
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import sqlite3
import threading
import time
from uuid import uuid4
from smoke import ROOT, run

PAGES = {'/alpha': 'Alpha page', '/beta': 'Beta page'}


def main():
    profile = ROOT / 'artifacts' / f'history-page-index-{uuid4().hex[:8]}' / 'profile'
    database = profile / 'BrowserData' / 'history.sqlite3'
    database.parent.mkdir(parents=True)
    with closing(sqlite3.connect(database)) as db, db:
        db.executescript('''PRAGMA application_id=1380271176;
            PRAGMA user_version=2;
            CREATE TABLE visits(id INTEGER PRIMARY KEY, url TEXT NOT NULL, title TEXT NOT NULL, visited_at INTEGER NOT NULL);
            CREATE INDEX visits_time ON visits(visited_at);
            CREATE INDEX visits_url ON visits(url, visited_at);
            CREATE TABLE downloads(id INTEGER PRIMARY KEY, name TEXT NOT NULL, path TEXT NOT NULL, origin TEXT NOT NULL,
                state TEXT NOT NULL, received INTEGER NOT NULL, total INTEGER NOT NULL, finished_at INTEGER NOT NULL);
            CREATE TABLE favicons(host TEXT PRIMARY KEY, png BLOB NOT NULL, updated_at INTEGER NOT NULL);
            CREATE INDEX favicons_time ON favicons(updated_at);''')
        now = int(time.time() * 1000)
        db.executemany('INSERT INTO visits(url,title,visited_at) VALUES(?,?,?)', [
            ('https://history-index.test/literal', '100%_done fixture', now - 120_000),
            ('https://history-index.test/wildcard', '100XYdone fixture', now - 60_000)])

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args): pass
        def do_GET(self):
            title = PAGES.get(self.path, 'Fixture')
            body = f"<!doctype html><html lang='en'><title>{title}</title><h1>{title}</h1>".encode()
            self.send_response(200)
            self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers(); self.wfile.write(body)
    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        directory, rows = run(f'http://127.0.0.1:{server.server_port}/alpha', ['--probe-history=page'], allow_failure=True, profile=profile)
    finally:
        server.shutdown(); server.server_close()
    opened = next((r['details'] for r in rows if r['event'] == 'history_page_opened'), {})
    messages = [r['details']['message'] for r in rows if r['event'] == 'history_page_probe']
    steps = [r['details']['step'] for r in rows if r['event'] == 'history_probe_step']
    with closing(sqlite3.connect(database)) as db:
        migrated = db.execute('PRAGMA user_version').fetchone()[0] == 3
    checks = {
        'opened_as_trusted_ui_tab': opened.get('chrome_style') is True and opened.get('ui_profile') is True and opened.get('registered') is True,
        'not_in_web_profile': opened.get('web_profile') is False,
        'shell_command_refused': 'RED_HISTORY_PAGE:shell_command:403' in messages,
        'rendered_visits': any(m.startswith('RED_HISTORY_PAGE:rows:') and int(m.rsplit(':', 1)[1]) >= 2 for m in messages),
        'legacy_history_migrated': migrated,
        'indexed_literal_list_and_days': 'RED_HISTORY_PAGE:indexed:true' in messages,
        'indexed_address_suggestion': any(r['event'] == 'command_input_probe' and r['details'].get('indexedHistory') is True for r in rows),
        'deleted_selected_from_store': 'RED_HISTORY_PAGE:deleted:0' in messages and 'deleted_through_page' in steps,
        'navigation_locked': 'RED_HISTORY_PAGE:locked:sol://ui/history.html' in messages,
        'probe_passed': any(r['event'] == 'probe_result' and r['details']['pass'] for r in rows),
    }
    result = {'passed': all(checks.values()), 'checks': checks, 'opened': opened, 'messages': messages}
    (directory / 'history_page.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2), flush=True)
    if not result['passed']: raise RuntimeError('History page smoke failed')


if __name__ == '__main__': main()
