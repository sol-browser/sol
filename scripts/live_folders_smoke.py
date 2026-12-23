"""GitHub Live Folders (docs/live-folders.md) in the real browser, from owned search answers.

--probe-live-folders feeds the folder's list and CI searches from fixtures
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
import sys
from smoke import ROOT, run

EXPECTED = ['pull_beside_anchor', 'pull_details', 'create_fills_rows', 'one_live_folder_per_space', 'glyph_is_reserved', 'open_makes_tab_in_folder',
            'unknown_key_refused', 'refresh_marks_new_rows', 'left_pull_keeps_its_tab', 'signed_out_clears_rows',
            'failure_is_shown', 'convert_keeps_tabs', 'unload_returns_row']


def main():
    class Handler(BaseHTTPRequestHandler):
        avatar_requests = 0
        def log_message(self, *_args): pass
        def do_GET(self):
            if self.path in ('/live/avatar.png', '/live-restart/avatar.png'):
                Handler.avatar_requests += 1
                body = (ROOT / 'apps/browser-ui/src/site-icons/github.png').read_bytes()
                self.send_response(200)
                self.send_header('Content-Type', 'image/png')
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            body = b'<!doctype html><title>Live Folders fixture</title><h1>Live Folders fixture</h1>'
            self.send_response(200); self.send_header('Content-Type', 'text/html'); self.send_header('Content-Length', str(len(body)))
            self.end_headers(); self.wfile.write(body)
    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        restart = '--restart' in sys.argv
        url = f'http://127.0.0.1:{server.server_port}/live' + ('-restart' if restart else '')
        flags = ['--workspace', '--probe-live-folders']
        directory, rows = run(url, flags)
        if restart:
            profile = directory / 'profile'
            files = profile / 'BrowserData' / 'figma-recents.v1.dpapi'
            assert b'Owned restart fixture' not in files.read_bytes()
            assert Handler.avatar_requests == 1
            directory, rows = run(url, flags, profile=profile)
            before = next(r['details'] for r in rows if r['event'] == 'card_cache_before_hover')
            assert before == {'avatar': True, 'figma': True, 'mail': True, 'calendar': True}, before
            assert not files.exists(), 'Cleared snapshot survived shutdown'
            assert not (profile / 'BrowserData' / 'sidebar-indicators.v1.dpapi').exists()
            print('Restart restored four snapshots before hover and cleared indicators on disk')
    finally:
        server.shutdown(); server.server_close()
    checks = {row['details']['check']: row['details'] for row in rows if row['event'] == 'live_folders_check'}
    finished = any(row['event'] == 'live_folders_probe_finished' for row in rows)
    print(json.dumps({'checks': checks, 'finished': finished}, indent=2))
    failed = [name for name in EXPECTED if not checks.get(name, {}).get('pass')]
    # What React drew (LiveFolderRows.tsx): both headings, three rows with one draft; after
    # opening #12, its tab is drawn inside the folder's list in the row's place.
    dom = {row['details'].get('step'): row['details'] for row in rows if row['event'] in ('live_folders_dom','integration_document')}
    print(json.dumps({'dom': dom}, indent=2))
    filled, opened = dom.get('filled', {}), dom.get('opened', {})
    # The sidebar's own routes: live.create through the shell's query allowlist, and the floating preview button.
    if dom.get('create', {}).get('code') != 0: failed.append('create_through_sidebar_route')
    if dom.get('anchor', {}).get('found') is not True: failed.append('pull_anchor_missing')
    if not (filled.get('heads') == ['Review requests', 'Created by me'] and
            sorted(filled.get('items', [])) == ['Draft work', 'Fix sidebar & peek', 'Mine'] and filled.get('drafts') == 1):
        failed.append('sidebar_draws_rows')
    if not (sorted(opened.get('items', [])) == ['Draft work', 'Mine'] and opened.get('tabsInList') == 1):
        failed.append('sidebar_draws_tab_in_place')
    # A row's icon lines up with an opened tab's icon in the same list; the folder shows GitHub's mark.
    if not (isinstance(opened.get('rowIconX'), (int, float)) and isinstance(opened.get('tabIconX'), (int, float)) and
            abs(opened['rowIconX'] - opened['tabIconX']) <= 1):
        failed.append('rows_align_with_tabs')
    if filled.get('previewTargets') != 3 or opened.get('previewTargets') != 3:
        failed.append('preview_available_before_and_after_open')
    opened_panels = [r for r in rows if r['event'] == 'panel_open' and r['details'].get('kind') == 'integration']
    if dom.get('draft', {}).get('checks') != 'pending' or len(opened_panels) != 1:
        failed.append('pull_preview_moves_without_reopening')
    preview = dom.get('preview', {})
    if any(r['event'] == 'popup_presented' and r['details'].get('motion_enabled') for r in rows):
        if not any(r['event'] == 'integration_move_started' for r in rows): failed.append('hover_motion_missing')
    if Handler.avatar_requests != 1: failed.append('author_avatar_not_reused')
    if not preview.get('avatar'): failed.append('pull_author_avatar')
    if not (preview.get('fits') and preview.get('checks') == 'success' and all(
            part in preview.get('text', '') for part in ('sol-probe/app', '#12', 'Fix sidebar & peek', 'octo', '3', 'In review'))):
        failed.append('hover_shows_pull_details_beside_sidebar')
    if not filled.get('githubGlyph'): failed.append('folder_shows_github_mark')
    # Expanding the folder animates its rows like the folder's tabs (useSidebarMotion.ts).
    if not dom.get('animated', {}).get('rows'): failed.append('rows_animate_on_expand')
    passed = finished and not failed
    print(json.dumps({'passed': passed, 'failed': failed, 'report': str(directory)}))
    if not passed: raise SystemExit('Live Folders smoke failed')


if __name__ == '__main__':
    main()
