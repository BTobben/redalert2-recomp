"""Run Westwood's English updater against a disposable game directory."""

from contextlib import contextmanager
import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

PATCH_EXE = 'RA21006EN.EXE'
PATCH_TITLE = 'Command & Conquer: Red Alert 2 1.006 Patch'
SUCCESS_TITLE = 'Patch successful'
REG_PATH = r'Software\Westwood\Red Alert 2'
PATCH_TIMEOUT = 300


@contextmanager
def windows_patch_lock():
    """Keep simultaneous Recomp installs from sharing a temporary registry path."""
    kernel32 = ctypes.windll.kernel32
    kernel32.CreateMutexW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.LPCWSTR]
    kernel32.CreateMutexW.restype = wintypes.HANDLE
    kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel32.ReleaseMutex.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    mutex = kernel32.CreateMutexW(None, False, r'Global\RedAlert2RecompCdPatch')
    if not mutex:
        raise ValueError('Could not lock the temporary Westwood installation path.')
    try:
        if kernel32.WaitForSingleObject(mutex, 0) not in (0, 0x80):
            raise ValueError('Another Red Alert 2 CD setup is applying the patch.')
        try:
            yield
        finally:
            kernel32.ReleaseMutex(mutex)
    finally:
        kernel32.CloseHandle(mutex)


@contextmanager
def windows_patch_registry(game):
    """Provide the path RTPatch requires and restore both values on exit."""
    import winreg

    root = winreg.HKEY_LOCAL_MACHINE
    access = winreg.KEY_READ | winreg.KEY_WRITE | winreg.KEY_WOW64_32KEY
    try:
        try:
            key = winreg.OpenKey(root, REG_PATH, 0, access)
            created = False
        except FileNotFoundError:
            key = winreg.CreateKeyEx(root, REG_PATH, 0, access)
            created = True
    except PermissionError as error:
        raise ValueError('Run CD setup from an Administrator PowerShell. '
                         'The Westwood updater needs a temporary installation path.') from error
    saved = {}
    try:
        with key:
            for name in ('InstallPath', 'Version'):
                try:
                    saved[name] = winreg.QueryValueEx(key, name)
                except FileNotFoundError:
                    saved[name] = None
            try:
                winreg.SetValueEx(key, 'InstallPath', 0, winreg.REG_SZ, str(game))
                yield
            finally:
                for name, value in saved.items():
                    if value is None:
                        try:
                            winreg.DeleteValue(key, name)
                        except FileNotFoundError:
                            pass
                    else:
                        data, kind = value
                        winreg.SetValueEx(key, name, 0, kind, data)
    finally:
        if created:
            winreg.DeleteKeyEx(root, REG_PATH, winreg.KEY_WOW64_32KEY)


def run_dialogs(command, game, handle_windows):
    with subprocess.Popen(command, cwd=game) as patch:
        deadline = time.monotonic() + PATCH_TIMEOUT
        confirmed = set()
        try:
            while patch.poll() is None:
                if time.monotonic() >= deadline:
                    raise ValueError('The Westwood updater timed out.')
                handle_windows(patch.pid, confirmed)
                time.sleep(0.25)
            if patch.returncode:
                raise ValueError(f'The Westwood updater exited with code {patch.returncode}.')
        finally:
            if patch.poll() is None:
                patch.kill()
                patch.wait()


def on_windows_patch_windows(pid, confirmed):
    user32 = ctypes.windll.user32
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows.argtypes = [callback_type, wintypes.LPARAM]
    user32.EnumChildWindows.argtypes = [wintypes.HWND, callback_type, wintypes.LPARAM]
    user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    errors = []

    def window_text(window):
        buffer = ctypes.create_unicode_buffer(512)
        user32.GetWindowTextW(window, buffer, len(buffer))
        return buffer.value

    @callback_type
    def visit(window, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(window, ctypes.byref(owner))
        if owner.value != pid or not user32.IsWindowVisible(window):
            return True
        title = window_text(window)
        if title in ('Patch Warning', 'Patch Error', 'Location of the ra2.exe file'):
            errors.append(title)
            return True
        if title not in (PATCH_TITLE, SUCCESS_TITLE):
            return True
        texts = []

        @callback_type
        def child(control, _):
            texts.append(window_text(control))
            return True

        user32.EnumChildWindows(window, child, 0)
        if any('This patch will update' in text or 'Patch successful' in text for text in texts):
            if window not in confirmed and user32.PostMessageW(window, 0x111, 1, 0):
                confirmed.add(window)
        return True

    user32.EnumWindows(visit, 0)
    if errors:
        raise ValueError(f'The Westwood updater reported: {errors[0]}')


def click_x11(x, y):
    xlib = ctypes.CDLL('libX11.so.6')
    xtest = ctypes.CDLL('libXtst.so.6')
    xlib.XOpenDisplay.argtypes = [ctypes.c_char_p]
    xlib.XOpenDisplay.restype = ctypes.c_void_p
    xlib.XCloseDisplay.argtypes = [ctypes.c_void_p]
    xlib.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
    xtest.XTestFakeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int,
                                          ctypes.c_int, ctypes.c_ulong]
    xtest.XTestFakeButtonEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int,
                                          ctypes.c_ulong]
    display = xlib.XOpenDisplay(None)
    if not display:
        raise ValueError('Cannot reach the temporary Wine display.')
    try:
        xtest.XTestFakeMotionEvent(display, -1, x, y, 0)
        xtest.XTestFakeButtonEvent(display, 1, 1, 20)
        xtest.XTestFakeButtonEvent(display, 1, 0, 40)
        xlib.XSync(display, 0)
    finally:
        xlib.XCloseDisplay(display)


def on_wine_patch_windows(_pid, confirmed):
    # The English updater's two message boxes on the private 640x480 Xvfb.
    tree = subprocess.check_output(['xwininfo', '-root', '-tree'], text=True)
    for line in tree.splitlines():
        if '("ra21006en.exe"' not in line.casefold():
            continue
        if any(f'"{title}"' in line for title in ('Patch Warning', 'Patch Error',
                                                 'Location of the ra2.exe file')):
            raise ValueError('The Westwood updater reported an error while patching the CD files.')
        if f'"{PATCH_TITLE}"' not in line and f'"{SUCCESS_TITLE}"' not in line:
            continue
        dialog = re.search(r'^\s*(0x[0-9a-f]+).*?\b(328|304)x115[+-]\d+[+-]\d+\s+\+(\d+)\+(\d+)', line)
        if dialog and dialog[1] not in confirmed:
            x = int(dialog[3]) + (118 if dialog[2] == '328' else 154)
            click_x11(x, int(dialog[4]) + 94)
            confirmed.add(dialog[1])


def wine_worker(game):
    # The launcher provides a dedicated prefix, never the user's Wine prefix.
    cwd = subprocess.check_output(['winepath', '-w', str(game)], text=True,
                                  cwd=game, timeout=100).strip()
    for view in ('32', '64'):
        subprocess.run(['wine', 'reg', 'add', 'HKLM\\' + REG_PATH, '/v', 'InstallPath',
                        '/t', 'REG_SZ', '/d', cwd, '/f', f'/reg:{view}'],
                       cwd=game, check=True, timeout=60, stdout=subprocess.DEVNULL)
    run_dialogs(['wine', f'./{PATCH_EXE}'], game, on_wine_patch_windows)


def apply_patch(game, scratch, data):
    if os.name == 'nt':
        # The updater may choose a second copy found under its own directory.
        # Store it beside the staged files, with no second install underneath.
        exe = game / PATCH_EXE
        exe.write_bytes(data)
        try:
            with windows_patch_lock(), windows_patch_registry(game):
                run_dialogs([str(exe)], game, on_windows_patch_windows)
        finally:
            exe.unlink()
    elif sys.platform.startswith('linux'):
        missing = [name for name in ('wine', 'winepath', 'wineserver', 'xvfb-run', 'xwininfo')
                   if not shutil.which(name)]
        if missing:
            raise ValueError('CD setup needs Wine and a temporary X11 display. Missing: '
                             + ', '.join(missing))
        exe = game / PATCH_EXE
        exe.write_bytes(data)
        env = dict(os.environ, WINEPREFIX=str(scratch / 'patch-wine'), WINEDEBUG='-all',
                   WINEDLLOVERRIDES='mscoree,mshtml,winemenubuilder.exe=',
                   XDG_CACHE_HOME=str(scratch / 'patch-cache'), LIBGL_ALWAYS_SOFTWARE='1')
        try:
            subprocess.run(['xvfb-run', '-a', '-s', '-screen 0 640x480x24',
                            sys.executable, __file__, str(game)], env=env, check=True,
                           timeout=PATCH_TIMEOUT + 180)
        finally:
            subprocess.run(['wineserver', '-k'], env=env, check=False,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=15)
            exe.unlink()
    else:
        raise ValueError('CD setup is supported on Windows and Linux.')


if __name__ == '__main__':
    try:
        wine_worker(Path(sys.argv[1]))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f'Westwood updater: {error}', file=sys.stderr)
        raise SystemExit(1)
