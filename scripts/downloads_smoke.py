"""Real downloads through the workspace's native download manager.

Owned loopback server and a per-run downloads directory (probe override);
the user's own Downloads folder is never touched. The in-UI probe drives the
downloads; this script then checks the files on disk.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import argparse
import json
import os
import subprocess
from pathlib import Path
import threading
import time
from smoke import ROOT, run
import struct
import zlib


def png(width: int, height: int, colour: tuple[int, int, int]) -> bytes:
    """A plain RGB PNG (a real picture for Windows to preview)."""
    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    rows = b''.join(b'\0' + bytes(v for x in range(width) for v in (colour[0], (y * 255) // height, (x * 255) // width))
                    for y in range(height))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


PHOTO = png(320, 200, (220, 40, 90))

REPORT = bytes(range(256)) * 256  # 65536 bytes, recognisable content.
FIXTURE = '''<!doctype html><html lang="en"><meta charset="utf-8"><title>Downloads fixture</title>
<body style="font:16px Segoe UI;padding:32px;line-height:2.2"><h1>Downloads fixture</h1>
<a href="/download/report.pdf">report.pdf (64 KB)</a><br><a href="/download/slow.bin">slow.bin (4 MB, slow)</a><br>
<a href="/download/stream.log">stream.log (unknown size)</a><br><a href="/download/evil">hostile file name</a></body>'''.encode()
SLOW_SIZE, SLOW_CHUNK = 4 * 1024 * 1024, 16 * 1024
RESERVED = {'CON', 'PRN', 'AUX', 'NUL', *(f'COM{i}' for i in range(1, 10)), *(f'LPT{i}' for i in range(1, 10))}


def manual(port: int, target: Path) -> None:
    """A person clicks the fixture's links; downloads go to a disposable folder."""
    directory = ROOT / 'artifacts' / f'downloads-manual-{int(time.time())}'
    directory.mkdir(parents=True)
    exe = Path(os.environ.get('RED_BROWSER_TEST_EXE', ROOT / 'build/Release/apps/desktop/Release/sol.exe'))
    command = [str(exe), '--workspace', f'--profile-dir={directory / "profile"}', f'--probe-report={directory / "native.jsonl"}',
               '--probe-input', f'--probe-url=http://127.0.0.1:{port}/fixture', f'--probe-downloads-dir={target}']
    with (directory / 'process.log').open('w') as log:
        subprocess.Popen(command, cwd=exe.parent, stdout=log, stderr=log).wait()
    print(json.dumps({'directory': str(directory), 'downloads_dir': str(target), 'files': sorted(p.name for p in target.iterdir())}, indent=2))


def animation_window(window: dict) -> bool:
    """Chromium's DownloadBubbleStartedAnimationViews: an untitled, click-through popup widget."""
    # On engine 158.1.43 (before red_20) it is a visible 64x64 window, plus two
    # 0x0 ones of the same kind (2026-12-01, artifacts/20261201T020215Z-656aa6e7).
    return (window.get('class', '').startswith('Chrome_WidgetWin') and not window.get('titled') and bool(window.get('transparent'))
            and window.get('width', 0) > 0 and window.get('height', 0) > 0)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument('--manual', action='store_true')
    # Engines with red_20 (docs/cef-patches.md): Chromium's download-started
    # animation must not open its popup window when a download starts.
    parser.add_argument('--require-no-download-animation', action='store_true')
    args = parser.parse_args()
    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'
        def log_message(self, *_args):
            pass
        def send(self, body: bytes, extra: dict[str, str]):
            self.send_response(200)
            for key, value in {'Cache-Control': 'no-store', 'Content-Length': str(len(body)), **extra}.items():
                self.send_header(key, value)
            self.end_headers()
            self.wfile.write(body)
        def do_GET(self):
            if self.path == '/download/photo.png':
                self.send(PHOTO, {'Content-Type': 'image/png', 'Content-Disposition': 'attachment; filename="photo.png"'})
            elif self.path == '/download/report.pdf':
                self.send(REPORT, {'Content-Type': 'application/pdf', 'Content-Disposition': 'attachment; filename="report.pdf"'})
            elif self.path == '/download/evil':
                self.send(b'device name', {'Content-Type': 'text/plain', 'Content-Disposition': 'attachment; filename="..\\\\..\\\\CON.txt"'})
            elif self.path == '/download/slow.bin':
                self.send_response(200)
                self.send_header('Content-Type', 'application/octet-stream')
                self.send_header('Content-Disposition', 'attachment; filename="slow.bin"')
                self.send_header('Content-Length', str(SLOW_SIZE))
                self.end_headers()
                try:
                    for _ in range(SLOW_SIZE // SLOW_CHUNK):
                        self.wfile.write(b'\0' * SLOW_CHUNK)
                        time.sleep(0.1)  # ~160 KB/s: long enough to pause, resume and cancel.
                except (ConnectionError, OSError):
                    pass  # The browser canceled.
            elif self.path == '/download/stream.log':
                # No Content-Length: the UI must show an indeterminate progress bar.
                self.send_response(200)
                self.send_header('Content-Type', 'text/plain')
                self.send_header('Content-Disposition', 'attachment; filename="stream.log"')
                self.send_header('Connection', 'close')
                self.end_headers()
                try:
                    for i in range(120):
                        self.wfile.write(f'line {i}\n'.encode() * 400)
                        self.wfile.flush()
                        time.sleep(0.1)
                except (ConnectionError, OSError):
                    pass
                self.close_connection = True
            else:
                self.send(FIXTURE, {'Content-Type': 'text/html; charset=utf-8'})
    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    target = ROOT / 'artifacts' / f'downloads-{int(time.time())}'
    target.mkdir(parents=True)
    # A disposable Screenshots folder: the user's own is never read.
    screenshots = target.parent / f'{target.name}-screenshots'
    screenshots.mkdir()
    (screenshots / 'Screenshot fixture.png').write_bytes(png(400, 240, (40, 120, 230)))
    (screenshots / 'notes.txt').write_text('not a picture')
    if args.manual:
        try:
            manual(server.server_port, target)
        finally:
            server.shutdown(); server.server_close()
        return
    try:
        directory, rows = run(f'http://127.0.0.1:{server.server_port}/fixture',
                              ['--probe-downloads', f'--probe-downloads-dir={target}', f'--probe-screenshots-dir={screenshots}'],
                              allow_failure=True, timeout=100)
    finally:
        server.shutdown()
        server.server_close()
    files = sorted(p.name for p in target.iterdir())
    library = next((r['details'] for r in rows if r['event'] == 'library_downloads'), None)
    def zone(name: str) -> str:
        try:
            return (target / f'{name}:Zone.Identifier').read_text(errors='replace')
        except OSError:
            return ''
    checks = {
        'probe_passed': any(r['event'] == 'downloads_checks_pass' for r in rows),
        'chrome_bubble_disabled': any(r['event'] == 'chrome_download_bubble' and r['details'].get('disabled') for r in rows),
        # The real popover window rendered the three completed downloads.
        'popover_rendered': any(r['event'] == 'panel_rendered' and r['details'].get('kind') == 'downloads'
                                and r['details'].get('rows', 0) >= 3 for r in rows),
        'report_content': (target / 'report.pdf').read_bytes() == REPORT if (target / 'report.pdf').exists() else False,
        'no_overwrite': (target / 'report (1).pdf').exists(),
        # Chromium pre-cleans some names before our sanitizer (unit-tested separately).
        # Library's Retry downloaded photo.png again as "photo (1).png".
        'retry_downloaded': (target / 'photo (1).png').read_bytes() == PHOTO if (target / 'photo (1).png').exists() else False,
        'device_name_neutralised': len(files) == 5 and 'photo.png' in files and not any(n.split('.')[0].upper() in RESERVED for n in files),
        'nothing_outside_directory': not (target.parent / 'CON.txt').exists(),
        'canceled_file_removed': not any(n.startswith('slow.bin') or n.endswith('.crdownload') for n in files),
        # Windows Mark-of-the-Web lets SmartScreen check files the user opens.
        'mark_of_the_web': 'ZoneId=' in zone('report.pdf'),
        # Library > Downloads in the real shell (downloads-probe.ts libraryDownloads).
        'library_downloads': bool(library),
        'library_capture': (directory / 'library-downloads.png').is_file() and (directory / 'library-downloads.png').stat().st_size > 1000,
        'screenshot_folder_untouched': sorted(p.name for p in screenshots.iterdir()) == ['Screenshot fixture.png', 'notes.txt'],
        # Library asked before reading Windows' Screenshots folder (user decision 2026-12-01).
        'screenshots_asked_first': bool(library) and library.get('screenshotsAskedFirst') is True,
    }
    new_windows = next((r['details'].get('windows', []) for r in rows if r['event'] == 'download_new_windows'), None)
    checks['new_windows_recorded'] = new_windows is not None
    if args.require_no_download_animation:
        checks['no_download_animation'] = new_windows is not None and not any(animation_window(w) for w in new_windows)
    summary = {'passed': all(checks.values()), 'checks': checks, 'new_windows': new_windows, 'files': files, 'library': library, 'zone_identifier': zone('report.pdf'),
               'run': directory.name, 'downloads_dir': str(target),
               'states': [r['details'] for r in rows if r['event'] in ('download_started', 'download_state')]}
    (directory / 'downloads.json').write_text(json.dumps(summary, indent=2) + '\n')
    print(json.dumps(summary, indent=2))
    if not summary['passed']:
        raise SystemExit('Downloads acceptance failed')


if __name__ == '__main__':
    main()
