#!/usr/bin/env python3
"""The Applications submenu in the Zac menu (shell/menubar/launch.c,
main.c): installed apps, plus nested Utilities and Mac Classic Apps
folders whose programs open when chosen.

usage: test_applications_menu.py ZACOS9-WM MENUBAR VPTR
"""
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from zacos9test import wait_for

compositor, menubar_path, vptr = (str(Path(a).resolve()) for a in sys.argv[1:4])

with tempfile.TemporaryDirectory(prefix="zacos9-apps-menu-") as directory:
    root = Path(directory)
    for sub in ("config/zacos9", "data/applications", "system-data", "cache",
                "home", "bin", "markers"):
        (root / sub).mkdir(parents=True)
    apps = root / "data/applications"
    markers = root / "markers"
    (apps / "alpha.desktop").write_text(
        "[Desktop Entry]\nType=Application\nName=Alpha\n"
        f"Exec=/usr/bin/touch {markers / 'alpha.ran'}\nCategories=Network;\n")
    (apps / "helper.desktop").write_text(
        "[Desktop Entry]\nType=Application\nName=Helper Utility\n"
        f"Exec=/usr/bin/touch {markers / 'helper.ran'}\nCategories=Utility;\n")
    (apps / "classic.desktop").write_text(
        "[Desktop Entry]\nType=Application\nName=Classic App\n"
        f"Exec=/usr/bin/touch {markers / 'classic.ran'}\n"
        "Categories=X-ZacOS9-MacClassicApp;\n")
    (root / "config/zacos9/desktop.conf").write_text("hint-bubbles=0\nclock=off\n")
    # Run a copy outside the build tree, with no store or updater beside it:
    # the Zac menu then always starts with About and Applications, so the
    # pointer coordinates below stay fixed.
    menubar = str(root / "bin" / "zacos9-menubar")
    shutil.copy2(menubar_path, menubar)
    env = dict(os.environ, XDG_RUNTIME_DIR=directory, HOME=str(root / "home"),
               XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"),
               XDG_DATA_DIRS=str(root / "system-data"), XDG_CACHE_HOME=str(root / "cache"),
               PATH=str(root / "bin"), WLR_BACKENDS="headless", WLR_RENDERER="pixman",
               WLR_HEADLESS_OUTPUTS="1", ZACOS9_STARTUP="0",
               ZACOS9_MENUBAR=shlex.quote(menubar), ZACOS9_FINDER="", ZACOS9_COLLAR="",
               ZACOS9_INHIBIT="")
    env.pop("WAYLAND_DISPLAY", None)
    with (root / "compositor.log").open("w+") as log:
        server = subprocess.Popen([compositor], env=env, stdout=log, stderr=log)
        try:
            sockets = wait_for("the compositor", lambda: server.poll() is None and [
                p for p in root.glob("wayland-*") if not p.name.endswith(".lock")])
            env["WAYLAND_DISPLAY"] = sockets[0].name
            time.sleep(2)  # the menu bar

            def vp(*args):
                subprocess.run([vptr, *map(str, args)], env=env, check=True, timeout=20)

            def open_applications():
                # The Applications item is the second row of the Zac menu.
                # The first submenu opens beside it, its first row level with
                # Applications, then Mac Classic Apps and the main apps.
                vp("home", "move", "10", "10", "click", "wait", "250",
                   "home", "move", "60", "44", "wait", "300")

            def launch(marker, *moves):
                open_applications()
                vp(*moves, "click", "wait", "600")
                wait_for(f"{marker.name} launched", marker.exists, 5)
                marker.unlink()

            launch(markers / "alpha.ran",
                   "move", "180", "0", "wait", "250",
                   "move", "0", "32", "wait", "250")
            print("ok: Applications lists ordinary apps and choosing one opens it")

            launch(markers / "helper.ran",
                   "move", "180", "0", "wait", "300",
                   "move", "240", "0", "wait", "300")
            print("ok: Utilities opens as a nested submenu and its app opens")

            launch(markers / "classic.ran",
                   "move", "180", "0", "wait", "250",
                   "move", "0", "16", "wait", "250",
                   "move", "240", "0", "wait", "300")
            print("ok: Mac Classic Apps opens as a nested submenu and its app opens")
        except Exception:
            log.seek(0)
            print(log.read()[-3000:], file=sys.stderr)
            raise
        finally:
            server.terminate()
            try:
                server.wait(5)
            except subprocess.TimeoutExpired:
                server.kill()
