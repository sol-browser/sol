"""The page's context menu: its items for the page, a picture, a link and a field, and the QR code it opens.

--choose <place> <command> only picks one of Chrome's items (IDC_...) and lists the windows that opened.
--copy also presses Copy, which replaces what is on the clipboard.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from threading import Thread
import ctypes
import json
import shutil
import struct
import sys
import tempfile

from smoke import run

PLACES = ('page', 'image', 'link', 'field')
QR = 'IDC_CONTENT_CONTEXT_GENERATE_QR_CODE'
QR_ID = '51034'
IMAGE = b"<svg xmlns='http://www.w3.org/2000/svg' width='300' height='90'><rect width='300' height='90'/></svg>"
BODY = b"""<!doctype html><title>Menu</title><style>body{margin:0}*{box-sizing:border-box}
body>*{position:absolute;left:0;width:300px;height:90px}</style><img style="top:100px" src="/picture.svg">
<a style="top:200px;display:block" href="/other">link</a><textarea style="top:300px"></textarea>"""


class Page(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        picture = self.path == '/picture.svg'
        body = IMAGE if picture else BODY
        self.send_response(200)
        self.send_header('Content-Type', 'image/svg+xml' if picture else 'text/html')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def details(rows, event):
    return [row.get('details', {}) for row in rows if row['event'] == event]


def session(mode, downloads=''):
    with ThreadingHTTPServer(('127.0.0.1', 0), Page) as server:
        Thread(target=server.serve_forever, daemon=True).start()
        directory, rows = run(f'http://127.0.0.1:{server.server_port}/source',
                              ['--probe-link-headers=devtools', f'--probe-developer-mode={mode}',
                               *([f'--probe-downloads-dir={downloads}'] if downloads else [])], allow_failure=True)
        server.shutdown()
    return directory, rows, json.loads((directory / 'summary.json').read_text())['passed']


def png_size(path):
    data = path.read_bytes()
    return struct.unpack('>II', data[16:24]) if data.startswith(b'\x89PNG\r\n\x1a\n') else (0, 0)


def clipboard_bitmap():
    """Width and height of the CF_DIB on the clipboard, as other apps would paste it."""
    user, kernel = ctypes.WinDLL('user32'), ctypes.WinDLL('kernel32')
    user.GetClipboardData.restype = kernel.GlobalLock.restype = ctypes.c_void_p
    kernel.GlobalLock.argtypes = kernel.GlobalUnlock.argtypes = [ctypes.c_void_p]
    if not user.OpenClipboard(None):
        return None
    try:
        handle = user.GetClipboardData(8)
        if not handle:
            return None
        header = struct.unpack('<Iii', ctypes.string_at(kernel.GlobalLock(handle), 12))
        kernel.GlobalUnlock(handle)
        return header[1:]
    finally:
        user.CloseClipboard()


def main():
    if '--choose' in sys.argv:
        place, command = sys.argv[sys.argv.index('--choose') + 1:][:2]
        directory, rows, _ = session(f'page-menu:{PLACES.index(place)}:{command}')
        start = next(i for i, row in enumerate(rows) if row['event'] == 'page_menu_chosen')
        print(json.dumps([rows[start], *[row for row in rows[start:] if row['event'] in ('toplevel_shown', 'page_created', 'tab_opened')]], indent=1))
        print(directory)
        return
    results = {}
    directory, rows, passed = session('page-menu')
    menus = [[label for label in row['labels'] if not label.endswith('|')] for row in details(rows, 'page_context_menu_final')]
    results['menus'] = passed and len(menus) == len(PLACES)
    # Chrome offers the code for the page and for a picture; Sol keeps both.
    results['qr_items'] = [any(label.startswith(QR_ID + '|') for label in menu) for menu in menus] == [True, True, False, False]
    for place in (0, 1):
        downloads = Path(tempfile.mkdtemp(prefix='sol-qr-'))  # Never the person's own Downloads.
        directory, rows, passed = session(f'page-menu:{place}:{QR}', downloads)
        name = PLACES[place]
        results[f'{name}_shell'] = passed
        results[f'{name}_chosen'] = details(rows, 'page_menu_chosen') == [{'chosen': True}]
        results[f'{name}_panel'] = any(row['kind'] == 'qrCode' and row['width'] == 288 for row in details(rows, 'popup_presented'))
        saved = sorted(downloads.glob('QR code 127.0.0.1*.png'))
        picture = details(rows, 'qr_picture')
        results[f'{name}_saved'] = len(saved) == 1 and len(picture) == 1 and picture[0]['saved'] and not picture[0]['copied'] and \
            png_size(saved[0]) == (picture[0]['side'], picture[0]['side']) and picture[0]['side'] >= 1024
        for path in saved:
            shutil.copyfile(path, directory / 'saved.png')
        shutil.rmtree(downloads, ignore_errors=True)
        print(name, directory)
    if '--copy' in sys.argv:
        directory, rows, passed = session(f'page-menu:0:{QR}:copy')
        picture = details(rows, 'qr_picture')
        results['copied'] = passed and len(picture) == 1 and picture[0]['copied'] and not picture[0]['saved'] and \
            clipboard_bitmap() == (picture[0]['side'], picture[0]['side'])
    print(json.dumps(dict(checks=results, menus=dict(zip(PLACES, menus))), indent=2, ensure_ascii=True))
    if not all(results.values()):
        raise RuntimeError('Page menu smoke failed')


if __name__ == '__main__':
    main()
