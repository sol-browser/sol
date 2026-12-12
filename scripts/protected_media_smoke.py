"""Open the real Spotify player in a disposable Sol profile and check the native mount.

Covers whichever engine plays protected tabs (docs/codecs.md): Windows' WebView2
Runtime when it is present, else the castLabs ECS helper (or with
SOL_PROTECTED_MEDIA_ENGINE=ecs). Sol's probe report names the engine and its window.
"""
import argparse
import ctypes
from ctypes import wintypes as wt
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import subprocess
from threading import Event, Thread
import time
import uuid

from page_keys_smoke import ROOT, chord, click, keys, sol_window, user32, write_settings
from spotify_ecs_host import GuiThreadInfo, owner_pid, rect, until


def records(path, event):
    if not path.exists():
        return []
    found = []
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            continue
        if row.get('event') == event:
            found.append(row.get('details', row))
    return found


def helper_window(root, sol_pid):
    found = []
    callback_type = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

    def visit(hwnd, _):
        parent = user32.GetParent(hwnd)
        if owner_pid(hwnd) != sol_pid and owner_pid(parent) == sol_pid and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True

    user32.EnumChildWindows(root, callback_type(visit), 0)
    return next(iter(found), None)


def client_box(hwnd):
    origin = wt.POINT()
    assert user32.ClientToScreen(hwnd, ctypes.byref(origin))
    return origin.x, origin.y, *rect(hwnd, client=True)[2:]


def check_viewport(child):
    host = client_box(user32.GetParent(child))
    outer = rect(child)
    inner = client_box(child)
    assert outer == host and inner == host, f'Host {host}, Electron frame {outer}, Electron client {inner}'
    gdi = ctypes.windll.gdi32
    region = gdi.CreateRectRgn(0, 0, 0, 0)
    try:
        assert user32.GetWindowRgn(child, region) == 3, 'Electron needs a rounded clipping region'
        assert not gdi.PtInRegion(region, 0, 0), 'Electron corner is square'
        assert gdi.PtInRegion(region, outer[2] // 2, outer[3] // 2), 'Electron region does not fill the page'
    finally:
        gdi.DeleteObject(region)


def check_edge_hit_test(child):
    send = user32.SendMessageTimeoutW
    send.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM, wt.UINT, wt.UINT, ctypes.POINTER(ctypes.c_size_t)]
    send.restype = wt.LPARAM
    x, y, width, height = rect(child)
    for left, top in ((x, y + height // 2), (x + width - 1, y + height // 2),
                      (x + width // 2, y + height - 1), (x + width - 1, y + height - 1)):
        point = (left & 0xffff) | ((top & 0xffff) << 16)
        result = ctypes.c_size_t()
        assert send(child, 0x84, 0, point, 0x2, 1000, ctypes.byref(result)), 'Electron did not answer WM_NCHITTEST'
        assert not 10 <= result.value <= 17, f'Electron exposes a resize edge at {(left, top)}'


def check_surface_on_top(root, child):
    """The Sol host must be on top and the actual runtime below it must receive clicks."""
    name = ctypes.create_unicode_buffer(64)
    user32.GetClassNameW(child, name, 64)
    assert name.value == 'SolProtectedMediaHost', f'Unexpected player host {name.value}'
    parent = user32.GetParent(child)
    until("WebView2 surface above the mount's own windows", lambda: user32.GetWindow(parent, 5) == child, 5)
    def runtime_fills_host():
        runtime = user32.GetWindow(child, 5)
        return runtime and user32.IsWindowVisible(runtime) and rect(runtime) == client_box(child)
    until('visible runtime fills the Sol player host', runtime_fills_host, 5)
    if in_foreground(root):  # Otherwise another window may cover the page centre.
        # IsWindowVisible can precede the end of the tab switch animation.
        def centre_hit():
            x, y, width, height = rect(child)
            target = user32.WindowFromPoint(wt.POINT(x + width // 2, y + height // 2))
            return in_foreground(root) and user32.IsChild(child, target)
        until('page centre hits a WebView2 descendant', centre_hit, 5)
        print('The page centre hits WebView2.', flush=True)
    else:
        print('Sol was not in front: the page-centre hit was not checked.', flush=True)


def keyboard_target():
    info = GuiThreadInfo()
    info.size = ctypes.sizeof(info)
    return info.focus if user32.GetGUIThreadInfo(0, ctypes.byref(info)) else None


def in_foreground(root):
    return user32.GetAncestor(user32.GetForegroundWindow(), 2) == root


def activate_test_window(root):
    if not in_foreground(root):
        user32.SetForegroundWindow(root)
    try:
        until('foreground Sol test window', lambda: in_foreground(root), 5)
    except RuntimeError as exc:
        foreground = user32.GetForegroundWindow()
        raise RuntimeError(f'{exc}; expected {root}, foreground {foreground} (PID {owner_pid(foreground)})') from exc


def focus_view(root, child):
    until('foreground Sol test window', lambda: in_foreground(root), 5)
    targets = []

    def hit():
        x, y, width, height = rect(child)
        targets.clear()
        for column, row in ((3, 2), (2, 2), (3, 3), (2, 3)):
            point = wt.POINT(x + width * column // 4, y + height * row // 4)
            target = user32.WindowFromPoint(point)
            targets.append((target, owner_pid(target)))
            if (target == child or user32.IsChild(child, target)) and in_foreground(root):
                return point
        return None

    try:
        point = until('the Electron tab receives native clicks', hit, 5)
    except RuntimeError as exc:
        raise RuntimeError(f'{exc}; Electron {child}, area {rect(child)}, targets {targets}') from exc
    previous_focus = keyboard_target()
    click(point.x, point.y)
    try:
        until('keyboard focus follows the native click into Electron',
              lambda: user32.IsChild(child, keyboard_target()), 5)
    except RuntimeError as exc:
        raise RuntimeError(f'{exc}; focus before {previous_focus}, after {keyboard_target()}, Electron {child}') from exc


class Page(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        self.server.received.set()
        self.send_response(200)
        self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.end_headers()
        self.wfile.write(b'<title>Ordinary Sol tab</title>')


def webview_port(profile):
    # Only this disposable WebView2 process has a loopback debugging endpoint.
    port_file = profile / 'BrowserData/ProtectedMedia/WebView2/EBWebView/DevToolsActivePort'
    until('temporary WebView2 debugging port', port_file.exists, 8)
    port = int(port_file.read_text().splitlines()[0])
    # Match the runtime started with this run's disposable user data directory.
    # Keep other WebView2 command lines out of test logs.
    env = dict(os.environ, SOL_SMOKE_WEBVIEW_DATA=str(port_file.parent))
    command = r"""
$ErrorActionPreference = 'Stop'
$runtime = @(Get-CimInstance Win32_Process -Filter "Name = 'msedgewebview2.exe'" |
    Where-Object { $_.CommandLine -and $_.CommandLine.Contains($env:SOL_SMOKE_WEBVIEW_DATA) -and
        $_.CommandLine -match '(?:^|\s)"?--remote-debugging-port=0(?:"|\s|$)' -and
        $_.CommandLine -notmatch '(?:^|\s)"?--type=' })
if ($runtime.Count -ne 1) { throw 'Expected one WebView2 browser process for the smoke profile' }
$occlusion = $false
$webAuth = $false
foreach ($arg in [regex]::Matches($runtime[0].CommandLine, '--disable-(features|blink-features)=([^"\s]+)')) {
    $features = $arg.Groups[2].Value.Split(',')
    if ($arg.Groups[1].Value -eq 'features') { $occlusion = $features -ccontains 'CalculateNativeWinOcclusion' }
    if ($arg.Groups[1].Value -eq 'blink-features') { $webAuth = $features -ccontains 'WebAuth' }
}
if (!$occlusion -or !$webAuth) { throw "Missing expected WebView2 switches (occlusion=$occlusion, WebAuth=$webAuth)" }
"""
    subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', command],
                   env=env, timeout=12, check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    print('WebView2 production switches verified in the browser process', flush=True)
    return port


def exercise_fullscreen(profile, report, root, child):
    port = webview_port(profile)
    initial = rect(root)
    for mode in ('enter', 'exit'):
        subprocess.run(['node', str(ROOT / 'scripts/protected_media_fullscreen.mjs'), str(port), mode],
                       timeout=12, check=True)
        def transitioned():
            events = records(report, 'page_fullscreen')
            if not events or events[-1]['fullscreen'] != (mode == 'enter'):
                return False
            if mode == 'enter':
                return rect(child) == client_box(root) and rect(child) == client_box(user32.GetParent(child))
            return rect(root) == initial and rect(child) == client_box(user32.GetParent(child)) and rect(child) != client_box(root)
        until('WebView2 fullscreen ' + mode, transitioned, 8)
        check_surface_on_top(root, child)
    check_viewport(child)
    print('WebView2 HTML fullscreen entered and restored the original window.', flush=True)
    return port


def exercise_pointer_form(profile, root, child):
    """Send a real click to an isolated form with only a dummy value."""
    port = webview_port(profile)
    subprocess.run(['node', str(ROOT / 'scripts/protected_media_return.mjs'), str(port), 'pointer'], timeout=35, check=True)

    def form(mode):
        return json.loads(subprocess.check_output(
            ['node', str(ROOT / 'scripts/protected_media_fullscreen.mjs'), str(port), mode], text=True, timeout=12))

    point = form('form')
    x, y, _, _ = client_box(child)
    x += round(point['x'] * point['scale'])
    y += round(point['y'] * point['scale'])
    # Put only the disposable fixture in front. Windows can refuse
    # SetForegroundWindow for a background runner even though it owns the test.
    user32.SetWindowPos.argtypes = [wt.HWND, wt.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.UINT]
    user32.SetWindowPos.restype = wt.BOOL
    assert user32.SetWindowPos(root, -1, 0, 0, 0, 0, 0x13), 'Could not raise the test window'
    try:
        target = user32.WindowFromPoint(wt.POINT(x, y))
        assert user32.IsChild(child, target), 'The test button is covered by another window'
        assert not (user32.GetAsyncKeyState(0x01) & 0x8000), 'The primary mouse button is already pressed'
        click(x, y)
    finally:
        user32.SetWindowPos(root, -2, 0, 0, 0, 0, 0x13)  # Restore ordinary stacking.
    assert form('form-result') == {'clicks': 1, 'submits': 1}, 'Native click did not submit the test form'
    print('A native click submitted the focused WebView2 password form.', flush=True)


def main(exe, foreground, fullscreen=False, login=None, pointer_form=False):
    directory = ROOT / 'artifacts' / ('protected-media-' + uuid.uuid4().hex[:8])
    profile = directory / 'profile'
    (profile / 'Default').mkdir(parents=True)
    write_settings(profile, {})
    print(directory, flush=True)
    report = directory / 'sol.jsonl'
    base = [str(exe), '--workspace', f'--profile-dir={profile}']
    spotify = 'https://open.spotify.com/'
    server = ThreadingHTTPServer(('127.0.0.1', 0), Page)
    server.received = Event()
    Thread(target=server.serve_forever, daemon=True).start()
    ordinary = f'http://127.0.0.1:{server.server_port}/'
    handle = None
    env = os.environ.copy()
    if fullscreen or login or pointer_form:
        env['WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS'] = '--remote-debugging-address=127.0.0.1 --remote-debugging-port=0'
    process = subprocess.Popen(base + [f'--probe-report={report}', '--probe-input', spotify], cwd=exe.parent, env=env)
    try:
        def window():
            if process.poll() is not None:
                raise RuntimeError(f'Sol exited before opening a window ({process.returncode})')
            return sol_window(process.pid)

        handle = until('Sol window', window, 25)

        def ready():
            rows = records(report, 'protected_media_tab')
            if rows and rows[-1]['failed']:
                raise RuntimeError('The Protected Media tab failed to load')
            return next((row for row in rows if row['committed'] and row['mounted']), None)

        loaded = until('protected Spotify page', ready, 90)
        assert loaded['profile'] == 'default'
        engine = loaded.get('engine', 'helper')
        print(f'Engine: {engine}', flush=True)
        if login:
            assert engine == 'system', 'Spotify login test requires WebView2'
            script = 'protected_media_return.mjs' if login == 'return' else 'protected_media_login.mjs'
            subprocess.run(['node', str(ROOT / 'scripts' / script), str(webview_port(profile)), login], timeout=45, check=True)
            assert user32.IsWindowVisible(int(loaded['surface'])), 'Login left the protected tab'
            latest = records(report, 'protected_media_tab')[-1]
            assert not latest['failed'] and latest['surface'] == loaded['surface']
            user32.PostMessageW(handle, 0x10, 0, 0)
            assert process.wait(timeout=25) == 0
            return
        until('Spotify favicon decoded by Sol', lambda: records(report, 'protected_media_favicon'), 30)
        if engine == 'system':
            child = int(loaded['surface'])
            assert child and user32.IsWindow(child) and user32.IsWindowVisible(child), 'WebView2 surface is not a visible window'
            assert user32.GetAncestor(child, 2) == handle, 'WebView2 surface is not inside the Sol window'
            check_surface_on_top(handle, child)
        else:
            child = until('visible Electron child of Sol', lambda: helper_window(handle, process.pid), 10)
            helper_pid = owner_pid(child)
            assert 0 < helper_pid != process.pid
        check_viewport(child)
        check_edge_hit_test(child)
        if pointer_form:
            assert engine == 'system', 'Pointer form check requires WebView2'
            exercise_pointer_form(profile, handle, child)
            user32.PostMessageW(handle, 0x10, 0, 0)
            assert process.wait(timeout=25) == 0
            return
        if foreground:
            activate_test_window(handle)
            focus_view(handle, child)
        initial_box = rect(child)
        user32.ShowWindow(handle, 9)
        x, y, width, height = rect(handle)
        user32.SetWindowPos(handle, 0, x, y, max(680, width - 100), max(500, height - 75), 0x14)
        until('Electron on new Sol bounds', lambda: rect(child) != initial_box, 8)
        check_viewport(child)
        if engine == 'system':
            check_surface_on_top(handle, child)

        if fullscreen:
            assert engine == 'system', 'Fullscreen check requires WebView2'
            port = exercise_fullscreen(profile, report, handle, child)
            subprocess.run(['node', str(ROOT / 'scripts/protected_media_fullscreen.mjs'), str(port), 'link',
                            str(server.server_port)], timeout=12, check=True)
        else:
            handoff = subprocess.run(base + [ordinary], cwd=exe.parent, timeout=15)
            assert handoff.returncode in (0, 24), handoff.returncode
        assert server.received.wait(12), 'The ordinary tab did not load the loopback page'
        until('Electron hidden behind ordinary tab', lambda: not user32.IsWindowVisible(child), 15)
        assert user32.IsWindow(child), 'Switching away destroyed the Spotify tab'
        storage = profile / 'BrowserData/ProtectedMedia'
        if engine == 'system':
            assert (storage / 'WebView2').is_dir(), 'No WebView2 data folder'
            assert (storage / 'WebView2/EBWebView/WV2Profile_spotify-default').is_dir(), 'Wrong WebView2 profile'
        else:
            assert (storage / 'Partitions/spotify-default').is_dir()
        if foreground:
            activate_test_window(handle)
            chord(0x09)  # Ctrl+Tab to the previously used Spotify tab.
            until('the same Electron child restored', lambda: user32.IsWindowVisible(child), 5)
            if engine == 'system':
                check_surface_on_top(handle, child)
            focus_view(handle, child)
            check_viewport(child)
            time.sleep(.25)
            assert in_foreground(handle)
            keys((0x11, False))
            try:
                time.sleep(.06)
                assert in_foreground(handle)
                keys((0x57, False), (0x57, True))  # Ctrl+W with physically focused Electron content.
            finally:
                keys((0x11, True))
            until('Ctrl+W closed the Electron child', lambda: not user32.IsWindow(child), 8)
        user32.PostMessageW(handle, 0x10, 0, 0)
        assert process.wait(timeout=25) == 0
        until('Electron child closed', lambda: not user32.IsWindow(child), 8)
        print(f'Passed ({engine} engine): Spotify navigation, favicon, rounded viewport, resize, tab visibility, '
              'profile data and shutdown.')
    finally:
        server.shutdown()
        server.server_close()
        if process.poll() is None and handle and owner_pid(handle) == process.pid:
            user32.PostMessageW(handle, 0x10, 0, 0)
        if process.poll() is None:
            try:
                process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                process.terminate()
                process.wait(timeout=10)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, required=True)
    parser.add_argument('--foreground', action='store_true', help='Exercise tab switches and Ctrl+W with physical keyboard input')
    parser.add_argument('--fullscreen', action='store_true', help='Exercise HTML fullscreen via temporary loopback WebView2 debugging')
    parser.add_argument('--spotify-login', action='store_true', help='Test three Spotify sign-in buttons, stopping at each provider')
    parser.add_argument('--spotify-return', action='store_true', help='Test a synthetic multi-origin sign-in and Spotify return')
    parser.add_argument('--pointer-form', action='store_true', help='Test a real click on a form with a dummy password')
    args = parser.parse_args()
    if args.pointer_form and (args.spotify_login or args.spotify_return or args.fullscreen or args.foreground):
        parser.error('Run --pointer-form by itself')
    if args.spotify_return:
        if args.spotify_login or args.fullscreen or args.foreground:
            parser.error('Run --spotify-return by itself')
        main(args.exe.resolve(), False, login='return')
    elif args.spotify_login:
        if args.foreground or args.fullscreen:
            parser.error('Run --spotify-login separately from foreground and fullscreen checks')
        for provider in ('google', 'facebook', 'apple'):
            main(args.exe.resolve(), False, login=provider)
    else:
        main(args.exe.resolve(), args.foreground, args.fullscreen, pointer_form=args.pointer_form)
