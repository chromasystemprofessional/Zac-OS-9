#!/usr/bin/env python3
"""Build the AI9 tool cursors from the user's own Illustrator 9 and the
Inkscape cursor set.

The AI9 cursors with a usable CURS resource are generated from the user's
installation (select, pen, zoom). Pencil, Calligraphy and Measure have no
usable AI9 cursor: their CURS resources are blank or are the Pen's, so they
use Inkscape's own tool cursors. Everything else is copied from Inkscape's
cursor theme on first install, which also gives a fresh profile a complete
set. A cursor the user has changed is kept.

usage: ai9-cursors.py [--source DIR] [--profile DIR]
                      [--dash DIR] [--force]
"""

import argparse
import base64
import io
import os
import re
import struct
import sys
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from macfont import resources  # noqa: E402

# Inkscape cursor filename -> AI9 CURS resource name. These are generated
# from the user's AI9; the AI9 images are black/white pixel art.
GENERATED = {
    "select.svg": "Select arrow",
    "select-mouseover.svg": "Arrow active",
    "select-dragging.svg": "Arrow active",
    "pen.svg": "Pen Start",
    "zoom-in.svg": "Zoom In",
    "zoom-out.svg": "Zoom Out",
}

# Inkscape tool cursors that AI9 either lacks or whose CURS resource is
# blank (Pen/Pencil/Measure and the brush). Kept as Inkscape's vectors.
VECTOR = ("pencil.svg", "calligraphy.svg", "measure.svg")




def find_resource_fork(source):
    source = Path(source).expanduser()
    candidates = [
        source / ".rsrc" / "Adobe Illustrator\u00ae 9.0",
        source / ".rsrc" / "Adobe Illustrator 9.0",
        source / "Adobe Illustrator\u00ae 9.0",
        source / "Adobe Illustrator 9.0",
    ]
    if source.is_file():
        return source
    for path in candidates:
        if path.is_file():
            return path
    return None


def cursors_by_name(fork):
    """{resource name: body} for every CURS in the fork."""
    found = {}
    for _rid, (name, body) in resources(Path(fork).read_bytes()).get("CURS", {}).items():
        if name:
            found[name] = body
    return found


def decode(body, scale=2):
    """CURS (16x16 1-bit bitmap + mask + hotspot) -> RGBA image and hotspot."""
    if len(body) < 68:
        raise ValueError("not a CURS resource")
    bitmap, mask = body[:32], body[32:64]
    # CURS stores the hotspot as vertical then horizontal.
    hot_y, hot_x = struct.unpack(">hh", body[64:68])
    image = Image.new("RGBA", (16, 16), (0, 0, 0, 0))
    for y in range(16):
        for x in range(16):
            bit = (bitmap[y * 2 + x // 8] >> (7 - (x % 8))) & 1
            visible = (mask[y * 2 + x // 8] >> (7 - (x % 8))) & 1
            if visible:
                image.putpixel((x, y), (0, 0, 0, 255) if bit else (255, 255, 255, 255))
    image = image.resize((16 * scale, 16 * scale), Image.NEAREST)
    return image, hot_x * scale, hot_y * scale


def cursor_svg(image, hot_x, hot_y):
    buf = io.BytesIO()
    image.save(buf, "PNG")
    data = base64.b64encode(buf.getvalue()).decode()
    return (
        '<svg xmlns="http://www.w3.org/2000/svg" '
        'xmlns:xlink="http://www.w3.org/1999/xlink" '
        f'width="{image.width}" height="{image.height}" '
        f'inkscape:hotspot_x="{hot_x}" inkscape:hotspot_y="{hot_y}" '
        'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape">'
        f'<image width="{image.width}" height="{image.height}" '
        f'xlink:href="data:image/png;base64,{data}"/></svg>\n'
    )


def embedded_image(path):
    """The PNG inside a generated cursor SVG, or None."""
    try:
        text = Path(path).read_text()
    except OSError:
        return None
    match = re.search(r"base64,([^\"]+)", text)
    if not match:
        return None
    try:
        return Image.open(io.BytesIO(base64.b64decode(match.group(1)))).convert("RGBA")
    except Exception:
        return None


def embedded_hotspot(path):
    """The (hot_x, hot_y) of a generated cursor SVG, or None."""
    try:
        text = Path(path).read_text()
    except OSError:
        return None
    x = re.search(r'inkscape:hotspot_x="(-?\d+)"', text)
    y = re.search(r'inkscape:hotspot_y="(-?\d+)"', text)
    if not x or not y:
        return None
    return int(x.group(1)), int(y.group(1))


def copy_shared(dash, cursor_dir):
    for name in ("cursors.css", "-common.svg"):
        source = Path(dash) / name
        target = cursor_dir / name
        if source.is_file() and not target.exists():
            target.write_bytes(source.read_bytes())


def copy_dash(dash, cursor_dir):
    """Give a fresh profile every tool cursor Inkscape has."""
    if not Path(dash).is_dir():
        return
    for source in sorted(Path(dash).glob("*.svg")):
        if source.name in ("-common.svg",) or source.name in GENERATED or source.name in VECTOR:
            continue
        target = cursor_dir / source.name
        if not target.exists():
            target.write_bytes(source.read_bytes())


def backup(target):
    if target.exists():
        saved = target.with_name(target.name + ".before-ai9-cursors")
        # Keep the first copy: later runs should not replace the original
        # pre-AI9 cursor with a previously generated one.
        if not saved.exists():
            target.replace(saved)


def repair(by_name, profile, force=False, dash=None):
    """Write generated AI9 cursors plus Inkscape's tool cursors.

    Returns [(file, action)] for the report."""
    cursor_dir = Path(profile).expanduser() / "icons" / "AI9" / "cursors"
    cursor_dir.mkdir(parents=True, exist_ok=True)
    dash = Path(dash).expanduser() if dash else None
    if dash:
        copy_shared(dash, cursor_dir)
        copy_dash(dash, cursor_dir)

    done = []
    for filename, resource_name in GENERATED.items():
        body = by_name.get(resource_name)
        if not body:
            done.append((filename, f"no {resource_name!r} cursor resource; kept"))
            continue
        image, hot_x, hot_y = decode(body)
        target = cursor_dir / filename
        current = embedded_image(target)
        hotspot = embedded_hotspot(target)
        if current is not None and not force:
            if (current.size == image.size and current.tobytes() == image.tobytes()
                    and hotspot == (hot_x, hot_y)):
                done.append((filename, "already correct"))
                continue
        if target.exists() and current is None and not force:
            # A vector cursor is a user choice, not a generated AI9 one.
            done.append((filename, "kept user cursor"))
            continue
        backup(target)
        target.write_text(cursor_svg(image, hot_x, hot_y))
        done.append((filename, f"wrote from {resource_name!r}"))

    if dash:
        for filename in VECTOR:
            source = Path(dash) / filename
            if not source.is_file():
                done.append((filename, "no Inkscape cursor; kept"))
                continue
            target = cursor_dir / filename
            current = embedded_image(target)
            if target.exists() and current is None and not force:
                done.append((filename, "kept user cursor"))
                continue
            if current is not None or not target.exists() or force:
                backup(target)
                target.write_bytes(source.read_bytes())
                done.append((filename, f"wrote from Inkscape"))
    return done


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", default="~/Classic/Adobe Illustrator 9.0",
                        help="the installed Illustrator 9 folder")
    parser.add_argument("--profile", default="~/.config/inkscape-ai9",
                        help="the Inkscape profile")
    parser.add_argument("--dash", default="~/.local/opt/inkscape-ai9/share/inkscape/icons/Dash/cursors",
                        help="Inkscape's cursor theme, for the non-AI9 tools")
    parser.add_argument("--force", action="store_true",
                        help="replace a cursor even if it is not generated")
    args = parser.parse_args()

    fork = find_resource_fork(args.source)
    if not fork:
        sys.exit(f"ai9-cursors: no Illustrator 9 resource fork under {args.source}")
    for filename, action in repair(cursors_by_name(fork), args.profile,
                                   args.force, args.dash):
        print(f"ai9-cursors: {filename}: {action}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
