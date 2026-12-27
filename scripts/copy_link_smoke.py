"""The copy-link button's menu in the real browser: Super Copy, Copy as Markdown and Copy as Rich Link.

The clipboard's text is put back afterwards. Nothing runs while the clipboard holds something else (a picture, files).
"""
import ctypes
from ctypes import wintypes
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from smoke import run

user32, kernel32 = ctypes.windll.user32, ctypes.windll.kernel32
kernel32.GlobalLock.restype = ctypes.c_void_p
kernel32.GlobalLock.argtypes = kernel32.GlobalUnlock.argtypes = [wintypes.HGLOBAL]
kernel32.GlobalAlloc.restype = wintypes.HGLOBAL
kernel32.GlobalAlloc.argtypes = [wintypes.UINT, ctypes.c_size_t]
user32.GetClipboardData.restype = wintypes.HANDLE
user32.SetClipboardData.argtypes = [wintypes.UINT, wintypes.HANDLE]
CF_UNICODETEXT = 13
PAGE = ('<!doctype html><html lang="en"><meta charset="utf-8"><title>Fish &amp; [chips] &lt;b&gt; \u0421\u043e\u043d\u0446\u0435</title>'
        '<h1>Fixture</h1></html>').encode()


def saved_text():
    if not user32.CountClipboardFormats():
        return None
    if not user32.IsClipboardFormatAvailable(CF_UNICODETEXT):
        raise SystemExit('The clipboard holds something other than text: not run, so that it is not lost')
    if not user32.OpenClipboard(None):
        raise SystemExit('The clipboard is busy')
    try:
        handle = user32.GetClipboardData(CF_UNICODETEXT)
        pointer = kernel32.GlobalLock(handle)
        try:
            return ctypes.wstring_at(pointer)
        finally:
            kernel32.GlobalUnlock(handle)
    finally:
        user32.CloseClipboard()


def restore(text):
    if not user32.OpenClipboard(None):
        return
    user32.EmptyClipboard()
    if text is not None:
        data = (text + '\0').encode('utf-16le')
        handle = kernel32.GlobalAlloc(0x0002, len(data))
        ctypes.memmove(kernel32.GlobalLock(handle), data, len(data))
        kernel32.GlobalUnlock(handle)
        user32.SetClipboardData(CF_UNICODETEXT, handle)
    user32.CloseClipboard()


def fragment(html):
    raw = html.encode()
    offsets = dict(line.split(b':', 1) for line in raw.split(b'\r\n')[:5] if b':' in line)
    return raw[int(offsets.get(b'StartFragment', 0)):int(offsets.get(b'EndFragment', 0))].decode()


def main():
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_): pass
        def do_GET(self):
            self.send_response(200)
            self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Content-Length', str(len(PAGE)))
            self.end_headers()
            self.wfile.write(PAGE)

    before = saved_text()
    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    clean = f'http://127.0.0.1:{server.server_port}/page_(1)?id=7&b=2'
    try:
        directory, rows = run(clean + '&utm_source=test&fbclid=1', ['--workspace', '--probe-menu=copy'], allow_failure=True, timeout=60)
    finally:
        restore(before)
        server.shutdown(); server.server_close()
    seen = {r['event']: r['details'] for r in rows if r['event'].startswith('copy_') and 'details' in r}
    markdown, rich = seen.get('copy_markdown_probe', {}), seen.get('copy_rich_probe', {})
    checks = {
        'super_copy': seen.get('copy_menu_probe', {}).get('clipboard') == clean,
        'markdown': markdown.get('clipboard') == '[Fish & \\[chips\\] \\<b> \u0421\u043e\u043d\u0446\u0435](' + clean.replace('(', '%28').replace(')', '%29') + ')',
        'markdown_is_plain': markdown.get('html') == '',
        'rich_plain_is_address': rich.get('clipboard') == clean,
        'rich_link': fragment(rich.get('html', '')) == f'<a href="{clean.replace("&", "&amp;")}">Fish &amp; [chips] &lt;b&gt; \u0421\u043e\u043d\u0446\u0435</a>',
    }
    print(json.dumps({'directory': str(directory), 'seen': seen, 'checks': checks, 'passed': all(checks.values())}, indent=2))
    if not all(checks.values()):
        raise SystemExit(1)


if __name__ == '__main__':
    main()
