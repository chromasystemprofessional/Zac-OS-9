#!/usr/bin/env python3
"""Executor's Browser Hot Band stays visible above the application or
document it launches, while another program can still come in front of it.

usage: test_hotband_stacking.py ZACOS9-WM FIELD-CLIENT VPTR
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
BLUE = (0x00, 0x00, 0xFF)
COLORS = {"#ff00ff": MAGENTA, "#00aa00": GREEN, "#0000ff": BLUE}

with tempfile.TemporaryDirectory(prefix="zacos9-hotband-stacking-") as directory:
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

            def window(app_id, color, title, *extra, pos):
                output = []
                p = subprocess.Popen(
                    [field_client, "--keys", "--app-id", app_id, "--color", color,
                     "--title", title, "--pos", str(pos[0]), str(pos[1]), *extra],
                    env=env, stdout=subprocess.PIPE, stderr=log, text=True)
                processes.append(p)
                threading.Thread(target=lambda: [output.append(line.strip()) for line in p.stdout],
                                 daemon=True).start()
                wait_for(f"{app_id} shown", lambda: "shown" in output)
                wait_for(f"{app_id} drawn", lambda: count(COLORS[color]) > 1000)

            # A movable modal with an empty title is Executor's Hot Band; a
            # normal document window with the same app id is an app launched
            # from it.
            hotband = window("org.zacos9.executor", "#ff00ff", " ", "--modal", pos=(100, 100))
            time.sleep(0.2)
            document = window("org.zacos9.executor", "#00aa00", "Document", pos=(150, 250))
            overlap = (250, 270)
            wait_for("the Hot Band above the launched document",
                     lambda: at(*overlap) == MAGENTA)
            print("ok: Browser's Hot Band stays visible above the app it launched")

            # Another program still comes in front of Executor's windows.
            alpha = window("alpha", "#0000ff", "Alpha", pos=(350, 100))
            overlap_alpha = (380, 150)
            wait_for("alpha in front of the Hot Band",
                     lambda: at(*overlap_alpha) == BLUE)
            print("ok: another program's window comes in front of the Hot Band")

            # Clicking another Executor window brings the Hot Band back with
            # it; clicking the other program puts that in front again.
            vp("home", "move", "200", "420", "click", "wait", "500")
            wait_for("the Hot Band visible again for the document",
                     lambda: at(*overlap) == MAGENTA)
            vp("home", "move", "600", "250", "click", "wait", "500")
            wait_for("alpha back in front of the Hot Band",
                     lambda: at(*overlap_alpha) == BLUE)
            print("ok: focusing Executor's document keeps the Hot Band above it")
        finally:
            for p in reversed(processes):
                if p.poll() is None:
                    p.terminate()
            for p in reversed(processes):
                try:
                    p.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    p.kill()
print("ok: the Hot Band stacks above Executor's own windows")
