#!/usr/bin/env python3
"""Press every Photoshop 6 tool key in a disposable GIMP workspace.

This is the live half of ps6-shortcuts.py.  It starts Xvfb and a private
D-Bus session, copies the workspace profile to a temporary home, and asks
GIMP's Tool Options label which tool each key selects.  The profile, the
session bus and the user's home are never touched.

The Photoshop 6 theme is assumed: the foreground/background swatches are
sampled just below the toolbox for X and D.

usage:
  ps6-live-check.py [--profile DIR] [--template FILE] [--display :98]
"""

import argparse
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

try:
    import gi

    gi.require_version("Atspi", "2.0")
    from gi.repository import Atspi  # noqa: E402
except (ImportError, ValueError):
    print("SKIP: python3-gi with Atspi is not installed")
    raise SystemExit(77)

sys.dont_write_bytecode = True
_spec = importlib.util.spec_from_file_location(
    "ps6_shortcuts", Path(__file__).with_name("ps6-shortcuts.py"))
_shortcuts = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_shortcuts)
PS6, TOOL_LABELS = _shortcuts.PS6, _shortcuts.TOOL_LABELS


def atspi_app():
    desktop = Atspi.get_desktop(0)
    for index in range(desktop.get_child_count()):
        app = desktop.get_child_at_index(index)
        if app.get_name().lower() in ("gimp", "gnu image manipulation program"):
            return app
    return None


def walk(node, out):
    try:
        role = node.get_role_name()
        name = node.get_name() or ""
        desc = node.get_description() or ""
        count = node.get_child_count() or 0
        extents = node.get_extents(Atspi.CoordType.SCREEN)
        states = node.get_state_set()
        flags = [state.value_nick for state in states.get_states()] if states else []
    except Exception:
        return
    out.append((role, name, desc, flags, extents))
    for index in range(count):
        child = node.get_child_at_index(index)
        if child:
            walk(child, out)


def tree():
    app = atspi_app()
    if app is None:
        return []
    out = []
    walk(app, out)
    return out


def tool_panels():
    return [(name, ext) for role, name, desc, _flags, ext in tree()
            if role == "panel" and " Tool:" in desc and ext.width > 1
            and ext.y >= 0]


def active_tool():
    labels = [(name, ext) for role, name, desc, _flags, ext in tree()
              if role == "label" and name and ext.x > 1000
              and 20 <= ext.y < 80]
    if not labels:
        return None
    return labels[0][0]


def quick_mask_checked():
    for role, name, desc, flags, ext in tree():
        if role == "check box" and "Quick Mask" in desc:
            return "checked" in flags
    return None


def fullscreen_checked():
    for role, name, desc, flags, ext in tree():
        if role == "check menu item" and name == "Fullscreen":
            return "checked" in flags
    return None


def screenshot(display, path):
    subprocess.run(["import", "-display", display, "-window", "root",
                    str(path)], check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    from PIL import Image
    return Image.open(path).convert("RGB")


def swatches(image, panels):
    """Foreground/background pixels below the last visible toolbox row."""
    x0 = min(ext.x for _name, ext in panels)
    y0 = max(ext.y + ext.height for _name, ext in panels)
    return (image.getpixel((x0 + 29, y0 + 14)),
            image.getpixel((x0 + 54, y0 + 29)))


def key(display, accelerator):
    subprocess.run(["xdotool", "key", accelerator], check=True,
                   env={**os.environ, "DISPLAY": display},
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def wait_for(predicate, timeout=30.0, interval=0.25):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        value = predicate()
        if value:
            return value
        time.sleep(interval)
    return None


def close_welcome(display):
    for role, name, desc, _flags, ext in tree():
        if role == "frame" and name.startswith("Welcome to GIMP"):
            key(display, "Escape")
            time.sleep(1.0)
            return


def start_xvfb(display):
    proc = subprocess.Popen(
        ["Xvfb", display, "-screen", "0", "1600x1100x24", "-nolisten", "tcp"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def ready():
        return subprocess.run(
            ["xdotool", "getdisplaygeometry"],
            env={**os.environ, "DISPLAY": display},
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0

    if not wait_for(ready, timeout=10.0):
        proc.terminate()
        raise SystemExit("ps6-live-check: Xvfb did not start")
    return proc


def close(proc):
    if proc is None or proc.poll() is not None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()


def normalise_label(text):
    return (text or "").lower().replace("colour", "color").strip()


def skip(why):
    print(f"SKIP: {why}")
    return 77


def main_inner(args):
    profile = Path(args.profile).expanduser()
    if not (profile / "shortcutsrc").is_file():
        return skip(f"no shortcutsrc in {profile}")
    for program in ("Xvfb", "xdotool", "import"):
        if shutil.which(program) is None:
            return skip(f"{program} is not installed")
    try:
        from PIL import Image  # noqa: F401
    except ImportError:
        return skip("Pillow is not installed")

    temp = Path(tempfile.mkdtemp(prefix="ps6-live-"))
    home = temp / "home"
    run = temp / "run"
    for directory in (home / ".config", home / ".cache", home / ".local/share",
                      run):
        directory.mkdir(parents=True, exist_ok=True)
    workspace = temp / "profile"
    shutil.copytree(profile, workspace)
    if args.template:
        shutil.copy(args.template, workspace / "shortcutsrc")
    session = profile / ".zacos9" / "sessionrc"
    if session.is_file():
        shutil.copy(session, workspace / "sessionrc")

    image_path = temp / "ps6-live.png"
    from PIL import Image
    Image.new("RGB", (640, 480), "white").save(image_path)

    if args.display:
        display = args.display
        if (Path("/tmp") / f".X{display.lstrip(':')}-lock").exists():
            return skip(f"display {display} is in use")
    else:
        for number in range(120, 200):
            display = f":{number}"
            if not (Path("/tmp") / f".X{number}-lock").exists():
                break
        else:
            return skip("no free X display for Xvfb")
    xvfb = start_xvfb(display)

    env = {
        **os.environ,
        "DISPLAY": display,
        "HOME": str(home),
        "XDG_CONFIG_HOME": str(home / ".config"),
        "XDG_CACHE_HOME": str(home / ".cache"),
        "XDG_DATA_HOME": str(home / ".local/share"),
        "XDG_RUNTIME_DIR": str(run),
        "GIMP3_DIRECTORY": str(workspace),
        "GDK_BACKEND": "x11",
        "NO_AT_BRIDGE": "0",
    }
    log_path = temp / "gimp.log"
    log = open(log_path, "w")
    gimp = subprocess.Popen([args.gimp, "--new-instance", str(image_path),
                             "--no-splash"], env=env, stdout=log,
                            stderr=subprocess.STDOUT)
    checks = []
    try:
        if not wait_for(lambda: tool_panels(), timeout=40.0):
            log.close()
            print(log_path.read_text(errors="replace")[-2000:])
            return 1
        close_welcome(display)
        time.sleep(1.0)
        panels = wait_for(tool_panels, timeout=20.0)
        if not panels:
            raise SystemExit("ps6-live-check: no toolbox")

        def record(name, ok, detail):
            checks.append((name, ok, detail))
            print(f"{'ok  ' if ok else 'FAIL'}  {name}: {detail}")

        modes = {"quick-mask-toggle", "view-fullscreen",
                 "context-colors-swap", "context-colors-default"}
        for tool, ps6_key, action, _kind, _note in PS6:
            if action in modes:
                continue
            if action is None:
                key(display, "v")
                time.sleep(0.2)
                before = active_tool()
                key(display, ps6_key.lower())
                time.sleep(0.3)
                after = active_tool()
                ok = before is not None and after == before
                record(f"{ps6_key} {tool}", ok,
                       after if ok else f"selected {after}")
                continue
            key(display, ps6_key.lower())
            time.sleep(0.3)
            actual = active_tool()
            wanted = TOOL_LABELS[action]
            ok = normalise_label(actual) in [normalise_label(label)
                                             for label in wanted]
            record(f"{ps6_key} {tool}", ok,
                   actual if ok else f"{actual}, expected {wanted[0]}")

        # Quick Mask
        key(display, "v")
        time.sleep(0.2)
        before = quick_mask_checked()
        key(display, "q")
        time.sleep(0.4)
        after = quick_mask_checked()
        record("Q Quick Mask", before is not None and after is not None
               and after != before, f"{before} -> {after}")
        key(display, "q")
        time.sleep(0.3)

        # Fullscreen
        before = fullscreen_checked()
        key(display, "f")
        time.sleep(0.4)
        after = fullscreen_checked()
        record("F Screen Mode", before is not None and after is not None
               and after != before, f"{before} -> {after}")
        key(display, "f")
        time.sleep(0.3)
        panels = tool_panels() or panels

        # Colors
        image = screenshot(display, temp / "swatches.png")
        before = swatches(image, panels)
        key(display, "x")
        time.sleep(0.4)
        image = screenshot(display, temp / "swatches.png")
        after = swatches(image, panels)
        record("X Swap Colors", after == (before[1], before[0]),
               f"{before} -> {after}")
        key(display, "d")
        time.sleep(0.4)
        image = screenshot(display, temp / "swatches.png")
        final = swatches(image, panels)
        record("D Default Colors", final == ((0, 0, 0), (255, 255, 255)),
               f"{after} -> {final}")
    finally:
        log.close()
        close(gimp)
        close(xvfb)
        shutil.rmtree(temp, ignore_errors=True)

    failed = [check for check in checks if not check[1]]
    print(f"\n{len(checks) - len(failed)} passed, {len(failed)} failed")
    return 1 if failed else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", default="~/.config/gimp-photoshop6",
                        help="workspace profile to copy")
    parser.add_argument("--template",
                        help="copy this template over the profile's shortcutsrc")
    parser.add_argument("--display",
                        help="X display to use; default is a free :120-:199")
    parser.add_argument("--gimp", default="gimp",
                        help="GIMP executable")
    args = parser.parse_args()

    if os.environ.get("PS6_LIVE_INNER") != "1":
        dbus = shutil.which("dbus-run-session")
        if dbus is None:
            print("SKIP: dbus-run-session is not installed")
            raise SystemExit(77)
        env = {**os.environ, "PS6_LIVE_INNER": "1"}
        os.execvpe(dbus, [dbus, "--", sys.executable,
                          str(Path(__file__).resolve()), *sys.argv[1:]], env)
    raise SystemExit(main_inner(args))


if __name__ == "__main__":
    main()
