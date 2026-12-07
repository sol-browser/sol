"""Open a real private-page context menu beside an HTML fullscreen page.

Requires two active Windows displays and uses the mouse and keyboard briefly
in windows from a disposable Sol profile. The page records every resize event
so a viewport that shrinks and recovers within one frame still fails the test.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import subprocess
import threading
import time
from uuid import uuid4

from page_keys_smoke import INPUT, user32
from smoke import ROOT


PAGE = b'''<!doctype html><title>Fullscreen fixture</title>
<body style="margin:0;background:#44a0c8">Click to enter fullscreen
<script>
function report() {
  navigator.sendBeacon(`/viewport/${!!document.fullscreenElement}/${innerWidth}/${innerHeight}`);
}
document.addEventListener('click', () => document.documentElement.requestFullscreen());
document.addEventListener('fullscreenchange', report);
addEventListener('resize', report);
</script>'''
PRIVATE_PAGE = b'<!doctype html><title>Private fixture</title><p>Open the context menu here</p>'
ENUM_WINDOW = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
ENUM_MONITOR = c.WINFUNCTYPE(w.BOOL, w.HANDLE, w.HDC, c.POINTER(w.RECT), w.LPARAM)
user32.GetForegroundWindow.restype = w.HWND
user32.GetWindow.argtypes = (w.HWND, w.UINT)
user32.GetWindow.restype = w.HWND
user32.WindowFromPoint.argtypes = (w.POINT,)
user32.WindowFromPoint.restype = w.HWND


def wait_for(predicate, description, timeout=15):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if result := predicate():
            return result
        time.sleep(.025)
    raise RuntimeError(f'Timed out waiting for {description}')


def displays():
    found = []

    @ENUM_MONITOR
    def collect(_monitor, _dc, bounds, _data):
        rect = bounds.contents
        found.append((rect.left, rect.top, rect.right, rect.bottom))
        return True

    user32.EnumDisplayMonitors(None, None, collect, 0)
    return sorted(found, key=lambda rect: (rect[:2] != (0, 0), rect[:2]))


def pid_of(hwnd):
    pid = w.DWORD()
    user32.GetWindowThreadProcessId(hwnd, c.byref(pid))
    return pid.value


def bounds(hwnd):
    rect = w.RECT()
    if not user32.GetWindowRect(hwnd, c.byref(rect)):
        raise c.WinError()
    return rect.left, rect.top, rect.right, rect.bottom


def windows(pid, title, owner=None, window_class=None):
    found = []

    @ENUM_WINDOW
    def collect(hwnd, _data):
        if pid_of(hwnd) == pid and user32.IsWindowVisible(hwnd) and user32.GetWindow(hwnd, 4) == owner:
            text = c.create_unicode_buffer(64)
            if window_class is not None:
                user32.GetClassNameW(hwnd, text, len(text))
                if text.value == window_class:
                    found.append(hwnd)
                return True
            user32.GetWindowTextW(hwnd, text, len(text))
            if text.value == title:
                found.append(hwnd)
        return True

    user32.EnumWindows(collect, 0)
    return found


def send(events):
    batch = (INPUT * len(events))(*events)
    if user32.SendInput(len(batch), batch, c.sizeof(INPUT)) != len(batch):
        raise c.WinError()


def type_keys(pid, strokes, *, unicode=False):
    if pid_of(user32.GetForegroundWindow()) != pid:
        raise RuntimeError('The test browser lost foreground before keyboard input')
    events = []
    for code, released in strokes:
        event = INPUT(type=1)
        event.ki.wVk = 0 if unicode else code
        event.ki.wScan = code if unicode else 0
        event.ki.dwFlags = (4 if unicode else 0) | (2 if released else 0)
        events.append(event)
    send(events)


def chord(pid, *keys):
    type_keys(pid, [(key, False) for key in keys] + [(key, True) for key in reversed(keys)])


def click(pid, point, *, right=False):
    wait_for(lambda: pid_of(user32.WindowFromPoint(w.POINT(*point))) == pid,
             'the test browser to be unobstructed at the click position', timeout=5)
    user32.SetCursorPos(*point)
    events = [INPUT(type=0), INPUT(type=0)]
    events[0].mi.dwFlags, events[1].mi.dwFlags = (8, 16) if right else (2, 4)
    send(events)


def point_in(hwnd):
    x, y, right, bottom = bounds(hwnd)
    return x + (right - x) * 2 // 3, y + (bottom - y) // 2


def move(hwnd, display):
    x, y, right, bottom = display
    if not user32.SetWindowPos(hwnd, None, x + 60, y + 80,
                               min(1100, right - x - 120), min(740, bottom - y - 150), 0x10):
        raise c.WinError()


def activate_start_window(pid, hwnd):
    if user32.GetForegroundWindow() == hwnd:
        return
    # The window may start behind another app on the target display. Expose
    # only this disposable window until a real click gives it the foreground.
    flags = 0x13  # SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE
    if not user32.SetWindowPos(hwnd, c.c_void_p(-1), 0, 0, 0, 0, flags):  # HWND_TOPMOST
        raise c.WinError()
    try:
        x, y, right, _ = bounds(hwnd)
        click(pid, ((x + right) // 2, y + 18))
        wait_for(lambda: user32.GetForegroundWindow() == hwnd, 'Sol foreground')
    finally:
        if not user32.SetWindowPos(hwnd, c.c_void_p(-2), 0, 0, 0, 0, flags):  # HWND_NOTOPMOST
            raise c.WinError()


def menu_windows(pid, owner):
    # Sol's menus are native windows (windows/menu_popup.cpp) with no title.
    return windows(pid, None, owner, 'SolNativeMenu')


def run(exe, fullscreen_display, menu_display, directory):
    events = []

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args):
            pass

        def do_GET(self):
            events.append(self.path)
            body = {'/fullscreen': PAGE, '/private': PRIVATE_PAGE}.get(self.path, b'')
            self.send_response(200 if body else 404)
            self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self):
            events.append(self.path)
            self.send_response(204)
            self.end_headers()

    profile = directory / 'profile'
    (profile / 'BrowserData').mkdir(parents=True)
    (profile / 'BrowserData/content-blocker-off').write_text('off\n', encoding='utf-8')
    cursor = w.POINT()
    user32.GetCursorPos(c.byref(cursor))
    stages = {}
    with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server, (directory / 'process.log').open('wb') as log:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        url = f'http://127.0.0.1:{server.server_port}'
        process = subprocess.Popen([str(exe), '--workspace', '--probe-lifecycle=hold',
                                    f'--probe-report={directory / "native.jsonl"}', f'--profile-dir={profile}',
                                    f'--probe-url={url}/fullscreen'], cwd=exe.parent, stdout=log, stderr=log)
        pid = process.pid
        try:
            main = wait_for(lambda: next(iter(windows(pid, 'Sol')), None), 'the Sol window', timeout=45)
            move(main, fullscreen_display)
            activate_start_window(pid, main)
            chord(pid, 0x11, 0x10, ord('N'))
            private = wait_for(lambda: next((hwnd for hwnd in windows(pid, 'Sol') if hwnd != main), None), 'the private window')
            move(private, menu_display)
            click(pid, point_in(private))
            wait_for(lambda: user32.GetForegroundWindow() == private, 'private-window foreground')
            chord(pid, 0x11, ord('L'))
            wait_for(lambda: pid_of(user32.GetForegroundWindow()) == pid and user32.GetForegroundWindow() != private,
                     'the private address bar')
            time.sleep(.4)  # Let the address bar finish its opening animation before typing.
            type_keys(pid, [(ord(char), up) for char in url + '/private' for up in (False, True)], unicode=True)
            chord(pid, 0x0D)
            wait_for(lambda: '/private' in events, 'the private fixture to load')
            wait_for(lambda: '/fullscreen' in events, 'the fullscreen fixture to load')
            time.sleep(.5)  # Let the test pages become visible after the navigation handoff.

            entered_at = len(events)
            click(pid, point_in(main))
            # DOM reports are in DIPs. The native root must cover the physical display.
            wait_for(lambda: bounds(main) == fullscreen_display and
                     any(path.startswith('/viewport/true/') for path in events[entered_at:]), 'HTML fullscreen')
            time.sleep(2.8)  # Wait for the fullscreen hint and initial geometry to settle.
            viewport = next(path for path in reversed(events[entered_at:]) if path.startswith('/viewport/true/'))

            def observe(name, action, ready):
                start = len(events)
                action()
                wait_for(ready, name)
                time.sleep(.5)  # Allow both DWM presentation and the renderer beacons to arrive.
                stages[name] = {'viewport_events': [path for path in events[start:] if path.startswith('/viewport/')],
                                'root_bounds': bounds(main)}

            def menu_on_other_display():
                menus = menu_windows(pid, private)
                if not menus:
                    return False
                x, y, right, bottom = bounds(menus[0])
                return (menu_display[0] <= x < right <= menu_display[2] and
                        menu_display[1] <= y < bottom <= menu_display[3] and user32.GetForegroundWindow() == menus[0])

            observe('first menu', lambda: click(pid, point_in(private), right=True), menu_on_other_display)
            observe('Escape dismissal', lambda: chord(pid, 0x1B),
                    lambda: user32.GetForegroundWindow() == private and not menu_windows(pid, private))
            observe('reused menu', lambda: click(pid, point_in(private), right=True), menu_on_other_display)
            result = {'passed': all(s['root_bounds'] == fullscreen_display and
                                    all(path == viewport for path in s['viewport_events']) for s in stages.values()),
                      'fullscreen_display': fullscreen_display, 'menu_display': menu_display, 'viewport': viewport,
                      'stages': stages, 'directory': str(directory)}
            (directory / 'comparison.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
            print(json.dumps(result, indent=2))
            if not result['passed']:
                raise RuntimeError('The other display’s menu changed the fullscreen viewport')
        finally:
            (directory / 'beacons.json').write_text(json.dumps(events, indent=2), encoding='utf-8')
            user32.SetCursorPos(cursor.x, cursor.y)
            for hwnd in windows(pid, 'Sol'):
                user32.PostMessageW(hwnd, 0x0010, 0, 0)
            try:
                process.wait(timeout=12)
            except subprocess.TimeoutExpired:
                subprocess.run(['taskkill', '/PID', str(pid), '/T', '/F'], capture_output=True)
                process.wait(timeout=10)
            server.shutdown()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--primary', action='store_true', help='Put fullscreen on the primary display instead')
    args = parser.parse_args()
    monitors = displays()
    if len(monitors) < 2:
        print('This smoke test requires two active Windows displays')
        raise SystemExit(77)  # regression.py: skipped, not failed
    fullscreen_display, menu_display = monitors[:2] if args.primary else [monitors[1], monitors[0]]
    exe = Path(os.environ.get('RED_BROWSER_TEST_EXE', ROOT / 'build/Release/apps/desktop/Release/sol.exe')).resolve()
    directory = ROOT / 'artifacts' / f'fullscreen-cross-display-{uuid4().hex[:8]}'
    print(f'Running two-display fullscreen smoke: {directory}', flush=True)
    run(exe, fullscreen_display, menu_display, directory)


if __name__ == '__main__':
    main()
