#!/usr/bin/env python3
"""Build the Inkscape AI9 icon theme from a local Illustrator 9 installation.

The AI9 artwork is never bundled with ZacOS.  This reads the resource fork of
the user's own installed copy (usually ~/Classic/Adobe Illustrator 9.0) and
writes the icons the Inkscape-AI9 fork uses into the user profile.

usage: ai9-assets.py [--source DIR] [--profile DIR]
"""
import argparse
import base64
import io
import os
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
try:
    from macfont import resources
    from macicons import decode_icn1
except Exception as exc:  # noqa: BLE001
    sys.exit(f"ai9-assets: cannot import the Mac decoders: {exc}")

# Resource id -> icon name used by the toolbox and the Inkscape chrome.
TOOLS = {
    "ai9tool-select": 5034,
    "ai9tool-direct": 5033,
    "ai9tool-pen": 5006,
    "ai9tool-type": 5003,
    "ai9tool-ellipse": 5008,
    "ai9tool-rect": 5007,
    "ai9tool-brush": 5098,
    "ai9tool-pencil": 5004,
    "ai9tool-rotate": 5011,
    "ai9tool-free-transform": 5010,
    "ai9tool-reflect": 5012,
    "ai9tool-scale": 5013,
    "ai9tool-blend": 5009,
    "ai9tool-graph": 5073,
    "ai9tool-gradient": 5096,
    "ai9tool-eyedropper": 5099,
    "ai9tool-scissors": 5014,
    "ai9tool-hand": 5001,
    "ai9tool-zoom": 5035,
    # Standard Inkscape names, so the rest of the UI also picks them up.
    "tool-pointer": 5034,
    "tool-node-editor": 5033,
    "draw-rectangle": 5007,
    "draw-ellipse": 5008,
    "draw-path": 5006,
    "draw-text": 5003,
    "draw-freehand": 5004,
    "draw-calligraphic": 5098,
    "color-gradient": 5096,
    "color-picker": 5099,
    "color-fill": 5009,
    "zoom": 5035,
    "tool-measure": 5073,
    "node-add": 5063,
    "node-delete": 5065,
    "node-join": 5066,
    "node-break": 5063,
}

# Panel artwork that AI9 draws but the ICN# set does not carry.  Keep the
# copies already generated from the user's screen when present.
COPY_FROM_PROFILE = (
    "ai9tool-group.svg",
    "ai9tool-lasso.svg",
    "ai9tool-mesh.svg",
)

def png_svg(data, size=32):
    bitmap, mask = decode_icn1(data, size)
    from PIL import Image
    im = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    for y in range(size):
        for x in range(size):
            if mask[y][x]:
                im.putpixel((x, y), (0, 0, 0, 255) if bitmap[y][x] else (255, 255, 255, 255))
    buf = io.BytesIO()
    im.save(buf, "PNG")
    b64 = base64.b64encode(buf.getvalue()).decode()
    return (f'<svg xmlns="http://www.w3.org/2000/svg" '
            f'xmlns:xlink="http://www.w3.org/1999/xlink" width="{size}" height="{size}" '
            f'viewBox="0 0 {size} {size}"><image width="{size}" height="{size}" '
            f'xlink:href="data:image/png;base64,{b64}"/></svg>\n')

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

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", default="~/Classic/Adobe Illustrator 9.0",
                        help="the installed Illustrator 9 folder or its resource fork")
    parser.add_argument("--profile", default="~/.config/inkscape-ai9",
                        help="the Inkscape profile to write into")
    args = parser.parse_args()

    fork = find_resource_fork(args.source)
    if not fork:
        sys.exit(f"ai9-assets: no Illustrator 9 resource fork under {args.source}")
    resources_by_type = resources(fork.read_bytes())
    icons = resources_by_type.get("ICN#", {})
    if not icons:
        sys.exit(f"ai9-assets: no ICN# resources in {fork}")

    profile = Path(args.profile).expanduser()
    theme = profile / "icons" / "AI9"
    actions = theme / "scalable" / "actions"
    symbolic = theme / "symbolic" / "actions"
    actions.mkdir(parents=True, exist_ok=True)
    symbolic.mkdir(parents=True, exist_ok=True)

    made = 0
    for name, rid in TOOLS.items():
        if rid not in icons:
            continue
        svg = png_svg(icons[rid][1])
        (actions / f"{name}.svg").write_text(svg)
        (symbolic / f"{name}-symbolic.svg").write_text(svg)
        made += 1
    for name in COPY_FROM_PROFILE:
        existing = actions / name
        if existing.exists():
            shutil.copy2(existing, symbolic / name.replace(".svg", "-symbolic.svg"))
    # Fallbacks for the three panel-only icons when this is a fresh profile.
    fallbacks = {
        "ai9tool-group.svg": "tool-node-editor.svg",
        "ai9tool-lasso.svg": "tool-node-editor.svg",
        "ai9tool-mesh.svg": "color-gradient.svg",
    }
    for name, source_name in fallbacks.items():
        target = actions / name
        if not target.exists() and (actions / source_name).exists():
            shutil.copy2(actions / source_name, target)
            shutil.copy2(actions / source_name, symbolic / name.replace(".svg", "-symbolic.svg"))

    (theme / "index.theme").write_text(
        "[Icon Theme]\nName=AI9\nComment=Illustrator 9 tool icons\n"
        "Inherits=Hicolor\nDirectories=scalable/actions,symbolic/actions\n\n"
        "[scalable/actions]\nMinSize=8\nSize=16\nMaxSize=512\nContext=Actions\nType=Scalable\n\n"
        "[symbolic/actions]\nMinSize=8\nSize=16\nMaxSize=512\nContext=Actions\nType=Scalable\n")
    print(f"ai9-assets: wrote {made} icons into {theme}")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
