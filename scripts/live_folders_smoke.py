"""GitHub Live Folders (docs/live-folders.md) in the real browser, from owned search answers.

--probe-live-folders feeds the folder's two GitHub searches from fixtures
(State::live_github_fixture), and a tab opened from a row loads an owned page instead of
github.com (IntegrationFixtureResource): nothing is fetched from GitHub.
Checks: creating fills the review and own lists (plain titles, drafts, review count); one Live
Folder per Space; its glyph cannot be changed from the UI; opening a row makes a pinned tab in
the folder in the row's place; an unknown key opens nothing; a refresh marks new rows and a
pull request that left the lists keeps its tab; signed out clears the rows; a failed refresh
shows; Convert to Folder keeps the tabs; unloading a pull request's tab brings its row back.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import threading
from smoke import run

EXPECTED = ['create_fills_rows', 'one_live_folder_per_space', 'glyph_is_reserved', 'open_makes_tab_in_folder',
            'unknown_key_refused', 'refresh_marks_new_rows', 'left_pull_keeps_its_tab', 'signed_out_clears_rows',
            'failure_is_shown', 'convert_keeps_tabs', 'unload_returns_row']


def main():
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args): pass
        def do_GET(self):
            body = b'<!doctype html><title>Live Folders fixture</title><h1>Live Folders fixture</h1>'
            self.send_response(200); self.send_header('Content-Type', 'text/html'); self.send_header('Content-Length', str(len(body)))
            self.end_headers(); self.wfile.write(body)
    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        directory, rows = run(f'http://127.0.0.1:{server.server_port}/live', ['--workspace', '--probe-live-folders'])
    finally:
        server.shutdown(); server.server_close()
    checks = {row['details']['check']: row['details'] for row in rows if row['event'] == 'live_folders_check'}
    finished = any(row['event'] == 'live_folders_probe_finished' for row in rows)
    print(json.dumps({'checks': checks, 'finished': finished}, indent=2))
    failed = [name for name in EXPECTED if not checks.get(name, {}).get('pass')]
    # What React drew (LiveFolderRows.tsx): both headings, three rows with one draft; after
    # opening #12, its tab is drawn inside the folder's list in the row's place.
    dom = {row['details'].get('step'): row['details'] for row in rows if row['event'] == 'live_folders_dom'}
    print(json.dumps({'dom': dom}, indent=2))
    filled, opened = dom.get('filled', {}), dom.get('opened', {})
    # The sidebar's own routes: live.create through the shell's query allowlist, and the row's button.
    if dom.get('create', {}).get('code') != 0: failed.append('create_through_sidebar_route')
    if dom.get('click', {}).get('found') is not True: failed.append('row_button_clicked')
    if not (filled.get('heads') == ['Review requests', 'Created by me'] and
            sorted(filled.get('items', [])) == ['Draft work', 'Fix sidebar & peek', 'Mine'] and filled.get('drafts') == 1):
        failed.append('sidebar_draws_rows')
    if not (sorted(opened.get('items', [])) == ['Draft work', 'Mine'] and opened.get('tabsInList') == 1):
        failed.append('sidebar_draws_tab_in_place')
    # A row's icon lines up with an opened tab's icon in the same list; the folder shows GitHub's mark.
    if not (isinstance(opened.get('rowIconX'), (int, float)) and isinstance(opened.get('tabIconX'), (int, float)) and
            abs(opened['rowIconX'] - opened['tabIconX']) <= 1):
        failed.append('rows_align_with_tabs')
    if not filled.get('githubGlyph'): failed.append('folder_shows_github_mark')
    # Expanding the folder animates its rows like the folder's tabs (useSidebarMotion.ts).
    if not dom.get('animated', {}).get('rows'): failed.append('rows_animate_on_expand')
    passed = finished and not failed
    print(json.dumps({'passed': passed, 'failed': failed, 'report': str(directory)}))
    if not passed: raise SystemExit('Live Folders smoke failed')


if __name__ == '__main__':
    main()
