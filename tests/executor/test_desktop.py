"""Executor 2000 on the ZacOS desktop: each Mac window is a ZacOS-framed
toplevel, its menus appear in the ZacOS menu bar, and input/clipboard work
through the compositor.

usage: test_desktop.py ZACOS9-WM MENUBAR VPTR

The emulator itself is not built by meson: set ZACOS9_EXECUTOR_TEST_BIN to
its executable (or have build/emulators/bin/executor), and have SimpleText
in ~/Classic; otherwise the test skips.
"""
import os
import shlex
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from zacos9test import wait_for

compositor, menubar, vptr = (str(Path(a).resolve()) for a in sys.argv[1:4])


def skip(why):
    print(f"SKIP: {why}")
    sys.exit(77)


def find_executor():
    candidates = []
    if os.environ.get("ZACOS9_EXECUTOR_TEST_BIN"):
        candidates.append(Path(os.environ["ZACOS9_EXECUTOR_TEST_BIN"]))
    if os.environ.get("ZACOS9_EXECUTOR_BIN"):
        candidates.append(Path(os.environ["ZACOS9_EXECUTOR_BIN"]))
        candidates.append(Path(os.environ["ZACOS9_EXECUTOR_BIN"]) / "executor")
    candidates += [
        Path.home() / ".local/libexec/zacos9/executor",
        Path(__file__).resolve().parents[2] / "build/emulators/bin/executor",
        Path.cwd() / "emulators/bin/executor",
    ]
    for path in candidates:
        if path.is_file() and os.access(path, os.X_OK):
            return str(path)
    return None


executor = find_executor()
if not executor:
    skip("an Executor 2000 binary is not available (set ZACOS9_EXECUTOR_TEST_BIN)")
if not shutil.which("grim"):
    skip("grim is needed to see the desktop")
app = Path.home() / "Classic/Home Office Collection/Important Information/SimpleText"
if not app.is_file():
    skip("SimpleText is not installed in ~/Classic")

DESKTOP = (102, 102, 204)


def parse_ppm(data):
    fields = []
    at = 2
    while len(fields) < 3:
        while data[at:at + 1].isspace():
            at += 1
        end = at
        while not data[end:end + 1].isspace():
            end += 1
        fields.append(int(data[at:end]))
        at = end
    while data[at:at + 1].isspace():
        at += 1
    w, h, _ = fields
    pix = data[at:]
    return w, h, pix


with tempfile.TemporaryDirectory(prefix="zacos9-executor-desktop-") as directory:
    root = Path(directory)
    run = root / "run"
    run.mkdir(mode=0o700)
    for name in ("config", "data", "cache", "home"):
        (root / name).mkdir(parents=True)
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("XDG_", "ZACOS9_")) and k not in ("WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS")}
    env.update(
        XDG_RUNTIME_DIR=str(run), XDG_CONFIG_HOME=str(root / "config"),
        XDG_DATA_HOME=str(root / "data"), XDG_CACHE_HOME=str(root / "cache"),
        HOME=str(root / "home"),
        WLR_BACKENDS="headless", WLR_RENDERER="pixman", WLR_HEADLESS_OUTPUTS="1",
        ZACOS9_STARTUP="0", ZACOS9_COLLAR="", ZACOS9_FINDER="", ZACOS9_INHIBIT="",
        ZACOS9_MENUBAR=shlex.quote(menubar),
        QT_QPA_PLATFORM="wayland", QT_STYLE_OVERRIDE="",
        QT_WAYLAND_DISABLE_WINDOWDECORATION="1",
    )
    processes = []
    with (root / "compositor.log").open("w+") as log:
        try:
            server = subprocess.Popen([compositor], env=env, stdout=log, stderr=log)
            processes.append(server)
            sockets = wait_for("the compositor", lambda: server.poll() is None and [
                p for p in run.glob("wayland-*") if not p.name.endswith(".lock")])
            env["WAYLAND_DISPLAY"] = sockets[0].name
            menu_socket = run / f"zacos9-menubar-{sockets[0].name}.sock"
            wait_for("the menu bar's socket", menu_socket.exists, 15)

            def vp(*args):
                subprocess.run([vptr, *map(str, args)], env=env, check=True, timeout=20)

            def screenshot():
                path = root / "shot.ppm"
                subprocess.run(["grim", "-t", "ppm", str(path)], env=env, check=True, timeout=10)
                return parse_ppm(path.read_bytes())

            def window_bbox():
                w, h, pix = screenshot()
                blue = bytes(DESKTOP)
                row_count = [0] * h
                col_count = [0] * w
                for y in range(20, h):
                    row = pix[y * w * 3:(y + 1) * w * 3]
                    for x in range(w):
                        if row[x * 3:x * 3 + 3] != blue:
                            row_count[y] += 1
                            col_count[x] += 1
                rows = [y for y in range(20, h) if row_count[y] >= 30]
                cols = [x for x in range(w) if col_count[x] >= 30]
                assert rows and cols, "no window on screen"
                return min(cols), min(rows), max(cols), max(rows)

            started = []

            def start_app(name):
                ctl = root / f"ctl-{len(started)}.sock"
                exlog = (root / f"{name}.log").open("w+")
                process = subprocess.Popen(
                    [executor, "--control", f"unix:{ctl}", "--no-suspend-events", str(app)],
                    env=env, stdout=exlog, stderr=exlog)
                processes.append(process)
                started.append(process)
                wait_for("Executor's control socket", ctl.exists, 15)
                time.sleep(2.0)
                assert process.poll() is None, "Executor exited at startup"
                return process

            def menu_titles():
                w, h, pix = screenshot()
                columns = []
                for x in range(w):
                    columns.append(any(sum(pix[(y * w + x) * 3:(y * w + x) * 3 + 3]) < 250
                                       for y in range(2, 18)))
                clusters = []
                start = None
                gap = 0
                for x, dark in enumerate(columns):
                    if dark:
                        if start is None:
                            start = x
                        gap = 0
                    elif start is not None:
                        gap += 1
                        if gap > 5:
                            clusters.append((start, x - gap))
                            start = None
                            gap = 0
                if start is not None:
                    clusters.append((start, w - 1))
                return clusters

            # First run: menus in the ZacOS menu bar, a second Mac window
            # from File > New, and a clean File > Quit.
            app_process = start_app("menus")
            bbox0 = wait_for("SimpleText's window", window_bbox, 15)
            assert bbox0[0] > 0 and bbox0[1] >= 20, "the Mac window is a framed toplevel, not full screen"
            assert bbox0[2] - bbox0[0] < 1000, "the Mac window is not a full-screen surface"

            clusters = wait_for("SimpleText's menus in the menu bar",
                                lambda: [c for c in menu_titles() if 40 <= c[0] < 400], 10)
            assert len(clusters) >= 3, f"Mac menu bar titles not found in {clusters}"
            file_x = (clusters[0][0] + clusters[0][1]) // 2
            vp("home", "move", 1000, 650, "wait", 150)
            before = screenshot()
            vp("home", "move", file_x, 10, "down", "wait", 200, "move", 10, 17,
               "wait", 250, "up", "wait", 900)
            time.sleep(0.5)
            vp("home", "move", 1000, 650, "wait", 150)
            after = screenshot()
            w, h = before[0], before[1]
            changed = sum(1 for y in range(20, h, 2) for x in range(0, w, 2)
                          if before[2][(y * w + x) * 3:(y * w + x) * 3 + 3] !=
                          after[2][(y * w + x) * 3:(y * w + x) * 3 + 3])
            # The new window opens at the same Mac position and covers the
            # first one exactly; its title ("untitled 2") still changes the
            # window frame.
            assert changed > 50, "File > New did not open another window"
            assert app_process.poll() is None
            print("ok: Mac menus select in the ZacOS menu bar (File > New), each window a toplevel")

            vp("home", "move", file_x, 10, "down", "wait", 200,
               "move", 10, 160, "wait", 250, "up", "wait", 500)
            wait_for("File > Quit to end SimpleText", lambda: app_process.poll() is not None, 8)
            assert app_process.returncode == 0, f"SimpleText exited {app_process.returncode}"
            print("ok: File > Quit ends the Mac application")

            # Second run: typing, clipboard, moving and resizing a window.
            app_process = start_app("window")
            bbox0 = wait_for("SimpleText's window", window_bbox, 15)
            content_x = bbox0[0] + 100
            content_y = bbox0[1] + 60
            vp("home", "move", content_x, content_y, "click", "wait", 300,
               "type", "Hello Win", "wait", 200, "cmd", "a", "wait", 150,
               "cmd", "c", "wait", 500)
            time.sleep(0.4)
            copied = subprocess.run(["wl-paste", "--no-newline"], env=env,
                                    capture_output=True, text=True, timeout=5)
            assert copied.returncode == 0 and copied.stdout == "Hello Win", \
                f"clipboard had {copied.stdout!r}"
            print("ok: per-window pointer, keyboard and clipboard")

            # Drag the ZacOS frame (the Mac app's own title bar is not shown).
            title_x = bbox0[0] + 300
            title_y = bbox0[1] + 10
            vp("home", "move", title_x, title_y, "down", "wait", 150,
               "move", 100, 60, "wait", 150, "up", "wait", 400)
            time.sleep(0.3)
            bbox1 = window_bbox()
            assert abs(bbox1[0] - (bbox0[0] + 100)) <= 4 and \
                abs(bbox1[1] - (bbox0[1] + 60)) <= 4, f"drag moved {bbox0} -> {bbox1}"
            print("ok: dragging the ZacOS frame moves the Mac window")

            # Move it up away from the bottom edge and shrink it by the
            # frame's grow corner: the Mac window resizes with the frame.
            vp("home", "move", bbox1[0] + 300, bbox1[1] + 10, "down", "wait", 150,
               "move", 20 - bbox1[0], 20 - bbox1[1], "wait", 150, "up", "wait", 400)
            time.sleep(0.3)
            bbox2 = window_bbox()
            assert bbox2[3] < 715, f"window still touches the screen edge: {bbox2}"
            gx = bbox2[2] - 4
            gy = bbox2[3] - 4
            vp("home", "move", gx, gy, "down", "wait", 150,
               "move", -60, -60, "wait", 150, "move", -60, -60, "wait", 150,
               "up", "wait", 700)
            time.sleep(0.4)
            bbox3 = window_bbox()
            assert bbox3[2] <= bbox2[2] - 80 and bbox3[3] <= bbox2[3] - 80, \
                f"grow corner resized {bbox2} -> {bbox3}"
            print("ok: resizing the ZacOS frame resizes the Mac window")

            # Third run: the host frame's close box closes the Mac window.
            app_process.terminate()
            app_process.wait()
            app_process = start_app("close")
            bbox0 = wait_for("SimpleText's window", window_bbox, 15)
            time.sleep(0.3)
            vp("home", "move", bbox0[0] + 200, bbox0[1] + 10, "click", "wait", 200)
            vp("home", "move", bbox0[0] + 10, bbox0[1] + 10, "click", "wait", 500)
            time.sleep(0.7)
            w, h, pix = screenshot()
            blue = bytes(DESKTOP)
            remaining = sum(1 for y in range(20, h, 2) for x in range(0, w, 2)
                            if pix[(y * w + x) * 3:(y * w + x) * 3 + 3] != blue)
            assert remaining < 100, f"host close left window pixels: {remaining}"
            print("ok: host close box closes the Mac window")
        finally:
            for p in reversed(processes):
                if p.poll() is None:
                    p.terminate()
                    try:
                        p.wait(5)
                    except subprocess.TimeoutExpired:
                        p.kill()
