"""Exercise Sol's probe-only native popup over a real CEF child window.

Presses real keys (SendInput through popup_baseline.send): they go to whatever has focus. Run only
after the user says they are away from the PC.
"""

import argparse
import ctypes
from datetime import datetime, timezone
from http.server import ThreadingHTTPServer
import json
import subprocess
import threading
import time
import uuid

from PIL import ImageGrab

from popup_baseline import (EXE, ROOT, Page, bounds, center_window, require_foreground,
                            rows, screen_patch, send, sol_window, user32, wait_for, write_settings)


def press(key, modifier=0):
    events = ((key, 0), (key, 2))
    send(*(((modifier, 0), *events, (modifier, 2)) if modifier else events))


def edit_text(edit):
    buffer = ctypes.create_unicode_buffer(4097)
    send_message = user32.SendMessageW
    send_message.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_size_t, ctypes.c_void_p]
    send_message.restype = ctypes.c_ssize_t
    send_message(edit, 0x000D, len(buffer), ctypes.addressof(buffer))  # WM_GETTEXT.
    return buffer.value


def check_edit(edit, popup, pid):
    if require_foreground(pid) != popup:
        raise RuntimeError('The native popup does not own the keyboard')
    initial = edit_text(edit)
    if not initial:
        raise RuntimeError('The RichEdit field has no initial text')

    def check(description, predicate):
        wait_for(lambda: predicate(edit_text(edit)), 1, description)
        return True

    press(ord('A'))
    result = {'initial_selection_replaced': check('Typing did not replace the initial selection', lambda text: len(text) == 1)}
    press(ord('Z'), 0x11)
    result['undo_typing'] = check('Undo did not restore the original text', lambda text: text == initial)
    press(ord('A'), 0x11)
    press(0x2E)  # Delete the selected text without touching the clipboard.
    result['select_all_and_delete'] = check('Delete did not remove the selection', lambda text: not text)
    press(ord('Z'), 0x11)
    result['undo_delete'] = check('Undo did not restore the deletion', lambda text: text == initial)
    return result


def observe_animation(window, pid, evidence):
    left, top, right, bottom = bounds(window)
    y = (top + bottom) // 2
    values = []
    start = time.perf_counter()
    with screen_patch((left, y, right, y + 1)) as capture:
        while time.perf_counter() - start < .5:
            require_foreground(pid)
            pixels = capture().convert('L')
            values.append({'ms': round(1000 * (time.perf_counter() - start), 2),
                           'edge': pixels.getpixel((3, 0)), 'center': pixels.getpixel(((right - left) // 2, 0))})
            if evidence('native_popup_probe_settled'):
                break
    return {
        'fade_observed': any(24 < reading['center'] < 246 for reading in values),
        'inset_observed': any(reading['edge'] > reading['center'] + 12 for reading in values),
        'frames': values,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--manual', action='store_true', help='leave the disposable window open for physical IME and clipboard checks')
    parser.add_argument('--dpi', type=int, help='move the workspace to a monitor configured at this DPI')
    args = parser.parse_args()
    directory = ROOT / 'artifacts' / (datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ-native-popup-') + uuid.uuid4().hex[:8])
    directory.mkdir(parents=True)
    print(directory, flush=True)
    profile = directory / 'profile'
    (profile / 'Default').mkdir(parents=True)
    write_settings(profile, {})
    report = directory / 'native.jsonl'
    server = ThreadingHTTPServer(('127.0.0.1', 0), Page)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    def evidence(event):
        return next((row['details'] for row in rows(report) if row['event'] == event), None)

    with (directory / 'process.log').open('w', encoding='utf-8') as log:
        process = subprocess.Popen([str(EXE), '--workspace', '--probe-input=native-popup', '--probe-interface-language=en',
            f'--profile-dir={profile}', f'--probe-url=http://localhost:{server.server_port}', f'--probe-report={report}'],
            cwd=EXE.parent, stdout=log, stderr=log)
        root = None
        try:
            root = wait_for(lambda: sol_window(process.pid), 20, 'Sol did not show its workspace')
            if not evidence('native_popup_probe_opening'):
                center_window(root, args.dpi)
                user32.SetForegroundWindow(root)
            opened = wait_for(lambda: evidence('native_popup_probe_opening'), 20, 'Probe could not open above the real Sol page')
            if args.dpi is not None and opened['dpi'] != args.dpi:
                raise RuntimeError(f'The popup opened at {opened["dpi"]} DPI instead of {args.dpi}')
            if opened['composition_hresult'] != 0:
                raise RuntimeError(f'DirectComposition setup failed: {opened}')
            window, edit = int(opened['hwnd']), int(opened['edit_hwnd'])
            animation = observe_animation(window, process.pid, evidence)
            settled = wait_for(lambda: evidence('native_popup_probe_settled'), 5, 'The popup did not settle')
            if require_foreground(process.pid) != window:
                raise RuntimeError('The native popup lost the foreground before capture')
            ImageGrab.grab(bbox=bounds(window), all_screens=True).save(directory / 'native-popup.png')
            result = {'opened': opened, 'settled': settled, 'animation': animation, 'edit': check_edit(edit, window, process.pid)}
            (directory / 'result.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
            print(json.dumps({**result, 'animation': {key: value for key, value in animation.items() if key != 'frames'}}), flush=True)
            if not all(settled.values()) or not all(result['edit'].values()):
                raise RuntimeError('Native ownership, z-order, selection or Undo failed')
            if opened['animated'] and not (animation['fade_observed'] and animation['inset_observed']):
                raise RuntimeError('Desktop sampling did not see both the scale and opacity transitions')
            if args.manual:
                process.wait()
            else:
                press(0x1B)
                wait_for(lambda: not user32.IsWindow(window), 5, 'Escape did not close the popup')
        finally:
            if root:
                user32.PostMessageW(root, 0x10, 0, 0)
            try:
                process.wait(timeout=8)
            except subprocess.TimeoutExpired:
                subprocess.run(['taskkill', '/PID', str(process.pid), '/T', '/F'], capture_output=True)
            server.shutdown()
            server.server_close()


if __name__ == '__main__':
    main()
