"""Hover the real Sol toolbar in a disposable profile. Moves and restores the pointer.
No global clicks or keystrokes. Capture only the test window's tooltip rectangle.
"""
import argparse
import ctypes
from ctypes import wintypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import subprocess
import threading
import time
import uuid

from PIL import ImageGrab, ImageChops
from page_keys_smoke import ROOT, EXE, user32

user32.WindowFromPoint.argtypes = [wintypes.POINT]
user32.WindowFromPoint.restype = user32.GetForegroundWindow.restype = wintypes.HWND
user32.IsChild.argtypes = [wintypes.HWND, wintypes.HWND]
user32.ClientToScreen.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]


class GuiThreadInfo(ctypes.Structure):
    _fields_ = [('size', wintypes.DWORD), ('flags', wintypes.DWORD),
                *[(key, wintypes.HWND) for key in ('active', 'focus', 'capture', 'menu', 'move', 'caret')],
                ('bounds', wintypes.RECT)]


def focus(root):
    info = GuiThreadInfo()
    info.size = ctypes.sizeof(info)
    if not user32.GetGUIThreadInfo(user32.GetWindowThreadProcessId(root, None), ctypes.byref(info)):
        raise ctypes.WinError()
    assert info.focus
    return info.focus


class Fixture(BaseHTTPRequestHandler):
    def log_message(self, *_): pass

    def do_GET(self):
        if self.path == '/clicked':
            self.server.clicked.set()
        body = b'<!doctype html><title>Toolbar</title><body style="background:#007849"><script>onclick=()=>fetch("/clicked")</script>'
        self.send_response(200)
        self.send_header('Content-Type', 'text/html')
        self.end_headers()
        self.wfile.write(body)


def check(server, mode, layout_only):
    directory = ROOT / 'artifacts' / ('toolbar-hint-' + mode + '-' + uuid.uuid4().hex[:8])
    directory.mkdir()
    print(directory, flush=True)
    report = directory / 'native.jsonl'
    origin = f'http://127.0.0.1:{server.server_port}/'
    probe = 'toolbar-hints' + ('-' + mode if mode in ('split', 'hidden') else '')
    args = [str(EXE), '--workspace', f'--probe-input={probe}', '--probe-interface-language=en',
            f'--profile-dir={directory / "profile"}', f'--probe-report={report}', f'--probe-url={origin}']
    if mode == 'developer':
        args.append('--probe-developer-mode')

    def events(name):
        if not report.exists(): return []
        return [r['details'] for line in report.read_text(encoding='utf-8').splitlines(keepends=True)
                if line.endswith('\n') and (r := json.loads(line))['event'] == name]

    def wait(name, count=1, timeout=15):
        end = time.monotonic() + timeout
        while time.monotonic() < end and process.poll() is None:
            found = events(name)
            if len(found) >= count: return found[-1]
            time.sleep(.04)
        raise RuntimeError(f'Missing {name} #{count}')

    original = wintypes.POINT()
    if not layout_only and not user32.GetCursorPos(ctypes.byref(original)):
        raise RuntimeError('No input desktop')
    root = None
    last = None
    with (directory / 'process.log').open('w') as log:
        process = subprocess.Popen(args, cwd=EXE.parent, stdout=log, stderr=log)
    try:
        obs = wait('native_input_observation', 3)
        root = int(obs['root']['handle'])
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(root, ctypes.byref(pid))
        assert pid.value == process.pid
        coords = wait('toolbar_hint_targets')
        assert 'error' not in coords, coords
        names = {'split': ['copy'], 'plain': ['copy', 'close', 'back'], 'hidden': ['menu'], 'developer': ['developer']}
        print(coords, flush=True)
        assert all(coords[name] for name in names[mode])
        if mode == 'split': assert abs(coords['copy'][0] - coords['divider'][0]) < 15
        if not layout_only: user32.SetForegroundWindow(root)
        time.sleep(.2)
        base = wintypes.POINT()
        user32.ClientToScreen(root, ctypes.byref(base))
        client = wintypes.RECT()
        user32.GetClientRect(root, ctypes.byref(client))
        scale = coords['scale']

        def foreground():
            if user32.GetForegroundWindow() != root:
                raise RuntimeError('Test window lost foreground')

        def move(x, y):
            nonlocal last
            foreground()
            last = (base.x + x, base.y + y)
            if not user32.SetCursorPos(*last):
                raise RuntimeError('SetCursorPos failed on this desktop')

        def capture(box):
            foreground()
            return ImageGrab.grab(bbox=box, all_screens=True).convert('RGB')

        for name in [] if layout_only else names[mode]:
            move(client.right // 2, client.bottom // 2)
            time.sleep(.25)
            before = len(events('toolbar_hint_shown'))
            x, y = [round(v * scale) for v in coords[name]]
            previous_focus = focus(root)
            started = time.monotonic()
            move(x, y)
            info = wait('toolbar_hint_shown', before + 1, 3)
            assert time.monotonic() - started >= .50, 'hint appeared too soon'
            left, top, right, bottom = [info[k] for k in ('left', 'top', 'right', 'bottom')]
            assert top > y and left <= x <= right
            if name == 'close': assert abs(client.right - right - 6 * scale) <= 1
            if name == 'menu': assert abs(left - 6 * scale) <= 1
            rect = (base.x + left, base.y + top, base.x + right, base.y + bottom)
            time.sleep(.14)
            assert focus(root) == previous_focus, 'hint stole focus'
            image = capture(rect)
            image.save(directory / f'{name}.png')
            # The fill continues under the translucent border: no page color along the straight edge.
            middle = image.width // 2
            edge, fill = image.getpixel((middle, 0)), image.getpixel((middle, round(2 * scale)))
            assert max(abs(a - b) for a, b in zip(edge, fill)) < 60, f'page shows through the border: {edge} {fill}'
            if mode == 'split':
                edge = info['divider']
                assert info['splitCorners'] and left < edge - 8 * scale and right > edge + 16 * scale, info
                # The top few pixels of the opaque fill span both curved borders.
                line = image.crop((round(edge - left - 7*scale), round(2*scale),
                                   round(edge - left + 15*scale), round(4*scale)))
                assert all(b - a < 10 for a, b in line.getextrema()), line.getextrema()
            if name == 'copy' and mode == 'plain':
                point = wintypes.POINT(base.x + x, base.y + (top + bottom)//2)
                hit = user32.WindowFromPoint(point)
                page = next(b for b in events('native_input_observation')[-1]['browsers']
                            if b['visible'] and int(b['parent']) == root and b['y'] > base.y and b['height'] > 100)
                handle = int(page['handle'])
                assert hit == handle or user32.IsChild(handle, hit), 'tooltip intercepted the pointer'
                # Post to the verified test page only. Never click the desktop.
                server.clicked.clear()
                user32.ScreenToClient(hit, ctypes.byref(point))
                packed = point.x | (point.y << 16)
                for message, button in [(0x201, 1), (0x202, 0)]:
                    user32.PostMessageW(hit, message, button, packed)
                assert server.clicked.wait(2), 'click did not reach the page'
            move(client.right // 2, client.bottom // 2)
            time.sleep(.4)
            after = capture(rect)
            assert ImageChops.difference(image, after).getbbox(), 'tooltip not painted or not cleared'
            print(name, info, flush=True)
        if not layout_only and mode == 'plain':
            before = len(events('toolbar_hint_shown'))
            move(*(round(v * scale) for v in coords['address']))
            time.sleep(.8)
            assert len(events('toolbar_hint_shown')) == before, 'URL should not have a tooltip'
    finally:
        pos = wintypes.POINT()
        user32.GetCursorPos(ctypes.byref(pos))
        if last == (pos.x, pos.y): user32.SetCursorPos(original.x, original.y)
        if root and process.poll() is None: user32.PostMessageW(root, 0x10, 0, 0)
        try: process.wait(timeout=6)
        except subprocess.TimeoutExpired:
            process.terminate()
            process.wait()
    assert process.returncode == 0, process.returncode


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--layout-only', action='store_true', help='Check the real CEF layout without moving the pointer')
    parser.add_argument('modes', nargs='*')
    args = parser.parse_args()
    with ThreadingHTTPServer(('127.0.0.1', 0), Fixture) as server:
        server.clicked = threading.Event()
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            for mode in args.modes or ['plain', 'split', 'hidden', 'developer']:
                check(server, mode, args.layout_only)
        finally:
            server.shutdown()
