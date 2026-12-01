"""Watches Windows' taskbar flashes (HSHELL_FLASH) while another window is in front.

A small top-level window of this process registers as a shell hook window, so
Windows tells it whenever a window asks for attention (the yellow taskbar
button). It can also take the foreground, standing in for "another app in
front", without synthesizing any input. Used by taskbar_flash_experiment.py.
"""
import ctypes
import threading
import time
from ctypes import wintypes

user32 = ctypes.WinDLL('user32', use_last_error=True)
kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
kernel32.GetTickCount64.restype = ctypes.c_ulonglong

HSHELL_FLASH = 0x8006  # HSHELL_REDRAW | HSHELL_HIGHBIT
WS_OVERLAPPEDWINDOW = 0x00CF0000
WS_VISIBLE = 0x10000000
WM_CLOSE = 0x0010
WM_DESTROY = 0x0002
LRESULT = ctypes.c_ssize_t
WNDPROC = ctypes.WINFUNCTYPE(LRESULT, wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)


class WNDCLASSW(ctypes.Structure):
    _fields_ = [('style', wintypes.UINT), ('lpfnWndProc', WNDPROC), ('cbClsExtra', ctypes.c_int), ('cbWndExtra', ctypes.c_int),
                ('hInstance', wintypes.HINSTANCE), ('hIcon', wintypes.HICON), ('hCursor', wintypes.HANDLE),
                ('hbrBackground', wintypes.HBRUSH), ('lpszMenuName', wintypes.LPCWSTR), ('lpszClassName', wintypes.LPCWSTR)]


user32.DefWindowProcW.restype = LRESULT
user32.DefWindowProcW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.CreateWindowExW.restype = wintypes.HWND
user32.CreateWindowExW.argtypes = [wintypes.DWORD, wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.DWORD, ctypes.c_int, ctypes.c_int,
                                   ctypes.c_int, ctypes.c_int, wintypes.HWND, wintypes.HMENU, wintypes.HINSTANCE, wintypes.LPVOID]
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.GetForegroundWindow.restype = wintypes.HWND
user32.GetAncestor.restype = wintypes.HWND
user32.GetAncestor.argtypes = [wintypes.HWND, wintypes.UINT]


def window_process(hwnd) -> int:
    pid = wintypes.DWORD()
    user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
    return pid.value


def activate(hwnd) -> bool:
    """Makes hwnd the foreground window without synthesized input; True if it is in front."""
    foreground = user32.GetForegroundWindow()
    current = kernel32.GetCurrentThreadId()
    other = user32.GetWindowThreadProcessId(foreground, None) if foreground else 0
    attached = bool(other and other != current and user32.AttachThreadInput(current, other, True))
    user32.BringWindowToTop(hwnd)
    user32.SetForegroundWindow(hwnd)
    if attached:
        user32.AttachThreadInput(current, other, False)
    if user32.GetForegroundWindow() != hwnd:
        user32.SwitchToThisWindow(hwnd, True)
    return user32.GetForegroundWindow() == hwnd


def top_windows(pids: set[int]) -> list[int]:
    """Visible top-level windows of these processes."""
    found = []
    callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)(
        lambda hwnd, _: (found.append(hwnd) if user32.IsWindowVisible(hwnd) and window_process(hwnd) in pids else None) or True)
    user32.EnumWindows(callback, 0)
    return found


class FlashWatch:
    """Runs the watcher window on its own thread; .events lists (time, hwnd, pid, root_pid)."""

    def __init__(self):
        self.events: list[dict] = []
        self.hwnd = None
        self.started = time.monotonic()
        self._ready = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)

    def __enter__(self):
        self._thread.start()
        if not self._ready.wait(5) or not self.hwnd:
            raise RuntimeError('Flash watcher window was not created')
        return self

    def __exit__(self, *_):
        if self.hwnd:
            user32.PostMessageW(self.hwnd, WM_CLOSE, 0, 0)
        self._thread.join(5)

    def _run(self):
        shell_message = user32.RegisterWindowMessageW('SHELLHOOK')

        def procedure(hwnd, message, wparam, lparam):
            if message == shell_message and (wparam & 0x7FFF) == (HSHELL_FLASH & 0x7FFF) and wparam & 0x8000:
                target = wintypes.HWND(lparam)
                root = user32.GetAncestor(target, 2)  # GA_ROOT
                name = ctypes.create_unicode_buffer(64); user32.GetClassNameW(target, name, 64)
                self.events.append({'at': round(time.monotonic() - self.started, 3), 'tick_ms': kernel32.GetTickCount64(),
                                    'pid': window_process(target), 'root_pid': window_process(root) if root else 0,
                                    'class': name.value, 'is_root': bool(root) and root == lparam,
                                    'hwnd': lparam or 0, 'root_hwnd': root or 0,
                                    'foreground_pid': window_process(user32.GetForegroundWindow())})
            if message == WM_DESTROY:
                user32.PostQuitMessage(0)
                return 0
            return user32.DefWindowProcW(hwnd, message, wparam, lparam)

        self._procedure = WNDPROC(procedure)  # kept alive with the window
        instance = kernel32.GetModuleHandleW(None)
        window_class = WNDCLASSW(lpfnWndProc=self._procedure, hInstance=instance, lpszClassName='SolFlashWatch')
        user32.RegisterClassW(ctypes.byref(window_class))
        self.hwnd = user32.CreateWindowExW(0, 'SolFlashWatch', 'Sol flash watch (another app in front)', WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                           80, 80, 420, 200, None, None, instance, None)
        if self.hwnd:
            user32.RegisterShellHookWindow(self.hwnd)
        self._ready.set()
        message = wintypes.MSG()
        while user32.GetMessageW(ctypes.byref(message), None, 0, 0) > 0:
            user32.TranslateMessage(ctypes.byref(message))
            user32.DispatchMessageW(ctypes.byref(message))
        user32.DeregisterShellHookWindow(self.hwnd)

    def take_foreground(self) -> bool:
        """Brings the watcher window to the front (no synthesized input) and says whether it is in front."""
        return activate(self.hwnd)

    def in_front(self) -> bool:
        return user32.GetForegroundWindow() == self.hwnd
