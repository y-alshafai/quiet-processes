"""Exercise the built program in an interactive Windows session with Python 3."""
from argparse import ArgumentParser
from contextlib import contextmanager
import ctypes
from ctypes import wintypes as w
from pathlib import Path
import os
import struct
import subprocess
import sys
import time
import winreg


user = ctypes.WinDLL("user32", use_last_error=True)
gdi = ctypes.WinDLL("gdi32", use_last_error=True)
kernel = ctypes.WinDLL("kernel32", use_last_error=True)
shell = ctypes.WinDLL("shell32", use_last_error=True)
size_t = ctypes.c_size_t
lparam = ctypes.c_ssize_t
wparam = ctypes.c_size_t


def function(library, name, result, *arguments):
    api = getattr(library, name)
    api.restype = result
    api.argtypes = arguments
    return api


window_callback = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, lparam)
enum_windows = function(user, "EnumWindows", w.BOOL, window_callback, lparam)
window_pid = function(user, "GetWindowThreadProcessId", w.DWORD, w.HWND, ctypes.POINTER(w.DWORD))
find_child = function(user, "FindWindowExW", w.HWND, w.HWND, w.HWND, w.LPCWSTR, w.LPCWSTR)
class_name = function(user, "GetClassNameW", ctypes.c_int, w.HWND, w.LPWSTR, ctypes.c_int)
dialog_item = function(user, "GetDlgItem", w.HWND, w.HWND, ctypes.c_int)
is_iconic = function(user, "IsIconic", w.BOOL, w.HWND)
is_visible = function(user, "IsWindowVisible", w.BOOL, w.HWND)
is_enabled = function(user, "IsWindowEnabled", w.BOOL, w.HWND)
get_cursor = function(user, "GetCursorPos", w.BOOL, ctypes.POINTER(w.POINT))
set_cursor = function(user, "SetCursorPos", w.BOOL, ctypes.c_int, ctypes.c_int)
window_at = function(user, "WindowFromPoint", w.HWND, w.POINT)
mouse_event = function(user, "mouse_event", None, w.DWORD, w.DWORD, w.DWORD, w.DWORD, size_t)
show_async = function(user, "ShowWindowAsync", w.BOOL, w.HWND, ctypes.c_int)
get_rect = function(user, "GetWindowRect", w.BOOL, w.HWND, ctypes.POINTER(w.RECT))
set_position = function(user, "SetWindowPos", w.BOOL, w.HWND, w.HWND, ctypes.c_int,
                        ctypes.c_int, ctypes.c_int, ctypes.c_int, w.UINT)
post = function(user, "PostMessageW", w.BOOL, w.HWND, w.UINT, wparam, lparam)
send_timeout = function(user, "SendMessageTimeoutW", lparam, w.HWND, w.UINT, wparam, lparam,
                        w.UINT, w.UINT, ctypes.POINTER(size_t))
get_dc = function(user, "GetDC", w.HDC, w.HWND)
release_dc = function(user, "ReleaseDC", ctypes.c_int, w.HWND, w.HDC)
print_window = function(user, "PrintWindow", w.BOOL, w.HWND, w.HDC, w.UINT)
create_dc = function(gdi, "CreateCompatibleDC", w.HDC, w.HDC)
create_bitmap = function(gdi, "CreateCompatibleBitmap", w.HBITMAP, w.HDC, ctypes.c_int, ctypes.c_int)
select_object = function(gdi, "SelectObject", w.HANDLE, w.HDC, w.HANDLE)
delete_object = function(gdi, "DeleteObject", w.BOOL, w.HANDLE)
delete_dc = function(gdi, "DeleteDC", w.BOOL, w.HDC)
get_dibits = function(gdi, "GetDIBits", ctypes.c_int, w.HDC, w.HBITMAP, w.UINT, w.UINT,
                      ctypes.c_void_p, ctypes.c_void_p, w.UINT)
open_process = function(kernel, "OpenProcess", w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
close_handle = function(kernel, "CloseHandle", w.BOOL, w.HANDLE)
process_times = function(kernel, "GetProcessTimes", w.BOOL, w.HANDLE, *([ctypes.POINTER(w.FILETIME)] * 4))


class MemoryCounters(ctypes.Structure):
    _fields_ = [
        ("cb", w.DWORD), ("faults", w.DWORD), ("peak_working_set", size_t), ("working_set", size_t),
        ("peak_paged_pool", size_t), ("paged_pool", size_t), ("peak_nonpaged_pool", size_t),
        ("nonpaged_pool", size_t), ("pagefile", size_t), ("peak_pagefile", size_t), ("private", size_t),
    ]


process_memory = function(kernel, "K32GetProcessMemoryInfo", w.BOOL, w.HANDLE,
                          ctypes.POINTER(MemoryCounters), w.DWORD)


def send(hwnd, message, value=0, param=0):
    result = size_t()
    if not send_timeout(hwnd, message, value, param, 0x0002, 3500, ctypes.byref(result)):
        raise ctypes.WinError(ctypes.get_last_error())
    return lparam(result.value).value


def find_window(pid, name):
    result = None

    @window_callback
    def visit(hwnd, _):
        nonlocal result
        owner = w.DWORD()
        window_pid(hwnd, ctypes.byref(owner))
        if owner.value == pid:
            label = ctypes.create_unicode_buffer(128)
            class_name(hwnd, label, len(label))
            if label.value == name:
                result = hwnd
                return False
        return True

    enum_windows(visit, 0)
    return result


def wait_for(predicate, description, seconds=4):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        result = predicate()
        if result:
            return result
        time.sleep(0.06)
    raise AssertionError(f"Timed out: {description}")


def capture(hwnd, destination):
    rect = w.RECT()
    if not get_rect(hwnd, ctypes.byref(rect)):
        raise ctypes.WinError(ctypes.get_last_error())
    width, height = rect.right - rect.left, rect.bottom - rect.top
    screen = get_dc(None)
    dc = create_dc(screen)
    bitmap = create_bitmap(screen, width, height)
    previous = select_object(dc, bitmap)
    try:
        if not print_window(hwnd, dc, 2):
            raise ctypes.WinError(ctypes.get_last_error())
        select_object(dc, previous)
        stride = (width * 3 + 3) & ~3
        pixels = ctypes.create_string_buffer(stride * height)
        info = ctypes.create_string_buffer(struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24,
                                                      0, len(pixels), 0, 0, 0, 0))
        if get_dibits(dc, bitmap, 0, height, pixels, info, 0) != height:
            raise ctypes.WinError(ctypes.get_last_error())
        file_header = struct.pack("<2sIHHI", b"BM", 54 + len(pixels), 0, 0, 54)
        destination.write_bytes(file_header + info.raw[:40] + pixels.raw)
    finally:
        select_object(dc, previous)
        delete_object(bitmap)
        delete_dc(dc)
        release_dc(None, screen)


def sample(handle):
    times = (w.FILETIME(), w.FILETIME(), w.FILETIME(), w.FILETIME())
    if not process_times(handle, *(ctypes.byref(value) for value in times)):
        raise ctypes.WinError(ctypes.get_last_error())
    cpu = sum((value.dwHighDateTime << 32) + value.dwLowDateTime for value in times[2:]) / 10_000_000
    counters = MemoryCounters()
    counters.cb = ctypes.sizeof(counters)
    if not process_memory(handle, ctypes.byref(counters), counters.cb):
        raise ctypes.WinError(ctypes.get_last_error())
    return time.monotonic(), cpu, counters.working_set, counters.private


def read_text(handle):
    if not handle:
        return ""
    buffer = ctypes.create_unicode_buffer(32768)
    send(handle, 0x000D, len(buffer), ctypes.addressof(buffer))
    return buffer.value


def write_text(handle, text):
    buffer = ctypes.create_unicode_buffer(text)
    send(handle, 0x000C, 0, ctypes.addressof(buffer))


class TrayIdentifier(ctypes.Structure):
    _fields_ = [("size", w.DWORD), ("window", w.HWND), ("icon", w.UINT),
                ("guid", ctypes.c_ubyte * 16)]


icon_rect = function(shell, "Shell_NotifyIconGetRect", ctypes.c_long, ctypes.POINTER(TrayIdentifier),
                     ctypes.POINTER(w.RECT))
client_to_screen = function(user, "ClientToScreen", w.BOOL, w.HWND, ctypes.POINTER(w.POINT))
get_pixel = function(gdi, "GetPixel", w.DWORD, w.HDC, ctypes.c_int, ctypes.c_int)


def dark_surface(window):
    rect = w.RECT()
    get_rect(window, ctypes.byref(rect))
    point = w.POINT(40, 4)
    client_to_screen(window, ctypes.byref(point))
    screen = get_dc(None)
    dc = create_dc(screen)
    bitmap = create_bitmap(screen, rect.right - rect.left, rect.bottom - rect.top)
    previous = select_object(dc, bitmap)
    try:
        assert print_window(window, dc, 2)
        color = get_pixel(dc, point.x - rect.left, point.y - rect.top)
        assert color != 0xFFFFFFFF, "could not sample the themed surface"
        channels = tuple((color >> shift) & 0xFF for shift in (0, 8, 16))
        return sum(channels) < 384
    finally:
        select_object(dc, previous)
        delete_object(bitmap)
        delete_dc(dc)
        release_dc(None, screen)


def click_first_row(table, x=30):
    header = send(table, 0x101F)
    bounds = w.RECT()
    get_rect(header, ctypes.byref(bounds))
    point = x | ((bounds.bottom - bounds.top + 8) << 16)
    post(table, 0x0201, 1, point)
    post(table, 0x0202, 0, point)


def child_process():
    return subprocess.Popen([sys.executable, "-c", "import time; time.sleep(120)"],
                            creationflags=subprocess.CREATE_NO_WINDOW)


def drag_scroll_thumb(rail):
    bounds = w.RECT()
    get_rect(rail, ctypes.byref(bounds))
    center = (bounds.right - bounds.left) // 2
    start = center | (8 << 16)
    finish = center | ((3 * (bounds.bottom - bounds.top) // 4) << 16)
    send(rail, 0x0201, 1, start)
    send(rail, 0x0200, 1, finish)
    send(rail, 0x0202, 0, finish)


def visible_rails(window):
    rails = []
    child = None
    while child := find_child(window, child, "Static", None):
        if is_visible(child):
            bounds = w.RECT()
            get_rect(child, ctypes.byref(bounds))
            rails.append((bounds.left, child))
    return [child for _, child in sorted(rails)]


def click_foreground_button(button):
    bounds = w.RECT()
    assert get_rect(button, ctypes.byref(bounds)), "find the button on the desktop"
    center = w.POINT((bounds.left + bounds.right) // 2, (bounds.top + bounds.bottom) // 2)
    assert window_at(center) == button, "the tray button must be unobstructed"
    assert set_cursor(center.x, center.y), "move the pointer onto the button"
    mouse_event(0x0002, 0, 0, 0, 0)
    mouse_event(0x0004, 0, 0, 0, 0)


@contextmanager
def test_preferences():
    with winreg.CreateKeyEx(winreg.HKEY_CURRENT_USER, r"Software\QuietProcesses", 0,
                            winreg.KEY_QUERY_VALUE | winreg.KEY_SET_VALUE) as key:
        previous = {}
        for name, value in (("Language", 0), ("Theme", 2)):
            try:
                previous[name] = winreg.QueryValueEx(key, name)
            except FileNotFoundError:
                previous[name] = None
            winreg.SetValueEx(key, name, 0, winreg.REG_DWORD, value)
        try:
            yield
        finally:
            for name, entry in previous.items():
                if entry is None:
                    winreg.DeleteValue(key, name)
                else:
                    value, kind = entry
                    winreg.SetValueEx(key, name, 0, kind, value)


def exercise(exe, screenshot, timings, dark_screenshot, about_screenshot=None,
             tray_screenshot=None, launch_fixture=None, menu_screenshot=None, help_screenshot=None,
             locale_screenshots=None):
    function(user, "SetProcessDpiAwarenessContext", w.BOOL, w.HANDLE)(-4)
    first = child_process()
    try:
        app = subprocess.Popen([str(exe)])
        try:
            window = wait_for(lambda: find_window(app.pid, "QuietProcesses.Trial05"), "main window")
            wait_for(lambda: dialog_item(window, 209), "desktop controls")
            search, scope, refresh, live, user_apps, table, path = (
                dialog_item(window, i) for i in (200, 201, 202, 203, 207, 208, 209)
            )
            system_apps = dialog_item(window, 217)
            assert all((search, scope, refresh, live, user_apps, system_apps, table, path))

            def rows():
                return send(table, 0x1004)

            def search_for(query):
                write_text(search, query)

            def select_scope(index):
                send(window, 0x0111, 340 + index)

            def select_group(system=False):
                send(system_apps if system else user_apps, 0x00F5)

            def open_dialog(command, title):
                post(window, 0x0111, command, 0)
                return wait_for(lambda: candidate if (candidate := find_window(app.pid, "#32770")) and
                                read_text(candidate) == title else None, title, 8)

            def appearance(row, expected):
                menu = open_dialog(205, "Appearance")
                button = wait_for(lambda: dialog_item(menu, row), f"appearance row {row}")
                post(button, 0x00F5, 0, 0)
                wait_for(lambda: not find_window(app.pid, "#32770"), "appearance selection")
                wait_for(lambda: dark_surface(window) == expected, "apply the theme to the main surface")

            wait_for(lambda: rows() > 10, "process table population")
            try:
                with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize") as key:
                    system_dark = winreg.QueryValueEx(key, "AppsUseLightTheme")[0] == 0
            except FileNotFoundError:
                system_dark = False
            appearance(600, system_dark)
            appearance(601, False)
            send(dialog_item(window, 218), 0x00F5)
            assert all(send(table, 0x101D, i) > 0 for i in (1, 3, 4))
            assert send(table, 0x101D, 5) == 0, "secondary columns should start compact"
            send(live, 0x00F5)
            assert read_text(live) == "Live refresh off"
            rail = wait_for(lambda: visible_rails(window), "slim process scroll thumb")[0]
            beginning = send(table, 0x1027)
            drag_scroll_thumb(rail)
            assert send(table, 0x1027) > beginning, "dragging the thumb should scroll the view"
            search_for(str(first.pid))
            assert rows() == 1
            select_scope(1)
            assert rows() == 1
            select_scope(2)
            assert rows() == 0
            select_scope(0)
            select_group(system=True)
            assert rows() == 0
            select_group()
            assert rows() == 1
            header = send(table, 0x101F)
            bounds = w.RECT()
            get_rect(header, ctypes.byref(bounds))
            click = 30 | ((bounds.bottom - bounds.top + 8) << 16)
            post(table, 0x0201, 1, click)
            post(table, 0x0202, 0, click)
            selected = wait_for(lambda: read_text(path), "selected process path")
            assert Path(selected).name.lower() == Path(sys.executable).name.lower(), selected
            send(refresh, 0x00F5)
            time.sleep(0.25)
            assert read_text(path) == selected, "manual refresh lost the selected process"
            post(window, 0x0111, 210, 0)
            detail_window = wait_for(lambda: find_window(app.pid, "#32770"), "process details", 8)
            detail_box = wait_for(lambda: dialog_item(detail_window, 420), "details text")
            properties = read_text(detail_box)
            assert "Architecture" in properties and "Working set" in properties
            assert "COMMAND LINE" in properties and Path(sys.executable).name.lower() in properties.lower()
            assert set_position(detail_window, None, 0, 0, 520, 325, 0x0016)
            detail_rail = wait_for(lambda: visible_rails(detail_window), "slim details scroll thumb")[0]
            drag_scroll_thumb(detail_rail)
            assert send(detail_box, 0x00CE) > 0, "dragging should scroll the process report"
            post(detail_window, 0x0010, 0, 0)
            wait_for(lambda: not find_window(app.pid, "#32770"), "details dismissal")

            search_for(Path(sys.executable).name)
            expanded = rows()
            assert expanded > 1, "the app family should show all matching processes while searching"
            arrow = 10 | ((bounds.bottom - bounds.top + 8) << 16)
            post(table, 0x0201, 1, arrow)
            post(table, 0x0202, 0, arrow)
            wait_for(lambda: rows() == 1, "tree collapse")
            post(table, 0x0201, 1, arrow)
            post(table, 0x0202, 0, arrow)
            wait_for(lambda: rows() == expanded, "tree expand")

            help_window = open_dialog(206, "Quiet Processes Help")
            assert not dark_surface(help_window)
            assert "Use Top memory" in read_text(dialog_item(help_window, 420))
            post(help_window, 0x0010, 0, 0)
            wait_for(lambda: not find_window(app.pid, "#32770"), "Help dismissal")
            post(window, 0x0111, 215, 0)
            about_window = wait_for(lambda: find_window(app.pid, "#32770"), "About dialog")
            assert read_text(about_window) == "About Quiet Processes"
            about_text = wait_for(lambda: dialog_item(about_window, 420), "About text")
            assert "Yamen Alshafai" in read_text(about_text) and "https://github.com/y-alshafai" in read_text(about_text)
            assert read_text(dialog_item(about_window, 423)) == "GitHub feedback"
            if about_screenshot:
                time.sleep(0.1)
                capture(about_window, about_screenshot)
            post(about_window, 0x0010, 0, 0)
            wait_for(lambda: not find_window(app.pid, "#32770"), "About dismissal")
            post(window, 0x0111, 216, 0)
            startup_window = wait_for(lambda: find_window(app.pid, "#32770"), "Startup review", 8)
            startup_box = wait_for(lambda: dialog_item(startup_window, 420), "startup report")
            assert "Startup folders and Run registry entries" in read_text(startup_box)
            assert dialog_item(startup_window, 422)
            post(startup_window, 0x0010, 0, 0)
            wait_for(lambda: not find_window(app.pid, "#32770"), "Startup review dismissal")
            if screenshot:
                search_for("")
                select_group()
                time.sleep(0.2)
                capture(window, screenshot)
            appearance(602, True)
            if dark_screenshot:
                time.sleep(0.2)
                capture(window, dark_screenshot)
            menu = open_dialog(205, "Appearance")
            assert dark_surface(menu)
            if menu_screenshot:
                time.sleep(0.15)
                capture(menu, menu_screenshot)
            button = wait_for(lambda: dialog_item(menu, 602), "active theme row")
            post(button, 0x0100, 0x1B, 0)
            wait_for(lambda: not find_window(app.pid, "#32770"), "appearance Escape dismissal")
            help_window = open_dialog(206, "Quiet Processes Help")
            assert dark_surface(help_window)
            if help_screenshot:
                capture(help_window, help_screenshot)
            post(help_window, 0x0010, 0, 0)
            wait_for(lambda: not find_window(app.pid, "#32770"), "dark Help dismissal")
            post(window, 0x0010, 0, 0)
            wait_for(lambda: not is_visible(window), "close to tray")
            assert app.poll() is None, "closing the window should leave the tray app running"

            def panel_handle():
                candidate = find_window(app.pid, "QuietProcesses.TrayPanel05")
                return candidate if candidate and is_visible(candidate) else None

            def open_panel():
                post(window, 0x8003, 0, (1 << 16) | 0x0400)
                return wait_for(panel_handle, "tray panel activation")

            cursor = w.POINT()
            get_cursor(ctypes.byref(cursor))
            identifier = TrayIdentifier(ctypes.sizeof(TrayIdentifier), window, 1)
            anchor = w.RECT()
            located = icon_rect(ctypes.byref(identifier), ctypes.byref(anchor)) == 0
            x = (anchor.left + anchor.right) // 2 if located else cursor.x
            y = (anchor.top + anchor.bottom) // 2 if located else cursor.y
            try:
                set_cursor(x, y)
                coords = (x & 0xFFFF) | ((y & 0xFFFF) << 16)
                post(window, 0x8003, coords, (1 << 16) | 0x0200)
                panel = wait_for(panel_handle, "hover opens the process panel without opening the main window")
                assert not is_visible(window)
                tray_list = dialog_item(panel, 533)
                wait_for(lambda: send(tray_list, 0x1004) > 2, "tray process rows")
                assert send(tray_list, 0x101D, 3) > 0, "tray displays memory"
                send(dialog_item(panel, 531), 0x00F5)
                assert send(tray_list, 0x1004) > 2
                send(dialog_item(panel, 530), 0x00F5)
                send(dialog_item(panel, 539), 0x00F5)
                if tray_screenshot:
                    capture(panel, tray_screenshot)
                write_text(dialog_item(panel, 532), Path(sys.executable).name)
                tray_expanded = send(tray_list, 0x1004)
                assert tray_expanded > 1, "tray search expands matching family members"
                click_first_row(tray_list, x=10)
                wait_for(lambda: send(tray_list, 0x1004) == 1, "collapse a tray app family")
                send(tray_list, 0x0100, 0x27)
                wait_for(lambda: send(tray_list, 0x1004) == tray_expanded, "expand a tray app family")
                write_text(dialog_item(panel, 532), "")
                position = w.RECT()
                get_rect(panel, ctypes.byref(position))
                set_cursor(position.left + 20, position.top + 20)
                time.sleep(0.5)
                assert panel_handle(), "the panel should stay open while the pointer is over it"
                set_cursor(0, 0)
                wait_for(lambda: not panel_handle(), "hover panel dismisses when pointer leaves")
            finally:
                set_cursor(cursor.x, cursor.y)

            if launch_fixture:
                fixture = subprocess.Popen([str(launch_fixture)])
                try:
                    fixture_window = wait_for(lambda: find_window(fixture.pid, "QuietProcesses.LaunchFixture"),
                                              "fixture window")
                    show_async(fixture_window, 6)
                    wait_for(lambda: is_iconic(fixture_window), "fixture minimizes")
                    panel = open_panel()
                    tray_list = dialog_item(panel, 533)
                    write_text(dialog_item(panel, 532), str(fixture.pid))
                    wait_for(lambda: send(tray_list, 0x1004) == 1, "tray finds minimized fixture")
                    click_first_row(tray_list)
                    tray_activate = dialog_item(panel, 535)
                    wait_for(lambda: is_enabled(tray_activate) and read_text(tray_activate) == "Activate",
                             "tray recognizes an app window")
                    # Windows grants foreground activation after actual input, not a posted button message.
                    try:
                        get_cursor(ctypes.byref(cursor))
                        click_foreground_button(tray_activate)
                        wait_for(lambda: not is_iconic(fixture_window), "activate from tray")
                        wait_for(lambda: not panel_handle(), "tray dismisses after activation")
                    finally:
                        set_cursor(cursor.x, cursor.y)
                    panel = open_panel()
                    tray_list = dialog_item(panel, 533)
                    wait_for(lambda: send(tray_list, 0x1004) == 1, "tray keeps fixture search")
                    click_first_row(tray_list)
                    post(dialog_item(panel, 536), 0x00F5, 0, 0)
                    assert fixture.wait(timeout=5) == 0, "graceful close from tray"
                    assert not is_visible(window)
                finally:
                    if fixture.poll() is None:
                        fixture.terminate()
                        fixture.wait(timeout=5)

            ending = child_process()
            try:
                panel = open_panel()
                tray_list = dialog_item(panel, 533)
                write_text(dialog_item(panel, 532), str(ending.pid))
                wait_for(lambda: send(tray_list, 0x1004) == 1, "tray finds disposable background fixture")
                click_first_row(tray_list)
                end_button = dialog_item(panel, 537)
                post(end_button, 0x00F5, 0, 0)
                confirmation = wait_for(lambda: find_window(app.pid, "#32770"), "end process confirmation")
                post(confirmation, 0x0111, 7, 0)
                wait_for(lambda: not find_window(app.pid, "#32770"), "cancel end process")
                assert ending.poll() is None
                post(end_button, 0x00F5, 0, 0)
                confirmation = wait_for(lambda: find_window(app.pid, "#32770"), "confirm ending test process")
                post(confirmation, 0x0111, 6, 0)
                assert ending.wait(timeout=5) == 1
                assert not is_visible(window)
            finally:
                if ending.poll() is None:
                    ending.terminate()
                    ending.wait(timeout=5)
            panel = open_panel()
            write_text(dialog_item(panel, 532), "")
            post(dialog_item(panel, 534), 0x00F5, 0, 0)
            wait_for(lambda: is_visible(window), "open the full window from the tray panel")
            post(window, 0x0010, 0, 0)
            wait_for(lambda: not is_visible(window), "close to tray again")
            duplicate = subprocess.run([str(exe)], timeout=5)
            assert duplicate.returncode == 0
            wait_for(lambda: is_visible(window), "reopen the existing instance")
            send(live, 0x00F5)
            assert read_text(live) == "Live refresh on"

            if timings:
                handle = open_process(0x1000, False, app.pid)
                if not handle:
                    raise ctypes.WinError(ctypes.get_last_error())
                try:
                    begin = sample(handle)
                    time.sleep(16)
                    active = sample(handle)
                    post(window, 0x0010, 0, 0)
                    wait_for(lambda: not is_visible(window), "hide to tray with live refresh on")
                    second = child_process()
                    try:
                        select_scope(0)
                        select_group()
                        search_for(str(second.pid))
                        assert read_text(user_apps).startswith("User apps")
                        assert rows() == 0
                        time.sleep(6)
                        assert rows() == 0, "the table refreshed while in the tray"
                        minimized = sample(handle)
                        panel = open_panel()
                        tray_list = dialog_item(panel, 533)
                        write_text(dialog_item(panel, 532), str(second.pid))
                        wait_for(lambda: send(tray_list, 0x1004) == 1, "live snapshot in tray panel")
                        assert not is_visible(window)
                        post(dialog_item(panel, 534), 0x00F5, 0, 0)
                        wait_for(lambda: is_visible(window), "restore full window from tray panel")
                        try:
                            wait_for(lambda: rows() == 1, "live snapshot after restore", 6.5)
                        except AssertionError:
                            print(f"Restore state: visible={bool(is_visible(window))}, "
                                  f"minimized={bool(is_iconic(window))}, search={read_text(search)!r}, "
                                  f"scope={read_text(scope)!r}, user apps={read_text(user_apps)!r}, "
                                  f"live={read_text(live)!r}, rows={rows()}, fixture={second.poll()}")
                            raise
                    finally:
                        second.terminate()
                        second.wait(timeout=5)
                    elapsed, cpu = active[0] - begin[0], active[1] - begin[1]
                    print(f"Live view: {active[2] / 2**20:.1f} MiB working set, "
                          f"{active[3] / 2**20:.1f} MiB private commit, "
                          f"{cpu * 100 / elapsed:.2f}% of one logical CPU over {elapsed:.1f} s "
                          f"({cpu * 100 / elapsed / (os.cpu_count() or 1):.3f}% of total logical CPU capacity).")
                    print(f"Tray: {minimized[1] - active[1]:.3f} CPU seconds during the pause.")
                finally:
                    close_handle(handle)

            post(window, 0x0111, 212, 0)
            picker = wait_for(lambda: find_window(app.pid, "#32770"), "Run app file chooser")
            post(picker, 0x0010, 0, 0)
            wait_for(lambda: not find_window(app.pid, "#32770"), "Run app chooser dismissal")

            def close_dialog(dialog):
                post(dialog, 0x0010, 0, 0)
                wait_for(lambda: not find_window(app.pid, "#32770"), "close translated dialog")

            def change_language(current, code, target):
                menu = open_dialog(205, current)
                language_branch = wait_for(lambda: dialog_item(menu, 609), "language submenu")
                post(language_branch, 0x00F5, 0, 0)
                expected = ("English", "Français", "العربية")
                wait_for(lambda: all(read_text(dialog_item(menu, 601 + i)) == text
                                     for i, text in enumerate(expected)), "language names in display order")
                post(dialog_item(menu, 601 + code), 0x00F5, 0, 0)
                wait_for(lambda: read_text(dialog_item(window, 205)) == target, f"switch to {target}")

            search_for(str(first.pid))
            wait_for(lambda: rows() == 1, "language switch search fixture")
            click_first_row(table)
            wait_for(lambda: read_text(path), "select the fixture for localization checks")
            change_language("Appearance", 1, "Apparence")
            assert read_text(refresh) == "Actualiser" and read_text(dialog_item(window, 218)) == "Tri mémoire"
            assert read_text(search) == str(first.pid) and rows() == 1
            detail_window = open_dialog(210, Path(sys.executable).name + " — Détails du processus")
            properties = read_text(wait_for(lambda: dialog_item(detail_window, 420), "French reports"))
            assert "Mémoire résidente" in properties and "LIGNE DE COMMANDE" in properties
            close_dialog(detail_window)
            if locale_screenshots:
                capture(window, locale_screenshots / "quiet-05-fr.bmp")

            change_language("Apparence", 2, "المظهر")
            assert read_text(refresh) == "تحديث" and read_text(dialog_item(window, 218)) == "أعلى ذاكرة"
            assert read_text(search) == str(first.pid) and rows() == 1
            help_window = open_dialog(206, "مساعدة Quiet Processes")
            help_text = wait_for(lambda: dialog_item(help_window, 420), "Arabic Help content")
            assert "أعلى ذاكرة" in read_text(help_text) and dark_surface(help_window)
            if locale_screenshots:
                capture(help_window, locale_screenshots / "quiet-05-ar-help.bmp")
            close_dialog(help_window)
            about_window = open_dialog(215, "حول Quiet Processes")
            assert "تطوير Yamen Alshafai" in read_text(wait_for(lambda: dialog_item(about_window, 420), "Arabic About"))
            assert read_text(dialog_item(about_window, 423)) == "ملاحظات عبر GitHub"
            if locale_screenshots:
                capture(about_window, locale_screenshots / "quiet-05-ar-about.bmp")
            close_dialog(about_window)
            startup_window = open_dialog(216, "مراجعة بدء التشغيل")
            assert "مجلدات بدء التشغيل" in read_text(wait_for(lambda: dialog_item(startup_window, 420), "Arabic Startup"))
            close_dialog(startup_window)
            if locale_screenshots:
                search_for("")
                capture(window, locale_screenshots / "quiet-05-ar.bmp")
            post(window, 0x0010, 0, 0)
            wait_for(lambda: not is_visible(window), "close localized window to tray")
            panel = open_panel()
            assert read_text(dialog_item(panel, 534)) == "فتح النافذة"
            assert read_text(dialog_item(panel, 539)) == "أعلى ذاكرة"
            post(dialog_item(panel, 534), 0x00F5, 0, 0)
            wait_for(lambda: is_visible(window), "reopen Arabic main window")
            post(window, 0x0111, 214, 0)
            assert app.wait(timeout=5) == 0
            app = subprocess.Popen([str(exe)])
            window = wait_for(lambda: find_window(app.pid, "QuietProcesses.Trial05"), "restart in Arabic")
            wait_for(lambda: read_text(dialog_item(window, 205)) == "المظهر", "saved Arabic preference")
            assert dark_surface(window), "saved Dark preference"
            change_language("المظهر", 0, "Appearance")
            print("French and Arabic controls, reports, About, tray, and language/theme persistence passed.", flush=True)
            post(window, 0x0111, 214, 0)
            assert app.wait(timeout=5) == 0
            print("Desktop UI smoke passed.")
        finally:
            if app.poll() is None:
                app.terminate()
                app.wait(timeout=5)
    finally:
        first.terminate()
        first.wait(timeout=5)


if __name__ == "__main__":
    parser = ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("--screenshot", type=Path)
    parser.add_argument("--dark-screenshot", type=Path)
    parser.add_argument("--timings", action="store_true")
    parser.add_argument("--about-screenshot", type=Path)
    parser.add_argument("--tray-screenshot", type=Path)
    parser.add_argument("--menu-screenshot", type=Path)
    parser.add_argument("--help-screenshot", type=Path)
    parser.add_argument("--fixture", type=Path)
    parser.add_argument("--locale-screenshots", type=Path)
    args = parser.parse_args()
    fixture = args.fixture or args.exe.with_name("LaunchFixture.exe")
    with test_preferences():
        exercise(args.exe.resolve(), args.screenshot, args.timings, args.dark_screenshot, args.about_screenshot,
                 args.tray_screenshot, fixture.resolve() if fixture.is_file() else None,
                 args.menu_screenshot, args.help_screenshot, args.locale_screenshots)
