"""The AI9 startup screen skips recent documents whose file is gone.

usage: test_start_screen.py [INKSCAPE]

Skipped (77) when Xvfb, xdotool, dbus-run-session or the Inkscape-AI9 binary
is absent. The test never touches the user's profile or session bus.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def skip(why):
    print(f"SKIP: {why}")
    raise SystemExit(77)


def binary():
    if len(sys.argv) > 1:
        return sys.argv[1]
    for path in ("~/.local/opt/inkscape-ai9/bin/inkscape",
                 "/usr/lib/zacos9/illustrator9/bin/inkscape"):
        path = os.path.expanduser(path)
        if os.access(path, os.X_OK):
            return path
    return None


def call(display, *argv):
    return subprocess.run(argv, env=dict(os.environ, DISPLAY=display),
                          capture_output=True, text=True, check=False)


def window_for(display, name):
    found = call(display, "xdotool", "search", "--onlyvisible", "--name", name)
    return found.stdout.split()[0] if found.returncode == 0 and found.stdout.split() else None


def geometry(display, window):
    result = call(display, "xdotool", "getwindowgeometry", "--shell", window)
    values = dict(line.split("=", 1) for line in result.stdout.splitlines() if "=" in line)
    return int(values["WIDTH"]), int(values["HEIGHT"])


def main():
    if os.environ.get("ZACOS9_AI9_TEST_BUS") != "1":
        if not shutil.which("dbus-run-session"):
            skip("dbus-run-session is not installed")
        env = dict(os.environ, ZACOS9_AI9_TEST_BUS="1")
        raise SystemExit(subprocess.call(
            ["dbus-run-session", "--", sys.executable, __file__, *sys.argv[1:]],
            env=env))

    for program in ("Xvfb", "xdotool"):
        if not shutil.which(program):
            skip(f"{program} is not installed")
    binary_path = binary()
    if not binary_path:
        skip("the Inkscape-AI9 binary is not installed")

    with tempfile.TemporaryDirectory(prefix="zacos9-ai9-start-") as directory:
        root = Path(directory)
        for name in ("home", "profile", "cache", "data", "run"):
            (root / name).mkdir()
        (root / "profile" / "preferences.xml").write_text(
            '<?xml version="1.0"?><inkscape><group id="options">'
            '<group id="boot" enabled="1" theme="colorful">'
            '<group id="shown" ver1.4="1"/></group>'
            '</group></inkscape>\n')
        document = root / "test.svg"
        document.write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" width="200" height="150">'
            '<rect width="200" height="150" fill="#3070c0"/></svg>\n')
        missing = root / "gone.svg"
        (root / "data" / "recently-used.xbel").write_text(
            '<?xml version="1.0" encoding="UTF-8"?>\n'
            '<xbel version="1.0" '
            'xmlns:bookmark="http://www.freedesktop.org/standards/desktop-bookmarks" '
            'xmlns:mime="http://www.freedesktop.org/standards/shared-mime-info">\n'
            f'  <bookmark href="{missing.as_uri()}" added="2026-12-20T00:00:00Z" '
            'modified="2026-12-26T22:00:00Z" visited="2026-12-20T00:00:00Z">\n'
            '    <info><metadata owner="http://freedesktop.org">'
            '<mime:mime-type type="image/svg+xml"/><bookmark:applications>'
            '<bookmark:application name="org.inkscape.Inkscape" '
            'exec="&apos;org.inkscape.Inkscape %u&apos;" '
            'modified="2026-12-26T22:00:00Z" count="1"/>'
            '</bookmark:applications></metadata></info>\n'
            '  </bookmark>\n'
            f'  <bookmark href="{document.as_uri()}" added="2026-12-20T00:00:00Z" '
            'modified="2026-12-26T21:00:00Z" visited="2026-12-20T00:00:00Z">\n'
            '    <info><metadata owner="http://freedesktop.org">'
            '<mime:mime-type type="image/svg+xml"/><bookmark:applications>'
            '<bookmark:application name="org.inkscape.Inkscape" '
            'exec="&apos;org.inkscape.Inkscape %u&apos;" '
            'modified="2026-12-26T21:00:00Z" count="1"/>'
            '</bookmark:applications></metadata></info>\n'
            '  </bookmark>\n'
            '</xbel>\n')

        display, xvfb = None, None
        first = 120 + (os.getpid() % 60)
        for offset in range(80):
            number = 120 + ((first - 120 + offset) % 80)
            if Path(f"/tmp/.X{number}-lock").exists():
                continue
            candidate = subprocess.Popen(
                ["Xvfb", f":{number}", "-screen", "0", "1400x900x24", "-nolisten", "tcp"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(0.3)
            if candidate.poll() is None:
                display, xvfb = f":{number}", candidate
                break
            candidate.terminate()
        if not display:
            skip("no free X display for Xvfb")

        env = dict(os.environ, DISPLAY=display, GDK_BACKEND="x11",
                   INKSCAPE_AI9="1",
                   INKSCAPE_PROFILE_DIR=str(root / "profile"),
                   HOME=str(root / "home"), XDG_CONFIG_HOME=str(root / "home"),
                   XDG_CACHE_HOME=str(root / "cache"),
                   XDG_DATA_HOME=str(root / "data"),
                   XDG_RUNTIME_DIR=str(root / "run"),
                   GTK_USE_PORTAL="0", QT_USE_PORTAL="0",
                   ZACOS9_GTK_PORTAL="0")
        app = subprocess.Popen([binary_path], env=env,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            deadline = time.monotonic() + 20
            start_screen = None
            while time.monotonic() < deadline and app.poll() is None:
                start_screen = window_for(display, "^Inkscape ")
                if start_screen:
                    break
                time.sleep(0.2)
            if not start_screen:
                raise AssertionError("the startup screen did not appear")

            width, height = geometry(display, start_screen)
            # Row 2 is the newest recent document (only test.svg once the
            # missing gone.svg entry is skipped); Open is bottom-right.
            call(display, "xdotool", "mousemove", "--window", start_screen,
                 "185", "321", "click", "1")
            time.sleep(0.3)
            call(display, "xdotool", "mousemove", "--window", start_screen,
                 str(width - 258), str(height - 28), "click", "1")

            deadline = time.monotonic() + 20
            opened = None
            while time.monotonic() < deadline and app.poll() is None:
                opened = window_for(display, "test.svg - Inkscape")
                if opened:
                    break
                time.sleep(0.2)
            assert opened, "the startup screen did not open the available recent document"
            print("ok    the startup screen skips missing recent files and opens an existing one")
        finally:
            if app.poll() is None:
                app.terminate()
                try:
                    app.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    app.kill()
            if xvfb:
                xvfb.terminate()
                xvfb.wait(timeout=5)


main()
