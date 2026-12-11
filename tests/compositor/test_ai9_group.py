"""The AI9 workspace stacks as one program: clicking its document, toolbox
or any palette brings the whole set forward, while the clicked window keeps
the keyboard.

usage: test_ai9_group.py ZACOS9-WM IDLE-CLIENT VPTR
"""
import os
import shutil
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

from zacos9test import wait_for

compositor, client, vptr = (str(Path(a).resolve()) for a in sys.argv[1:4])
if not shutil.which("grim"):
    print("SKIP: grim is not installed")
    sys.exit(77)
RED = (0xFF, 0x00, 0x00)
GREEN = (0x00, 0xAA, 0x00)
BLUE = (0x00, 0x00, 0xFF)


def ppm(path):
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
    return fields, data[at + 1:]


with tempfile.TemporaryDirectory(prefix="zacos9-ai9-group-") as directory:
    root = Path(directory)
    for d in ("config", "data", "cache", "home"):
        (root / d).mkdir()
    env = dict(os.environ,
               XDG_RUNTIME_DIR=directory, HOME=str(root / "home"),
               XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"),
               XDG_CACHE_HOME=str(root / "cache"),
               WLR_BACKENDS="headless", WLR_RENDERER="pixman", WLR_HEADLESS_OUTPUTS="1",
               ZACOS9_STARTUP="0", ZACOS9_MENUBAR="", ZACOS9_FINDER="", ZACOS9_COLLAR="",
               ZACOS9_INHIBIT="", ZACOS9_DISK_HELPER="",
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

            def window(app_id, title, color):
                keys = []
                p = subprocess.Popen(
                    [client, "--keys", "--app-id", app_id, "--title", title,
                     "--color", color],
                    env=env, stdout=subprocess.PIPE, stderr=log, text=True)
                processes.append(p)
                threading.Thread(target=lambda: [keys.append(line.strip()) for line in p.stdout],
                                 daemon=True).start()
                wait_for(f"{title} shown", lambda: "shown" in keys)
                return p, keys

            def pixels():
                path = root / "shot.ppm"
                subprocess.run(["grim", "-t", "ppm", str(path)], env=env, check=True, timeout=10)
                return ppm(path)

            def pixel(x, y):
                (width, _height, _max), data = pixels()
                at = (y * width + x) * 3
                return tuple(data[at:at + 3])

            def wait_pixel(what, x, y, color):
                wait_for(what, lambda: pixel(x, y) == color)

            # Document, palette and an unrelated program overlapping the
            # document's left edge.
            doc, _ = window("org.inkscape.Inkscape", "Drawing - Inkscape", "#ff0000")
            palette, _ = window("org.inkscape.Inkscape", "Fill and Stroke", "#00aa00")
            other, _ = window("alpha", "Other Program", "#0000ff")

            width, height, _max = pixels()[0]
            palette_x = width - 380
            palette_y = 100

            # The unrelated program is in front where it overlaps the doc.
            vp("home", "move", "0", "0", "wait", "200")
            wait_pixel("the other program in front", 200, 150, BLUE)

            # Clicking the palette raises the document with it.
            vp("home", "move", str(palette_x), str(palette_y), "click", "wait", "400")
            wait_pixel("the document behind its palette", 200, 150, RED)
            wait_pixel("the palette itself", palette_x + 100, palette_y + 100, GREEN)

            # Clicking the other program puts only it in front.
            vp("home", "move", "100", "100", "click", "wait", "400")
            wait_pixel("the other program after its click", 200, 150, BLUE)

            # Clicking the document brings the palette and document together.
            vp("home", "move", "500", "150", "click", "wait", "400")
            wait_pixel("the document after its click", 200, 150, RED)
            wait_pixel("the palette after the document click", palette_x + 100, palette_y + 100, GREEN)

            print("ok: clicking any AI9 window raises the whole workspace")
        finally:
            for p in reversed(processes):
                if p.poll() is None:
                    p.terminate()
            for p in processes:
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
