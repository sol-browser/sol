"""Measure Sol popup openings on the interactive desktop using a disposable profile.

Sends real mouse clicks and key presses (SendInput): they move the user's pointer and type into the
focused window. Run only after the user says they are away from the PC.
"""

import argparse
from contextlib import contextmanager
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import statistics
import subprocess
import threading
import time
import uuid
import re

from PIL import Image, ImageChops, ImageGrab

from page_keys_smoke import EXE, ROOT, INPUT, sol_window, user32, write_settings
from memory_report import kind as process_kind, processes as sol_processes


TITLES = {'menu': 'Menu', 'command': 'Command bar'}
gdi32 = ctypes.windll.gdi32
user32.GetDC.argtypes = [wintypes.HWND]
user32.GetDC.restype = wintypes.HDC
user32.ReleaseDC.argtypes = [wintypes.HWND, wintypes.HDC]
gdi32.CreateCompatibleDC.argtypes = [wintypes.HDC]
gdi32.CreateCompatibleDC.restype = wintypes.HDC
gdi32.CreateDIBSection.argtypes = [wintypes.HDC, ctypes.c_void_p, wintypes.UINT,
                                   ctypes.POINTER(ctypes.c_void_p), wintypes.HANDLE, wintypes.DWORD]
gdi32.CreateDIBSection.restype = wintypes.HANDLE
gdi32.SelectObject.argtypes = [wintypes.HDC, wintypes.HANDLE]
gdi32.SelectObject.restype = wintypes.HANDLE
gdi32.DeleteObject.argtypes = [wintypes.HANDLE]
gdi32.DeleteDC.argtypes = [wintypes.HDC]
gdi32.BitBlt.argtypes = [wintypes.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                        wintypes.HDC, ctypes.c_int, ctypes.c_int, wintypes.DWORD]
user32.GetForegroundWindow.restype = wintypes.HWND
user32.GetDpiForWindow.argtypes = [wintypes.HWND]
user32.GetDpiForWindow.restype = wintypes.UINT
user32.WindowFromPoint.argtypes = [wintypes.POINT]
user32.WindowFromPoint.restype = wintypes.HWND
user32.MonitorFromWindow.argtypes = [wintypes.HWND, wintypes.DWORD]
user32.MonitorFromWindow.restype = wintypes.HMONITOR
ctypes.windll.kernel32.GetTickCount64.restype = ctypes.c_ulonglong


class BitmapHeader(ctypes.Structure):
    _fields_ = [('size', wintypes.DWORD), ('width', wintypes.LONG), ('height', wintypes.LONG),
                ('planes', wintypes.WORD), ('depth', wintypes.WORD), ('compression', wintypes.DWORD),
                ('image_size', wintypes.DWORD), ('x_resolution', wintypes.LONG), ('y_resolution', wintypes.LONG),
                ('colors', wintypes.DWORD), ('important_colors', wintypes.DWORD)]


class MonitorInfo(ctypes.Structure):
    _fields_ = [('size', wintypes.DWORD), ('monitor', wintypes.RECT), ('work', wintypes.RECT), ('flags', wintypes.DWORD)]


def center_window(window, dpi=None):
    monitor = user32.MonitorFromWindow(window, 2)  # MONITOR_DEFAULTTONEAREST.
    if dpi is not None:
        measure = ctypes.windll.shcore.GetDpiForMonitor
        measure.argtypes = [wintypes.HMONITOR, ctypes.c_int, ctypes.POINTER(wintypes.UINT), ctypes.POINTER(wintypes.UINT)]
        matches = []
        callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HMONITOR, wintypes.HDC,
                                         ctypes.POINTER(wintypes.RECT), wintypes.LPARAM)

        @callback_type
        def find(candidate, _dc, _rect, _data):
            x, y = wintypes.UINT(), wintypes.UINT()
            if measure(candidate, 0, ctypes.byref(x), ctypes.byref(y)) == 0 and x.value == dpi:
                matches.append(candidate)
            return True

        user32.EnumDisplayMonitors(None, None, find, 0)
        if not matches:
            raise RuntimeError(f'No monitor configured at {dpi} DPI')
        if monitor not in matches:
            monitor = matches[0]
    info = MonitorInfo(ctypes.sizeof(MonitorInfo))
    user32.GetMonitorInfoW.argtypes = [wintypes.HMONITOR, ctypes.POINTER(MonitorInfo)]
    if not user32.GetMonitorInfoW(monitor, ctypes.byref(info)):
        raise ctypes.WinError()
    left, top, right, bottom = bounds(window)
    x = max(info.work.left, (info.work.left + info.work.right - (right - left)) // 2)
    y = max(info.work.top, (info.work.top + info.work.bottom - (bottom - top)) // 2)
    if not user32.SetWindowPos(window, None, x, y, 0, 0, 0x15):  # No resize, z-order change or activation.
        raise ctypes.WinError()


@contextmanager
def screen_patch(box):
    """Read only a small rectangle from the composed desktop; exclude the cursor."""
    x, y, right, bottom = box
    width, height = right - x, bottom - y
    header = BitmapHeader(ctypes.sizeof(BitmapHeader), width, -height, 1, 32)
    pixels = ctypes.c_void_p()
    desktop = user32.GetDC(None)
    memory_dc = gdi32.CreateCompatibleDC(desktop)
    bitmap = gdi32.CreateDIBSection(memory_dc, ctypes.byref(header), 0, ctypes.byref(pixels), None, 0)
    old = gdi32.SelectObject(memory_dc, bitmap)

    def capture():
        if not gdi32.BitBlt(memory_dc, 0, 0, width, height, desktop, x, y, 0x40CC0020):  # CAPTUREBLT | SRCCOPY
            raise ctypes.WinError()
        gdi32.GdiFlush()
        return Image.frombytes('RGB', (width, height), ctypes.string_at(pixels, width * height * 4), 'raw', 'BGRX')

    try:
        if not (desktop and memory_dc and bitmap and old):
            raise ctypes.WinError()
        yield capture
    finally:
        if old:
            gdi32.SelectObject(memory_dc, old)
        if bitmap:
            gdi32.DeleteObject(bitmap)
        if memory_dc:
            gdi32.DeleteDC(memory_dc)
        if desktop:
            user32.ReleaseDC(None, desktop)


def owner_pid(window):
    pid = wintypes.DWORD()
    if window:
        user32.GetWindowThreadProcessId(window, ctypes.byref(pid))
    return pid.value


def require_foreground(pid):
    window = user32.GetForegroundWindow()
    if owner_pid(window) != pid:
        raise RuntimeError('The disposable Sol instance lost the foreground')
    return window


def bounds(window, *, client=False):
    rect = wintypes.RECT()
    if client:
        origin = wintypes.POINT()
        if not (user32.GetClientRect(window, ctypes.byref(rect)) and
                user32.ClientToScreen(window, ctypes.byref(origin))):
            raise ctypes.WinError()
        return origin.x, origin.y, origin.x + rect.right, origin.y + rect.bottom
    if not user32.GetWindowRect(window, ctypes.byref(rect)):
        raise ctypes.WinError()
    return rect.left, rect.top, rect.right, rect.bottom


def send(*events):
    batch = (INPUT * len(events))()
    for item, (key, flags) in zip(batch, events):
        if key:
            item.type = 1
            item.ki.wVk, item.ki.dwFlags = key, flags
        else:
            item.mi.dwFlags = flags
    if user32.SendInput(len(batch), batch, ctypes.sizeof(INPUT)) != len(batch):
        raise RuntimeError('SendInput failed')


def wait_for(read, timeout, description):
    deadline = time.perf_counter() + timeout
    while time.perf_counter() < deadline:
        result = read()
        if result:
            return result
        time.sleep(.015)
    raise RuntimeError(description)


def rows(report):
    if not report.exists():
        return []
    # Ignore the last line if it was read mid-write.
    data = report.read_text(encoding='utf-8')
    return [json.loads(line) for line in data.split('\n')[:-1]]


def memory(exe, profile, pid, receipt):
    report = subprocess.Popen([str(exe), f'--profile-dir={profile}', f'--memory-report={receipt}'], cwd=exe.parent,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    report.wait(timeout=10)
    wait_for(lambda: receipt.exists() and receipt.stat().st_size, 3, 'Sol did not write the memory report')
    browsers = json.loads(receipt.read_text(encoding='utf-8'))
    if browsers['browserProcessId'] != pid:
        raise RuntimeError('The memory report came from a different Sol instance')
    roles = {}
    for browser in browsers['browsers']:
        roles.setdefault(browser['rendererHostId'], []).append(browser['role'])
    all_processes = sol_processes()
    ids = {pid}
    while children := {row['pid'] for row in all_processes if row['parent'] in ids} - ids:
        ids.update(children)
    samples = []
    for row in all_processes:
        if row['pid'] not in ids:
            continue
        client = re.search(r'--renderer-client-id=(\d+)', row['cmd'])
        host = int(client.group(1)) if client else None
        samples.append({'pid': row['pid'], 'kind': process_kind(row['cmd']), 'renderer_host': host,
                        'started': row['started'], 'private_bytes': row['private'], 'roles': roles.get(host, [])})
    return {'processes': len(samples), 'per_process': samples,
            'popup_renderers': [row for row in samples if any(
                role.startswith('sol:menu-') or role == 'sol:command-bar' for role in row['roles'])]}


def open_popup(kind, pid, root, report, screenshot=None):
    box = bounds(root, client=True)
    x, y, right, bottom = box
    scale = user32.GetDpiForWindow(root) / 96
    if kind == 'menu':
        pointer = wintypes.POINT(x + round(26 * scale), y + round(15 * scale))
        user32.SetCursorPos(pointer.x, pointer.y)
        if owner_pid(user32.WindowFromPoint(pointer)) != pid:
            raise RuntimeError('The logo is occluded')
        patch_x, patch_y = x + round(90 * scale), y + round(70 * scale)
    else:
        reference_height = min(round(388 * scale), bottom - y - round(76 * scale))
        patch_x, patch_y = (x + right) // 2, y + (bottom - y - reference_height) // 2 + round(20 * scale)
    patch_box = patch_x, patch_y, patch_x + round(32 * scale), patch_y + round(24 * scale)
    time.sleep(.25)
    offset = len(rows(report))
    opened, presented = ('menu_opened', 'menu_presented') if kind == 'menu' else ('command_open', 'popup_presented')
    events = {}
    first = None
    with screen_patch(patch_box) as capture:
        baseline = capture()
        require_foreground(pid)
        start_tick = ctypes.windll.kernel32.GetTickCount64()
        start = time.perf_counter()
        if kind == 'menu':
            send((0, 2), (0, 4))  # Left button down and up.
        else:
            send((0x11, 0), (ord('L'), 0), (ord('L'), 2), (0x11, 2))
        while time.perf_counter() - start < 3:
            require_foreground(pid)
            before = time.perf_counter()
            histogram = ImageChops.difference(baseline, capture()).convert('L').histogram()
            after = time.perf_counter()
            if first is None and sum(histogram[8:]) >= sum(histogram) * .30:
                first = (before, after)
            if presented not in events:
                relevant = rows(report)[offset:]
                events = {row['event']: row['tick_ms'] for row in relevant if row['event'] == opened or
                          (row['event'] == presented and (kind == 'menu' or row['details']['command']))}
            if first and presented in events and after - start >= (events[presented] - start_tick) / 1000 + .35:
                break
            time.sleep(.002)
    if opened not in events or presented not in events:
        raise RuntimeError(f'Did not observe {opened} and {presented} in {report}')

    popup = require_foreground(pid)
    title = ctypes.create_unicode_buffer(128)
    user32.GetWindowTextW(popup, title, len(title))
    window_class = ctypes.create_unicode_buffer(128)
    user32.GetClassNameW(popup, window_class, len(window_class))
    native_class = 'SolNativeMenu' if kind == 'menu' else 'SolNativeCommandBar'
    if not title.value.endswith(TITLES[kind]) and window_class.value != native_class:
        raise RuntimeError(f'Did not get focus in the {kind} popup')
    left, top, r, b = bounds(popup, client=True)
    if not (left < patch_box[0] < patch_box[2] < r and top < patch_box[1] < patch_box[3] < b):
        raise RuntimeError('The sampling rectangle was outside the popup interior')
    if first is None:
        raise RuntimeError('No visible change in the popup interior')
    if screenshot:
        ImageGrab.grab(bbox=(left, top, r, b), all_screens=True).save(screenshot)
    return {
        'visible_ms': round(1000 * (first[1] - start), 2),
        'capture_ms': round(1000 * (first[1] - first[0]), 2),
        'open_event_ms': events[opened] - start_tick,
        'present_event_ms': events[presented] - start_tick,
    }


def dismiss(pid, root):
    require_foreground(pid)
    send((0x1B, 0), (0x1B, 2))
    wait_for(lambda: user32.GetForegroundWindow() == root, 3, 'Escape did not return focus to Sol')
    time.sleep(.4)


def trial(exe, url, directory, profile, kind, number, *, prime=False):
    directory.mkdir()
    report = directory / 'native.jsonl'
    with (directory / 'process.log').open('w', encoding='utf-8') as log:
        process = subprocess.Popen([str(exe), '--workspace', '--probe-input', '--probe-interface-language=en',
            f'--profile-dir={profile}', f'--probe-url={url}', f'--probe-report={report}'],
            cwd=exe.parent, stdout=log, stderr=log)
        root = None
        try:
            root = wait_for(lambda: sol_window(process.pid), 20, 'Sol did not show its workspace')
            center_window(root)
            wait_for(lambda: any(row['event'] == 'native_input_observation' and row['details']['native_input_area']
                                 for row in rows(report)), 20, 'The CEF page did not own a native input area')
            if prime:
                # Let the persisted ad-blocker cache finish its first-run setup.
                time.sleep(12)
                return
            user32.SetForegroundWindow(root)
            wait_for(lambda: user32.GetForegroundWindow() == root, 2, 'Could not foreground the disposable Sol window')
            time.sleep(.8)
            result = {'dpi': user32.GetDpiForWindow(root),
                      'startup': memory(exe, profile, process.pid, directory / 'browsers-startup.json')}
            result['cold'] = open_popup(kind, process.pid, root, report, directory / f'{kind}.png' if number == 1 else None)
            result[f'first_{kind}'] = memory(exe, profile, process.pid, directory / f'browsers-first-{kind}.json')
            dismiss(process.pid, root)
            result['warm'] = open_popup(kind, process.pid, root, report)
            dismiss(process.pid, root)
            return result
        finally:
            if root:
                user32.PostMessageW(root, 0x10, 0, 0)  # WM_CLOSE.
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                subprocess.run(['taskkill', '/PID', str(process.pid), '/T', '/F'], capture_output=True)


class Page(BaseHTTPRequestHandler):
    def do_GET(self):
        body = b'<!doctype html><title>Popup performance fixture</title><body style="background:#fff"></body>'
        self.send_response(200)
        self.send_header('Content-Type', 'text/html')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *_):
        pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, default=EXE)
    parser.add_argument('--trials', type=int, default=10, help='fresh processes per popup')
    parser.add_argument('--kind', choices=(*TITLES, 'both'), default='both')
    args = parser.parse_args()
    if args.trials < 1:
        parser.error('--trials must be positive')
    server = ThreadingHTTPServer(('127.0.0.1', 0), Page)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    directory = ROOT / 'artifacts' / (datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ-popup-') + uuid.uuid4().hex[:8])
    directory.mkdir(parents=True)
    print(directory, flush=True)
    results = {kind: [] for kind in TITLES if args.kind in (kind, 'both')}
    url = f'http://localhost:{server.server_port}'
    profiles = {kind: directory / f'{kind}-profile' for kind in results}
    try:
        for kind, profile in profiles.items():
            (profile / 'Default').mkdir(parents=True)
            write_settings(profile, {})
            trial(args.exe.resolve(), url, directory / f'{kind}-prime', profile, kind, 0, prime=True)
        for number in range(1, args.trials + 1):
            for kind, profile in profiles.items():
                sample = trial(args.exe.resolve(), url, directory / f'{kind}-{number:02}', profile, kind, number)
                results[kind].append(sample)
                (directory / 'samples.json').write_text(json.dumps(results, indent=2) + '\n', encoding='utf-8')
                sample_receipt = sample[f'first_{kind}']
                print(json.dumps({'kind': kind, 'trial': number, 'dpi': sample['dpi'], 'cold': sample['cold'], 'warm': sample['warm'],
                                  'process_count': [sample['startup']['processes'], sample_receipt['processes']],
                                  'popup_renderers': sample_receipt['popup_renderers']}), flush=True)
    finally:
        server.shutdown()
        server.server_close()
    for kind, samples in results.items():
        print(kind, {phase: statistics.median(sample[phase]['visible_ms'] for sample in samples) for phase in ('cold', 'warm')})


if __name__ == '__main__':
    main()
