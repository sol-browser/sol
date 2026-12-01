"""Real Release/CEF tab unloading with a probe-only low-memory signal."""
from collections import Counter
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import sqlite3
import threading
import uuid
from urllib.parse import urlsplit

from smoke import ROOT, run


def prepare_profile(case, unload_minutes=60):
    profile = ROOT / 'artifacts' / f'memory-pressure-{case}-{uuid.uuid4().hex[:8]}' / 'profile'
    data = profile / 'BrowserData'
    data.mkdir(parents=True)
    (data / 'content-blocker-off').write_text('off\n', encoding='ascii')
    with sqlite3.connect(data / 'settings.sqlite3') as db:
        db.executescript('PRAGMA application_id=1380271184; PRAGMA user_version=1;'
                         'CREATE TABLE preferences(id INTEGER PRIMARY KEY CHECK(id=1), value TEXT NOT NULL);')
        db.execute('INSERT INTO preferences VALUES (1, ?)', (json.dumps({
            'schema': 1, 'searchEngine': 'google', 'downloadDirectory': '', 'askDownload': False,
            'startup': 'restore', 'homepage': 'https://example.com/', 'shortcuts': {}, 'contentBlocker': False,
            'unloadMinutes': unload_minutes,
        }),))
    return profile


def run_case(case, source_html=''):
    requests = Counter()

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            path = urlsplit(self.path).path
            requests[path] += 1
            prompt = """
                <button style="position:absolute;left:40px;top:40px;width:140px;height:50px">Edit draft</button>
                <script>addEventListener('beforeunload', event => {
                    event.preventDefault(); event.returnValue = '';
                });</script>
            """ if case == 'veto' and path == '/source' else ''
            extra = source_html if path == '/source' else ''
            body = f'<!doctype html><title>{path}</title>{prompt}{extra}'.encode()
            self.send_response(200)
            self.send_header('Content-Type', 'text/html')
            self.send_header('Cache-Control', 'no-store')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    profile = prepare_profile(case, 0 if case == 'never' else 60)

    with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        query = '?pressure-veto' if case == 'veto' else ''
        try:
            directory, rows = run(f'http://127.0.0.1:{server.server_port}/source{query}',
                                  ['--probe-link-headers=unload', '--probe-unload=pressure'], profile=profile, timeout=85)
        finally:
            server.shutdown()

    steps = {row['details']['step']: row['details'] for row in rows if row['event'] == 'pressure_probe_step'}
    unload = [row['details'] for row in rows if row['event'] == 'tab_unloaded']
    hidden = sum(row['event'] == 'unload_probe_hidden_row' for row in rows)
    histories = [row['details']['restored'] for row in rows if row['event'] == 'tab_history_restored']
    print(json.dumps({'case': case, 'run': directory.name, 'steps': steps, 'unload': unload,
                      'requests': dict(requests), 'histories': histories, 'hidden': hidden}, indent=2))
    assert set(steps) == {'normal', 'first', 'recovered', 'reopened'}, case
    assert all(step[tab]['listed'] for step in steps.values() for tab in ('source', 'second', 'other')), case
    assert all(steps['normal'][tab]['live'] for tab in ('source', 'second', 'other')), case
    assert all(steps[step]['other']['active'] and steps[step]['other']['live']
               for step in ('normal', 'first', 'recovered')), case
    assert steps['reopened']['source']['active'] and steps['reopened']['source']['live'] and hidden == 0, case
    assert all(item['memory_pressure'] for item in unload), case
    if case == 'never':
        assert not unload and not histories and requests['/source'] == 1, case
        assert all(steps[step][tab]['live'] for step in ('first', 'recovered') for tab in ('source', 'second')), case
    elif case == 'veto':
        assert [item['closed'] for item in unload] == [False, True], case
        assert steps['first']['source']['live'] and steps['first']['second']['live'], case
        assert steps['recovered']['source']['live'] and not steps['recovered']['second']['live'], case
        assert requests['/source'] == 1 and not histories, case
    else:
        assert [item['closed'] for item in unload] == [True] and histories == [True], case
        assert all(not steps[step]['source']['live'] and steps[step]['second']['live']
                   for step in ('first', 'recovered')), case
        assert requests['/source'] == 2, case
    return directory, rows


if __name__ == '__main__':
    for scenario in ('pressure', 'never', 'veto'):
        run_case(scenario)
    print(json.dumps({'passed': True}))
