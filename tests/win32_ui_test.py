import ctypes as c
import ctypes.wintypes as w
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time

u = c.WinDLL("user32")
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)

class GuiThreadInfo(c.Structure):
    _fields_ = [("size", w.DWORD), ("flags", w.DWORD)] + [
        (name, w.HWND) for name in ("active", "focus", "capture", "menu", "move", "caret")
    ] + [("caret_rect", w.RECT)]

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
    ("GetWindow", w.HWND, [w.HWND, w.UINT]),
    ("GetGUIThreadInfo", w.BOOL, [w.DWORD, c.POINTER(GuiThreadInfo)]),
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
    text = c.create_unicode_buffer(512)
    u.GetWindowTextW(hwnd, text, len(text))
    return text.value

def child(parent, title=None, cls=None):
    return next((h for h in enumerate_windows(parent)
                 if u.IsWindowVisible(h) and (title is None or get_title(h) == title)
                 and (cls is None or get_class(h) == cls)), None)

def click(hwnd):
    assert hwnd
    u.SendMessageW(hwnd, 0xF5, 0, 0)  # BM_CLICK

def combo_with_option(parent, option):
    text = c.create_unicode_buffer(option)
    return next((h for h in enumerate_windows(parent) if get_class(h) == "ComboBox"
                 and u.SendMessageW(h, 0x158, -1, c.addressof(text)) >= 0), None)  # CB_FINDSTRINGEXACT

def keyboard_focus(hwnd):
    info = GuiThreadInfo()
    info.size = c.sizeof(info)
    thread = u.GetWindowThreadProcessId(hwnd, None)
    return info.focus if u.GetGUIThreadInfo(thread, c.byref(info)) else None

def is_above(hwnd, other):
    while other := u.GetWindow(other, 3):  # GW_HWNDPREV
        if other == hwnd:
            return True
    return False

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

def press(hwnd, key, extended=False):
    scan = (u.MapVirtualKeyW(key, 0) << 16) | (int(extended) << 24)
    u.PostMessageW(hwnd, 0x100, key, scan | 1)
    u.PostMessageW(hwnd, 0x101, key, scan | 0xC0000001)

def make_game(path):
    rom = bytearray(0x8000)
    # Enable vblank NMI, then wait. Each frame produces the same short CPU trace.
    program = bytes.fromhex("78 A9 80 8D 00 42 CB 80 FD")
    handler = bytes.fromhex("AD 10 42 EA EA EA 40")
    rom[:len(program)] = program
    rom[0x40:0x40 + len(handler)] = handler
    rom[0x7FC0:0x7FD5] = b"NATIVE DIALOG TEST   "
    rom[0x7FD5:0x7FDC] = bytes.fromhex("20 00 08 00 01 00 00")
    rom[0x7FFA:0x7FFE] = bytes.fromhex("40 80 00 80")
    path.write_bytes(rom)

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
        assert is_above(child(lib, "Region:", "Static"), child(lib, "Game", "Button"))
        assert is_above(child(lib, str(roms), "Static"), child(lib, "ROM Folders", "Button"))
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

        def dialog(title, previous=None):
            hwnd = eventually(lambda: next((h for h in owned(proc.pid) if h != previous and get_title(h) == title), None))
            assert get_class(hwnd) == "#32770" and u.GetWindow(hwnd, 4) == main  # GW_OWNER
            assert u.IsWindowEnabled(main)
            return hwnd

        settings_button = next(h for h in controls if get_title(h) == "Settings...")
        click(settings_button)
        settings = dialog("Settings")
        advanced = child(settings, "Show advanced settings")
        tabs = child(settings, cls="SysTabControl32")
        assert u.SendMessageW(tabs, 0x1304, 0, 0) == 4  # TCM_GETITEMCOUNT
        frametime = child(settings, "Show frametime graph", "Button")
        assert frametime and u.SendMessageW(frametime, 0xF0, 0, 0) == 0  # BM_GETCHECK
        click(frametime)
        assert u.SendMessageW(frametime, 0xF0, 0, 0) == 1
        preset = eventually(lambda: combo_with_option(settings, "Consumer TV"))
        u.SendMessageW(settings, 0x28, preset, 1)  # WM_NEXTDLGCTL
        eventually(lambda: keyboard_focus(settings) == preset)
        press(preset, 0x26)  # Up selects Custom
        eventually(lambda: (combo := combo_with_option(settings, "Consumer TV")) and combo != preset
                   and u.SendMessageW(combo, 0x147, 0, 0) == 0  # CB_GETCURSEL
                   and keyboard_focus(settings) == combo)
        click(advanced)
        eventually(lambda: u.SendMessageW(tabs, 0x1304, 0, 0) == 5 and child(settings, "Advanced"))
        options = eventually(lambda: combo_with_option(settings, "Phosphors"))
        u.SendMessageW(settings, 0x28, options, 1)
        press(options, 0x28)  # Down selects Geometry
        eventually(lambda: (combo := combo_with_option(settings, "Phosphors")) and combo != options
                   and u.SendMessageW(combo, 0x147, 0, 0) == 1 and keyboard_focus(settings) == combo)
        press(tabs, 0x27)  # Right selects Sound
        track = eventually(lambda: child(settings, cls="msctls_trackbar32") if child(settings, "Volume:") else None)
        buffer = eventually(lambda: combo_with_option(settings, "20 ms"))
        default_buffer = u.SendMessageW(buffer, 0x158, -1, c.addressof(c.create_unicode_buffer("20 ms")))
        assert u.SendMessageW(buffer, 0x147, 0, 0) == default_buffer  # CB_GETCURSEL
        press(buffer, 0x28)  # Down selects 24 ms
        eventually(lambda: u.SendMessageW(buffer, 0x147, 0, 0) == default_buffer + 1)
        ini = fixture / "furamicom.ini"
        click(child(settings, "Apply"))
        eventually(lambda: "audio_buffer_ms=24" in ini.read_text(encoding="utf-8").splitlines())
        assert "show_frametime=1" in ini.read_text(encoding="utf-8").splitlines()
        press(buffer, 0x26)  # Up selects 20 ms again
        eventually(lambda: u.SendMessageW(buffer, 0x147, 0, 0) == default_buffer)
        eventually(lambda: is_above(track, tabs))
        assert u.SendMessageW(track, 0x401, 0, 0) == 0  # TBM_GETRANGEMIN
        assert u.SendMessageW(track, 0x402, 0, 0) == 100  # TBM_GETRANGEMAX
        press(track, 0x27)
        eventually(lambda: child(settings, "81%"))
        click(child(settings, "Apply"))
        eventually(lambda: "volume=81" in ini.read_text(encoding="utf-8"))
        assert "audio_buffer_ms=20" in ini.read_text(encoding="utf-8").splitlines()
        print("native Sound defaults to 20 ms and can save 20 ms again after choosing 24 ms")
        assert settings in owned(proc.pid)
        click(advanced)
        eventually(lambda: u.SendMessageW(tabs, 0x1304, 0, 0) == 4 and not child(settings, "Advanced"))
        click(child(settings, "Cancel"))
        eventually(lambda: settings not in owned(proc.pid) and u.IsWindowVisible(settings_button))
        click(settings_button)
        settings = dialog("Settings")
        tabs = child(settings, cls="SysTabControl32")
        assert u.SendMessageW(tabs, 0x1304, 0, 0) == 5  # Cancel kept the value last applied
        press(tabs, 0x27)  # Sound to Controls
        eventually(lambda: child(settings, "Default Keys"))
        key = next(h for h in enumerate_windows(settings) if get_class(h) == "Button" and get_title(h) == "X")
        click(key)
        eventually(lambda: get_title(key) == "press a key...")
        press(key, 0x90, extended=True)
        eventually(lambda: get_title(key).lower() == "numlock")
        press(tabs, 0x1B)
        eventually(lambda: settings not in owned(proc.pid))
        print("modeless Settings switches tabs, updates volume, applies changes and cancels unapplied edits")

        tools_menu = u.GetSubMenu(menu, 3)
        u.SendMessageW(main, 0x117, tools_menu, 3)
        u.PostMessageW(main, 0x111, u.GetMenuItemID(tools_menu, 4), 0)
        netplay = dialog("Netplay")
        edits = [h for h in enumerate_windows(netplay) if get_class(h) == "Edit"]
        for group, label, field, action in zip(("Host (player 1)", "Join (player 2)"), ("Port:", "Address:"),
                                               edits, ("Host Game", "Join Game"), strict=True):
            box = child(netplay, group)
            assert box
            assert all(is_above(control, box) for control in (child(netplay, label), field, child(netplay, action)))
        assert child(netplay, "Start the game first.")
        for name in ("Host Game", "Join Game", "Disconnect"):
            assert not u.IsWindowEnabled(child(netplay, name))
        click(child(netplay, "Close"))
        eventually(lambda: netplay not in owned(proc.pid))
        print("modeless Netplay opens without a game, disables unavailable actions and closes")

        about_menu = u.GetSubMenu(menu, 4)
        u.PostMessageW(main, 0x111, u.GetMenuItemID(about_menu, 1), 0)
        about = eventually(lambda: next((h for h in owned(proc.pid) if get_title(h) == "About Super Furamicom"), None))
        assert get_class(about) == "#32770"
        assert any("Uses SDL (zlib license)." in get_title(h) for h in enumerate_windows(about))
        u.PostMessageW(about, 0x10, 0, 0)
        eventually(lambda: about not in owned(proc.pid))
        set_text(edit, "broken")
        eventually(lambda: u.IsWindowEnabled(play))
        press(edit, 0x0D)
        error = dialog("Couldn't start the game")
        click(child(error, "OK"))
        eventually(lambda: error not in owned(proc.pid))
        print("Enter in Find launches the selected search result")

        def open_setup():
            u.SendMessageW(main, 0x117, tools_menu, 3)
            u.PostMessageW(main, 0x111, u.GetMenuItemID(tools_menu, 1), 0)
            wizard = dialog("Super Furamicom Setup")
            assert child(wizard, "Welcome to Super Furamicom")
            return wizard

        def setup_folder_fields(wizard, next_label):
            def ready():
                if not (child(wizard, "Where are your games?") and child(wizard, next_label)):
                    return None
                fields = [h for h in enumerate_windows(wizard) if get_class(h) == "Edit"]
                return fields if len(fields) == 2 else None
            return eventually(ready)

        wizard = open_setup()
        quick = child(wizard, "Quick setup (recommended)", "Button")
        assert u.SendMessageW(quick, 0xF0, 0, 0) == 1  # BM_GETCHECK
        press(quick, 0x0D)
        finish = eventually(lambda: child(wizard, "Finish"))
        eventually(lambda: child(wizard, "1 game found."))
        folder_fields = setup_folder_fields(wizard, "Finish")
        set_text(folder_fields[0], "")
        eventually(lambda: not u.IsWindowEnabled(finish))
        u.SendMessageW(wizard, 0x28, folder_fields[0], 1)  # WM_NEXTDLGCTL
        press(folder_fields[0], 0x09)  # Tab to the new-folder field without changing the choice
        eventually(lambda: keyboard_focus(wizard) == folder_fields[1])
        assert not u.IsWindowEnabled(finish)
        assert u.SendMessageW(child(wizard, "Use a folder I already have"), 0xF0, 0, 0) == 1
        set_text(folder_fields[0], str(fixture / "missing"))
        eventually(lambda: child(wizard, "Folder not found."))
        click(finish)
        assert child(wizard, "Where are your games?")
        click(child(wizard, "< Back"))
        click(eventually(lambda: child(wizard, "Custom setup")))
        click(child(wizard, "Next >"))
        folder_fields = setup_folder_fields(wizard, "Next >")
        set_text(folder_fields[0], str(roms))
        click(child(wizard, "Next >"))
        eventually(lambda: child(wizard, "Picture") and child(wizard, "Video signal:"))
        frametime = eventually(lambda: child(wizard, "Show frametime graph", "Button"))
        assert u.SendMessageW(frametime, 0xF0, 0, 0) == 1
        click(child(wizard, "Show advanced settings"))
        eventually(lambda: not child(wizard, "Advanced"))
        click(child(wizard, "Next >"))
        eventually(lambda: child(wizard, "Sound", "Static") and child(wizard, "Volume:"))
        click(child(wizard, "Next >"))
        eventually(lambda: child(wizard, "Controls") and child(wizard, "Default Keys"))
        press(child(wizard, "Finish"), 0x1B)
        eventually(lambda: wizard not in owned(proc.pid))
        assert "show_advanced=1" in ini.read_text(encoding="utf-8")
        print("modeless Setup supports Quick and Custom navigation, live folder counts, empty paths, and Cancel")

        game.unlink()
        file_menu = u.GetSubMenu(menu, 0)
        u.PostMessageW(main, 0x111, u.GetMenuItemID(file_menu, 2), 0)
        empty = next(h for h in controls if get_title(h) == "No games yet")
        eventually(lambda: u.IsWindowVisible(empty) and not u.IsWindowVisible(listing))
        print("native About dialog works; menu refresh switches to native empty state")

        wizard = open_setup()
        click(child(wizard, "Next >"))
        folder_fields = setup_folder_fields(wizard, "Finish")
        set_text(folder_fields[1], str(ini / "Games"))
        click(child(wizard, "Finish"))
        error = dialog("Setup")
        assert any(get_title(h).startswith("Couldn't make the folder") for h in enumerate_windows(error))
        click(child(error, "OK"))
        eventually(lambda: error not in owned(proc.pid))

        wizard = open_setup()
        click(child(wizard, "Next >"))
        folder_fields = setup_folder_fields(wizard, "Finish")
        new_folder = fixture / "New Games"
        set_text(folder_fields[1], str(new_folder))
        click(child(wizard, "Finish"))
        eventually(lambda: wizard not in owned(proc.pid) and new_folder.is_dir())
        assert f"rom_folder={new_folder}" in ini.read_text(encoding="utf-8").splitlines()
        print("Setup Finish creates and saves a new ROM folder and reports creation failures via native Message")
        u.PostMessageW(main, 0x10, 0, 0)
        exit_code = proc.wait(timeout=5)
        assert exit_code == 0, hex(exit_code)
        saved = (fixture / "furamicom.ini").read_text(encoding="utf-8").splitlines()
        assert "window_w=1000" in saved and "window_h=640" in saved
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()

    # Use a generated program, not a retail ROM. A short trace per vblank makes
    # frame progress observable without relying on screen capture or FPS text.
    game = fixture / "Dialog Test.sfc"
    trace = fixture / "frames.trace"
    make_game(game)
    ini.write_text("audio=0\nui_scale=100\nvsync=0\n", encoding="utf-8")
    proc = subprocess.Popen([str(binary), "--trace", str(trace), str(game)],
                            env={**os.environ, "PATH": str(app.parent) + os.pathsep + os.environ["PATH"]})
    try:
        main = eventually(lambda: next((h for h in owned(proc.pid) if get_title(h).startswith("Super Furamicom - ")), None))
        menu = eventually(lambda: u.GetMenu(main))
        tools_menu = u.GetSubMenu(menu, 3)
        about_menu = u.GetSubMenu(menu, 4)
        def assert_advancing(label=None):
            # CPU tracing uses buffered writes. Measuring over two seconds
            # absorbs a flush's worth of variation without masking the old stall.
            before = trace.stat().st_size if trace.exists() else 0
            started = time.monotonic()
            time.sleep(2)
            assert trace.exists()
            progress = trace.stat().st_size - before
            assert progress > 30000, f"emulation stalled with a dialog open: {progress} trace bytes in 2 seconds"
            if label:
                elapsed = time.monotonic() - started
                frames = trace.read_bytes()[before:before + progress].count(b" | RTI ")
                print(f"{label}: about {frames / elapsed:.1f} emulated frames/s (buffered vblank trace)")

        u.PostMessageW(main, 0x111, u.GetMenuItemID(tools_menu, 0), 0)
        settings = dialog("Settings")
        assert_advancing("Settings open")
        press(child(settings, cls="SysTabControl32"), 0x1B)
        eventually(lambda: settings not in owned(proc.pid))
        u.PostMessageW(main, 0x111, u.GetMenuItemID(about_menu, 1), 0)
        about = dialog("About Super Furamicom")
        assert_advancing()
        press(child(about, "OK"), 0x0D)
        eventually(lambda: about not in owned(proc.pid))
        u.PostMessageW(main, 0x111, u.GetMenuItemID(tools_menu, 4), 0)
        netplay = dialog("Netplay")
        assert child(netplay, "Not connected.")
        assert_advancing()
        with socket.socket() as port:
            port.bind(("127.0.0.1", 0))
            address = "127.0.0.1:" + str(port.getsockname()[1])
            edits = [h for h in enumerate_windows(netplay) if get_class(h) == "Edit"]
            set_text(edits[1], address)
            click(child(netplay, "Join Game"))
            error = dialog("Netplay", previous=netplay)
            assert child(error, "Couldn't connect to " + address + ".")
            assert_advancing()
            click(child(error, "OK"))
            eventually(lambda: error not in owned(proc.pid))
        press(main, 0x1B)
        pause = dialog("Paused")
        stopped = trace.stat().st_size
        time.sleep(.4)
        assert trace.stat().st_size == stopped, "Pause didn't pause emulation"
        press(child(pause, "Resume"), 0x1B)
        eventually(lambda: pause not in owned(proc.pid) and trace.stat().st_size > stopped)
        u.PostMessageW(main, 0x10, 0, 0)
        exit_code = proc.wait(timeout=5)
        assert exit_code == 0, hex(exit_code)
        print("game keeps advancing through Settings, About, Netplay and a connection error, and stops only in Pause")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
