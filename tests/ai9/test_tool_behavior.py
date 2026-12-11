"""Draw with the AI9 tools and check the saved SVG.

The shortcut test proves a key selects a tool; this one proves the tool does
its job. A private X display, session bus and profile are used, so the user's
desktop and documents are untouched.

usage: test_tool_behavior.py [INKSCAPE] [KEYMAP]

Skipped (77) when Xvfb, xdotool, dbus-run-session or the app is absent.
"""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET
from pathlib import Path

SVG_NS = "http://www.w3.org/2000/svg"
INKSCAPE_NS = "http://www.inkscape.org/namespaces/inkscape"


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


def count(root, tag):
    return len(root.findall(f".//{{{SVG_NS}}}{tag}"))


def count_pages(root):
    return sum(1 for element in root.iter()
               if element.tag == f"{{{INKSCAPE_NS}}}page")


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

    with tempfile.TemporaryDirectory(prefix="zacos9-ai9-behavior-") as directory:
        root = Path(directory)
        for name in ("home", "profile", "keys", "cache", "data", "run"):
            (root / name).mkdir()
        shutil.copy2(keys_dir / "inkscape.xml", root / "keys" / "inkscape.xml")
        shutil.copy2(keymap, root / "keys" / keymap.name)
        (root / "profile" / "preferences.xml").write_text(
            '<?xml version="1.0"?><inkscape><group id="options">'
            f'<group id="kbshortcuts" shortcutfile="{root / "keys" / keymap.name}"/>'
            '</group></inkscape>\n')
        document = root / f"behavior-{os.getpid()}.svg"
        document.write_text(
            f'<svg xmlns="{SVG_NS}" width="400" height="300" '
            'viewBox="0 0 400 300"><title>AI9 behavior</title></svg>\n')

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
            if candidate.poll() is None and Path(f"/tmp/.X11-unix/X{number}").exists():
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
        app = subprocess.Popen([binary_path, str(document)], env=env,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        def xdo(*args):
            subprocess.run(["xdotool", *args], env=env, check=False,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        def key(name):
            xdo("key", "--clearmodifiers", name)
            time.sleep(0.25)

        def click(x, y):
            xdo("mousemove", "--sync", str(x), str(y))
            xdo("click", "1")
            time.sleep(0.2)

        def drag(x1, y1, x2, y2):
            xdo("mousemove", "--sync", str(x1), str(y1))
            xdo("mousedown", "1")
            for step in range(1, 6):
                xdo("mousemove", "--sync",
                    str(x1 + (x2 - x1) * step // 5),
                    str(y1 + (y2 - y1) * step // 5))
                time.sleep(0.05)
            xdo("mouseup", "1")
            time.sleep(0.4)

        def save():
            xdo("key", "--clearmodifiers", "ctrl+s")
            time.sleep(0.8)
            return ET.parse(document).getroot()

        def active_tool():
            result = subprocess.run(
                ["gdbus", "call", "--session", "--dest", "org.inkscape.Inkscape",
                 "--object-path", "/org/inkscape/Inkscape/window/1",
                 "--method", "org.gtk.Actions.Describe", "tool-switch"],
                env=env, capture_output=True, text=True)
            text = result.stdout
            start, end = text.find("<'"), text.find("'>", text.find("<'"))
            return text[start + 2:end] if start >= 0 and end >= 0 else None

        def screen_hash(path):
            xdo("mousemove", "10", "10")
            time.sleep(0.2)
            subprocess.run(["import", "-window", window, str(path)], env=env, check=False)
            return hashlib.sha256(path.read_bytes()).hexdigest()

        try:
            deadline = time.monotonic() + 20
            window = None
            while time.monotonic() < deadline and app.poll() is None:
                found = subprocess.run(
                    ["xdotool", "search", "--name", f"{document.name} - Inkscape"],
                    env=env, capture_output=True, text=True)
                if found.returncode == 0 and found.stdout.split():
                    window = found.stdout.split()[0]
                    break
                time.sleep(0.2)
            if not window:
                raise AssertionError("the workspace did not open a window")
            xdo("windowfocus", window)
            # The temp profile has no saved window geometry; give the canvas
            # room before drawing.
            xdo("windowsize", window, "1200", "750")
            time.sleep(0.4)
            key("super+0")
            time.sleep(0.5)

            # Rectangle: M, drag.
            key("m")
            drag(200, 200, 300, 260)
            svg = save()
            assert count(svg, "rect") >= 1, "the Rectangle tool did not create a rect"
            print("ok    Rectangle tool creates a rect")

            # AI9 modifiers: Shift constrains, Alt draws from the center.
            # These report gaps rather than fail; Inkscape's defaults may
            # differ and the gap belongs in the parity report.
            key("m")
            drag(400, 400, 460, 455)
            svg = save()
            control = svg.findall(f".//{{{SVG_NS}}}rect")[-1]
            control_w = float(control.get("width") or 0)
            control_h = float(control.get("height") or 0)

            key("m")
            xdo("keydown", "shift")
            drag(500, 400, 560, 455)
            xdo("keyup", "shift")
            svg = save()
            shifted = svg.findall(f".//{{{SVG_NS}}}rect")[-1]
            shift_w = float(shifted.get("width") or 0)
            shift_h = float(shifted.get("height") or 0)
            if (abs(shift_w - shift_h) <= max(shift_w, shift_h) * 0.1
                    and abs(shift_w - control_w) <= control_w * 0.2):
                print("ok    Shift constrains the Rectangle tool")
            else:
                print(f"gap   AI9 Shift constrain: rect is {shift_w:.1f} x {shift_h:.1f}, "
                      f"control {control_w:.1f} x {control_h:.1f}")

            key("m")
            xdo("keydown", "alt")
            drag(600, 400, 660, 455)
            xdo("keyup", "alt")
            svg = save()
            centered = svg.findall(f".//{{{SVG_NS}}}rect")[-1]
            center_w = float(centered.get("width") or 0)
            center_h = float(centered.get("height") or 0)
            if (abs(center_w - 2 * control_w) <= control_w * 0.2
                    and abs(center_h - 2 * control_h) <= control_h * 0.2):
                print("ok    Alt draws the Rectangle from the center")
            else:
                print(f"gap   AI9 Alt from center: rect is {center_w:.1f} x {center_h:.1f}, "
                      f"control {control_w:.1f} x {control_h:.1f}")

            # Shape Builder: two overlapping rectangles, select both, Shift+M.
            key("m")
            drag(200, 500, 280, 560)
            key("m")
            drag(240, 520, 320, 580)
            key("v")
            drag(190, 490, 330, 590)
            key("shift+m")
            time.sleep(0.5)
            assert active_tool() == "Booleans", f"Shape Builder did not start: {active_tool()}"
            print("ok    Shape Builder starts with a selection")

            # Ellipse: L, drag.
            key("l")
            drag(350, 200, 430, 260)
            svg = save()
            assert count(svg, "ellipse") >= 1, "the Ellipse tool did not create an ellipse"
            print("ok    Ellipse tool creates an ellipse")

            # Pen: P, three clicks, Enter.
            key("p")
            click(200, 300)
            click(250, 340)
            click(300, 300)
            key("Return")
            svg = save()
            assert count(svg, "path") >= 1, "the Pen tool did not create a path"
            print("ok    Pen tool creates a path")

            # Type: T, click, type, Escape.
            key("t")
            click(200, 380)
            xdo("type", "--clearmodifiers", "AI9")
            key("Escape")
            svg = save()
            texts = svg.findall(f".//{{{SVG_NS}}}text")
            assert texts, "the Type tool did not create text"
            assert any("AI9" in "".join(t.itertext()) for t in texts), "the typed text is missing"
            print("ok    Type tool creates text")

            # Selector: V, click the rectangle, drag it.
            key("v")
            click(250, 230)
            before = ET.tostring(svg.findall(f".//{{{SVG_NS}}}rect")[0])
            drag(250, 230, 300, 280)
            svg = save()
            after = ET.tostring(svg.findall(f".//{{{SVG_NS}}}rect")[0])
            assert before != after, "the Selector did not move the rectangle"
            print("ok    Selector moves an object")

            # Gradient: select the rectangle, G, drag across it.
            key("v")
            click(300, 280)
            key("g")
            drag(270, 280, 340, 280)
            svg = save()
            assert count(svg, "linearGradient") >= 1, "the Gradient tool did not create a gradient"
            used = []
            for element in svg.iter():
                used.append(element.get("fill") or "")
                used.append(element.get("style") or "")
            assert any("url(" in value for value in used), "no object uses the gradient"
            print("ok    Gradient tool creates and applies a gradient")

            # Node editing: A, drag the Pen path's middle node.
            key("a")
            paths = svg.findall(f".//{{{SVG_NS}}}path")
            before = ET.tostring(paths[0])
            click(250, 340)
            drag(250, 340, 250, 320)
            svg = save()
            after = ET.tostring(svg.findall(f".//{{{SVG_NS}}}path")[0])
            assert before != after, "the Node tool did not edit the path"
            print("ok    Node tool edits a path")

            # Eraser: Shift+E, drag across the Pen path.
            key("shift+e")
            before = [ET.tostring(path) for path in svg.findall(f".//{{{SVG_NS}}}path")]
            drag(220, 305, 280, 305)
            svg = save()
            after = [ET.tostring(path) for path in svg.findall(f".//{{{SVG_NS}}}path")]
            assert before != after, "the Eraser did not change the path"
            print("ok    Eraser cuts into a path")

            # Paint Bucket: K, click inside the ellipse.
            key("k")
            before = ET.tostring(svg)
            click(390, 230)
            svg = save()
            assert ET.tostring(svg) != before, "the Paint Bucket did not change the drawing"
            print("ok    Paint Bucket fills an area")

            # Mesh: select the rectangle, U, drag across it.
            key("v")
            click(300, 280)
            key("u")
            drag(270, 270, 330, 300)
            svg = save()
            tags = {element.tag.rsplit("}", 1)[-1] for element in svg.iter()}
            assert any("mesh" in tag.lower() for tag in tags), "the Mesh tool created no mesh"
            print("ok    Mesh tool creates a mesh")

            # Pages: J selects the Pages tool; its New Page action adds one.
            key("j")
            pages_before = count_pages(svg)
            subprocess.run(
                ["gdbus", "call", "--session", "--dest", "org.inkscape.Inkscape",
                 "--object-path", "/org/inkscape/Inkscape/window/1",
                 "--method", "org.gtk.Actions.Activate",
                 "page-new", "[]", "{}"],
                env=env, capture_output=True, check=False)
            svg = save()
            assert count_pages(svg) > pages_before, "the Pages tool did not add a page"
            print("ok    Pages tool adds a page")

            # View tools change the canvas, not the document. Compare the
            # window before and after; the pointer is parked first so hover
            # state cannot account for the difference.
            if not shutil.which("import"):
                print("skip  Zoom and Space-drag pan: ImageMagick import is missing")
            else:
                before = screen_hash(root / "zoom-before.png")
                key("z")
                click(400, 300)
                after = screen_hash(root / "zoom-after.png")
                assert before != after, "the Zoom tool did not change the view"
                print("ok    Zoom tool changes the view")

                before = screen_hash(root / "pan-before.png")
                key("v")
                xdo("keydown", "space")
                drag(400, 300, 460, 350)
                xdo("keyup", "space")
                after = screen_hash(root / "pan-after.png")
                assert before != after, "Space-drag did not pan the view"
                print("ok    Space-drag pans the view")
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
