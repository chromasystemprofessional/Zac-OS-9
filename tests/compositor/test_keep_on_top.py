#!/usr/bin/env python3
"""Keep Window on Top (Application menu, menus.c; view.c): the front window
stays above ordinary windows while another program takes the keyboard,
until the item is chosen again.

usage: test_keep_on_top.py ZACOS9-WM MENUBAR IDLE-CLIENT VPTR
"""
import os
import shlex
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

from zacos9test import wait_for

compositor, menubar, client, vptr = (str(Path(a).resolve()) for a in sys.argv[1:5])
GREEN = (0x00, 0xAA, 0x00)
MAGENTA = (0xFF, 0x00, 0xFF)

with tempfile.TemporaryDirectory(prefix="zacos9-on-top-") as directory:
    root = Path(directory)
    for d in ("config", "data", "cache", "home"):
        (root / d).mkdir()
    env = dict(os.environ, XDG_RUNTIME_DIR=directory, HOME=str(root / "home"),
               XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"),
               XDG_CACHE_HOME=str(root / "cache"),
               WLR_BACKENDS="headless", WLR_RENDERER="pixman", WLR_HEADLESS_OUTPUTS="1",
               ZACOS9_STARTUP="0", ZACOS9_COLLAR="", ZACOS9_INHIBIT="", ZACOS9_FINDER="",
               ZACOS9_MENUBAR=shlex.quote(menubar),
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

            def vp(*args):
                subprocess.run([vptr, *args], env=env, check=True, timeout=10)

            keys = {}

            def window(app_id, color):
                p = subprocess.Popen([client, "--keys", "--app-id", app_id, "--color", color],
                                     env=env, stdout=subprocess.PIPE, stderr=log, text=True)
                processes.append(p)
                keys[app_id] = []
                threading.Thread(target=lambda: [keys[app_id].append(l.strip()) for l in p.stdout],
                                 daemon=True).start()
                want = GREEN if app_id == "alpha" else MAGENTA
                wait_for(f"{app_id} shown", lambda: "shown" in keys[app_id])
                wait_for(f"{app_id} drawn", lambda: count(want) > 1000)
                return p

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
                return sum(tuple(image[i:i + 3]) == color
                           for i in range(0, len(image) - 2, 3 * 7))

            def at(x, y):
                w, h, image = pixels()
                return tuple(image[(y * w + x) * 3:(y * w + x) * 3 + 3])

            def bounds(color):
                w, h, image = pixels()
                xs, ys = [], []
                for y in range(h):
                    row = y * w * 3
                    for x in range(w):
                        i = row + x * 3
                        if tuple(image[i:i + 3]) == color:
                            xs.append(x)
                            ys.append(y)
                assert xs and ys, f"colour {color} is not on screen"
                return min(xs), min(ys), max(xs) + 1, max(ys) + 1

            def click(x, y):
                vp("home", "move", str(x), str(y), "click", "wait", "500")

            def keep_on_top():
                # Application menu: Hide, Hide Others, Show All, separator,
                # Keep Window on Top (fourth row), separator, programs.
                vp("home", "move", "1250", "9", "down", "wait", "300",
                   "move", "-40", "73", "wait", "300", "up", "wait", "800")

            alpha = window("alpha", "#00aa00")
            gx0, gy0, gx1, gy1 = bounds(GREEN)
            # Move Alpha right so Bravo opens over its left part and Alpha's
            # title stays exposed on the right.
            title_alpha = (gx0 + (gx1 - gx0) // 2, gy0 - 10)
            vp("home", "move", *map(str, title_alpha), "down", "wait", "150",
               "move", "200", "0", "wait", "200", "up", "wait", "600")
            gx0, gy0, gx1, gy1 = bounds(GREEN)

            bravo = window("bravo", "#ff00ff")
            bx0, by0, bx1, by1 = bounds(MAGENTA)
            overlap = (max(gx0, bx0) + 20, max(gy0, by0) + 20)
            assert at(*overlap) == MAGENTA, "Bravo opens in front of Alpha"

            keep_on_top()
            # Alpha gets the keyboard; Bravo stays above it where they overlap.
            click(bx1 + 30, gy0 - 10)
            vp("type", "g")
            wait_for("Alpha to take the keyboard", lambda: "key g" in keys["alpha"])
            assert at(*overlap) == MAGENTA, "the pinned window stays above the focused one"
            print("ok: Keep Window on Top keeps Bravo above Alpha when Alpha takes the keyboard")

            # Choose it again on Bravo: Alpha then comes above Bravo.
            click(bx0 + 80, by0 - 10)
            vp("type", "b")
            wait_for("Bravo to take the keyboard", lambda: "key b" in keys["bravo"])
            keep_on_top()
            click(bx1 + 30, gy0 - 10)
            vp("type", "a")
            wait_for("Alpha to take the keyboard again", lambda: "key a" in keys["alpha"])
            assert at(*overlap) == GREEN, "turning it off lets the focused window cover Bravo"
            print("ok: choosing Keep Window on Top again lets the window go behind others")
        finally:
            for p in reversed(processes):
                if p.poll() is None:
                    p.terminate()
            for p in processes:
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
print("ok: a window can stay on top while another program has the keyboard")
