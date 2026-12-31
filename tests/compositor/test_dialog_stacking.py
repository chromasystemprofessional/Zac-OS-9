#!/usr/bin/env python3
"""Executor's Mac dialogs (its Hot Band is one) stack like ordinary windows:
another program's window comes in front of them and back again, instead of
staying behind every dialog.

usage: test_dialog_stacking.py ZACOS9-WM FIELD-CLIENT VPTR
"""
import os
import subprocess
import tempfile
import sys
import threading
import time
from pathlib import Path

from zacos9test import wait_for

compositor, field_client, vptr = (str(Path(a).resolve()) for a in sys.argv[1:4])
MAGENTA = (0xFF, 0x00, 0xFF)
GREEN = (0x00, 0xAA, 0x00)

with tempfile.TemporaryDirectory(prefix="zacos9-dialog-stacking-") as directory:
    root = Path(directory)
    for d in ("config", "data", "cache", "home"):
        (root / d).mkdir()
    env = dict(os.environ,
               XDG_RUNTIME_DIR=directory, HOME=str(root / "home"),
               XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"),
               XDG_CACHE_HOME=str(root / "cache"),
               WLR_BACKENDS="headless", WLR_RENDERER="pixman", WLR_HEADLESS_OUTPUTS="1",
               ZACOS9_STARTUP="0", ZACOS9_COLLAR="", ZACOS9_INHIBIT="",
               ZACOS9_FINDER="", ZACOS9_MENUBAR="",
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
                subprocess.run([vptr, *map(str, args)], env=env, check=True, timeout=10)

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

            def window(app_id, color, *extra, pos):
                output = []
                p = subprocess.Popen(
                    [field_client, "--keys", "--app-id", app_id, "--color", color,
                     "--pos", str(pos[0]), str(pos[1]), *extra],
                    env=env, stdout=subprocess.PIPE, stderr=log, text=True)
                processes.append(p)
                threading.Thread(target=lambda: [output.append(line.strip()) for line in p.stdout],
                                 daemon=True).start()
                wait_for(f"{app_id} shown", lambda: "shown" in output)
                wait_for(f"{app_id} drawn", lambda: count((0xFF, 0, 0xFF) if color == "#ff00ff"
                                                          else (0, 0xAA, 0)) > 1000)
                return p

            # An Executor movable modal dialog and an ordinary app window,
            # offset so they overlap in the middle.
            executor = window("org.zacos9.executor", "#ff00ff", "--modal", pos=(300, 200))
            time.sleep(0.2)
            alpha = window("alpha", "#00aa00", pos=(420, 300))
            # Alpha was started last, so it is in front of the dialog where
            # the windows overlap.
            overlap = (450, 350)
            wait_for("alpha in front of Executor's dialog", lambda: at(*overlap) == GREEN)
            print("ok: an ordinary app window comes in front of Executor's dialog")

            # Clicking the dialog's exposed left part brings the dialog forward.
            vp("home", "move", "350", "280", "click", "wait", "500")
            wait_for("Executor's dialog back in front", lambda: at(*overlap) == MAGENTA)
            print("ok: clicking Executor's dialog brings it in front")

            # Clicking the exposed right part of Alpha puts it back in front.
            vp("home", "move", "680", "450", "click", "wait", "500")
            wait_for("alpha back in front", lambda: at(*overlap) == GREEN)
            print("ok: clicking the other app window puts Executor's dialog behind again")
        finally:
            for p in reversed(processes):
                if p.poll() is None:
                    p.terminate()
            for p in reversed(processes):
                try:
                    p.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    p.kill()
print("ok: Executor dialogs stack with other programs' windows")
