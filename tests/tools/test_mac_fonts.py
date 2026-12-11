import json
import os
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hfs_fixture import make_hfs_font_image

tool = sys.argv[1]


def segments(data):
    out = []
    pos = 0
    while pos < len(data):
        assert data[pos] == 0x80, "a PFB segment starts with 0x80"
        kind = data[pos + 1]
        if kind == 3:
            out.append((3, b""))
            break
        length = struct.unpack("<I", data[pos + 2:pos + 6])[0]
        body = data[pos + 6:pos + 6 + length]
        assert len(body) == length, "a PFB segment has its stated length"
        out.append((kind, body))
        pos += 6 + length
        if kind == 3:
            break
    return out


def main():
    root = tempfile.mkdtemp()
    image = os.path.join(root, "Fonts.dsk")
    with open(image, "wb") as stream:
        stream.write(make_hfs_font_image())
    cache = os.path.join(root, "cache")
    result = subprocess.run([sys.executable, tool, "--image", image, "--cache", cache,
                             "--quiet"], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    with open(os.path.join(cache, "manifest.json")) as stream:
        manifest = json.load(stream)
    assert manifest["volume"] == "Test Fonts", manifest["volume"]
    assert manifest["font_count"] == 1, manifest
    assert manifest["family_count"] == 1, manifest
    assert manifest["bitmap_count"] == 1, "the unlinked leaf's bitmap font is counted"
    assert manifest["unreadable_count"] == 0, manifest["unreadable"]
    font = manifest["fonts"][0]
    assert font["family"] == "Test Family", font
    assert font["style"] == "Regular", font
    assert font["format"] == "Type 1", font
    assert font["file"].endswith(".pfb"), font

    with open(os.path.join(cache, "fonts", font["file"]), "rb") as stream:
        parsed = segments(stream.read())
    assert [kind for kind, _body in parsed] == [1, 2, 1, 3], parsed
    header = parsed[0][1]
    assert header.startswith(b"%!PS-AdobeFont-1.0: TestFont"), header[:40]
    assert b"/FamilyName (Test Family) def" in header, header
    assert b"currentfile eexec" in header, header
    assert parsed[1][1] == bytes(range(64)) * 2, "the binary segment is kept whole"
    assert b"cleartomark" in parsed[2][1], parsed[2][1]
    print("ok    Type 1 POST resources become an installable PFB")


main()
