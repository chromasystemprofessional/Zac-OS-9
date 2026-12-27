"""The AI9 cursor builder: AI9's generated cursors, Inkscape's tool cursors
for the rest, and a user's own cursor kept.

usage: test_cursors.py AI9-CURSORS
"""
import importlib.util
import struct
import sys
import tempfile
from pathlib import Path


def curs(diagonal):
    """A CURS body with a simple 16x16 pattern and hotspot (7, 0)."""
    bitmap = bytearray(32)
    for i in range(8):
        y = 3 + i
        x = 4 + i if diagonal else 7
        bitmap[y * 2 + x // 8] |= 1 << (7 - x % 8)
    mask = bytearray(b"\xff" * 32)
    return bytes(bitmap) + bytes(mask) + struct.pack(">hh", 0, 7)


def main():
    tool_path = sys.argv[1]
    spec = importlib.util.spec_from_file_location("ai9_cursors", tool_path)
    tool = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tool)

    pen = curs(True)
    wrong = curs(False)
    by_name = {
        "Pen Start": pen,
        "Select arrow": pen,
        "Arrow active": wrong,
        "Zoom In": pen,
        "Zoom Out": pen,
        "Eyedropper": wrong,
    }
    with tempfile.TemporaryDirectory(prefix="ai9-cursors-") as directory:
        root = Path(directory)
        profile = root / "profile"
        cursor_dir = profile / "icons" / "AI9" / "cursors"
        cursor_dir.mkdir(parents=True)
        dash = root / "dash"
        dash.mkdir()
        for name in ("pencil.svg", "calligraphy.svg", "measure.svg"):
            (dash / name).write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" id="{name}"/>\n')
        (dash / "cursors.css").write_text(".drop-shadow {}\n")

        image, hx, hy = tool.decode(wrong)
        for name in ("pen.svg", "pencil.svg", "measure.svg"):
            (cursor_dir / name).write_text(tool.cursor_svg(image, hx, hy))

        done = dict(tool.repair(by_name, profile, dash=dash))
        assert done["pen.svg"].startswith("wrote from 'Pen Start'"), done
        assert done["pencil.svg"] == "wrote from Inkscape", done
        assert done["calligraphy.svg"] == "wrote from Inkscape", done
        assert done["measure.svg"] == "wrote from Inkscape", done
        assert (cursor_dir / "pen.svg.before-ai9-cursors").exists(), "old pen cursor not kept"
        assert (cursor_dir / "pen.svg").read_text() != tool.cursor_svg(image, hx, hy)
        print("ok    AI9-generated and Inkscape tool cursors are installed")

        # The same pixels with the wrong hotspot are repaired too, while the
        # first backup is not overwritten.
        saved = cursor_dir / "pen.svg.before-ai9-cursors"
        saved_before = saved.read_text()
        (cursor_dir / "pen.svg").write_text(tool.cursor_svg(image, hx + 3, hy))
        done = dict(tool.repair(by_name, profile, dash=dash))
        assert done["pen.svg"].startswith("wrote from 'Pen Start'"), done
        assert tool.embedded_hotspot(cursor_dir / "pen.svg") == (hx, hy)
        assert saved.read_text() == saved_before, "backup overwritten on repair"
        print("ok    a wrong hotspot is repaired and the first backup is kept")

        # A hand-made vector cursor is a user choice and is kept.
        (cursor_dir / "pen.svg").write_text('<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"/>\n')
        before = (cursor_dir / "pen.svg").read_text()
        done = dict(tool.repair(by_name, profile, dash=dash))
        assert done["pen.svg"] == "kept user cursor", done
        assert (cursor_dir / "pen.svg").read_text() == before
        print("ok    a user cursor is kept")


main()
