#!/usr/bin/env python3
"""Other programs' "Show in Folder" (org.freedesktop.FileManager1 in
shell/finder/filemanager1.cpp, FolderWindow::open): with the Sniffer holding
a Downloads folder window that is already open behind another program, a
browser-like ShowItems or ShowFolders brings that window to the front even
though the Sniffer does not have the keyboard (platinum-shell-v1
activate_window).

usage: test_show_in_folder.py ZACOS9-WM MENUBAR FINDER IDLE-CLIENT VPTR
"""
import os
import shlex
import socket
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

from zacos9test import wait_for

compositor, menubar, finder, client, vptr = (str(Path(a).resolve()) for a in sys.argv[1:6])
GREEN = (0x00, 0xAA, 0x00)
MAGENTA = (0xFF, 0x00, 0xFF)
WHITE = (255, 255, 255)


with tempfile.TemporaryDirectory(prefix="zacos9-show-in-folder-") as directory:
    root = Path(directory)
    home = root / "home"
    for d in ("config", "data", "cache", "home/Desktop", "home/Downloads"):
        (root / d).mkdir(parents=True)
    downloaded = home / "Downloads/report.txt"
    downloaded.write_text("downloaded\n")
    env = dict(os.environ, XDG_RUNTIME_DIR=directory, HOME=str(home),
               XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"),
               XDG_CACHE_HOME=str(root / "cache"),
               WLR_BACKENDS="headless", WLR_RENDERER="pixman", WLR_HEADLESS_OUTPUTS="1",
               ZACOS9_STARTUP="0", ZACOS9_COLLAR="", ZACOS9_INHIBIT="",
               ZACOS9_MENUBAR=shlex.quote(menubar), ZACOS9_FINDER=shlex.quote(finder),
               QT_QPA_PLATFORM="wayland", QT_STYLE_OVERRIDE="",
               QT_WAYLAND_DISABLE_WINDOWDECORATION="1")
    env.pop("WAYLAND_DISPLAY", None)
    processes = []
    with (root / "compositor.log").open("w+") as log:
        try:
            server = subprocess.Popen([compositor], env=env, stdout=log, stderr=log)
            processes.append(server)
            sockets = wait_for("the compositor", lambda: server.poll() is None and [
                p for p in root.glob("wayland-*") if not p.name.endswith(".lock")])
            env["WAYLAND_DISPLAY"] = sockets[0].name
            sniffer = root / f"zacos9-finder.{sockets[0].name}.sock"
            wait_for("the Sniffer", sniffer.exists, 30)

            def vp(*args):
                subprocess.run([vptr, *args], env=env, check=True, timeout=20)

            def cmd(line):
                with socket.socket(socket.AF_UNIX) as s:
                    s.connect(str(sniffer))
                    s.sendall(f"cmd {line}\n".encode())

            def pixels():
                path = root / "shot.ppm"
                subprocess.run(["grim", "-t", "ppm", str(path)], env=env, check=True, timeout=10)
                data = path.read_bytes()
                fields, at = [], 2
                while len(fields) < 3:
                    while data[at:at + 1].isspace():
                        at += 1
                    end = at
                    while not data[end:end + 1].isspace():
                        end += 1
                    fields.append(int(data[at:end]))
                    at = end
                return fields[0], fields[1], data[at + 1:]

            def count(color):
                w, h, image = pixels()
                byte = bytes(color)
                return sum(image[i:i + 3] == byte
                           for i in range(0, len(image) - 2, 3 * 7))

            def at(x, y):
                w, h, image = pixels()
                return tuple(image[(y * w + x) * 3:(y * w + x) * 3 + 3])

            def bounds(color):
                w, h, image = pixels()
                byte = bytes(color)
                xs, ys = [], []
                for y in range(h):
                    row = y * w * 3
                    for x in range(w):
                        i = row + x * 3
                        if image[i:i + 3] == byte:
                            xs.append(x)
                            ys.append(y)
                assert xs and ys, f"colour {color} is not on screen"
                return min(xs), min(ys), max(xs) + 1, max(ys) + 1

            def folder_rect():
                """Bounds of the largest folder window's white body, or None."""
                w, h, image = pixels()
                white = b"\xff\xff\xff"
                rows = []
                for y in range(h):
                    row = y * w * 3
                    start, best_start, best_len = None, 0, 0
                    for x in range(w + 1):
                        is_white = (x < w and
                                    image[row + x * 3:row + x * 3 + 3] == white)
                        if is_white and start is None:
                            start = x
                        elif not is_white and start is not None:
                            if x - start > best_len:
                                best_start, best_len = start, x - start
                            start = None
                    if best_len >= 200:
                        rows.append((y, best_start, best_start + best_len))
                if not rows:
                    return None
                groups = [[rows[0]]]
                for row in rows[1:]:
                    if row[0] == groups[-1][-1][0] + 1:
                        groups[-1].append(row)
                    else:
                        groups.append([row])
                group = max(groups, key=len)
                if len(group) < 100:
                    return None
                return (min(r[1] for r in group), group[0][0],
                        max(r[2] for r in group), group[-1][0])

            def filemanager_call(method, uris):
                result = subprocess.run(
                    ["gdbus", "call", "--session", "--dest", "org.freedesktop.FileManager1",
                     "--object-path", "/org/freedesktop/FileManager1",
                     "--method", f"org.freedesktop.FileManager1.{method}",
                     "[" + ", ".join(f"'{u}'" for u in uris) + "]", "''"],
                    env=env, check=True, timeout=10, capture_output=True, text=True)
                return result

            def service_ready():
                result = subprocess.run(
                    ["gdbus", "call", "--session", "--dest", "org.freedesktop.DBus",
                     "--object-path", "/org/freedesktop/DBus",
                     "--method", "org.freedesktop.DBus.NameHasOwner",
                     "org.freedesktop.FileManager1"],
                    env=env, capture_output=True, text=True)
                return result.returncode == 0 and "true" in result.stdout

            keys = {}

            def bury(app_id, color_name, color):
                """Open a stand-in browser window and move it over the folder."""
                p = subprocess.Popen([client, "--keys", "--app-id", app_id,
                                      "--color", color_name],
                                     env=env, stdout=subprocess.PIPE, stderr=log, text=True)
                processes.append(p)
                keys[app_id] = []
                threading.Thread(target=lambda: [keys[app_id].append(l.strip())
                                                 for l in p.stdout], daemon=True).start()
                wait_for(f"{app_id} shown", lambda: "shown" in keys[app_id])
                wait_for(f"{app_id} drawn", lambda: count(color) > 1000)
                gx0, gy0, gx1, gy1 = bounds(color)
                cx, cy = (gx0 + gx1) // 2, (gy0 + gy1) // 2
                dx, dy = target[0] - cx, target[1] - cy
                vp("home", "move", str(cx), str(gy0 - 10), "down", "wait", "150",
                   "move", str(dx), str(dy), "wait", "200", "up", "wait", "600")
                wait_for(f"{app_id} covering Downloads", lambda: at(*target) == color)

            wait_for("the Sniffer's FileManager1 service", service_ready, 10)
            vp("key", "Escape")
            cmd(f"open-path {home}/Downloads")
            wait_for("the Downloads window", lambda: folder_rect() is not None, 10)
            x0, y0, x1, y1 = folder_rect()
            target = ((x0 + x1) // 2, (y0 + y1) // 2)
            assert at(*target) == WHITE, "the target point is in the folder's body"

            # Firefox's Show in Folder: an already-open Downloads window is
            # behind the browser, so the Sniffer has no keyboard focus.
            bury("bravo", "#00aa00", GREEN)
            filemanager_call("ShowItems", [downloaded.as_uri()])
            wait_for("ShowItems brings the buried Downloads window forward",
                     lambda: at(*target) == WHITE, 5)
            print("ok: Show in Folder brings an open folder window to the front")

            # ShowFolders (xdg-open and GIO) does the same for the folder.
            bury("charlie", "#ff00ff", MAGENTA)
            filemanager_call("ShowFolders", [(home / "Downloads").as_uri()])
            wait_for("ShowFolders brings the buried Downloads window forward",
                     lambda: at(*target) == WHITE, 5)
            print("ok: ShowFolders brings an open folder window to the front")
        finally:
            for p in reversed(processes):
                if p.poll() is None:
                    p.terminate()
            for p in processes:
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
