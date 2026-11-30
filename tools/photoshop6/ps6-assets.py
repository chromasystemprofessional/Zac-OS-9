#!/usr/bin/env python3
"""Build the Photoshop 6 workspace artwork from the user's own installation.

The Photoshop 6 splash, toolbox icons and application icon are read from the
resource fork of the installed Classic application and written into the GIMP
profile.  No Adobe artwork is shipped with ZacOS.

usage: ps6-assets.py [--source DIR] [--profile DIR]
"""
import argparse
import base64
import io
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
try:
    from macfont import resources
    from macicons import decode_cicn, decode_icn1
    from macpict import decode_pict
except Exception as exc:  # noqa: BLE001
    sys.exit(f"ps6-assets: cannot import the Mac decoders: {exc}")

# Photoshop 6 toolbox icon resources (cicn) -> GIMP tool icon names.
# The first group is the visible 22-slot toolbox; the rest are fly-out and
# alternate tools so the same icon set can also serve GIMP's tool groups.
TOOL_ICONS = {
    "gimp-tool-move": 1000,
    "gimp-tool-rect-select": 1001,
    "gimp-tool-ellipse-select": 1002,
    "gimp-tool-free-select": 1003,
    "gimp-tool-fuzzy-select": 1006,
    "gimp-tool-crop": 1007,
    "gimp-tool-iscissors": 1009,
    "gimp-tool-airbrush": 1014,
    "gimp-tool-paintbrush": 1021,
    "gimp-tool-pencil": 1017,
    "gimp-tool-ink": 1020,
    "gimp-tool-clone": 1028,
    "gimp-tool-perspective-clone": 1029,
    "gimp-tool-eraser": 1049,
    "gimp-tool-gradient": 1023,
    "gimp-tool-bucket-fill": 1052,
    "gimp-tool-blur": 1030,
    "gimp-tool-smudge": 1033,
    "gimp-tool-dodge": 1032,
    "gimp-tool-path": 1037,
    "gimp-tool-text": 1018,
    "gimp-tool-color-picker": 1054,
    "gimp-tool-zoom": 1036,
    "gimp-tool-measure": 1063,
    "gimp-tool-align": 1013,
    "gimp-tool-unified-transform": 1057,
    "gimp-tool-n-point-deformation": 1060,
    "gimp-tool-cage": 1055,
    "gimp-tool-by-color-select": 1056,
    "gimp-tool-foreground-select": 1044,
}


def find_resource_fork(source):
    source = Path(source).expanduser()
    names = (
        "Adobe\u00ae Photoshop\u00ae 6.0",
        "Adobe Photoshop 6.0",
        "Photoshop 6",
    )
    if source.is_file():
        return source
    for name in names:
        for candidate in (
            source / ".rsrc" / name,
            source / name,
        ):
            if candidate.is_file():
                return candidate
    # A folder copied by the Finder may have a plain "Icon\r" resource, but
    # the application fork is the one we need.  Search one level down.
    for entry in sorted(source.glob("*")):
        if entry.is_dir() and (entry / ".rsrc").is_dir():
            for name in names:
                candidate = entry / ".rsrc" / name
                if candidate.is_file():
                    return candidate
    return None


def rgba_rows(rows):
    from PIL import Image

    h = len(rows)
    w = len(rows[0]) if h else 0
    image = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    for y, row in enumerate(rows):
        for x, (r, g, b, a) in enumerate(row):
            if a:
                image.putpixel((x, y), (r, g, b, a))
    return image


def png_svg(image, size):
    buf = io.BytesIO()
    image.save(buf, "PNG")
    payload = base64.b64encode(buf.getvalue()).decode()
    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" '
        f'xmlns:xlink="http://www.w3.org/1999/xlink" width="{size}" height="{size}" '
        f'viewBox="0 0 {size} {size}"><image width="{size}" height="{size}" '
        f'xlink:href="data:image/png;base64,{payload}"/></svg>\n'
    )


def write_icon_theme(profile, resource_data, system_icons):
    icons = resource_data.get("cicn", {})
    if not icons:
        sys.exit("ps6-assets: no cicn resources in the Photoshop 6 resource fork")

    theme = profile / "icons" / "Photoshop6"
    if not theme.is_dir():
        source = Path(system_icons) / "Default"
        if not source.is_dir():
            sys.exit(f"ps6-assets: no GIMP icon theme at {source}")
        shutil.copytree(source, theme)
    apps = theme / "scalable" / "apps"
    apps.mkdir(parents=True, exist_ok=True)

    # GIMP's icon-theme sanity check wants a sibling hicolor directory; its
    # own hicolor theme is a tiny fallback set and is safe to copy.
    hicolor = profile / "icons" / "hicolor"
    if not hicolor.is_dir():
        source = Path(system_icons) / "hicolor"
        if source.is_dir():
            shutil.copytree(source, hicolor)

    made = 0
    for name, rid in TOOL_ICONS.items():
        if rid not in icons:
            continue
        rows = decode_cicn(icons[rid][1])
        image = rgba_rows(rows)
        svg = png_svg(image, image.width)
        (apps / f"{name}.svg").write_text(svg)
        (apps / f"{name}-symbolic.svg").write_text(svg)
        made += 1

    index = theme / "index.theme"
    if index.is_file():
        text = index.read_text()
        text = re.sub(r"^Name=.*$", "Name=Photoshop6", text, count=1, flags=re.M)
        text = re.sub(r"^Comment=.*$", "Comment=Photoshop 6 tool icons", text,
                      count=1, flags=re.M)
        text = re.sub(r"^Hidden=true\n?", "", text, flags=re.M)
        index.write_text(text)
    else:
        index.write_text(
            "[Icon Theme]\n"
            "Name=Photoshop6\n"
            "Comment=Photoshop 6 tool icons\n"
            "Inherits=Default,Hicolor\n"
            "Directories=scalable/apps\n\n"
            "[scalable/apps]\n"
            "MinSize=16\n"
            "Size=32\n"
            "MaxSize=256\n"
            "Context=Apps\n"
            "Type=Scalable\n"
        )
    return made


def _pict_image(resource_data, rid):
    from PIL import Image

    picts = resource_data.get("PICT", {})
    if rid not in picts:
        return None
    w, h, rows = decode_pict(picts[rid][1])
    image = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    for y in range(h):
        for x in range(w):
            r, g, b, a = rows[y][x]
            if a:
                image.putpixel((x, y), (r, g, b, a))
    return image


def _ui_font(size, bold=False):
    import subprocess
    from PIL import ImageFont

    candidates = ["Geneva", "Helvetica", "DejaVu Sans"]
    for family in candidates:
        try:
            path = subprocess.run(
                ["fc-match", "-f", "%{file}", family],
                capture_output=True, text=True, timeout=5).stdout.strip()
        except (OSError, subprocess.SubprocessError):
            path = ""
        if path and Path(path).is_file():
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def _registration_text(resource_data):
    for key, value in resource_data.items():
        if key.strip() != "Reg":
            continue
        body = value[0][1] if isinstance(value[0], tuple) else value[0]
        if not body:
            continue
        name_len = body[0]
        name = body[1:1 + name_len].decode("mac_roman", "replace")
        serial = ""
        # The format is a fixed 128-byte registration name followed by a
        # Pascal serial string.  Not all installers fill the serial.
        if len(body) > 129:
            n = body[128]
            serial = body[129:129 + n].decode("mac_roman", "replace")
        return name, serial
    return "", ""


def _credit_lines(resource_data):
    body = resource_data.get("STR#", {}).get(3501, (None, b""))[1]
    text = body.decode("mac_roman", "replace")
    values = {}
    for part in text.split("^r"):
        if "$$$/private/Credits/" not in part:
            continue
        item = part.split("$$$/private/Credits/", 1)[1]
        if "=" not in item:
            continue
        key, value = item.split("=", 1)
        values[key] = value
    lines = []
    for key in ("Names1", "Names2", "Names3", "Names4", "Names5"):
        if key in values:
            lines.append(values[key])
    lines.append("")
    for key in ("Legal1", "Legal2", "Legal3", "Legal4"):
        if key in values:
            lines.append(values[key])
    return [line.replace("^C", "\u00a9").replace("^R", "\u00ae")
                 .replace("^T", "\u2122").replace("^r", "") for line in lines]


def write_splash(profile, resource_data):
    from PIL import Image, ImageDraw

    background = _pict_image(resource_data, 3502)
    if background is None:
        return False

    image = Image.new("RGB", (480, 437), (255, 255, 255))
    image.paste(background.convert("RGB"), (0, 61), background)
    adobe = _pict_image(resource_data, 3501)
    if adobe is not None:
        image.paste(adobe, (33, 17), adobe)
    wordmark = _pict_image(resource_data, 3503)
    if wordmark is not None:
        image.paste(wordmark, (33, 240), wordmark)

    draw = ImageDraw.Draw(image)
    license_font = _ui_font(10, bold=True)
    small_font = _ui_font(8)
    tiny_font = _ui_font(7)
    name, serial = _registration_text(resource_data)
    if name:
        draw.text((285, 19), "Licensed to:  " + name, fill=(0, 0, 0), font=license_font)
    if serial:
        draw.text((339, 33), serial, fill=(0, 0, 0), font=small_font)
    draw.text((385, 228), "Version 6.0", fill=(0, 0, 0), font=small_font)

    y = 292
    for line in _credit_lines(resource_data):
        if not line:
            y += 5
            continue
        # Keep the long credit/legal lines on one line like the Classic
        # splash; use the tiny face for the legal block.
        font = small_font if y < 340 else tiny_font
        draw.text((33, y), line, fill=(0, 0, 0), font=font)
        y += 9

    image.save(profile / "gimp-splash.png")
    return True


def write_app_icon(profile, resource_data):
    icons = resource_data.get("ICN#", {})
    if 128 not in icons:
        return False
    bitmap, mask = decode_icn1(icons[128][1], 32)
    from PIL import Image

    image = Image.new("RGBA", (32, 32), (0, 0, 0, 0))
    for y in range(32):
        for x in range(32):
            if mask[y][x]:
                image.putpixel((x, y), (0, 0, 0, 255) if bitmap[y][x] else (255, 255, 255, 255))
    # The Finder shows this 32 px icon at larger sizes; nearest-neighbour keeps
    # the original pixels crisp instead of inventing artwork.
    image.resize((128, 128), Image.Resampling.NEAREST).save(profile / "photoshop6.png")
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", default="~/Classic/Photoshop 6.0",
                        help="the installed Photoshop 6 folder or its resource fork")
    parser.add_argument("--profile", default="~/.config/gimp-photoshop6",
                        help="the GIMP profile to write into")
    parser.add_argument("--system-icons", default="/usr/share/gimp/3.0/icons",
                        help="the GIMP icon themes used as the base")
    args = parser.parse_args()

    fork = find_resource_fork(args.source)
    if not fork:
        sys.exit(f"ps6-assets: no Photoshop 6 resource fork under {args.source}")
    resource_data = resources(fork.read_bytes())

    profile = Path(args.profile).expanduser()
    profile.mkdir(parents=True, exist_ok=True)
    made = write_icon_theme(profile, resource_data, args.system_icons)
    splash = write_splash(profile, resource_data)
    app_icon = write_app_icon(profile, resource_data)
    print(f"ps6-assets: wrote {made} toolbox icons into {profile / 'icons/Photoshop6'}")
    print(f"ps6-assets: splash {'written' if splash else 'not found'}, "
          f"application icon {'written' if app_icon else 'not found'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
