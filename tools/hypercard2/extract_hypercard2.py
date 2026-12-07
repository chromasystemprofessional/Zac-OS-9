#!/usr/bin/env python3
"""Extract HyperCard 2.4.1 from the user's own Installer into ~/Classic.

The HyperCard 2.4.1 installer is an Apple Installer "tome" archive: one
128-byte section per file, with the data and resource forks stored behind a
four-byte raw marker.  This reads the Installer manifest for the destination
paths and writes the files with their resource forks in SheepShaver's
.rsrc/<name> layout, so Classic Applications can see an installed copy.

No Apple file is shipped with ZacOS; the input is the user's own
HyperCard241.img_.sit (or the pieces extracted from it).

    extract-hypercard2.py --pieces DIR --destination ~/Classic/"HyperCard 2.4.1"
    extract-hypercard2.py --installer IMG --destination ...
"""
import argparse
import re
import shutil
import struct
import sys
import tempfile
from pathlib import Path

TOME_MAGIC = 0x6B630001
RAW = b"\x01src"
TOME_NAMES = (
    "HyperCardPPCData.compressed",
    "HyperCardPPCRsrc.compressed",
    "HyperCard.compressed",
    "HyperCardStacks.compressed",
    "HyperCardHelp.compressed",
)


def u16(data, offset):
    return struct.unpack_from(">H", data, offset)[0]


def u32(data, offset):
    return struct.unpack_from(">I", data, offset)[0]


def resource_fork(data):
    """Yield (type, id, body) for a raw Macintosh resource fork."""
    if len(data) < 16:
        raise ValueError("too short to be a resource fork")
    data_off, map_off, data_len, map_len = struct.unpack_from(">IIII", data, 0)
    if map_off + map_len > len(data) or data_off + data_len > len(data):
        raise ValueError("resource header points outside the file")
    rmap = data[map_off:map_off + map_len]
    type_off, name_off = struct.unpack_from(">HH", rmap, 24)
    type_list = rmap[type_off:]
    for i in range(u16(type_list, 0) + 1):
        entry = type_list[2 + i * 8:10 + i * 8]
        rtype, count, ref_off = struct.unpack(">4sHH", entry)
        for j in range(count + 1):
            ref = type_list[ref_off + j * 12:ref_off + j * 12 + 12]
            rid, name_index = struct.unpack(">hH", ref[:4])
            attrs_offset = u32(ref, 4)
            offset = attrs_offset & 0x00FFFFFF
            size = u32(data, data_off + offset)
            body = data[data_off + offset + 4:data_off + offset + 4 + size]
            name = ""
            if name_index != 0xFFFF:
                at = name_off + name_index
                name = data[at + 1:at + 1 + data[at]].decode("mac-roman", "replace")
            yield rtype.decode("mac-roman", "replace"), rid, name, body


def readable_tail(data):
    """The last printable run (a MacRoman path), and the length byte before it."""
    best = None
    for i in range(len(data)):
        if 32 <= data[i] < 127 or data[i] >= 160:
            j = i
            while j < len(data) and (32 <= data[j] < 127 or data[j] >= 160):
                j += 1
            if j - i >= 2 and (best is None or j - i > best[1] - best[0]):
                best = (i, j)
    if not best:
        return ""
    return data[best[0]:best[1]].decode("mac-roman", "replace")


def tome_sections(path):
    """Yield file sections from one Installer tome."""
    data = path.read_bytes()
    if len(data) < 36 or u32(data, 0) != TOME_MAGIC:
        return
    for i in range(u32(data, 28)):
        base = 36 + i * 128
        if base + 128 > len(data):
            break
        name_len = data[base + 6]
        name = data[base + 7:base + 7 + name_len].decode("mac-roman", "replace")
        rtype = data[base + 38:base + 42].decode("mac-roman", "replace")
        creator = data[base + 42:base + 46].decode("mac-roman", "replace")
        data_size, data_off, data_packed = struct.unpack_from(">III", data, base + 60)
        rsrc_size, rsrc_off, rsrc_packed = struct.unpack_from(">III", data, base + 76)

        def fork(offset, size, packed):
            if not size:
                return b""
            raw = data[offset:offset + packed]
            if raw[:4] != RAW:
                raise ValueError(
                    "%s: %s is not a raw Installer fork (InstaCompOne is not supported)"
                    % (path.name, name))
            return raw[4:4 + size]

        yield {
            "name": name,
            "type": rtype,
            "creator": creator,
            "data": fork(data_off, data_size, data_packed),
            "rsrc": fork(rsrc_off, rsrc_size, rsrc_packed),
            "source": path.name,
        }


def manifest(pieces):
    """Read Installer's infa/intf atoms -> the files to write."""
    installer = pieces / ".rsrc" / "Install HyperCard"
    if not installer.is_file():
        raise FileNotFoundError("no Install HyperCard manifest at %s" % installer)
    resources = list(resource_fork(installer.read_bytes()))
    intf = {rid: body for rtype, rid, _name, body in resources if rtype == "intf"}
    files = []
    for rtype, rid, _name, body in resources:
        if rtype != "infa" or len(body) < 0x22:
            continue
        intf_id = u32(body, 8) & 0xFFFF
        data_len = u32(body, 16)
        rsrc_len = u32(body, 20)
        name_len = body[0x20]
        name = body[0x21:0x21 + name_len].decode("mac-roman", "replace")
        target = intf.get(intf_id)
        if target is None or len(target) < 12:
            continue
        path = readable_tail(target)
        if not path or path.startswith("special-"):
            continue
        if ":" not in path:
            continue
        path = path.split(":", 1)[1]
        parts = path.split(":")
        if not parts or parts[0] != "HyperCard 2.4":
            continue
        files.append({
            "id": rid,
            "name": name,
            "type": target[4:8].decode("mac-roman", "replace"),
            "creator": target[8:12].decode("mac-roman", "replace"),
            "data_len": data_len,
            "rsrc_len": rsrc_len,
            "path": parts[1:],
        })
    return files


def find_entry(entry, pool):
    key = (entry["name"], entry["type"], entry["creator"], entry["data_len"], entry["rsrc_len"])
    matches = pool.get(key)
    if matches:
        return matches[0]
    if entry["name"] == "HyperCard" and entry["type"] == "APPL" and entry["data_len"] == 1194764:
        matches = pool.get(("HyperCard", "APPL", "WILD", 1194764, 474))
        if matches:
            return matches[0]
    if entry["name"] == "" and entry["rsrc_len"] == 2670:
        for matches in pool.values():
            for candidate in matches:
                if candidate["name"].startswith("Icon") and len(candidate["rsrc"]) == 2670:
                    return candidate
    return None


def write_finfo(directory, name, rtype, creator, is_dir=False):
    directory.mkdir(exist_ok=True)
    if is_dir:
        body = bytes(8) + struct.pack(">H", 0x03E0) + bytes(22)
    else:
        body = rtype.encode("mac-roman", "replace")[:4].ljust(4, b"\0")
        body += creator.encode("mac-roman", "replace")[:4].ljust(4, b"\0")
        body += struct.pack(">H", 0x0100) + bytes(4) + bytes(18)
    (directory / name).write_bytes(body[:32])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pieces", required=True,
                        help="the HyperCard Installer folder extracted from the image")
    parser.add_argument("--destination", required=True,
                        help="where to install, e.g. ~/Classic/HyperCard 2.4.1")
    parser.add_argument("--merge", action="store_true",
                        help="keep existing files and add missing ones")
    args = parser.parse_args()
    pieces = Path(args.pieces).expanduser()
    destination = Path(args.destination).expanduser()
    if not pieces.is_dir():
        parser.error("no Installer folder at %s" % pieces)
    if destination.exists() and not args.merge:
        shutil.rmtree(destination)

    tome_dir = pieces / "HyperCard Pieces"
    if not tome_dir.is_dir():
        tome_dir = pieces
    pool = {}
    for name in TOME_NAMES:
        path = tome_dir / name
        if not path.is_file():
            continue
        for entry in tome_sections(path):
            key = (entry["name"], entry["type"], entry["creator"],
                   len(entry["data"]), len(entry["rsrc"]))
            pool.setdefault(key, []).append(entry)

    app_rsrc = b""
    app_rsrc_path = tome_dir / ".rsrc" / "HyperCardPPCRsrc.compressed"
    if app_rsrc_path.is_file():
        app_rsrc = app_rsrc_path.read_bytes()

    missing = []
    written = 0
    for entry in manifest(pieces):
        source = find_entry(entry, pool)
        if source is None:
            missing.append(":".join(["HyperCard 2.4"] + entry["path"]))
            continue
        target = destination.joinpath(*entry["path"])
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(source["data"])
        rsrc = app_rsrc if entry["name"] == "HyperCard" and entry["type"] == "APPL" else source["rsrc"]
        if rsrc:
            rsrc_dir = target.parent / ".rsrc"
            rsrc_dir.mkdir(exist_ok=True)
            (rsrc_dir / target.name).write_bytes(rsrc)
        if entry["type"] == "APPL":
            target.chmod(0o755)
        write_finfo(target.parent / ".finf", target.name, entry["type"], entry["creator"])
        written += 1

    # Finder info for the folders too, so Old Dog shows the same kind of
    # folder in the shared volume.
    for folder in [destination] + [p for p in destination.rglob("*") if p.is_dir()]:
        folder.mkdir(parents=True, exist_ok=True)
        for child in folder.iterdir():
            if child.name in (".rsrc", ".finf"):
                continue
            if child.is_dir():
                write_finfo(folder / ".finf", child.name, "", "", is_dir=True)
        if folder == destination:
            parent_finf = destination.parent / ".finf"
            write_finfo(parent_finf, destination.name, "", "", is_dir=True)

    print("HyperCard 2.4.1: %d files installed in %s" % (written, destination))
    if missing:
        print("warning: %d file(s) were not in the installer tomes:" % len(missing),
              file=sys.stderr)
        for path in missing:
            print("  " + path, file=sys.stderr)
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
