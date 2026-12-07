"""Resize a normal Sol window and check the workspace traffic and final page size.

Runs a loopback fixture in a disposable profile. SetWindowPos uses the regular
Windows bounds path without taking the mouse. Use --baseline for a build with
window-geometry counters but without the layout-only resize path.
"""
import argparse
from contextlib import closing
import ctypes as c
from ctypes import wintypes as w
from ctypes import wintypes as w
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import sqlite3
import subprocess
from threading import Thread
import time
from uuid import uuid4

from fullscreen_cross_display_smoke import bounds, user32, wait_for, windows
from library_perf_experiment import seed
from smoke import ROOT


user32.GetDpiForWindow.argtypes = (w.HWND,)
user32.PostMessageW.argtypes = (w.HWND, w.UINT, w.WPARAM, w.LPARAM)
user32.SetWindowPos.argtypes = (w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT)


PAGE = b'''<!doctype html><title>Window resize fixture</title><h1>Window resize fixture</h1>
<script>
let timer;
function report() {
  clearTimeout(timer);
  timer = setTimeout(() => navigator.sendBeacon(`/size/${innerWidth}/${innerHeight}`), 100);
}
addEventListener('resize', report);
report();
</script>'''


def percentile95(values):
    return round(sorted(values)[int(.95 * (len(values) - 1))], 3)


def geometry_rows(trace):
    return [row['details'] for row in map(json.loads, trace.read_text(encoding='utf-8').splitlines())
            if row['event'] == 'window_geometry']


def measure(directory, url, viewport, args):
    profile = directory / 'profile'
    seed(profile, url, 1, args.tabs)
    (profile / 'Default').mkdir()  # An existing workspace skips first-run welcome.
    with closing(sqlite3.connect(profile / 'BrowserData/settings.sqlite3')) as db, db:
        db.executescript('CREATE TABLE preferences(id INTEGER PRIMARY KEY, value TEXT NOT NULL);'
                         'PRAGMA application_id=1380271184; PRAGMA user_version=1;')
        preferences = dict(schema=1, searchEngine='google', downloadDirectory='', askDownload=False,
                           startup='restore', homepage='https://www.google.com/', shortcuts={},
                           backdrop=args.backdrop, littleSolLinks=False)
        db.execute('INSERT INTO preferences VALUES(1,?)', (json.dumps(preferences),))
    trace = directory / 'timing.jsonl'
    executable = Path(os.environ.get('RED_BROWSER_TEST_EXE', ROOT / 'build/Release/apps/desktop/Release/sol.exe'))
    with (directory / 'process.log').open('w', encoding='utf-8') as log:
        process = subprocess.Popen([str(executable), '--workspace', f'--profile-dir={profile}',
                                    f'--trace-tab-switches={trace}', f'{url}?tab=0'],
                                   cwd=executable.parent, stdout=log, stderr=log)
        hwnd = None
        try:
            hwnd = wait_for(lambda: next(iter(windows(process.pid, 'Sol')), None), 'test window')
            wait_for(lambda: viewport, 'initial page viewport')
            time.sleep(1)
            left, top, right, bottom = bounds(hwnd)
            width, height = right - left, bottom - top
            dpi = user32.GetDpiForWindow(hwnd)
            initial = viewport[-1]
            # Sample counters after startup. The extra move uses screen coordinates only.
            move_only = 0x15  # SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE
            size_only = 0x16  # SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE
            if not user32.SetWindowPos(hwnd, None, left + 1, top, 0, 0, move_only):
                raise c.WinError()
            before = geometry_rows(trace)
            timings = []
            shifts = [*range(2, 122, 2), *range(118, 40, -2)]
            for shift in shifts:
                started = time.perf_counter()
                if not user32.SetWindowPos(hwnd, None, 0, 0, width + shift, height + shift, size_only):
                    raise c.WinError()
                elapsed = time.perf_counter() - started
                timings.append(elapsed * 1000)
                time.sleep(max(0, .0167 - elapsed))
            expected = tuple(size + round(shifts[-1] * 96 / dpi) for size in initial)
            # At fractional DPI the initial and final widths can round in different directions.
            tolerance = int(dpi % 96 != 0)
            wait_for(lambda: all(abs(actual - target) <= tolerance
                                 for actual, target in zip(viewport[-1], expected)),
                     f'final page viewport {expected}', timeout=5)
            # One additional position-only change samples the counters after the last resize settles.
            if not user32.SetWindowPos(hwnd, None, left, top, 0, 0, move_only):
                raise c.WinError()
            steps = geometry_rows(trace)[len(before):]
            full, layout, snapshot_us, shell_bytes = (int(steps[-1][key] - before[-1][key]) for key in
                ('workspace_publishes', 'layout_publishes', 'snapshot_microseconds', 'shell_bytes'))
            layout_bytes = [after['shell_bytes'] - prior['shell_bytes']
                            for prior, after in zip([before[-1], *steps], steps)
                            if after['workspace_publishes'] == prior['workspace_publishes'] and
                            after['layout_publishes'] == prior['layout_publishes'] + 1]
            changed = [row for row in steps if row['client_changed']]
            result = {'dpi': dpi, 'backdrop': args.backdrop, 'saved_tabs': args.tabs,
                      'resize_steps': len(timings), 'geometry_changes': len(changed),
                      'full_publishes': full, 'layout_publishes': layout, 'shell_bytes': shell_bytes,
                      'layout_message_p95_bytes': percentile95(layout_bytes) if layout_bytes else None,
                      'full_snapshot_build_ms': snapshot_us / 1000,
                      'native_callback_p95_ms': percentile95([row['callback_ms'] for row in changed]),
                      'set_window_pos_p95_ms': percentile95(timings), 'viewport': viewport[-1]}
            (directory / 'summary.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
            print(json.dumps(result, indent=2), flush=True)
            if len(changed) != len(timings):
                raise AssertionError('Every native resize step must update the workspace geometry')
            # A real change elsewhere in the workspace can still publish a full snapshot.
            # If one is already pending, it can also carry that step's geometry.
            if not args.baseline and (layout + full < len(timings) or
                                      len(layout_bytes) < len(timings) * .9 or
                                      not 0 < result['layout_message_p95_bytes'] < 512):
                raise AssertionError('Window geometry must use the existing layout-only update')
        finally:
            if hwnd:
                user32.PostMessageW(hwnd, 0x0010, 0, 0)  # WM_CLOSE, scoped to the fixture process.
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                subprocess.run(['taskkill', '/PID', str(process.pid), '/T', '/F'], capture_output=True)
                process.wait(timeout=5)
    if process.returncode != 0:
        raise RuntimeError(f'Test browser exited with code {process.returncode}')


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--baseline', action='store_true')
    parser.add_argument('--backdrop', choices=('none', 'mica', 'acrylic'), default='none')
    parser.add_argument('--tabs', type=int, default=320)
    args = parser.parse_args()
    if not 1 <= args.tabs <= 400:
        parser.error('Use 1–400 saved tabs')
    directory = ROOT / 'artifacts' / f'window-resize-{uuid4().hex[:8]}'
    viewport = []

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args):
            pass

        def do_GET(self):
            self.send_response(200)
            self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.end_headers()
            self.wfile.write(PAGE)

        def do_POST(self):
            viewport.append(tuple(map(int, self.path.removeprefix('/size/').split('/'))))
            self.send_response(204)
            self.end_headers()

    with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
        Thread(target=server.serve_forever, daemon=True).start()
        print(directory, flush=True)
        try:
            measure(directory, f'http://127.0.0.1:{server.server_port}/fixture', viewport, args)
        finally:
            server.shutdown()


if __name__ == '__main__':
    main()
