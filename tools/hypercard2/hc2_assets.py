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


def icon(source, profile, icons):
    """Extract the HyperCard application icon from its ICN# resource."""
    fork_path = source / ".rsrc" / "HyperCard"
    image = None
    if fork_path.is_file():
        try:
            resources = list(resource_fork(fork_path.read_bytes()))
        except ValueError:
            resources = []
        for rtype, rid, _name, body in resources:
            if rtype not in ("ICN#", "icl8") or len(body) < 128:
                continue
            if rtype == "ICN#":
                bits, mask = body[:128], body[128:256]
                img = Image.new("RGBA", (32, 32), (0, 0, 0, 0))
                for y in range(32):
                    for x in range(32):
                        at = y * 4 + x // 8
                        bit = 0x80 >> (x & 7)
                        if bits[at] & bit:
                            img.putpixel((x, y), (0, 0, 0, 255))
                        elif at < len(mask) and mask[at] & bit:
                            img.putpixel((x, y), (255, 255, 255, 255))
                image = img.resize((48, 48), Image.NEAREST)
                break
    if image is None:
        # The ZacCard icon is a good fallback and is already installed.
        fallback = Path("/usr/share/icons/hicolor/32x32/apps/zacos9-zaccard.png")
        if fallback.is_file():
            image = Image.open(fallback).convert("RGBA").resize((48, 48), Image.NEAREST)
    if image is None:
        return None
    profile.mkdir(parents=True, exist_ok=True)
    icons.mkdir(parents=True, exist_ok=True)
    out = profile / "hypercard2.png"
    image.save(out)
    shutil.copy2(out, icons / "hypercard2.png")
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True)
    parser.add_argument("--profile", required=True)
    parser.add_argument("--icons", default=str(Path.home() / ".local/share/icons"))
    args = parser.parse_args()
    source = Path(args.source).expanduser()
    profile = Path(args.profile).expanduser()
    if not (source / "Home").is_file():
        raise SystemExit("HyperCard workspace: %s has no Home stack" % source)
    stacks = profile / "stacks"
    copy_stacks(source, stacks)
    icon_path = icon(source, profile, Path(args.icons).expanduser())
    (profile / "ready").write_text("HyperCard 2.4.1\n")
    print("HyperCard 2.4.1 stacks: %s" % stacks)
    if icon_path:
        print("HyperCard 2.4.1 icon:   %s" % icon_path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
