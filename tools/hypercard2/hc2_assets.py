#!/usr/bin/env python3
"""Bring the user's own HyperCard 2.4.1 stacks into ZacCard's workspace.

The source is the copy the user installed in Old Dog (or that
extract_hypercard2.py made in ~/Classic).  Nothing from Apple is shipped:
this copies the Home, Help, Tour and stack folders from the user's own
installation into the workspace profile and takes the application icon from
the HyperCard resource fork.

    hc2_assets.py --source ~/Classic/"HyperCard 2.4.1" --profile ~/.local/share/zacos9/hypercard2
"""
import argparse
import os
import shutil
import sys
from pathlib import Path

from PIL import Image

from extract_hypercard2 import resource_fork

# The application folder also holds development tools and the Read Me; the
# workspace only needs the stacks and the Help/Tour folders.  Keep the
# folder names because Home's buttons look stacks up by name in the folders.
SKIP_TOP = {
    "HyperCard", "Read Me - HyperCard 2.4.1", "Scriptable Text Editor",
    "Button Tasks", "Stack Translators", "Flower.pic",
}


def copy_stacks(source, stacks):
    stacks.mkdir(parents=True, exist_ok=True)
    for entry in sorted(source.iterdir()):
        if entry.name in (".rsrc", ".finf", ".DS_Store") or entry.name in SKIP_TOP:
            continue
        target = stacks / entry.name
        if entry.is_dir():
            shutil.copytree(entry, target, dirs_exist_ok=True)
        else:
            shutil.copy2(entry, target)
    # Resource forks of the top-level stacks live in stacks/.rsrc/<name>
    # (the subfolders carry their own .rsrc).
    source_rsrc = source / ".rsrc"
    if source_rsrc.is_dir():
        shutil.copytree(source_rsrc, stacks / ".rsrc", dirs_exist_ok=True)
    # The alternate Home stacks and Help/Tour folders are inside More Stacks
    # and are already copied; make sure the main Home and Help are there.
    for required in ("Home", "HyperCard Help"):
        if not (stacks / required).exists() and not (stacks / required / required).exists():
            raise SystemExit("HyperCard workspace: %s has no %s" % (source, required))


# Classic Macintosh icon colours.  The 8-bit table is the system palette
# used by icl8; the 4-bit table is the standard 16-colour palette.
_MAC_LEVELS = (255, 204, 153, 102, 51, 0)


def _mac_palette_8():
    colors = []
    for r in range(6):
        for g in range(6):
            for b in range(6):
                if (r, g, b) == (5, 5, 5):
                    continue  # black is the final entry
                colors.append((_MAC_LEVELS[r] << 16) | (_MAC_LEVELS[g] << 8) | _MAC_LEVELS[b])
    colors += [
        0xEE0000, 0xDD0000, 0xBB0000, 0xAA0000, 0x880000,
        0x770000, 0x550000, 0x440000, 0x220000, 0x110000,
        0x00EE00, 0x00DD00, 0x00BB00, 0x00AA00, 0x008800,
        0x007700, 0x005500, 0x004400, 0x002200, 0x001100,
        0x0000EE, 0x0000DD, 0x0000BB, 0x0000AA, 0x000088,
        0x000077, 0x000055, 0x000044, 0x000022, 0x000011,
        0xEEEEEE, 0xDDDDDD, 0xBBBBBB, 0xAAAAAA, 0x888888,
        0x777777, 0x555555, 0x444444, 0x222222, 0x111111,
        0x000000,
    ]
    assert len(colors) == 256
    return colors


MAC_PALETTE_8 = _mac_palette_8()
MAC_PALETTE_4 = [
    0xFFFFFF, 0xFCF305, 0xFF6402, 0xDD0806, 0xF20884, 0x4600A5,
    0x0000D4, 0x02ABEA, 0x1FB714, 0x006411, 0x562C05, 0x90713A,
    0xC0C0C0, 0x808080, 0x404040, 0x000000,
]


def _bit(data, width, x, y):
    return (data[y * (width // 8) + x // 8] >> (7 - (x & 7))) & 1


def _rgba(value):
    return ((value >> 16) & 255, (value >> 8) & 255, value & 255, 255)


def _mask_for(by_type, rid, size):
    mask_type = "ICN#" if size == 32 else "ics#"
    body = by_type.get(mask_type, {}).get(rid)
    half = size * size // 8
    if body is not None and len(body) >= 2 * half:
        return body[half:2 * half]
    return b"\xff" * half


def _render_mono(bits, mask, size):
    image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    for y in range(size):
        for x in range(size):
            if _bit(mask, size, x, y):
                image.putpixel((x, y), (0, 0, 0, 255) if _bit(bits, size, x, y)
                               else (255, 255, 255, 255))
    return image


def _render_indexed(pixels, mask, size, depth, palette):
    image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    for y in range(size):
        for x in range(size):
            if not _bit(mask, size, x, y):
                continue
            if depth == 8:
                value = palette[pixels[y * size + x]]
            else:
                byte = pixels[(y * size + x) // 2]
                value = palette[(byte & 0x0F) if x & 1 else (byte >> 4)]
            image.putpixel((x, y), _rgba(value))
    return image


def _icon_family(source):
    """Return (32x32, 16x16) HyperCard icon images from the application fork."""
    fork_path = source / ".rsrc" / "HyperCard"
    if not fork_path.is_file():
        return None, None
    try:
        resources = list(resource_fork(fork_path.read_bytes()))
    except ValueError:
        return None, None
    by_type = {}
    for rtype, rid, _name, body in resources:
        by_type.setdefault(rtype, {})[rid] = body
    ids = set()
    for rtype in ("icl8", "icl4", "ICN#", "ics8", "ics4", "ics#"):
        ids.update(by_type.get(rtype, {}))
    for rid in sorted(ids):
        mask32 = _mask_for(by_type, rid, 32)
        mask16 = _mask_for(by_type, rid, 16)
        large = small = None
        if rid in by_type.get("icl8", {}):
            large = _render_indexed(by_type["icl8"][rid], mask32, 32, 8, MAC_PALETTE_8)
        elif rid in by_type.get("icl4", {}):
            large = _render_indexed(by_type["icl4"][rid], mask32, 32, 4, MAC_PALETTE_4)
        elif rid in by_type.get("ICN#", {}):
            body = by_type["ICN#"][rid]
            large = _render_mono(body[:128], body[128:256], 32)
        if rid in by_type.get("ics8", {}):
            small = _render_indexed(by_type["ics8"][rid], mask16, 16, 8, MAC_PALETTE_8)
        elif rid in by_type.get("ics4", {}):
            small = _render_indexed(by_type["ics4"][rid], mask16, 16, 4, MAC_PALETTE_4)
        elif rid in by_type.get("ics#", {}):
            body = by_type["ics#"][rid]
            small = _render_mono(body[:32], body[32:64], 16)
        if large is not None or small is not None:
            return large, small
    return None, None


def _player_icon_family(player_source):
    """Return (program 32, program 16, stack 32, stack 16) from HyperCard Player."""
    player_source = Path(player_source).expanduser()
    fork_path = player_source / ".rsrc" / "HyperCard Player"
    if not fork_path.is_file():
        fork_path = player_source
    if not fork_path.is_file():
        return None
    try:
        resources = list(resource_fork(fork_path.read_bytes()))
    except ValueError:
        return None
    by_type = {}
    for rtype, rid, _name, body in resources:
        by_type.setdefault(rtype, {})[rid] = body

    def family(rid):
        mask32 = _mask_for(by_type, rid, 32)
        mask16 = _mask_for(by_type, rid, 16)
        large = small = None
        if rid in by_type.get("icl8", {}):
            large = _render_indexed(by_type["icl8"][rid], mask32, 32, 8, MAC_PALETTE_8)
        elif rid in by_type.get("icl4", {}):
            large = _render_indexed(by_type["icl4"][rid], mask32, 32, 4, MAC_PALETTE_4)
        elif rid in by_type.get("ICN#", {}):
            body = by_type["ICN#"][rid]
            large = _render_mono(body[:128], body[128:256], 32)
        if rid in by_type.get("ics8", {}):
            small = _render_indexed(by_type["ics8"][rid], mask16, 16, 8, MAC_PALETTE_8)
        elif rid in by_type.get("ics4", {}):
            small = _render_indexed(by_type["ics4"][rid], mask16, 16, 4, MAC_PALETTE_4)
        elif rid in by_type.get("ics#", {}):
            body = by_type["ics#"][rid]
            small = _render_mono(body[:32], body[32:64], 16)
        return large, small

    # HyperCard Player's BNDL maps APPL to 128 (hand-on-card) and STAK to
    # 129 (blank card).
    program = family(128)
    stack = family(129)
    if program[0] is None and program[1] is None:
        return None
    if stack[0] is None and stack[1] is None:
        stack = program
    return program[0], program[1], stack[0], stack[1]


def _filled_pair(large, small):
    if large is None and small is None:
        return None, None
    if large is None:
        large = small.resize((32, 32), Image.NEAREST)
    if small is None:
        small = large.resize((16, 16), Image.NEAREST)
    return large, small


def _theme_sizes(large, small):
    return {
        16: small,
        32: large,
        48: large.resize((48, 48), Image.NEAREST),
        128: large.resize((128, 128), Image.NEAREST),
        256: large.resize((256, 256), Image.NEAREST),
    }


def icon(source, profile, icons, player_source=None):
    """Install the original HyperCard application and stack icons."""
    app_large = app_small = stack_large = stack_small = None
    if player_source:
        player = _player_icon_family(player_source)
        if player:
            app_large, app_small, stack_large, stack_small = player
    if app_large is None and app_small is None:
        app_large, app_small = _icon_family(source)
    if app_large is None and app_small is None:
        # The ZacCard icon is a good fallback and is already installed.
        fallback = Path("/usr/share/icons/hicolor/32x32/apps/zacos9-zaccard.png")
        if fallback.is_file():
            app_large = Image.open(fallback).convert("RGBA")
    app_large, app_small = _filled_pair(app_large, app_small)
    if app_large is None:
        return None
    stack_large, stack_small = _filled_pair(stack_large, stack_small)
    if stack_large is None:
        stack_large, stack_small = app_large, app_small

    profile.mkdir(parents=True, exist_ok=True)
    icons.mkdir(parents=True, exist_ok=True)
    base = profile / "hypercard2.png"
    app_large.resize((48, 48), Image.NEAREST).save(base)
    shutil.copy2(base, icons / "hypercard2.png")
    stack_large.resize((48, 48), Image.NEAREST).save(icons / "hypercard2-stack.png")

    # Classic Mac icons are 16x16 and 32x32.  The larger Linux theme sizes
    # keep the pixel art crisp instead of smoothing it.
    for size, image in _theme_sizes(app_large, app_small).items():
        directory = icons / "hicolor" / ("%dx%d" % (size, size)) / "apps"
        directory.mkdir(parents=True, exist_ok=True)
        image.save(directory / "hypercard2.png")
    for size, image in _theme_sizes(stack_large, stack_small).items():
        for kind, name in (
                ("apps", "hypercard2-stack.png"),
                ("mimetypes", "application-x-hypercard-stack.png")):
            directory = icons / "hicolor" / ("%dx%d" % (size, size)) / kind
            directory.mkdir(parents=True, exist_ok=True)
            image.save(directory / name)
    return base


def stamp_stack_icons(stacks, icons):
    """Give every copied stack the blank-card icon the Finder can show alone.

    The Sniffer otherwise draws a document page around the default
    application's icon.  A custom icon is the stack itself, as on the Mac.
    """
    icon = icons / "hicolor" / "32x32" / "apps" / "hypercard2-stack.png"
    if not icon.is_file():
        return
    png = icon.read_bytes()
    if not png:
        return
    attr = b"user.zacos9.custom-icon"
    for path in stacks.rglob("*"):
        if not path.is_file() or path.is_symlink():
            continue
        try:
            with path.open("rb") as stream:
                head = stream.read(128)
        except OSError:
            continue
        if not ((head[4:8] == b"STAK" and head[8:12] == b"\xff\xff\xff\xff")
                or head[65:73] == b"STAKWILD"):
            continue
        try:
            if os.getxattr(path, attr) == png:
                continue
        except OSError:
            pass
        try:
            os.setxattr(path, attr, png)
        except OSError:
            pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True)
    parser.add_argument("--profile", required=True)
    parser.add_argument("--icons", default=str(Path.home() / ".local/share/icons"))
    parser.add_argument("--player-source",
        help="folder copied from the Mac OS 9 CD's CD Extras/HyperCard Player")
    args = parser.parse_args()
    source = Path(args.source).expanduser()
    profile = Path(args.profile).expanduser()
    if not (source / "Home").is_file():
        raise SystemExit("HyperCard workspace: %s has no Home stack" % source)
    stacks = profile / "stacks"
    copy_stacks(source, stacks)
    icons = Path(args.icons).expanduser()
    icon_path = icon(source, profile, icons, args.player_source)
    stamp_stack_icons(stacks, icons)
    (profile / "ready").write_text("HyperCard 2.4.1\n")
    print("HyperCard 2.4.1 stacks: %s" % stacks)
    if icon_path:
        print("HyperCard 2.4.1 icon:   %s" % icon_path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
