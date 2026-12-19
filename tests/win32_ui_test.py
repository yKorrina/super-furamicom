import ctypes as c
import ctypes.wintypes as w
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

u = c.WinDLL("user32")
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
for name, result, args in (
    ("EnumWindows", w.BOOL, [callback, w.LPARAM]),
    ("EnumChildWindows", w.BOOL, [w.HWND, callback, w.LPARAM]),
    ("GetWindowThreadProcessId", w.DWORD, [w.HWND, c.POINTER(w.DWORD)]),
    ("GetWindowTextW", c.c_int, [w.HWND, w.LPWSTR, c.c_int]),
    ("GetClassNameW", c.c_int, [w.HWND, w.LPWSTR, c.c_int]),
    ("GetClientRect", w.BOOL, [w.HWND, c.POINTER(w.RECT)]),
    ("GetWindowLongW", w.LONG, [w.HWND, c.c_int]),
    ("MapVirtualKeyW", w.UINT, [w.UINT, w.UINT]),
    ("GetMenu", w.HMENU, [w.HWND]),
    ("GetSubMenu", w.HMENU, [w.HMENU, c.c_int]),
    ("GetMenuItemID", w.UINT, [w.HMENU, c.c_int]),
    ("GetMenuState", w.UINT, [w.HMENU, w.UINT, w.UINT]),
    ("SendMessageW", w.LPARAM, [w.HWND, w.UINT, w.WPARAM, w.LPARAM]),
    ("PostMessageW", w.BOOL, [w.HWND, w.UINT, w.WPARAM, w.LPARAM]),
    ("IsWindowEnabled", w.BOOL, [w.HWND]),
    ("IsWindowVisible", w.BOOL, [w.HWND]),
):
    method = getattr(u, name)
    method.restype, method.argtypes = result, args

def get_class(hwnd):
    text = c.create_unicode_buffer(256)
    u.GetClassNameW(hwnd, text, len(text))
    return text.value

def get_title(hwnd):
    text = c.create_unicode_buffer(256)
    u.GetWindowTextW(hwnd, text, len(text))
    return text.value

def enumerate_windows(parent=None):
    windows = []
    visitor = callback(lambda hwnd, _: not windows.append(hwnd))
    if parent:
        u.EnumChildWindows(parent, visitor, 0)
    else:
        u.EnumWindows(visitor, 0)
    return windows

def owned(pid):
    for hwnd in enumerate_windows():
        owner = w.DWORD()
        u.GetWindowThreadProcessId(hwnd, c.byref(owner))
        if owner.value == pid and u.IsWindowVisible(hwnd):
            yield hwnd

def eventually(test):
    for _ in range(100):
        if result := test():
            return result
        time.sleep(.05)
    raise AssertionError("condition timed out: " + str(test))

def set_text(hwnd, text):
    data = c.create_unicode_buffer(text)
    u.SendMessageW(hwnd, 0xC, 0, c.addressof(data))

def press(hwnd, key):
    scan = u.MapVirtualKeyW(key, 0) << 16
    u.PostMessageW(hwnd, 0x100, key, scan | 1)
    u.PostMessageW(hwnd, 0x101, key, scan | 0xC0000001)

app = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as test:
    fixture = Path(test)
    roms = fixture / "roms"
    roms.mkdir()
    binary = shutil.copy2(app, fixture)
    (fixture / "furamicom.ini").write_text(
        f"audio=0\nui_scale=100\nrom_folder={roms}\nwindow_w=1000\nwindow_h=640\nhotkey_visualizer=O\n",
        encoding="utf-8",
    )
    game = roms / "Broken Game.sfc"
    game.write_bytes(b"not a game")
    proc = subprocess.Popen([str(binary)], env={**os.environ, "PATH": str(app.parent) + os.pathsep + os.environ["PATH"]})
    try:
        main = eventually(lambda: next((h for h in owned(proc.pid) if get_title(h) == "Super Furamicom"), None))
        menu = eventually(lambda: u.GetMenu(main))
        lib = eventually(lambda: next((h for h in enumerate_windows(main) if get_class(h) == "SuperFuramicomLibrary" and u.IsWindowVisible(h)), None))
        client = w.RECT()
        assert u.GetClientRect(main, c.byref(client))
        assert (client.right, client.bottom) == (1000, 640)
        controls = enumerate_windows(lib)
        edit = next(h for h in controls if get_class(h) == "Edit")
        listing = next(h for h in controls if get_class(h) == "SysListView32")
        play = next(h for h in controls if get_title(h) == "Play")
        status = next(h for h in controls if get_class(h) == "msctls_statusbar32")
        eventually(lambda: u.SendMessageW(listing, 0x1004, 0, 0) == 1 and u.IsWindowEnabled(play))
        print("native menu, report ListView, status bar, and enabled Play for one game")

        set_text(edit, "not found")
        eventually(lambda: u.SendMessageW(listing, 0x1004, 0, 0) == 0 and not u.IsWindowEnabled(play))
        game_menu = u.GetSubMenu(menu, 1)
        u.SendMessageW(main, 0x117, game_menu, 1)
        assert u.GetMenuState(game_menu, 0, 0x400) & 3
        set_text(edit, "broken")
        eventually(lambda: u.SendMessageW(listing, 0x1004, 0, 0) == 1 and u.IsWindowEnabled(play))
        print("native search handles matches and no matches; menu Play tracks selection")

        u.PostMessageW(listing, 0x102, ord("x"), 0)
        eventually(lambda: u.SendMessageW(listing, 0x1004, 0, 0) == 0)
        u.PostMessageW(listing, 0x102, 0x08, 0)
        eventually(lambda: u.SendMessageW(listing, 0x1004, 0, 0) == 1)
        u.PostMessageW(listing, 0x102, ord("x"), 0)
        eventually(lambda: u.SendMessageW(listing, 0x1004, 0, 0) == 0)
        u.PostMessageW(listing, 0x100, 0x1B, 0)
        eventually(lambda: u.SendMessageW(listing, 0x1004, 0, 0) == 1)
        print("typing, Backspace, and Escape in the ListView update Find")

        u.PostMessageW(listing, 0x100, 0xD, 0)
        error = eventually(lambda: next((h for h in owned(proc.pid) if get_title(h) == "Couldn't start the game"), None))
        assert get_class(error) == "#32770"
        u.PostMessageW(error, 0x10, 0, 0)
        eventually(lambda: error not in owned(proc.pid))
        print("Enter in the native ListView launches and reports invalid ROM via a native dialog")

        press(edit, 0x7A)
        eventually(lambda: not u.GetWindowLongW(main, -16) & 0x00C00000)
        press(edit, 0x7A)
        eventually(lambda: u.GetWindowLongW(main, -16) & 0x00C00000)
        for key, title in ((ord("O"), "Visualizer"), (0x79, "Manipulator")):
            press(listing, key)
            tool = eventually(lambda: next((h for h in owned(proc.pid) if get_title(h) == title), None))
            u.PostMessageW(tool, 0x10, 0, 0)
            eventually(lambda: tool not in owned(proc.pid))
        print("fullscreen and tool shortcuts work from native library controls")

        set_text(edit, "broken")
        eventually(lambda: u.SendMessageW(listing, 0x1004, 0, 0) == 1)
        press(edit, ord("O"))
        eventually(lambda: u.SendMessageW(listing, 0x1004, 0, 0) == 0)
        assert all(get_title(h) != "Visualizer" for h in owned(proc.pid))
        print("typing a remapped letter in Find only changes the search")

        about_menu = u.GetSubMenu(menu, 4)
        u.PostMessageW(main, 0x111, u.GetMenuItemID(about_menu, 1), 0)
        about = eventually(lambda: next((h for h in owned(proc.pid) if get_title(h) == "About Super Furamicom"), None))
        assert get_class(about) == "#32770"
        u.PostMessageW(about, 0x10, 0, 0)
        eventually(lambda: about not in owned(proc.pid))
        game.unlink()
        file_menu = u.GetSubMenu(menu, 0)
        u.PostMessageW(main, 0x111, u.GetMenuItemID(file_menu, 2), 0)
        empty = next(h for h in controls if get_title(h) == "No games yet")
        eventually(lambda: u.IsWindowVisible(empty) and not u.IsWindowVisible(listing))
        print("native About dialog works; menu refresh switches to native empty state")
        u.PostMessageW(main, 0x10, 0, 0)
        exit_code = proc.wait(timeout=5)
        assert exit_code == 0, hex(exit_code)
        saved = (fixture / "furamicom.ini").read_text(encoding="utf-8").splitlines()
        assert "window_w=1000" in saved and "window_h=640" in saved
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
