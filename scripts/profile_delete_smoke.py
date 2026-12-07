"""Deleting a profile in Settings (docs/profiles.md, "Deleting a profile").

First run: a profile with a live page is deleted through its card and dialog;
its Space moves to Default and the page reopens there. The profile's folders
stay (Chromium holds them) and are listed for removal. Second run on the same
Sol profile: they are gone before any website profile loads.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from threading import Thread
import json
import sqlite3
from smoke import run


def main():
    class Fixture(BaseHTTPRequestHandler):
        def log_message(self, *_): pass
        def do_GET(self):
            body = b'<!doctype html><title>Profile delete fixture</title><h1>Profile delete fixture</h1><input aria-label="Unsaved input">'
            self.send_response(200); self.send_header('Content-Type', 'text/html'); self.send_header('Content-Length', str(len(body)))
            self.end_headers(); self.wfile.write(body)
    with ThreadingHTTPServer(('127.0.0.1', 0), Fixture) as server:
        Thread(target=server.serve_forever, daemon=True).start()
        try:
            directory, rows = run(f'http://127.0.0.1:{server.server_port}/profiles-delete', ['--probe-organization'])
            profile = directory / 'profile'
            ui = [row['details'] for row in rows if row['event'] == 'profile_settings_ui']
            assert [item['phase'] for item in ui] == ['delete-preview', 'deleted'] and all(item['passed'] for item in ui), ui
            box, viewport = ui[0]['dialog'], ui[0]['viewport']
            assert box['x'] >= 0 and box['y'] >= 0 and box['right'] <= viewport['width'] and box['bottom'] <= viewport['height'], ui
            for image in ('profile-delete-dialog.png', 'profile-deleted.png'): assert (directory / image).stat().st_size > 1000, image
            snapshot = next(row['details'] for row in rows if row['event'] == 'organization_checks_pass')
            assert [item['id'] for item in snapshot['profiles']] == ['default'], snapshot['profiles']
            with sqlite3.connect(profile / 'BrowserData' / 'workspace.sqlite3') as db:
                assert db.execute("SELECT count(*) FROM browsing_profiles").fetchone()[0] == 1
                assert db.execute("SELECT profile_id FROM spaces WHERE name='Doomed space'").fetchone()[0] == 'default'
            listed = (profile / 'BrowserData' / 'deleted_profiles.txt').read_text(encoding='utf-8').split()
            assert len(listed) == 1, listed
            doomed = listed[0]
            folders = [profile / f'Profile-{doomed}', profile / 'BrowserData' / f'Profile-{doomed}']
            assert all(folder.exists() for folder in folders), 'the loaded profile kept its folders until exit'
            # Second start on the same Sol profile removes them.
            # Installed Sol always runs the workspace (main_win.cpp); without it nothing opens the tree.
            second, _ = run(f'http://127.0.0.1:{server.server_port}/after-delete', ['--workspace'], profile=profile)
        finally: server.shutdown()
    assert not any(folder.exists() for folder in folders), [str(folder) for folder in folders if folder.exists()]
    assert not (profile / 'BrowserData' / 'deleted_profiles.txt').exists()
    assert (profile / 'Default').exists(), 'the default profile is untouched'
    print(json.dumps({'passed': True, 'ui': ui, 'deleted': doomed, 'screenshots': str(directory), 'restart': str(second)}, indent=2), flush=True)


if __name__ == '__main__': main()
