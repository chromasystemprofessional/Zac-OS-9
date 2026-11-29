#!/usr/bin/env python3
"""The emulators' GPL source tarball is byte-for-byte reproducible.

usage: test_source_tarball.py SOURCE-TARBALL-SH
"""
import os
import subprocess
import sys
import tarfile
import tempfile
import time
from pathlib import Path

script = Path(sys.argv[1])
epoch = "1700000000"

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    tree = root / "macemu-abc123"
    (tree / "SheepShaver").mkdir(parents=True)
    (tree / "README").write_text("macemu\n")
    (tree / "SheepShaver" / "main.cpp").write_text("int main(void) { return 0; }\n")
    old = time.time() - 86400
    os.utime(tree / "README", (old, old))

    def build(name, stamp):
        output = root / name
        subprocess.run(["sh", script, str(tree), stamp, str(output)],
                       check=True)
        return output.read_bytes()

    first = build("one.tar.gz", epoch)
    # A different build time and different file mtimes must not matter.
    os.utime(tree / "README", None)
    second = build("two.tar.gz", epoch)
    assert first == second, "the source tarball changes with the build time"

    third = build("three.tar.gz", "1700000001")
    assert third != first, "the commit timestamp is not used"

    with tarfile.open(root / "one.tar.gz", "r:gz") as archive:
        members = archive.getmembers()
    names = [member.name for member in members]
    assert names == sorted(names), names
    assert names[0] == "macemu-abc123", names
    assert all(member.mtime == int(epoch) for member in members)
    assert all((member.uid, member.gid) == (0, 0) for member in members)

    header = first[:10]
    assert header[:2] == b"\x1f\x8b", header
    assert header[4:8] == b"\0\0\0\0", "gzip header has a timestamp"
    assert not header[3] & 0x08, "gzip header has a file name"

print("ok    the emulator source tarball is reproducible")
