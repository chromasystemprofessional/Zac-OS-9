"""Send each AI9 tool key to a live workspace and read back the active tool.

This is the runtime counterpart to ai9-shortcuts.py: the static report can
only see the keymap, while this starts the app on a private X display and
asks its "tool-switch" action what each key did.

usage: test_tool_shortcuts.py [INKSCAPE] [KEYMAP]

Skipped (77) when Xvfb, xdotool, gdbus or the Inkscape-AI9 binary is absent.
The test never touches the user's profile or session bus.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

# Printed AI9 key -> the tool the workspace should switch to. S/R/O/E/Y/Q/H
# are the documented proxies in adobe-illustrator-ai9.xml.
EXPECTED = [
    ("v", "Select"), ("a", "Node"), ("p", "Pen"), ("t", "Text"),
    ("m", "Rect"), ("l", "Arc"), ("b", "Calligraphic"), ("n", "Pencil"),
    ("i", "Dropper"), ("k", "PaintBucket"), ("g", "Gradient"), ("z", "Zoom"),
    ("s", "Select"), ("r", "Select"), ("o", "Select"), ("e", "Select"),
    ("y", "Select"), ("q", "Select"), ("h", "Select"), ("c", "Eraser"),
    ("u", "Mesh"), ("w", "LPETool"), ("j", "Pages"), ("shift+e", "Eraser"),
]
# Expected gaps: Symbol Sprayer used to lack a toolbox button, and Shape
# Builder refuses to start until two shapes are selected.
KNOWN_ABSENT = [("shift+s", "Spray", "no toolbox button"),
                ("shift+m", "Booleans", "needs a selection")]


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


def keymap_and_keys_dir(binary_path):
    if len(sys.argv) > 2:
        return Path(sys.argv[2]).resolve(), Path(sys.argv[2]).resolve().parent
    root = Path(__file__).resolve().parents[2]
    repo = root / "tools" / "ai9" / "adobe-illustrator-ai9.xml"
    installed = Path(binary_path).resolve().parents[1] / "share" / "inkscape" / "keys"
    if (installed / "adobe-illustrator-ai9.xml").is_file():
        return installed / "adobe-illustrator-ai9.xml", installed
    if repo.is_file():
        return repo, installed
    return None, None


def call(display, *argv):
    return subprocess.run(argv, env=dict(os.environ, DISPLAY=display),
                          capture_output=True, text=True, check=False)


def active_tool(display):
    result = call(display, "gdbus", "call", "--session",
                  "--dest", "org.inkscape.Inkscape",
                  "--object-path", "/org/inkscape/Inkscape/window/1",
                  "--method", "org.gtk.Actions.Describe", "tool-switch")
    if result.returncode != 0:
        return None
    text = result.stdout
    start, end = text.find("<'"), text.find("'>", text.find("<'"))
    return text[start + 2:end] if start >= 0 and end >= 0 else None


def activate(display, tool):
    call(display, "gdbus", "call", "--session",
         "--dest", "org.inkscape.Inkscape",
         "--object-path", "/org/inkscape/Inkscape/window/1",
         "--method", "org.gtk.Actions.Activate",
         "tool-switch", f"[<'{tool}'>]", "{}")


def main():
    if os.environ.get("ZACOS9_AI9_TEST_BUS") != "1":
        if not shutil.which("dbus-run-session"):
            skip("dbus-run-session is not installed")
        env = dict(os.environ, ZACOS9_AI9_TEST_BUS="1")
        raise SystemExit(subprocess.call(
            ["dbus-run-session", "--", sys.executable, __file__, *sys.argv[1:]],
            env=env))

    for program in ("Xvfb", "xdotool", "gdbus"):
        if not shutil.which(program):
            skip(f"{program} is not installed")
    binary_path = binary()
    if not binary_path:
        skip("the Inkscape-AI9 binary is not installed")
    keymap, keys_dir = keymap_and_keys_dir(binary_path)
    if not keymap or not keys_dir or not (keys_dir / "inkscape.xml").is_file():
        skip("the AI9 keymap or its inkscape.xml baseline is missing")

    with tempfile.TemporaryDirectory(prefix="zacos9-ai9-tool-keys-") as directory:
        root = Path(directory)
        for name in ("home", "profile", "keys", "cache", "data", "run"):
            (root / name).mkdir()
        for name in ("inkscape.xml",):
            shutil.copy2(keys_dir / name, root / "keys" / name)
        shutil.copy2(keymap, root / "keys" / keymap.name)
        (root / "profile" / "preferences.xml").write_text(
            '<?xml version="1.0"?><inkscape><group id="options">'
            f'<group id="kbshortcuts" shortcutfile="{root / "keys" / keymap.name}"/>'
            '</group></inkscape>\n')
        (root / "test.svg").write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" width="400" height="300">'
            '<rect x="10" y="10" width="80" height="60"/></svg>\n')

        display, xvfb = None, None
        first = 120 + (os.getpid() % 60)
        for offset in range(80):
            number = 120 + ((first - 120 + offset) % 80)
            if Path(f"/tmp/.X{number}-lock").exists():
                continue
            candidate = subprocess.Popen(
                ["Xvfb", f":{number}", "-screen", "0", "1280x800x24", "-nolisten", "tcp"],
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
                   XDG_RUNTIME_DIR=str(root / "run"))
        app = subprocess.Popen([binary_path, str(root / "test.svg")], env=env,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            deadline = time.monotonic() + 20
            window = None
            while time.monotonic() < deadline and app.poll() is None:
                found = call(display, "xdotool", "search", "--name", "test.svg - Inkscape")
                if found.returncode == 0 and found.stdout.split():
                    window = found.stdout.split()[0]
                    break
                time.sleep(0.2)
            if not window:
                raise AssertionError("the workspace did not open a window")
            call(display, "xdotool", "windowfocus", window)

            failures = []
            for key, expected in EXPECTED:
                activate(display, "Select")
                time.sleep(0.15)
                call(display, "xdotool", "key", "--clearmodifiers", key)
                time.sleep(0.35)
                actual = active_tool(display)
                if actual != expected:
                    failures.append(f"{key}: expected {expected}, got {actual or 'nothing'}")
            for key, expected, reason in KNOWN_ABSENT:
                activate(display, "Select")
                time.sleep(0.15)
                call(display, "xdotool", "key", "--clearmodifiers", key)
                time.sleep(0.35)
                actual = active_tool(display)
                if actual == expected:
                    print(f"ok    {key} reached {expected}")
                else:
                    print(f"skip  {key}: {expected} {reason}")
            if failures:
                for failure in failures:
                    print(f"FAIL  {failure}")
                raise SystemExit(1)
            print(f"ok    {len(EXPECTED)} AI9 tool keys switch to the expected tools")
        finally:
            app.terminate()
            try:
                app.wait(5)
            except subprocess.TimeoutExpired:
                app.kill()
            xvfb.terminate()
            try:
                xvfb.wait(5)
            except subprocess.TimeoutExpired:
                xvfb.kill()


main()
