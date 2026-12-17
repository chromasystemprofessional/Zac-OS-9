"""zacos9-expand: archives expanded in place (shell/finder/zacos9-expand).

    python3 tests/finder/test_expand.py shell/finder/zacos9-expand
"""
import io
import base64
import binascii
import json
import os
import runpy
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile
import libarchive
from unittest.mock import patch

TOOL = os.path.abspath(sys.argv[1])
fails = 0


def check(ok, what):
    global fails
    print(("ok    " if ok else "FAIL  ") + what)
    fails += not ok


def expand(path, env=None):
    r = subprocess.run([sys.executable, TOOL, path], capture_output=True, text=True,
                       timeout=30, env=env)
    return r.returncode, r.stdout.strip(), r.stderr.strip()


def seven_zip(path, entries):
    with libarchive.file_writer(path, "7zip") as archive:
        for name, data, mode in entries:
            archive.add_file_from_memory(name, len(data), data, permission=mode)


def stuffit(path, entries):
    """Original, uncompressed StuffIt 1 fixture with data and resource forks."""
    def crc(data):
        value = 0
        for byte in data:
            value ^= byte
            for _ in range(8):
                value = (value >> 1) ^ (0xa001 if value & 1 else 0)
        return value

    body = bytearray()
    for name, data, fork in entries:
        name = name.encode("mac_roman")
        header = (bytes([0, 0, len(name)]) + name + bytes(63 - len(name))
                  + b"TEXTttxt"
                  + struct.pack(">HIIIIIIHH", 0, 0, 0, len(fork), len(data),
                                len(fork), len(data), crc(fork), crc(data))
                  + bytes(6))
        body += header + struct.pack(">H", crc(header)) + fork + data
    with open(path, "wb") as output:
        output.write(b"SIT!" + struct.pack(">HI", len(entries), 22 + len(body))
                     + b"rLau" + bytes([1]) + bytes(7) + body)


def hqx(name, data_fork, resource_fork, file_type=b"TEXT", creator=b"ttxt",
        flags=0, listed=None, corrupt=None, line_break=b"\r"):
    """Original BinHex 4.0 fixture with both forks and Finder metadata."""
    alphabet = b'!"#$%&\'()*+,-012345689@ABCDEFGHIJKLMNPQRSTUVXYZ[`abcdefhijklmpqr'
    name_bytes = name.encode("mac_roman")
    data_size, resource_size = listed or (len(data_fork), len(resource_fork))
    header = (bytes([len(name_bytes)]) + name_bytes + b"\0" + file_type + creator
              + struct.pack(">HII", flags, data_size, resource_size))
    crcs = [binascii.crc_hqx(part, 0)
            for part in (header, data_fork, resource_fork)]
    if corrupt in ("header", "data", "resource"):
        crcs[("header", "data", "resource").index(corrupt)] ^= 1
    raw = b"".join(part + struct.pack(">H", crc)
                   for part, crc in zip((header, data_fork, resource_fork), crcs))
    escaped = bytearray()
    i = 0
    while i < len(raw):
        ch = raw[i]
        end = i + 1
        while end < len(raw) and raw[end] == ch and end - i < 255:
            end += 1
        escaped.extend(b"\x90\0" if ch == 0x90 else bytes([ch]))
        if end - i > 1:
            escaped.extend(bytes([0x90, end - i]))
        i = end
    value = bits = 0
    encoded = bytearray()
    for ch in escaped:
        value = (value << 8) | ch
        bits += 8
        while bits >= 6:
            bits -= 6
            encoded.append(alphabet[(value >> bits) & 63])
            value &= (1 << bits) - 1
    if bits:
        encoded.append(alphabet[(value << (6 - bits)) & 63])
    body = line_break.join(bytes(encoded[i:i + 64]) for i in range(0, len(encoded), 64))
    return b"(This file must be converted with BinHex 4.0)\r:" + body + b":\r"


with tempfile.TemporaryDirectory(prefix=".expand-tests-", dir=os.path.dirname(__file__)) as d:
    j = lambda *p: os.path.join(d, *p)

    with zipfile.ZipFile(j("Project.zip"), "w") as z:
        z.writestr("Project/readme.txt", "hi")
        z.writestr("Project/src/main.c", "int main(){}")
        z.writestr("__MACOSX/Project/._readme.txt", "junk")
        z.writestr("Project/._readme.txt", "junk")
        zi = zipfile.ZipInfo("Project/run.sh")
        zi.external_attr = 0o755 << 16
        z.writestr(zi, "#!/bin/sh\n")
    code, out, _ = expand(j("Project.zip"))
    check(code == 0 and out == j("Project"), "one top-level folder lands beside the archive")
    check(os.path.isfile(j("Project", "src", "main.c")), "its contents are all there")
    check(os.access(j("Project", "run.sh"), os.X_OK), "a zip's executable bit is kept")
    check(not os.path.exists(j("__MACOSX")) and not os.path.exists(j("Project", "._readme.txt")),
          "macOS's __MACOSX and ._ files are left out")
    check(os.path.isfile(j("Project.zip")), "the archive is kept")

    with zipfile.ZipFile(j("Photos.zip"), "w") as z:
        z.writestr("a.jpg", "1")
        z.writestr("b.jpg", "2")
    code, out, _ = expand(j("Photos.zip"))
    check(code == 0 and out == j("Photos") and sorted(os.listdir(out)) == ["a.jpg", "b.jpg"],
          "several top-level items go into a folder named after the archive")
    code, out, _ = expand(j("Photos.zip"))
    check(code == 0 and out == j("Photos 2"), "a name already taken gets a number, nothing overwritten")

    with zipfile.ZipFile(j("Single.zip"), "w") as z:
        z.writestr("notes.txt", "x")
    open(j("notes.txt"), "w").write("mine")
    code, out, _ = expand(j("Single.zip"))
    check(code == 0 and out == j("notes 2.txt") and open(j("notes.txt")).read() == "mine",
          "a single file beside an existing one keeps its extension after the number")

    with zipfile.ZipFile(j("Evil.zip"), "w") as z:
        z.writestr("../escaped.txt", "bad")
    code, _, err = expand(j("Evil.zip"))
    check(code != 0 and not os.path.exists(os.path.join(os.path.dirname(d), "escaped.txt")),
          "an entry that would land outside the folder is refused")
    check("outside" in err, "and says why")

    with tarfile.open(j("Tools.tar.gz"), "w:gz") as t:
        ti = tarfile.TarInfo("tools/x.txt")
        ti.size = 1
        t.addfile(ti, io.BytesIO(b"x"))
    code, out, _ = expand(j("Tools.tar.gz"))
    check(code == 0 and os.path.isfile(os.path.join(out, "x.txt")), ".tar.gz expands")

    fake_home = j("fakehome")
    desktop = os.path.join(fake_home, "Desktop")
    os.makedirs(desktop)
    read_only = j("ReadOnlyCD")
    os.mkdir(read_only)
    with zipfile.ZipFile(os.path.join(read_only, "OnDisc.zip"), "w") as z:
        z.writestr("One.txt", "1")
        z.writestr("Two.txt", "2")
    os.chmod(read_only, 0o555)
    disc_env = dict(os.environ, HOME=fake_home,
                    XDG_CONFIG_HOME=os.path.join(fake_home, ".config"))
    try:
        code, out, err = expand(os.path.join(read_only, "OnDisc.zip"), env=disc_env)
    finally:
        os.chmod(read_only, 0o755)
    check(code == 0 and out == os.path.join(desktop, "OnDisc") and
          sorted(os.listdir(out)) == ["One.txt", "Two.txt"],
          "an archive on a read-only disk expands onto the Desktop")

    open(j("Broken.zip"), "wb").write(b"PK\x03\x04 not really")
    code, _, err = expand(j("Broken.zip"))
    check(code != 0 and "damaged" in err, "a damaged zip says so")

    seven_zip(j("Seven.7z"), [
        ("Seven/readme.txt", b"hello", 0o644),
        ("Seven/run.sh", b"#!/bin/sh\n", 0o755),
        ("__MACOSX/._readme.txt", b"junk", 0o644),
        ("Seven/._readme.txt", b"junk", 0o644),
        ("Seven/.DS_Store", b"junk", 0o644),
    ])
    code, out, err = expand(j("Seven.7z"))
    check(code == 0 and out == j("Seven"), "7z's single folder is extracted in place")
    check(os.path.isfile(j("Seven", "readme.txt")) and
          open(j("Seven", "readme.txt"), "rb").read() == b"hello",
          "7z file contents are intact")
    check(os.access(j("Seven", "run.sh"), os.X_OK), "7z executable permission is kept")
    check(not os.path.exists(j("__MACOSX")) and
          not os.path.exists(j("Seven", "._readme.txt")) and
          not os.path.exists(j("Seven", ".DS_Store")), "7z macOS metadata is omitted")
    check(os.path.isfile(j("Seven.7z")), "the original 7z archive is kept")
    code, out, _ = expand(j("Seven.7z"))
    check(code == 0 and out == j("Seven 2"), "7z folder collisions use a numbered name")

    seven_zip(j("Bundle.7Z"), [("one.txt", b"1", 0o644), ("two.txt", b"2", 0o644)])
    code, out, _ = expand(j("Bundle.7Z"))
    check(code == 0 and out == j("Bundle") and sorted(os.listdir(out)) == ["one.txt", "two.txt"],
          "multiple 7z items use the archive name, including uppercase .7Z")
    seven_zip(j("One.7z"), [("notes.txt", b"new", 0o644)])
    code, out, _ = expand(j("One.7z"))
    check(code == 0 and out == j("notes 3.txt") and open(j("notes.txt")).read() == "mine",
          "7z single files preserve extensions and never overwrite existing files")

    for index, name in enumerate(("../escaped-7z.txt", "/escaped-7z.txt",
                                   "..\\escaped-7z.txt", "C:\\escaped-7z.txt")):
        path = j(f"Unsafe{index}.7z")
        seven_zip(path, [("safe.txt", b"first", 0o644), (name, b"bad", 0o644)])
        code, out, err = expand(path)
        check(code != 0 and not out and "outside" in err,
              f"7z refuses unsafe path {name!r} without publishing partial contents")
    check(not os.path.exists(os.path.join(os.path.dirname(d), "escaped-7z.txt")),
          "7z path traversal writes nothing beside the extraction directory")

    os.symlink("../outside", j("fixture-link"))
    with libarchive.file_writer(j("Link.7z"), "7zip") as archive:
        archive.add_files(j("fixture-link"))
    code, out, err = expand(j("Link.7z"))
    check(code != 0 and not out and "link" in err, "7z refuses archive-provided symbolic links")
    seven_zip(j("Empty.7z"), [])
    code, out, err = expand(j("Empty.7z"))
    check(code != 0 and not out and "empty" in err, "an empty 7z reports an error")
    open(j("Broken.7z"), "wb").write(b"7z\xbc\xaf\x27\x1c not really")
    code, out, err = expand(j("Broken.7z"))
    check(code != 0 and not out and "couldn't be expanded" in err, "a damaged 7z reports an error")
    # Original fixture: secret.txt contains "private test data\n", encrypted
    # with 7-Zip using the test-only password "test-password".
    encrypted = (
        "N3q8ryccAARWOeXMoAAAAAAAAAAvAAAAAAAAAKKY1e9jh/RWTNcbzmiszyoInVsUnARGkJYW"
        "tRNNSe/ps2uDOFyodbjC+NA7KRnNd459k8p8A1Q575vIArAl0dnO03hK2dweQk6s/Vx0"
        "y6CuSLa6gbdW2RiTW/4UnSCa+UI4tPIepZR8dIkhFhZC7urE1v5riNEAjAXWAJVrju/L"
        "0wbUxBaeQK/N9aCrjvbipyX45jUzOA3oWfqx7NhvQkX3WjOZFwYgAQmAgAAHCwEAASQG"
        "8QcBElMPY0H/CjdFyLtnvYAwAHjixgxyCgHcaLe2AAA="
    )
    open(j("Encrypted.7z"), "wb").write(base64.b64decode(encrypted))
    code, out, err = expand(j("Encrypted.7z"))
    check(code != 0 and not out and "password" in err,
          "an encrypted 7z reports unsupported password protection without hanging")

    # BinHex 4.0: a single Mac file with both forks and Finder metadata.
    open(j("Read Me.hqx"), "wb").write(hqx("Read Me.txt", b"hello world\n", b""))
    code, out, err = expand(j("Read Me.hqx"))
    check(code == 0 and out == j("Read Me.txt") and
          open(j("Read Me.txt"), "rb").read() == b"hello world\n" and
          os.path.isfile(j("Read Me.hqx")) and not os.path.exists(j("._Read Me.txt")),
          "BinHex data-only file decodes to the header's name beside the archive")
    code, out, err = expand(j("Read Me.hqx"))
    check(code == 0 and out == j("Read Me 2.txt") and
          open(j("Read Me 2.txt"), "rb").read() == b"hello world\n" and
          open(j("Read Me.txt"), "rb").read() == b"hello world\n",
          "BinHex single-file collisions preserve extensions and never overwrite")

    data_fork = b"\x90" * 10 + b"A" * 600 + b"\x00\xff" * 300
    resource_fork = b"original resource fork\x00\x01" * 20
    open(j("Classic.hqx"), "wb").write(hqx(
        "Classic File", data_fork, resource_fork, file_type=b"APPL",
        creator=b"Zac9", flags=0x0140, line_break=b"\r\n "))
    code, out, err = expand(j("Classic.hqx"))
    check(code == 0 and out == j("Classic") and
          open(j("Classic", "Classic File"), "rb").read() == data_fork,
          "BinHex decodes runs, literal 0x90 bytes and wrapped lines")
    sidecar = open(j("Classic", "._Classic File"), "rb").read()
    check(len(sidecar) >= 26 and struct.unpack_from(">II16sH", sidecar, 0)[:2] ==
          (0x00051607, 0x00020000), "BinHex resource fork becomes an AppleDouble sidecar")
    count = struct.unpack_from(">H", sidecar, 24)[0]
    entries = [struct.unpack_from(">III", sidecar, 26 + 12 * i) for i in range(count)]
    forks = {kind: sidecar[offset:offset + length] for kind, offset, length in entries}
    check(forks.get(2) == resource_fork and forks.get(9, b"")[:10] ==
          b"APPLZac9\x01@", "BinHex sidecar keeps the resource fork and Finder info")

    open(j("Fork.hqx"), "wb").write(hqx("OnlyFork", b"", b"resource only\n"))
    code, out, err = expand(j("Fork.hqx"))
    check(code == 0 and out == j("Fork") and
          os.path.getsize(j("Fork", "OnlyFork")) == 0 and
          b"resource only\n" in open(j("Fork", "._OnlyFork"), "rb").read(),
          "BinHex resource-only files publish a visible empty data fork and sidecar")
    open(j("Upper.HQX"), "wb").write(hqx("Upper.txt", b"upper\n", b""))
    code, out, err = expand(j("Upper.HQX"))
    check(code == 0 and out == j("Upper.txt") and
          open(j("Upper.txt"), "rb").read() == b"upper\n",
          "uppercase .HQX decodes too")
    open(j("Colon.hqx"), "wb").write(hqx("website:theme", b"colon\n", b""))
    code, out, err = expand(j("Colon.hqx"))
    check(code == 0 and out == j("website:theme") and
          open(j("website:theme"), "rb").read() == b"colon\n",
          "BinHex accepts legal Mac colon names")

    for index, name in enumerate(("../escape", "/absolute", "sub/file", "..",
                                   "..\\escape", "C:/escape")):
        open(j(f"Unsafe{index}.hqx"), "wb").write(hqx(name, b"bad", b""))
        code, out, err = expand(j(f"Unsafe{index}.hqx"))
        check(code != 0 and not out and "item name" in err and
              not os.path.exists(os.path.join(os.path.dirname(d), "escape")),
              f"BinHex refuses an unsafe header name: {name!r}")
    for corrupt in ("header", "data", "resource"):
        open(j(f"Corrupt-{corrupt}.hqx"), "wb").write(
            hqx(f"corrupt-{corrupt}.txt", b"payload", b"resource", corrupt=corrupt))
        code, out, err = expand(j(f"Corrupt-{corrupt}.hqx"))
        check(code != 0 and not out and "checksum" in err and
              not os.path.exists(j(f"corrupt-{corrupt}.txt")) and
              not os.path.exists(j(f"._corrupt-{corrupt}.txt")),
              f"BinHex rejects a damaged {corrupt} checksum without publishing")
    good = hqx("fine.txt", b"payload", b"")
    open(j("Broken.hqx"), "wb").write(
        good[:good.index(b":") + 1] + b"~" + good[good.index(b":") + 1:])
    code, out, err = expand(j("Broken.hqx"))
    check(code != 0 and not out and "invalid character" in err,
          "BinHex rejects characters outside the encoding alphabet")
    open(j("Truncated.hqx"), "wb").write(good[:good.rindex(b":")])
    code, out, err = expand(j("Truncated.hqx"))
    check(code != 0 and not out and "damaged" in err,
          "BinHex rejects a missing closing delimiter")
    open(j("Huge.hqx"), "wb").write(hqx("huge.bin", b"", b"", listed=((1 << 30) + 1, 0)))
    code, out, err = expand(j("Huge.hqx"))
    check(code != 0 and not out and "too large" in err,
          "BinHex refuses a header declaring an oversized item")

    # Real decoder integration uses only original, generated test data.
    if shutil.which("unar") and shutil.which("lsar"):
        nested = io.BytesIO()
        with zipfile.ZipFile(nested, "w") as archive:
            archive.writestr("inside.txt", "leave archived")
        stuffit(j("Original.SIT"), [
            ("Original.txt", b"original data\n", b"original fork\n"),
            ("OnlyTheme", b"", b"original resource-only theme\n"),
            ("nested.zip", nested.getvalue(), b""),
            ("website:theme", b"original colon filename\n", b""),
        ])
        code, out, err = expand(j("Original.SIT"))
        check(code == 0 and out == j("Original"), "original StuffIt fixture expands in place")
        if code == 0:
            check(open(j("Original", "Original.txt"), "rb").read() == b"original data\n",
                  "StuffIt original data fork is intact")
            sidecar = open(j("Original", "._Original.txt"), "rb").read()
            check(sidecar[:4] == b"\x00\x05\x16\x07" and b"original fork\n" in sidecar,
                  "StuffIt resource fork is preserved as hidden AppleDouble")
            check(b"original resource-only theme\n" in
                  open(j("Original", "._OnlyTheme"), "rb").read(),
                  "StuffIt resource-only entries retain their resource fork")
            check(os.path.isfile(j("Original", "OnlyTheme")) and
                  os.path.getsize(j("Original", "OnlyTheme")) == 0,
                  "StuffIt resource-only entries gain visible empty data forks")
            check(open(j("Original", "nested.zip"), "rb").read() == nested.getvalue()
                  and not os.path.exists(j("Original", "inside.txt")),
                  "StuffIt does not recursively extract nested ZIP archives")
            check(any(open(os.path.join(folder, name), "rb").read()
                      == b"original colon filename\n"
                      for folder, _, files in os.walk(j("Original"))
                      for name in files if not name.startswith("._")),
                  "legal Mac colon names are accepted without losing file contents")
        code, out, err = expand(j("Original.SIT"))
        check(code == 0 and out == j("Original 2"), "StuffIt folder collisions are numbered")
        stuffit(j("Theme.sit"), [("VisibleTheme", b"", b"original theme resource\n")])
        code, out, err = expand(j("Theme.sit"))
        check(code == 0 and out == j("Theme") and
              sorted(os.listdir(out)) == ["._VisibleTheme", "VisibleTheme"] and
              os.path.getsize(j("Theme", "VisibleTheme")) == 0,
              "a resource-only StuffIt theme publishes both forks together")
        stuffit(j("Single.sit"), [("single-sit.txt", b"single\n", b"")])
        code, out, err = expand(j("Single.sit"))
        check(code == 0 and out == j("single-sit.txt"),
              "StuffIt single data-only file uses its own name")
        code, out, err = expand(j("Single.sit"))
        check(code == 0 and out == j("single-sit 2.txt"),
              "StuffIt single-file collisions preserve extensions")
        stuffit(j("Traversal.sit"), [("../outside-sit.txt", b"unsafe", b"")])
        code, out, err = expand(j("Traversal.sit"))
        check(code != 0 and not out and "outside" in err,
              "real StuffIt traversal is refused before extraction")
        with open(j("Broken.sit"), "wb") as output:
            output.write(b"SIT! damaged archive")
        code, out, err = expand(j("Broken.sit"))
        check(code != 0 and not out, "damaged StuffIt archives publish nothing")
    else:
        print("skip  original StuffIt decoder integration (install unar)")

    # Decoder doubles exercise preflight metadata that classic SIT cannot
    # represent, and prove rejected listings never invoke the extractor.
    mockbin = j("decoders")
    os.mkdir(mockbin)
    decoder = """#!/usr/bin/python3
import json, os, sys
args = sys.argv[1:]
assert "-nr" in args and args[args.index("-p")+1] == ""
assert sys.stdin.read() == ""
with open(args[-1]) as source:
    fixture = json.load(source)
if os.path.basename(sys.argv[0]) == "lsar":
    assert "-ja" in args
    if fixture.get("broken_json"):
        print("not JSON")
    else:
        print(json.dumps(fixture["listing"]))
    sys.exit(fixture.get("listing_exit", 0))
assert args[args.index("-k")+1] == "hidden" and "-D" in args and "-f" in args
with open(os.environ["SIT_CALLED"], "w") as marker:
    marker.write("called")
root = args[args.index("-o")+1]
for name, content in fixture.get("files", {}).items():
    path = os.path.join(root, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as output:
        output.write(content)
kind = fixture.get("special")
if kind == "symlink":
    os.symlink("../outside", os.path.join(root, "link"))
elif kind == "hardlink":
    os.link(os.path.join(root, "first"), os.path.join(root, "second"))
elif kind == "fifo":
    os.mkfifo(os.path.join(root, "pipe"))
sys.exit(fixture.get("extract_exit", 0))
"""
    for command in ("lsar", "unar"):
        with open(os.path.join(mockbin, command), "w") as output:
            output.write(decoder)
        os.chmod(os.path.join(mockbin, command), 0o755)
    env = dict(os.environ, PATH=mockbin + os.pathsep + os.environ.get("PATH", ""),
               SIT_CALLED=j("called"))

    def mock_sit(entries, filename="Mock.sit", format_name="StuffIt", **options):
        listing = {"lsarFormatVersion": 2, "lsarFormatName": format_name,
                   "lsarProperties": options.pop("properties", {}), "lsarContents": entries}
        fixture = dict(listing=listing, **options)
        with open(j(filename), "w") as output:
            json.dump(fixture, output)
        if os.path.exists(j("called")):
            os.unlink(j("called"))
        return expand(j(filename), env)

    def sit_entry(name="safe.txt", **metadata):
        return dict(XADFileName=name, XADFileSize=5, **metadata)

    for name in ("../escape", "/absolute", "..\\escape", "C:\\escape",
                 "\\\\server\\share", "safe/../escape", "._../bad/../../escape",
                 "__MACOSX/../../escape", "safe\x00bad"):
        code, out, err = mock_sit([sit_entry(), sit_entry(name)], files={"safe.txt": "safe"})
        check(code != 0 and not out and not os.path.exists(j("called")),
              f"StuffIt validates every path before unar: {name!r}")
    for name in ("w: ornament", "Icons/w: ornament/note", "C:escape"):
        code, out, err = mock_sit([sit_entry(name)], files={name: "inside"})
        check(code == 0 and os.path.isfile(j(name)) and
              open(j(name)).read() == "inside",
              f"StuffIt accepts a legal Mac colon name: {name!r}")
    for metadata in ({"XADIsLink": 1}, {"XADIsHardLink": 1},
                     {"XADLinkDestination": "../escape"}, {"XADIsEncrypted": 1},
                     {"XADIsCharacterDevice": 1}, {"XADIsBlockDevice": 1},
                     {"XADIsFIFO": 1}, {"XADIsSocket": 1},
                     {"XADPosixPermissions": stat.S_IFLNK | 0o777},
                     {"XADPosixPermissions": stat.S_IFIFO | 0o644},
                     {"XADDeviceMajor": 0}, {"XADIsCorrupted": 1}):
        code, out, err = mock_sit([sit_entry(), sit_entry("._metadata", **metadata)])
        check(code != 0 and not out and not os.path.exists(j("called")),
              f"StuffIt rejects metadata before unar: {metadata}")
    for options in ({"properties": {"XADIsEncrypted": 1}}, {"broken_json": True},
                    {"listing_exit": 1}):
        code, out, err = mock_sit([sit_entry()], **options)
        check(code != 0 and not out and not os.path.exists(j("called")),
              f"StuffIt rejects archive metadata/listing errors: {options}")
    for size in (-1, "5", 1 << 31):
        code, out, err = mock_sit([{"XADFileName": "big", "XADFileSize": size}])
        check(code != 0 and not out and not os.path.exists(j("called")),
              f"StuffIt refuses invalid/oversized lengths: {size}")
    code, out, err = mock_sit([sit_entry()] * 10001)
    check(code != 0 and not out and not os.path.exists(j("called")),
          "StuffIt preflight entry count is bounded")
    code, out, err = mock_sit([{"XADFileName": "large", "XADFileSize": 1 << 30}] * 3)
    check(code != 0 and not out and not os.path.exists(j("called")),
          "StuffIt preflight total size is bounded")
    code, out, err = mock_sit([])
    check(code != 0 and "empty" in err and not os.path.exists(j("called")),
          "empty StuffIt does not run unar")
    for special in ("symlink", "hardlink", "fifo"):
        code, out, err = mock_sit([sit_entry("first")], files={"first": "safe"}, special=special)
        check(code != 0 and not out and "link or special" in err,
              f"StuffIt verifies staging and refuses decoder-produced {special}")
    code, out, err = mock_sit([sit_entry()], files={"partial.txt": "partial"}, extract_exit=1)
    check(code != 0 and not out and "couldn't be expanded" in err,
          "failed StuffIt extraction publishes nothing")
    code, out, err = mock_sit([sit_entry("nested.zip"), sit_entry("._nested.zip")],
                             files={"nested.zip": "not expanded", "._nested.zip": "fork",
                                    ".DS_Store": "kept", "__MACOSX/metadata": "kept",
                                    "website:theme": "legal Mac filename"})
    check(code == 0 and out == j("Mock") and
          open(j("Mock", "._nested.zip")).read() == "fork" and
          open(j("Mock", "nested.zip")).read() == "not expanded" and
          os.path.exists(j("Mock", ".DS_Store")) and
          os.path.exists(j("Mock", "__MACOSX", "metadata")) and
          os.path.exists(j("Mock", "website:theme")),
          "StuffIt keeps fork sidecars and metadata; nested archives are not expanded")
    check(os.path.isfile(j("Mock.sit")), "StuffIt keeps the original archive")

    code, out, err = mock_sit(
        [sit_entry("DiskDoubler.txt"), sit_entry("Second.txt")],
        filename="Disk.sea", format_name="DiskDoubler",
        files={"DiskDoubler.txt": "hello", "Second.txt": "world"})
    check(code == 0 and out == j("Disk") and
          open(j("Disk", "DiskDoubler.txt")).read() == "hello" and
          open(j("Disk", "Second.txt")).read() == "world" and
          os.path.isfile(j("Disk.sea")),
          "DiskDoubler .sea archives expand into a folder named after the archive, keeping it")
    code, out, err = mock_sit([sit_entry("stuffed.txt")], filename="Stuffed.sea",
                              format_name="StuffIt", files={"stuffed.txt": "hello"})
    check(code == 0 and out == j("stuffed.txt") and
          open(j("stuffed.txt")).read() == "hello",
          "StuffIt self-extracting .sea archives also expand")
    code, out, err = mock_sit([sit_entry("../escape-sea.txt")],
                              filename="Unsafe.sea", format_name="DiskDoubler")
    check(code != 0 and not out and not os.path.exists(j("called")) and "outside" in err,
          "DiskDoubler .sea traversal is refused before extraction")

    namespace = runpy.run_path(TOOL, run_name="expand_test")
    companion_root = j("companions")
    os.mkdir(companion_root)
    apple_double = (struct.pack(">II16sH", 0x00051607, 0x00020000, bytes(16), 1)
                    + struct.pack(">III", 2, 38, 4) + b"fork")
    for target in ("existing", "missing", "directory", "link", "hardlink", ".", ".."):
        sidecar = os.path.join(companion_root, "._" + target)
        with open(sidecar, "wb") as output:
            output.write(apple_double)
    with open(os.path.join(companion_root, "existing"), "wb") as output:
        output.write(b"keep existing data")
    os.mkdir(os.path.join(companion_root, "directory"))
    os.symlink("existing", os.path.join(companion_root, "link"))
    with open(os.path.join(companion_root, "hardlink-source"), "wb") as output:
        output.write(b"hardlink")
    os.link(os.path.join(companion_root, "hardlink-source"),
            os.path.join(companion_root, "hardlink"))
    namespace["sit_companions"](companion_root, [
        os.path.join(companion_root, "._existing"), os.path.join(companion_root, "._missing")])
    check(open(os.path.join(companion_root, "existing"), "rb").read() == b"keep existing data"
          and os.path.getsize(os.path.join(companion_root, "missing")) == 0,
          "AppleDouble companion creation never overwrites existing regular data")
    for target in ("directory", "link", "hardlink", ".", ".."):
        with patch("sys.stderr", new_callable=io.StringIO) as stderr:
            try:
                namespace["sit_companions"](companion_root,
                    [os.path.join(companion_root, "._" + target)])
                check(False, "unsafe AppleDouble target should exit")
            except SystemExit as exit:
                check(exit.code == 1 and "target" in stderr.getvalue(),
                      f"AppleDouble companion rejects unsafe/nonregular target {target!r}")
    with open(os.path.join(companion_root, "._broken"), "wb") as output:
        output.write(apple_double[:-1])
    with patch("sys.stderr", new_callable=io.StringIO) as stderr:
        try:
            namespace["sit_companions"](companion_root,
                [os.path.join(companion_root, "._broken")])
            check(False, "truncated AppleDouble should exit")
        except SystemExit as exit:
            check(exit.code == 1 and "invalid AppleDouble" in stderr.getvalue()
                  and not os.path.exists(os.path.join(companion_root, "broken")),
                  "AppleDouble companion requires valid resource entry bounds")
    for error, message in ((subprocess.TimeoutExpired("unar", 120), "too long"),
                           (FileNotFoundError(), "Install unar")):
        with patch("subprocess.run", side_effect=error), patch("sys.stderr", new_callable=io.StringIO) as stderr:
            try:
                namespace["sit_process"](["unar"], subprocess.DEVNULL, 1024)
                check(False, "StuffIt decoder failure should exit")
            except SystemExit as exit:
                check(exit.code == 1 and message in stderr.getvalue(),
                      f"StuffIt decoder errors are bounded and actionable: {message}")

    check(not [n for n in os.listdir(d) if n.startswith(".expanding-")],
          "no half-made folders are left behind")

print("FAILED" if fails else "all passed")
sys.exit(1 if fails else 0)
