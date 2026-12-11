#!/usr/bin/env python3
"""Build the AppleWorks workspace artwork from the user's own installation.

The Starting Points splash, button bar, document icons and application icon
are read from the resource fork of the AppleWorks application in Old Dog.
No Apple artwork is shipped with ZacOS.

usage: aw-assets.py [--source DIR] [--profile DIR]
"""
import argparse
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
try:
    from macfont import resources
    from macicons import decode_icn1, decode_icl8, decode_icns
    from macpict import decode_pict
except Exception as exc:  # noqa: BLE001
    sys.exit(f"aw-assets: cannot import the Mac decoders: {exc}")

APP_NAMES = (
    "AppleWorks 6",
    "AppleWorks 5",
    "AppleWorks 5.0.4",
    "AppleWorks",
)

# PICT resources used by AppleWorks 5 and 6.  The 6.x values are the ones
# found in the 6.2.3 application; 5.x uses the same splash and button-bar
# resources in the copies tested so far.
SPLASH_IDS = (129, 131)
TOOLBAR_HORIZONTAL = 191
TOOLBAR_VERTICAL = 192

# The four document-type artwork cells at the left of the horizontal button
# bar: word processing, spreadsheet, painting and database.
MODULE_CROPS = {
    "word-processing": (3, 2, 31, 30),
    "spreadsheet": (36, 2, 64, 30),
    "drawing": (136, 2, 168, 30),
    "painting": (3, 33, 31, 60),
    "database": (36, 33, 64, 60),
}

DOCUMENT_ICONS = {
    "document": 129,
    "template": 130,
    "text": 132,
    "palettes": 134,
    "dictionaries": 137,
    "assistants": 140,
}


def find_resource_fork(source):
    source = Path(source).expanduser()
    if source.is_file():
        # A bare application file has its resource fork beside it in .rsrc.
        sibling = source.parent / ".rsrc" / source.name
        if sibling.is_file():
            return sibling
        return source
    for name in APP_NAMES:
        for candidate in (source / ".rsrc" / name, source / name):
            if candidate.is_file():
                return candidate
    for entry in sorted(source.glob("*")):
        if entry.is_dir() and (entry / ".rsrc").is_dir():
            for name in APP_NAMES:
                candidate = entry / ".rsrc" / name
                if candidate.is_file():
                    return candidate
    return None


def images_from_pict(body):
    from PIL import Image

    width, height, rows = decode_pict(body)
    image = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    for y, row in enumerate(rows):
        for x, (r, g, b, a) in enumerate(row):
            if a:
                image.putpixel((x, y), (r, g, b, a))
    return image


def image_from_rows(rows):
    from PIL import Image

    height = len(rows)
    width = len(rows[0]) if height else 0
    image = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    for y, row in enumerate(rows):
        for x, (r, g, b, a) in enumerate(row):
            if a:
                image.putpixel((x, y), (r, g, b, a))
    return image


def write_icon(resource_data, art):
    from PIL import Image

    for rtype, rid, decoder in (
        ("icns", 128, lambda body: decode_icns(body, None, size=32)),
        ("icl8", 128, lambda body: decode_icl8(body, None, size=32)),
    ):
        if rid in resource_data.get(rtype, {}):
            image = image_from_rows(decoder(resource_data[rtype][rid][1]))
            image.resize((128, 128), Image.Resampling.NEAREST).save(art / "app.png")
            return True
    if 128 in resource_data.get("ICN#", {}):
        bitmap, mask = decode_icn1(resource_data["ICN#"][128][1], 32)
        image = Image.new("RGBA", (32, 32), (0, 0, 0, 0))
        for y in range(32):
            for x in range(32):
                if mask[y][x]:
                    image.putpixel((x, y), (0, 0, 0, 255) if bitmap[y][x]
                                   else (255, 255, 255, 255))
        image.resize((128, 128), Image.Resampling.NEAREST).save(art / "app.png")
        return True
    return False


def write_document_icons(resource_data, art):
    from PIL import Image

    made = 0
    for name, rid in DOCUMENT_ICONS.items():
        rows = None
        if rid in resource_data.get("icns", {}):
            rows = decode_icns(resource_data["icns"][rid][1], None, size=32)
        elif rid in resource_data.get("icl8", {}):
            rows = decode_icl8(resource_data["icl8"][rid][1], None, size=32)
        if rows is None:
            continue
        image = image_from_rows(rows)
        image.resize((64, 64), Image.Resampling.NEAREST).save(art / f"{name}.png")
        made += 1
    return made


def write_splash(resource_data, art):
    for rid in SPLASH_IDS:
        if rid in resource_data.get("PICT", {}):
            try:
                image = images_from_pict(resource_data["PICT"][rid][1])
            except Exception:  # noqa: BLE001 - an odd PICT is not fatal
                continue
            image.save(art / "splash.png")
            return True
    # AppleWorks 5 and some localised builds use another PICT id.  The
    # Starting Points splash is the largest window-sized picture in the
    # application.
    best = None
    for rid, (_name, body) in resource_data.get("PICT", {}).items():
        try:
            width, height, _rows = decode_pict(body)
        except Exception:  # noqa: BLE001
            continue
        if width >= 300 and height >= 200 and (best is None or width * height > best[0]):
            best = (width * height, rid)
    if best is not None:
        try:
            images_from_pict(resource_data["PICT"][best[1]][1]).save(art / "splash.png")
            return True
        except Exception:  # noqa: BLE001
            pass
    return False


def write_toolbars(resource_data, art):
    from PIL import Image

    made = 0
    for name, rid in (("toolbar.png", TOOLBAR_HORIZONTAL),
                      ("toolbar-vertical.png", TOOLBAR_VERTICAL)):
        if rid not in resource_data.get("PICT", {}):
            continue
        try:
            image = images_from_pict(resource_data["PICT"][rid][1])
        except Exception:  # noqa: BLE001
            continue
        image.save(art / name)
        made += 1
        if rid == TOOLBAR_HORIZONTAL:
            for module, box in MODULE_CROPS.items():
                if box[2] <= image.width and box[3] <= image.height:
                    image.crop(box).resize((64, 64), Image.Resampling.NEAREST).save(
                        art / f"module-{module}.png")
    return made


def version_of(resource_data):
    body = resource_data.get("vers", {}).get(1, (None, b""))[1]
    if len(body) < 7:
        return ""
    index = 6
    length = body[index]
    return body[index + 1:index + 1 + length].decode("mac_roman", "replace")


def copy_templates(source, profile):
    source = Path(source).expanduser()
    if source.is_file():
        source = source.parent
    templates = source / "Starting Points" / "Templates"
    if not templates.is_dir():
        return 0
    target = profile / ".zacos9" / "templates"
    target.mkdir(parents=True, exist_ok=True)
    made = 0
    for entry in sorted(templates.iterdir()):
        if not entry.is_file() or entry.name.startswith("."):
            continue
        suffix = entry.suffix.lower()
        if suffix and suffix not in (".cwk", ".cws", ".cwd", ".cwb", ".odt", ".ods",
                                     ".odp", ".odg", ".ott", ".ots", ".otp", ".otg"):
            continue
        # Classic templates often have no file name extension.  Give the
        # copy one so LibreOffice's import filter can recognise it.
        name = entry.name if suffix else entry.name + ".cwk"
        shutil.copy2(entry, target / name)
        made += 1
    return made


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", default="~/Classic/AppleWorks 6",
                        help="the installed AppleWorks folder or its resource fork")
    parser.add_argument("--profile", default="~/.config/libreoffice-appleworks",
                        help="the LibreOffice workspace profile")
    args = parser.parse_args()

    fork = find_resource_fork(args.source)
    if not fork:
        sys.exit(f"aw-assets: no AppleWorks resource fork under {args.source}")
    resource_data = resources(fork.read_bytes())

    profile = Path(args.profile).expanduser()
    art = profile / ".zacos9" / "art"
    art.mkdir(parents=True, exist_ok=True)

    splash = write_splash(resource_data, art)
    toolbars = write_toolbars(resource_data, art)
    icons = write_document_icons(resource_data, art)
    app_icon = write_icon(resource_data, art)
    if not app_icon:
        from PIL import Image, ImageDraw

        image = Image.new("RGBA", (128, 128), (221, 221, 221, 255))
        draw = ImageDraw.Draw(image)
        draw.rectangle((3, 3, 124, 124), outline=(0, 0, 0, 255))
        draw.text((28, 48), "AW", fill=(0, 0, 0, 255))
        image.save(art / "app.png")
        app_icon = True
    templates = copy_templates(args.source, profile)
    version = version_of(resource_data)
    if version:
        (art / "version").write_text(version + "\n", encoding="utf-8")

    print(f"aw-assets: splash {'written' if splash else 'not found'}, "
          f"button bars {toolbars}, document icons {icons}, "
          f"application icon {'written' if app_icon else 'not found'}")
    if templates:
        print(f"aw-assets: copied {templates} Starting Points template(s)")
    if version:
        print(f"aw-assets: AppleWorks {version}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
