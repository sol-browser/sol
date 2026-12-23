"""Sandboxed CEF DOM-reader acceptance; synthetic HTTPS pages, no real account."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
import threading
import uuid
from smoke import ROOT, run

class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_args): pass
    figma_reads = 0
    def reply(self, data):
        body = json.dumps(data).encode()
        self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        space = '11111111-1111-4111-8111-111111111111'
        if self.path == '/api/v3/loadUserContent' and body == {}:
            return self.reply({'recordMap': {'space': {space: {}}, 'space_view': {'a': {'value': {'space_id': space}}}}})
        if self.path == '/api/v3/getRecentPageVisits' and body == {'spaceId': space}:
            return self.reply({'pages': [
                {'id': '2' * 32, 'name': 'Older', 'visitedAt': 1234567891200},
                {'id': space, 'name': 'Newest', 'visitedAt': 1234567891234},
                {'id': 'https://example.org/', 'visitedAt': 9999999999999}]})
        self.send_error(400)

    def do_GET(self):
        if self.path == '/api/recent_files':
            Handler.figma_reads += 1
            if Handler.figma_reads == 2:
                return self.send_error(401)
            if Handler.figma_reads == 3:
                return self.reply({'meta': {'recent_files': [{'key': '../bad'}]}})
            return self.reply({'meta': {'recent_files': [
                {'key': 'abc', 'name': 'Old', 'updated_at': '2025-02-01T10:00:00Z'},
                {'key': 'xyz', 'name': 'Older', 'touched_at': '2026-01-01T10:00:00Z'},
                {'key': 'abc', 'name': 'Newest', 'touched_at': '2026-11-01T10:00:00.000Z'},
                {'key': '../evil', 'name': 'Invalid'}]}})
        body=b'<!doctype html><title>Owned integration start</title><h1>Fixture</h1>'
        self.send_response(200);self.send_header('Content-Type','text/html');self.send_header('Content-Length',str(len(body)));self.end_headers();self.wfile.write(body)

if __name__=='__main__':
    server=ThreadingHTTPServer(('127.0.0.1',0),Handler)
    threading.Thread(target=server.serve_forever,daemon=True).start()
    profile=ROOT/'artifacts'/('google-integrations-fixture-'+uuid.uuid4().hex[:8])/'profile'
    try: directory,rows=run(f'http://127.0.0.1:{server.server_port}/start',['--workspace','--probe-google-integrations'],profile=profile,allow_failure=True)
    finally: server.shutdown();server.server_close()
    first=lambda event:next((r['details'] for r in rows if r['event']==event),{})
    checks={event:first(event).get('passed') is True for event in (
        'mail_badges_before_hover','figma_cached','figma_stale_snapshot','figma_signed_out','figma_invalid_response','calendar_meeting_cached',
        'figma_account','notion_account','notion_open_in_pin','notion_create_in_pin','notion_revoke_only_this_host',
        'figma_coalesced','calendar_favorite_reminder','calendar_dismiss_keeps_agenda',
        'calendar_dismiss_survives_refresh','calendar_rescheduled_visible','calendar_create_in_original_favorite',
        'google_mail_reader','google_calendar_reader','google_stale_reader',
        'background_fixture_pinned','background_gmail_while_away','calendar_favorite_placed',
        'background_calendar_while_unloaded','background_gmail_no_unread_is_empty')}
    workers=[r['event'] for r in rows if r['event'] in ('mailbox_worker_created','mailbox_worker_closed')]
    # Hidden browsers serve Calendar only (3 jobs: the first read and 2 forced agenda refreshes). Gmail reads its Atom feed
    # and opens no browser (integrations/gmail_feed.h); Outlook Mail, removed on 2026-12-21, used 3 more.
    checks['figma_signed_out_clears_disk'] = not (profile/'BrowserData'/'figma-recents.v1.dpapi').exists()
    checks['figma_request_count'] = Handler.figma_reads == 3  # initial + forced 401 + retry
    checks['serial_workers_close']=workers==['mailbox_worker_created','mailbox_worker_closed']*3
    checks['workers_offscreen_in_profile']=len(workers)==6 and all(
        r['details'].get('offscreen') is True and r['details'].get('same_profile') is True
        for r in rows if r['event']=='mailbox_worker_created')
    joins = [r for r in rows if r['event'] == 'shared_sidebar_action' and
             r['details'].get('method') == 'integration.joinMeeting']
    checks['calendar_stale_rejected_then_join_clicked'] = len(joins) == 2
    checks['calendar_join_destination'] = first('calendar_join_destination').get('passed') is True
    checks['native_probe']=first('probe_result').get('pass') is True
    result={'passed':all(checks.values()),'checks':checks,'profile':str(profile),'live_accounts':False}
    (directory/'google_integrations.json').write_text(json.dumps(result,indent=2))
    print(json.dumps(result,indent=2),flush=True)
    if not result['passed']:raise SystemExit(1)
