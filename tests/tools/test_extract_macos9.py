import importlib.util
import json
import os
import struct
import subprocess
import sys
import tempfile

# Load the tool as a module to test parse_resource_fork directly.
spec = importlib.util.spec_from_file_location("extract", sys.argv[1])
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)


def build_resource_fork(resources):
    """Build a valid resource fork from [(type, id, body)].

    Header (data_off, map_off, data_len, map_len), then the data section
    (each resource prefixed by a 4-byte length), then the resource map whose
    reference entries carry each resource's real data offset."""
    data_offset = 256
    data = b""
    offsets = []
    for rtype, res_id, body in resources:
        offsets.append((rtype, res_id, len(data)))
        data += struct.pack(">I", len(body)) + body

    from collections import OrderedDict
    type_counts = OrderedDict()
    for rtype, res_id, body in resources:
        type_counts.setdefault(rtype, 0)
        type_counts[rtype] += 1

    # Type list: num types, then per type: type(4), num-1(2), ref-list offset(2)
    # (offset relative to the start of the type list).
    header_size = 2 + 8 * len(type_counts)
    cursor = header_size
    type_list = struct.pack(">H", len(type_counts) - 1)
    for rtype, count in type_counts.items():
        type_list += struct.pack(">4sHH", rtype, count - 1, cursor)
        cursor += 12 * count

    # Reference lists (no leading count: each is `count` 12-byte entries).
    for rtype, count in type_counts.items():
        for rt, rid, off in offsets:
            if rt != rtype:
                continue
            type_list += struct.pack(">h", rid)
            type_list += struct.pack(">H", 0xFFFF)  # no name
            type_list += bytes([0])                 # attributes
            type_list += struct.pack(">I", off)[1:] # 3-byte data offset
            type_list += struct.pack(">I", 0)       # reserved

    map_size = 28 + len(type_list)
    name_list_offset = 28 + len(type_list)
    map_header = struct.pack(">IIII", data_offset, data_offset + len(data), len(data), map_size)
    map_info = struct.pack(">IHH", 0, 0, 0)       # next map, file ref, attrs
    map_ = map_header + map_info + struct.pack(">HH", 28, name_list_offset) + type_list

    return struct.pack(">IIII", data_offset, data_offset + len(data), len(data), map_size) \
        + b"\x00" * (data_offset - 16) + data + map_


def test_parse():
    fork = build_resource_fork([(b"ICN#", 128, b"\x01\x02\x03")])
    items = tool.parse_resource_fork(fork)
    assert len(items) == 1, f"expected 1 resource, got {len(items)}"
    assert items[0][0] == b"ICN#", "type mismatch"
    assert items[0][2] == b"\x01\x02\x03", "body mismatch"
    print("ok    synthetic resource fork parsed")


def test_end_to_end():
    src = tempfile.mkdtemp()
    with open(os.path.join(src, "a.png"), "wb") as f:
        f.write(b"png")
    # Build a resource fork and save as a file
    fork = build_resource_fork([
        (b"icns", 128, b"iconbytes"),
        (b"thme", 1, b"thmedata"),
        (b"tdat", 128, b"textdata"),
        (b"icm#", 128, b"iconmask"),
        (b"acur", 128, b"animatedcursor"),
    ])
    with open(os.path.join(src, "Finder"), "wb") as f:
        f.write(fork)
    out = tempfile.mkdtemp() + "/theme"
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--source", src, "--output", out, "--name", "T"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert os.path.isfile(os.path.join(out, "theme.conf"))
    assert os.path.isfile(os.path.join(out, "icons", "a.png"))
    assert any(fn.startswith("icns_") for fn in os.listdir(os.path.join(out, "icons"))), \
        "resource-fork icon extracted"
    thme_files = [fn for fn in os.listdir(os.path.join(out, "theme")) if fn.startswith("thme_")]
    assert thme_files, "resource-fork theme extracted"
    with open(os.path.join(out, "theme", thme_files[0]), "rb") as f:
        assert f.read() == b"thmedata", "theme body is the full resource"
    for folder, prefix, body in (("theme", "tdat_", b"textdata"),
                                 ("icons", "icm#_", b"iconmask"),
                                 ("cursors", "acur_", b"animatedcursor")):
        files = [fn for fn in os.listdir(os.path.join(out, folder)) if fn.startswith(prefix)]
        assert files, (folder, prefix)
        with open(os.path.join(out, folder, files[0]), "rb") as f:
            assert f.read() == body, prefix
    print("ok    end-to-end bundle build")


def test_sound_set_from_theme_file():
    # A theme or Kaleidoscope scheme can carry interface sounds: the
    # WindowShade pair has documented snd IDs, and a full set names its
    # events with sdid. They become a Sound Sets folder and are not copied
    # again as alert sounds; an snd with no event identity stays an alert.
    def snd(samples=b"\x80\x40\xc0\x80"):
        head = struct.pack(">HHHI", 1, 1, 5, 0) + struct.pack(">H", 1)
        head += struct.pack(">HHI", 0x8051, 0, len(head) + 8)
        header = struct.pack(">IIIII", 0, len(samples), 22050 << 16, 0, 0) + struct.pack(">BB", 0, 60)
        return head + header + samples

    fork = build_resource_fork([
        (b"icns", 128, b"iconbytes"),
        (b"thme", 1, b"thmedata"),
        (b"snd ", 42, snd()),
        (b"sdid", 42, b"btnp#Press#ui#Button press"),
        (b"snd ", -14336, snd()),
        (b"snd ", -14335, snd()),
        (b"snd ", 43, snd()),
    ])
    with tempfile.TemporaryDirectory() as src:
        path = os.path.join(src, "Scheme")
        with open(path, "wb") as f:
            f.write(fork)
        out = os.path.join(src, "out")
        env = dict(os.environ)
        env["HOME"] = src
        env.pop("ZACOS9_CLASSIC_DIR", None)
        r = subprocess.run([sys.executable, sys.argv[1], "--file", path,
                            "--output", out, "--name", "Scheme"], env=env,
                           capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        with open(os.path.join(out, "soundset", "theme.json")) as f:
            manifest = json.load(f)
        assert manifest["name"] == "Scheme Sounds", manifest
        assert manifest["events"] == {
            "button-click": "button-click.wav",
            "window-collapse": "window-collapse.wav",
            "window-expand": "window-expand.wav",
        }, manifest
        for name in manifest["events"].values():
            with open(os.path.join(out, "soundset", name), "rb") as f:
                assert f.read(4) == b"RIFF", name
        # The set's sounds are not alert sounds; the unclaimed one still is.
        alert_sounds = sorted(name for name in os.listdir(os.path.join(out, "sounds"))
                              if name.endswith(".wav"))
        assert len(alert_sounds) == 1, alert_sounds
    print("ok    a theme's own sounds become a Sound Sets set")


def build_scen(items):
    """Build a flattened Appearance collection from [(tag, value_bytes)]."""
    import struct as _s
    header = _s.pack(">III", 0x00010000, 0x40000000, len(items))
    headers = b""
    pool = b""
    offs = []
    for tag, value in items:
        offs.append(len(pool))
        headers += _s.pack(">4sIII", tag, 0, 0x40000000, len(pool))
        pool += value
    return header + headers + _s.pack(">I", len(pool)) + pool


def test_scen_patt_epic():
    # scen with a patt blob (desktop pattern), an epic id and a dpnm name.
    import struct as _s
    patt = bytes(28)  # type-1 header stub; decode failure is fine, capture matters
    scen = build_scen([(b"patt", patt), (b"epic", _s.pack(">h", 2011)),
                       (b"dpnm", bytes((5,)) + b"Beach"),
                       (b"sndt", bytes((5,)) + b"Waves")])
    # A minimal version-1 BitsRect PICT (kept: not epic, not splash;
    # at 200x160 it also clears the icon-sized-PICT filter).
    pict = (_s.pack(">H", 0) + _s.pack(">hhhh", 0, 0, 160, 200) + b"\x11\x01" + bytes((0x90,))
            + _s.pack(">H", 25) + _s.pack(">hhhh", 0, 0, 160, 200)
            + _s.pack(">hhhh", 0, 0, 160, 200) * 2 + _s.pack(">H", 0)
            + b"\x00" * (25 * 160) + b"\xff")
    fork = build_resource_fork([(b"scen", 128, scen), (b"PICT", 2011, b"preview"),
                                (b"PICT", 128, b"splash"), (b"PICT", 129, pict)])
    with tempfile.TemporaryDirectory() as src:
        path = os.path.join(src, "T")
        with open(path, "wb") as f:
            f.write(fork)
        out = os.path.join(src, "out")
        r = subprocess.run([sys.executable, sys.argv[1], "--file", path,
                            "--output", out, "--name", "T"],
                           capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        # epic 2011 and splash 128 are skipped; other PICTs are kept.
        walls = os.listdir(os.path.join(out, "wallpapers"))
        assert not any("2011" in w or w == "picture-128.png" for w in walls), walls
        assert any("129" in w for w in walls), walls
        with open(os.path.join(out, "theme.conf")) as f:
            conf = f.read()
        assert "desktop-picture=Beach" in conf, conf
        assert "sound-set=Waves" in conf, conf
    print("ok    scen patt, epic exclusion and dpnm captured")


def test_chrome_slots():
    assert tool.chrome_slot("document window top") == "document-top"
    assert tool.chrome_slot("Document Window Top Inactive") == "document-top-inactive"
    assert tool.chrome_slot("WINDOW TITLE") == "document-top"
    assert tool.chrome_slot("Modal Bottom") == "modal-bottom"
    assert tool.chrome_slot("document window tab center") == "popup-tab"
    assert tool.chrome_slot("horz thumb grippy") is None
    assert tool.chrome_slot("Menu Bar Pressed") is None
    assert tool.chrome_slot("Menu background") == "menu-background"
    assert tool.chrome_slot("Menu Highlight") == "menu-highlight"
    assert tool.chrome_slot("Horz Thumb Stretch") == "scroll-thumb-horz-stretch"
    assert tool.chrome_slot("V Scroll Track") == "scroll-track-vert"
    assert tool.chrome_slot("Progress Bar Innards Active") == "progress-fill"
    assert tool.chrome_slot("Button Pressed") == "button-pressed"
    print("ok    chrome slot mapping")


def test_clut_positional():
    import importlib.util as _iu
    spec = _iu.spec_from_file_location("macicons", os.path.join(os.path.dirname(sys.argv[1]), "macicons.py"))
    mi = _iu.module_from_spec(spec); spec.loader.exec_module(mi)
    # System-file colour tables leave the ctEntry index 0 and use order.
    lookup = mi.clut_lookup([(0, (255, 0, 0)), (0, (0, 255, 0)), (0, (0, 0, 255))])
    assert lookup == [(255, 0, 0), (0, 255, 0), (0, 0, 255)], lookup
    print("ok    positional clut lookup")


def test_wctb():
    w = struct.pack(">6sH", b"\x00" * 6, 1) + struct.pack(">HHHH", 1, 0xFFFF, 0xCCCC, 0x9999) \
        + struct.pack(">HHHH", 7, 0xEEEE, 0xEEEE, 0xEEEE)
    out = tool.decode_wctb(w)
    assert out["window-frame"] == "ffcc99", out
    assert out["window-titlebar-light"] == "eeeeee", out
    print("ok    window colour table decoded")


def test_cicn():
    import importlib.util as _iu
    spec = _iu.spec_from_file_location("macicons", os.path.join(os.path.dirname(sys.argv[1]), "macicons.py"))
    mi = _iu.module_from_spec(spec); spec.loader.exec_module(mi)
    # 16x16 4-bit icon: PixMap + mask BitMap + bitmap BitMap + 4-byte handle
    # + mask data + bitmap data + ctab + pixel data.
    pixmap = struct.pack(">IHhhhhHHIIIHHHHIII", 0, 0x8008, 0, 0, 16, 16,
                         0, 0, 0, 72 << 16, 72 << 16, 0, 4, 1, 4, 0, 0, 0)
    bit_hdr = struct.pack(">IHhhhh", 0, 2, 0, 0, 16, 16)  # 1-bit BitMap, 2 bytes/row
    handle = struct.pack(">I", 0)
    mask = b"\xff" * 32            # 2 bytes/row * 16, all opaque
    bitmap = b"\x00" * 32          # 1-bit B&W copy, skipped by decoder
    ctab = struct.pack(">IHH", 0, 0, 1) + struct.pack(">HHHH", 0, 0, 0, 0) \
        + struct.pack(">HHHH", 1, 0xFFFF, 0xFFFF, 0xFFFF)
    pixel = b"\x11" * 128          # index 1 (white)
    rows = mi.decode_cicn(pixmap + bit_hdr + bit_hdr + handle + mask + bitmap + ctab + pixel)
    assert len(rows) == 16 and len(rows[0]) == 16, "16x16 rows"
    assert rows[0][0] == (255, 255, 255, 255), rows[0][0]
    print("ok    cicn decoded")


def test_pointers():
    import importlib.util as _iu
    import tempfile as _tf
    spec = _iu.spec_from_file_location("macicons", os.path.join(os.path.dirname(sys.argv[1]), "macicons.py"))
    mi = _iu.module_from_spec(spec); spec.loader.exec_module(mi)
    # A 'CURS': 16 rows of data, 16 rows of mask, hot spot (v, h) = (3, 5).
    # Pixel 0 is black (data and mask), pixel 1 is white (mask only).
    curs = bytearray(68)
    curs[0] = 0x80
    curs[32] = 0xC0
    struct.pack_into(">hh", curs, 64, 3, 5)
    rows, hot = mi.decode_curs(bytes(curs))
    assert hot == (5, 3), hot
    assert rows[0][0] == (0, 0, 0, 255), rows[0][0]
    assert rows[0][1] == (255, 255, 255, 255), rows[0][1]
    assert rows[0][2][3] == 0, "unmasked pixel is transparent"
    # A 'crsr' (16x16, 4-bit, embedded two-entry colour table): all pixels index 1, white.
    crsr = bytearray(298)
    struct.pack_into(">HII", crsr, 0, 0x8001, 96, 170)
    struct.pack_into(">IHhhhhHHIIIHHHHIII", crsr, 96, 0, 0x8008, 0, 0, 16, 16,
                     0, 0, 0, 72 << 16, 72 << 16, 0, 4, 1, 4, 0, 0, 0)
    struct.pack_into(">IHH", crsr, 146, 0, 0, 1)
    struct.pack_into(">HHHH", crsr, 154, 0, 0, 0, 0)
    struct.pack_into(">HHHH", crsr, 162, 1, 0xFFFF, 0xFFFF, 0xFFFF)
    crsr[170:298] = b"\x11" * 128
    struct.pack_into(">hh", crsr, 84, 3, 5)
    theme_raw = {"crsr": {128: bytes(crsr)}}
    system_raw = {"CURS": {i: bytes(curs) for i in range(-20721, -20714)}}
    with _tf.TemporaryDirectory() as out:
        assert tool.write_pointers(theme_raw, {}, system_raw, {}, out)
        cursors = os.path.join(out, "cursors")
        with open(os.path.join(cursors, "watch"), "rb") as f:
            blob = f.read()
        assert blob[:4] == b"Xcur"
        assert struct.unpack("<I", blob[12:16])[0] == 7 * 3, "7 frames at 16, 32 and 48 px"
        assert os.path.isfile(os.path.join(cursors, "wait"))
        assert os.path.isfile(os.path.join(cursors, "default")), "arrow from the theme's crsr 128"
        assert not os.path.exists(os.path.join(cursors, "left_side")), "no CURS -20852 supplied"
        with open(os.path.join(out, "index.theme")) as f:
            assert "Inherits=ZacOS9" in f.read()
    with _tf.TemporaryDirectory() as out:
        assert not tool.write_pointers({}, {}, {}, {}, out), "no pointers"
    print("ok    pointers written")


def test_system_sounds():
    import wave
    # A format 1 snd: one buffer command, a standard header, then 4 samples.
    head = struct.pack(">HHHI", 1, 1, 5, 0) + struct.pack(">H", 1)
    head += struct.pack(">HHI", 0x8051, 0, len(head) + 8)
    header = struct.pack(">IIIII", 0, 4, 22050 << 16, 0, 0) + struct.pack(">BB", 0, 60)
    snd = head + header + bytes((128, 200, 56, 128))
    with tempfile.TemporaryDirectory() as out:
        os.makedirs(os.path.join(out, "sounds"))
        tool.write_system_sounds({"snd ": {2: snd, 1: snd}}, out)
        names = sorted(os.listdir(os.path.join(out, "sounds")))
        assert names == ["system-sound-1.wav", "system-sound-2.wav"], names
        with wave.open(os.path.join(out, "sounds", "system-sound-1.wav")) as reader:
            assert reader.getnframes() == 4 and reader.getsampwidth() == 1
    print("ok    system sounds written")


def test_apple_menu():
    # A 16x16 8-bit icon whose every pixel is index 1, and a 256-entry palette.
    palette = [(i, (i, 0, 0)) for i in range(256)]
    with tempfile.TemporaryDirectory() as out:
        tool.write_apple_menu({b"ics8": [bytes([1]) * 256]}, [(9, palette)], out)
        path = os.path.join(out, "apple-menu.png")
        assert os.path.isfile(path), "apple-menu.png written"
        with open(path, "rb") as f:
            head = f.read(24)
        assert struct.unpack(">II", head[16:24]) == (16, 16)
    print("ok    apple menu icon written")


def test_standard_icon_ids():
    # Apple's Icons.h: kGenericHardDiskIconResource -3995 and
    # kGenericFileServerIconResource -3972. -3970 is the Suitcase.
    # -3995 is only the flat generic disk; the Finder's desktop drive is
    # family 29010 and wins when the theme supplies no disk art.
    kinds = {kind: rid for kind, _rtype, rid in tool.THEME_ICON_MAP}
    assert kinds["disk"] == -3995, "the theme's own hard disk is -3995"
    assert kinds["network-disk"] == -3972, "the file server is Apple's standard icon"
    print("ok    hard disk and file server use Apple's standard icon ids")


def test_apple_menu_reads_icon_suite():
    # A Mac OS 9 theme ships its Apple menu icon as an icon suite (icns);
    # the collector must keep it so the theme's own Apple wins.
    path = tempfile.mkdtemp() + "/Focus"
    with open(path, "wb") as f:
        f.write(build_resource_fork([(b"icns", -16386, b"\x00" * 32)]))
    apple, icons, cursors, cluts = {}, {}, {}, []
    tool.collect_helper_fork(path, cluts, apple, icons, cursors)
    assert apple.get(b"icns"), "a theme's Apple icon suite is collected"
    print("ok    the Apple menu reads a theme's icon suite")


def test_wallpaper_size_filter():
    def pict_resource(w, h):
        # A version-1 BitsRect PICT the decoder accepts (main's fixture
        # shape): frame, version opcode, rowbytes, bitmap/src/dst rects,
        # zero pixel rows, end opcode.
        import struct as _s
        rowbytes = (w + 7) // 8
        return (_s.pack(">H", 0) + _s.pack(">hhhh", 0, 0, h, w) + b"\x11\x01" + bytes((0x90,))
                + _s.pack(">H", rowbytes) + _s.pack(">hhhh", 0, 0, h, w)
                + _s.pack(">hhhh", 0, 0, h, w) * 2 + _s.pack(">H", 0)
                + b"\x00" * (rowbytes * h) + b"\xff")

    out = tempfile.mkdtemp() + "/theme"
    for sub in ("wallpapers", "patterns", "sounds"):
        os.makedirs(os.path.join(out, sub))
    tool.write_assets({"pict": [(1, pict_resource(32, 32)), (2, pict_resource(640, 480))]}, set(), out)
    pics = os.listdir(os.path.join(out, "wallpapers"))
    assert len(pics) == 1, f"icon-sized PICT must not become a wallpaper: {pics}"
    print("ok    icon-sized PICTs are not wallpapers")


def test_scen():
    data = build_scen([
        (b"name", b"\x0bConvergence"),
        (b"coll", b"\x00"),
        (b"smoo", b"\x01"),
        (b"vfsz", struct.pack(">h", 10)),
        (b"smos", struct.pack(">H", 12)),
        (b"hcol", struct.pack(">HHH", 0x9999, 0xCCCC, 0xFFFF)),
        (b"sbar", struct.pack(">H", 1)),
        (b"sbth", struct.pack(">H", 0)),
    ])
    tags = tool.decode_scen_collection(data)
    assert tags["name"] == "Convergence", tags
    assert tags["coll"] is False, tags
    assert tags["smoo"] is True, tags
    assert tags["vfsz"] == 10, tags
    assert tags["smos"] == 12, tags
    assert tags["hcol"] == (0x9999, 0xCCCC, 0xFFFF), tags
    assert tags["sbar"] == 1, tags
    assert tags["sbth"] == 0, tags
    print("ok    scen collection decoded")


def test_theme_icons_share_system_palette():
    # The gray-ramp rule is gone: every icon decodes through the standard
    # Mac tables, so a photo-sized clut cannot change its colours.
    photo = [(i, (i, 255 - i, 128)) for i in range(256)]
    gray = [(i, (10, 10, 10)) for i in range(8)]
    assert tool.macicons.resolve_palette([(9, photo)])[42][1] == (204, 204, 255), \
        "the standard table gives the folder fill whatever clut is nearby"
    print("ok    icons share the standard System palette")


def test_theme_art_writes_no_boot():
    gray = [(i, (i * 8, i * 8, i * 8)) for i in range(8)]
    out = tempfile.mkdtemp() + "/theme"
    os.makedirs(out)
    tool.write_theme_art({b"icl8": [b"\x00" * 1024], b"ICN#": [b"\x00" * 256]},
                         None, [(5, gray)], out)
    assert os.path.isfile(os.path.join(out, "menu-icon.png")), "menu icon written"
    boot = os.path.join(out, "boot")
    assert not os.path.isdir(boot) or not os.listdir(boot), \
        "the theme file icon must not stand in for boot art"
    print("ok    theme icon is not cloned into boot art")


def _gray_clut_body(n=8):
    out = struct.pack(">IHH", 0, 0, n - 1)
    for i in range(n):
        out += struct.pack(">HHHH", i, i * 257, i * 257, i * 257)
    return out


def _png_size(path):
    with open(path, "rb") as f:
        head = f.read(26)
    assert head[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    w, h = struct.unpack(">II", head[16:24])
    return w, h


def _sfnt_head():
    return struct.pack(">II", 0x00010000, 0) + struct.pack(">I", 0) + \
        struct.pack(">IHH", 0x5F0F3CF5, 0, 2048) + b"\x00" * 16 + \
        struct.pack(">hhhhhhhhh", 0, 0, 0, 0, 0, 8, 2, 0, 0)


def _sfnt_resource(family, subfamily):
    recs, strings, off = b"", b"", 0
    for name_id, text in ((1, family), (2, subfamily)):
        raw = text.encode("utf-16-be")
        recs += struct.pack(">HHHHHH", 3, 1, 0x409, name_id, len(raw), off)
        strings += raw
        off += len(raw)
    name_table = struct.pack(">HHH", 0, 2, 6 + 24) + recs + strings
    head = _sfnt_head()
    tables = [(b"name", name_table), (b"head", head)]
    out = struct.pack(">IHHHH", 0x00010000, len(tables), 0, 0, 0)
    pos = 12 + 16 * len(tables)
    for tag, body in tables:
        out += tag + struct.pack(">III", 0, pos, len(body))
        pos += len(body)
    for _tag, body in tables:
        out += body
    return out


def test_sfnt_to_ttf():
    out = tempfile.mkdtemp() + "/theme"
    for sub in ("wallpapers", "patterns", "sounds", "fonts"):
        os.makedirs(os.path.join(out, sub))
    tool.write_assets({"font": [_sfnt_resource("Charcoal", "Regular"), b"junk"]}, set(), out)
    faces = sorted(os.listdir(os.path.join(out, "fonts")))
    assert faces == ["Charcoal.ttf"], f"sfnt decodes to a named face: {faces}"
    with open(os.path.join(out, "fonts", faces[0]), "rb") as f:
        installed = f.read()
    assert installed[:4] == b"\x00\x01\x00\x00", "the face installs as a font"
    assert tool.macfont.parse_sfnt_names(installed) == ("Charcoal", "Regular")
    print("ok    sfnt resources decode to installable faces")

def _curs_resource(hot=(7, 4)):
    image = b"\xff" * 32
    mask = b"\xff" * 16 + b"\x00" * 16
    return image + mask + struct.pack(">HH", hot[1], hot[0])


def test_cursor_resources_decode():
    out = tempfile.mkdtemp() + "/theme"
    for sub in ("wallpapers", "patterns", "sounds", "fonts", "cursors", "icons"):
        os.makedirs(os.path.join(out, sub))
    tool.write_theme_cursors({(b"CURS", 1): [_curs_resource((7, 4))]}, out)
    assert _png_size(os.path.join(out, "cursors", "xterm-16.png")) == (16, 16)
    import json as _json
    with open(os.path.join(out, "cursors", "cursors.json")) as f:
        meta = _json.load(f)
    assert meta["xterm"]["file"] == "xterm-16.png", meta
    assert meta["xterm"]["hot"] == [7, 4], "hotspot survives the import"
    rows, hot = tool.decode_cursor(_curs_resource((7, 4)))
    assert hot == (7, 4)
    assert rows[0][0][3] == 255 and rows[15][0][3] == 0, "mask clears outside the shape"
    print("ok    cursor resources decode with hotspots and masks")


def test_file_mode_finds_apple_menu():
    # A theme file inside a Mac OS 9 tree: --file mode still picks up the
    # System file's Apple menu icon for apple-menu.png and the menu icon.
    # HOME is pointed at the temp tree so ~/Classic cannot interfere.
    root = tempfile.mkdtemp()
    os.environ["HOME"] = root
    sys_dir = os.path.join(root, "System Folder", ".rsrc")
    os.makedirs(sys_dir)
    theme_dir = os.path.join(root, "System Folder", "Appearance", "Theme Files", ".rsrc")
    os.makedirs(theme_dir)
    apple = build_resource_fork([
        (b"ics8", -16386, b"\x07" * 256),
        (b"ics#", -16386, b"\x00" * 64),
        (b"clut", 9, _gray_clut_body()),
        (b"icl8", -3999, b"\x2a" * 1024),
        (b"ICN#", -3999, b"\x00" * 128 + b"\xff" * 64 + b"\x00" * 64),
        (b"CURS", 1, b"\x00" * 32 + b"\xff" * 16 + b"\x00" * 16 + b"\x00\x07\x00\x04"),
    ])
    with open(os.path.join(sys_dir, "System"), "wb") as f:
        f.write(apple)
    finder = build_resource_fork([
        (b"icl8", 7202, b"\x17" * 1024),
        (b"ICN#", 7202, b"\xff" * 256),
        (b"CURS", 6604, b"\x00" * 32 + b"\xff" * 16 + b"\x00" * 16 + b"\x00\x02\x00\x02"),
    ])
    with open(os.path.join(sys_dir, "Finder"), "wb") as f:
        f.write(finder)
    theme = build_resource_fork([
        (b"icl8", 1024, b"\x00" * 1024),
        (b"ICN#", 1024, b"\x00" * 256),
        (b"clut", 200, _gray_clut_body()),
    ])
    theme_path = os.path.join(theme_dir, "Theme")
    with open(theme_path, "wb") as f:
        f.write(theme)
    assert tool.find_mac_file(theme_path, "System") == os.path.join(sys_dir, "System"), \
        "the System file is found by climbing from the theme file"
    out = tempfile.mkdtemp() + "/theme"
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--file", theme_path, "--output", out, "--name", "T"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert os.path.isfile(os.path.join(out, "apple-menu.png")), "Apple menu icon written"
    assert _png_size(os.path.join(out, "apple-menu.png")) == (16, 16)
    assert _png_size(os.path.join(out, "menu-icon.png")) == (20, 15), \
        "the Zac menu slot shows the Apple icon, not the theme file icon"
    assert _png_size(os.path.join(out, "icons", "folder-32.png")) == (32, 32)
    assert _png_size(os.path.join(out, "icons", "folder-16.png")) == (16, 16)
    assert _png_size(os.path.join(out, "icons", "caution-32.png")) == (32, 32)
    assert _png_size(os.path.join(out, "icons", "caution-16.png")) == (16, 16), \
        "mapped desktop icons decode at both sizes, caution from the Finder file"
    assert _png_size(os.path.join(out, "cursors", "xterm-16.png")) == (16, 16)
    assert _png_size(os.path.join(out, "cursors", "hand2-16.png")) == (16, 16), \
        "mapped pointers decode, hands from the Finder file"
    with open(os.path.join(out, "cursors", "Macintosh", "index.theme")) as _tf:
        index_theme = _tf.read()
    assert "Inherits=ZacOS9" in index_theme, "unmapped cursors fall back to ZacOS9"
    with open(os.path.join(out, "cursors", "Macintosh", "cursors", "xterm"), "rb") as _xf:
        assert _xf.read(4) == b"Xcur", "pointers ship as real Xcursor files"
    # The standard table applies: index 42 is the desktop folder's
    # periwinkle even against a gray clut.
    gray = tool.parse_clut(_gray_clut_body())
    table = dict(tool.macicons.resolve_palette([(9, gray)]))
    assert table[42] == (204, 204, 255), "folder fill is the standard periwinkle"
    # The mask cuts transparency: opaque top rows, clear bottom rows.
    rows = tool.decode_theme_icon({(b"icl8", -3999): [b"\x2a" * 1024],
        (b"ICN#", -3999): [b"\x00" * 128 + b"\xff" * 64 + b"\x00" * 64]},
        tool.macicons.resolve_palette([(9, gray)]), b"icl8", -3999, 32, 1024)
    assert rows[0][0][3] == 255 and rows[31][0][3] == 0, "masks stay transparent"
    print("ok    --file mode finds the System file's Apple menu icon")


def test_file_mode_finds_system_fallback_layouts():
    # A theme file outside the Mac OS 9 tree still finds the System file in
    # every place a copy may land: ~/System Folder, ~/Classic, a direct
    # ._System companion, and a NAME/rsrc fork from Old Dog's Unix volume.
    root = tempfile.mkdtemp()
    old_home = os.environ.get("HOME")
    os.environ["HOME"] = root
    try:
        themes = os.path.join(root, "themes")
        os.makedirs(themes)
        theme_path = os.path.join(themes, "Theme")
        with open(theme_path, "wb") as f:
            f.write(b"theme")
        fork = build_resource_fork([
            (b"ics8", -16386, b"\x07" * 256),
            (b"ics#", -16386, b"\x00" * 64),
        ])
        cases = [
            os.path.join(root, "System Folder", ".rsrc", "System"),
            os.path.join(root, "Classic", "System Folder", "System", "rsrc"),
            os.path.join(root, "Classic", "._System"),
            os.path.join(root, "Classic", "System"),
        ]
        for path in cases:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(fork)
            assert tool.find_mac_file(theme_path, "System") == path, path
            os.remove(path)
        print("ok    --file mode finds System outside the theme's tree")
    finally:
        if old_home is None:
            os.environ.pop("HOME", None)
        else:
            os.environ["HOME"] = old_home


def test_write_theme_pfonts():
    import importlib.util as _iu
    root = os.path.join(os.path.dirname(sys.argv[1]), "fonts", "build_fonts.py")
    spec = _iu.spec_from_file_location("build_fonts", root)
    bf = _iu.module_from_spec(spec)
    spec.loader.exec_module(bf)
    candidates = [
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu-core/DejaVuSans.ttf",
    ]
    ttf = next((p for p in candidates if os.path.isfile(p)), None)
    assert ttf is not None, "DejaVu Sans must be installed (fonts-dejavu-core)"
    out = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out, "fonts"))
    # The theme's own faces (named by its scen collection) rasterize at
    # text sizes, 1x and the fractional scales, into valid .pfont files.
    n = tool.write_theme_pfonts(out, {"lgsf": "DejaVu Sans", "vfnt": "DejaVu Sans"},
        {"DejaVu Sans": ttf})
    assert n == 8, f"system 12/15/18/21 plus views 11/14/17/19: {n}"
    for role, size in (("system", 12), ("system", 15), ("system", 18), ("system", 21),
            ("views", 11), ("views", 14), ("views", 17), ("views", 19)):
        path = os.path.join(out, "fonts", "theme-%s-%d.pfont" % (role, size))
        assert os.path.isfile(path), f"missing {path}"
        font = bf.Font(path)
        assert len(font.glyphs) > 100, f"{path} keeps its glyphs"
    # A theme naming a face it did not bring writes nothing (built-ins hold).
    out2 = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out2, "fonts"))
    assert tool.write_theme_pfonts(out2, {"lgsf": "Charcoal"}, {}) == 0
    assert os.listdir(os.path.join(out2, "fonts")) == []
    # A face that will not rasterize is skipped, not fatal.
    out3 = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out3, "fonts"))
    assert tool.write_theme_pfonts(out3, {"lgsf": "Broken"}, {"Broken": "/no/such.ttf"}) == 0
    assert os.listdir(os.path.join(out3, "fonts")) == []
    print("ok    theme window fonts rasterize from the theme's own faces")


def test_filtered_png_reads():
    import struct as _s
    import zlib as _z
    # A 2x2 RGBA image written with PNG filters (Sub on row 0, Up on row
    # 1): hand-placed art from other tools must read like our own output.
    row0 = [10, 0, 0, 255, 15, 10, 0, 255]
    filt0 = [1] + [row0[0], row0[1], row0[2], row0[3]] + \
        [(row0[4 + i] - row0[i]) & 0xFF for i in range(4)]
    row1 = [10, 20, 0, 255, 10, 20, 0, 255]
    filt1 = [2] + [(row1[i] - row0[i]) & 0xFF for i in range(8)]
    blob = _z.compress(bytes(filt0) + bytes(filt1))
    ihdr = _s.pack(">IIBBBBB", 2, 2, 8, 6, 0, 0, 0)

    def chunk(typ, data):
        out = _s.pack(">I", len(data)) + typ + data
        return out + _s.pack(">I", 0xFFFFFFFF & _z.crc32(typ + data))

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", blob) + \
        chunk(b"IEND", b"")
    path = os.path.join(tempfile.mkdtemp(), "filtered.png")
    with open(path, "wb") as f:
        f.write(png)
    rows = tool._read_png_rgba(path)
    assert rows == [[(10, 0, 0, 255), (15, 10, 0, 255)],
        [(10, 20, 0, 255), (10, 20, 0, 255)]], rows
    print("ok    filtered PNGs (hand-placed art) read correctly")


def _red_clut():
    # A gray-headed icon palette whose index 1 is red: the theme's own.
    out = struct.pack(">IHH", 0, 0, 1)
    out += struct.pack(">HHHH", 0, 5, 5, 5)
    out += struct.pack(">HHHH", 1, 0xC800, 0x1000, 0x1000)
    return out


def test_theme_own_icons_win():
    # A dropped theme file carrying its own desktop art: the bundle uses
    # its art, not the System file's — but renders it through the System
    # palette, the table icons display through (a scheme's own tables
    # describe its chrome; Aqua's folder decoded brown through its own).
    root = tempfile.mkdtemp()
    os.environ["HOME"] = root
    sys_dir = os.path.join(root, "Classic", "System Folder", ".rsrc")
    os.makedirs(sys_dir)
    gray256 = struct.pack(">IHH", 0, 0, 255)
    for i in range(256):
        gray256 += struct.pack(">HHHH", i, i * 257, i * 257, i * 257)
    system = build_resource_fork([
        (b"icl8", -3999, b"\x09" * 1024),
        (b"ICN#", -3999, b"\xff" * 256),
        (b"clut", 9, gray256),
    ])
    with open(os.path.join(sys_dir, "System"), "wb") as f:
        f.write(system)
    red = b"\x01" * 1024
    theme = build_resource_fork([
        (b"icl8", -3999, red),
        (b"ICN#", -3999, b"\xff" * 256),
        (b"clut", 800, _red_clut()),
    ])
    theme_path = os.path.join(root, "Theme")
    with open(theme_path, "wb") as f:
        f.write(theme)
    out = tempfile.mkdtemp() + "/theme"
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--file", theme_path, "--output", out, "--name", "T"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    folder = os.path.join(out, "icons", "folder-32.png")
    assert os.path.isfile(folder), "the theme's own folder decodes"
    with open(folder, "rb") as f:
        head = f.read(26)
    w, h = struct.unpack(">II", head[16:24])
    assert (w, h) == (32, 32)
    # Palette check: the theme's ink (index 1) renders through the
    # standard Mac 256-colour table (255, 255, 204), not the theme file's
    # red nor the System file's decoy gray clut.
    import zlib as _z
    with open(folder, "rb") as f:
        blob = f.read()
    pos, raw = 8, b""
    while pos + 8 <= len(blob):
        (length,) = struct.unpack(">I", blob[pos:pos + 4])
        typ = blob[pos + 4:pos + 8]
        if typ == b"IDAT":
            raw += blob[pos + 8:pos + 8 + length]
        pos += 12 + length
    px = _z.decompress(raw)
    # First row: filter byte + 32 RGBA pixels; all ink is index 1.
    assert px[1:5] == bytes((255, 255, 204, 255)), px[1:9].hex()
    print("ok    a theme file's own icons win, via the standard palette")


def test_write_unique_reuses_identical():
    out = tempfile.mkdtemp()
    first = tool.write_unique(out, "a.bin", b"same")
    again = tool.write_unique(out, "a.bin", b"same")
    assert first == again, "re-importing identical bytes reuses the file"
    assert os.listdir(out) == ["a.bin"], os.listdir(out)
    other = tool.write_unique(out, "a.bin", b"different")
    assert other != first and os.path.isfile(other), "different bytes still uniquify"
    print("ok    re-imports reuse identical files instead of duplicating")


def _tinted_clut_body():
    # An 8-entry table that starts gray but runs blue: the old
    # auto-colour rule picked it and dyed the chrome blue.
    out = struct.pack(">IHH", 0, 0, 7)
    for i, (r, g, b) in enumerate([(238, 238, 238), (204, 204, 255), (153, 153, 255),
            (102, 102, 204), (51, 51, 153), (0, 0, 136), (0, 0, 85), (0, 0, 0)]):
        out += struct.pack(">HHHH", i, r * 257, g * 257, b * 257)
    return out


def _platinum_clut_body():
    # A true 8-entry gray ramp in Platinum tones.
    out = struct.pack(">IHH", 0, 0, 7)
    for i, v in enumerate([0xEE, 0xCC, 0xAA, 0x77, 0x55, 0x33, 0x11, 0x00]):
        out += struct.pack(">HHHH", i, v * 257, v * 257, v * 257)
    return out


def _theme_with_cluts():
    root = tempfile.mkdtemp()
    # Tinted first (old code picked it), true gray second.
    fork = build_resource_fork([
        (b"icl8", -3999, b"\x00" * 1024),
        (b"ICN#", -3999, b"\xff" * 256),
        (b"clut", 208, _tinted_clut_body()),
        (b"clut", 216, _platinum_clut_body()),
    ])
    path = os.path.join(root, "Theme")
    with open(path, "wb") as f:
        f.write(fork)
    return path


def test_auto_colours_need_true_gray():
    # A tinted ramp listed first must not dye the window chrome: only a
    # real gray ramp sets it, else the built-in platinum grays show.
    out = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out, "icons"))
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--file", _theme_with_cluts(),
         "--output", out, "--name", "T", "--auto-colours"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    conf = {}
    with open(os.path.join(out, "theme.conf")) as f:
        for line in f:
            if "=" in line:
                k, v = line.strip().split("=", 1)
                conf[k] = v
    assert conf.get("title-stripe-dark") == "777777", conf
    assert conf.get("frame-dark") == "aaaaaa", conf
    assert conf.get("frame-face") == "cccccc", conf
    # Without any true gray ramp the chrome keys stay out entirely.
    out2 = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out2, "icons"))
    blue_only = build_resource_fork([
        (b"icl8", -3999, b"\x00" * 1024),
        (b"ICN#", -3999, b"\xff" * 256),
        (b"clut", 208, _tinted_clut_body()),
    ])
    theme2 = os.path.join(tempfile.mkdtemp(), "Theme")
    with open(theme2, "wb") as f:
        f.write(blue_only)
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--file", theme2,
         "--output", out2, "--name", "T2", "--auto-colours"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    with open(os.path.join(out2, "theme.conf")) as f:
        body = f.read()
    assert "title-stripe-dark" not in body, body
    assert "frame-face" not in body, body
    print("ok    auto colours need a true gray ramp")


def _ppat_body():
    # Minimal 8x8 8-bit ppat: checkerboard of black and white.
    import struct as _s
    pixmap = _s.pack(">H4HHHI", 0x8008, 0, 0, 8, 8, 0, 0, 0)
    pixmap += _s.pack(">IIHHHHIII", 0x00480000, 0x00480000, 0, 8, 1, 8, 0, 142, 0)
    assert len(pixmap) == 46
    pixels = bytes((x + y) % 2 for y in range(8) for x in range(8))
    clut = _s.pack(">IHH", 0, 0, 1) + _s.pack(">HHHH", 0, 0, 0, 0) + \
        _s.pack(">HHHH", 1, 0xFFFF, 0xFFFF, 0xFFFF)
    assert len(clut) == 8 + 16
    return _s.pack(">H", 1) + _s.pack(">I", 28) + _s.pack(">I", 78) + b"\x00" * 10 + \
        b"\x00" * 8 + b"\x00" * 4 + pixmap + pixels + clut


def test_pattern_chrome_approximates():
    # Without a true gray ramp the chrome comes from the theme's own
    # desktop tile (here a black/white checkerboard, average 0x7F):
    # explicit flags still win over it.
    root = tempfile.mkdtemp()
    fork = build_resource_fork([
        (b"icl8", -3999, b"\x00" * 1024),
        (b"ICN#", -3999, b"\xff" * 256),
        (b"clut", 208, _tinted_clut_body()),
        (b"ppat", 1000, _ppat_body()),
    ])
    path = os.path.join(root, "Theme")
    with open(path, "wb") as f:
        f.write(fork)
    out = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out, "icons"))
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--file", path,
         "--output", out, "--name", "T", "--auto-colours"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    conf = {}
    with open(os.path.join(out, "theme.conf")) as f:
        for line in f:
            if "=" in line:
                k, v = line.strip().split("=", 1)
                conf[k] = v
    # Checkerboard average 0x7F lightened halfway: 0xBF.
    assert conf.get("title-base") == "bfbfbf", conf
    assert conf.get("frame-face") == "9f9f9f", conf
    out2 = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out2, "icons"))
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--file", path,
         "--output", out2, "--name", "T2", "--auto-colours",
         "--title-base", "FF0000", "--frame-face", "00FF00"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    conf2 = {}
    with open(os.path.join(out2, "theme.conf")) as f:
        for line in f:
            if "=" in line:
                k, v = line.strip().split("=", 1)
                conf2[k] = v
    assert conf2.get("title-base") == "FF0000", conf2
    assert conf2.get("frame-face") == "00FF00", conf2
    print("ok    desktop tile approximates missing chrome, flags win")


def test_fonts_dir_follows_system_folder():
    # Older installs keep a bare System file in ~/Classic/System while the
    # Fonts folder is in ~/Classic/System Folder. The extractor must find
    # it there instead of leaving the theme without its own faces.
    old_home = os.environ.get("HOME")
    root = tempfile.mkdtemp()
    os.environ["HOME"] = root
    try:
        os.makedirs(os.path.join(root, "Classic", "System"))
        os.makedirs(os.path.join(root, "Classic", "System Folder", "Fonts"))
        system = os.path.join(root, "Classic", "System", "._System")
        with open(system, "wb") as f:
            f.write(b"\x00" * 16)
        fonts = tool.fonts_dir_for(system)
        assert fonts == os.path.join(root, "Classic", "System Folder", "Fonts"), fonts
    finally:
        if old_home is None:
            os.environ.pop("HOME", None)
        else:
            os.environ["HOME"] = old_home
    print("ok    a bare System file still finds the System Folder's Fonts")


def test_file_mode_uses_explicit_fonts_without_pillow():
    # --fonts feeds both the installable faces and the scaled pfonts. A
    # missing Pillow must skip rasterising, not abort the import and leave
    # a half-written bundle. The TTF still installs either way.
    root = tempfile.mkdtemp()
    fonts = os.path.join(root, "Fonts")
    os.makedirs(os.path.join(fonts, ".rsrc"))
    with open(os.path.join(fonts, ".rsrc", "Charcoal"), "wb") as f:
        f.write(build_resource_fork([(b"sfnt", 1, _sfnt_resource("Charcoal", "Regular"))]))
    scen = build_scen([
        (b"lgsf", bytes((8,)) + b"Charcoal"),
        (b"vfnt", bytes((6,)) + b"Geneva"),
        (b"vfsz", struct.pack(">h", 10)),
    ])
    theme = build_resource_fork([(b"scen", 2000, scen), (b"icl8", 1024, b"\x00" * 1024)])
    theme_path = os.path.join(root, "Theme")
    with open(theme_path, "wb") as f:
        f.write(theme)
    out = os.path.join(root, "out")
    r = subprocess.run([sys.executable, sys.argv[1], "--file", theme_path,
                        "--output", out, "--name", "T", "--fonts", fonts],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert os.path.isfile(os.path.join(out, "theme.conf")), "the bundle is completed"
    assert os.path.isfile(os.path.join(out, "fonts", "Charcoal.ttf")), \
        "the explicitly named Fonts folder is collected"
    print("ok    --fonts is collected and a missing Pillow does not abort")


def test_theme_system_folder():
    # The System Folder's own icon family (-3983) rides along like the
    # other mapped desktop icons.
    root = tempfile.mkdtemp()
    os.environ["HOME"] = root
    red = b"\x01" * 1024
    theme = build_resource_fork([
        (b"icl8", -3983, red),
        (b"ICN#", -3983, b"\xff" * 256),
        (b"clut", 800, _red_clut()),
    ])
    theme_path = os.path.join(root, "Theme")
    with open(theme_path, "wb") as f:
        f.write(theme)
    out = tempfile.mkdtemp() + "/theme"
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--file", theme_path, "--output", out, "--name", "T"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    folder = os.path.join(out, "icons", "system-folder-32.png")
    assert os.path.isfile(folder), "the theme's own System Folder decodes"
    import zlib as _z
    with open(folder, "rb") as f:
        blob = f.read()
    pos, raw = 8, b""
    while pos + 8 <= len(blob):
        (length,) = struct.unpack(">I", blob[pos:pos + 4])
        if blob[pos + 4:pos + 8] == b"IDAT":
            raw += blob[pos + 8:pos + 8 + length]
        pos += 12 + length
    px = _z.decompress(raw)
    assert px[1:5] == bytes((255, 255, 204, 255)), px[1:9].hex()
    print("ok    the System Folder's own icon maps like the rest")


def _icns_rgb_icon(rgb, size=32):
    """A 24-bit icon suite with one solid colour, for the System Resources
    path: the il32 channel data is RLE, eight literal runs per channel."""
    runs = (size * size) // 128
    payload = b""
    for value in rgb:
        payload += (b"\x7f" + bytes([value]) * 128) * runs
    def chunk(tag, data):
        return tag + struct.pack(">I", len(data) + 8) + data
    body = chunk(b"il32", payload) + chunk(b"l8mk", b"\xff" * (size * size))
    return b"icns" + struct.pack(">I", len(body) + 8) + body


def _icns_indexed_icon(index, size=16):
    def chunk(tag, data):
        return tag + struct.pack(">I", len(data) + 8) + data
    body = chunk(b"ics8", bytes([index]) * (size * size))
    # ics# holds the 1-bit bitmap and the mask: two bits per pixel row.
    body += chunk(b"ics#", b"\xff" * (size * size // 8 * 2))
    return b"icns" + struct.pack(">I", len(body) + 8) + body


def test_system_resources_icons_win():
    # Mac OS 9 keeps the icon suites the desktop draws in System Resources,
    # beside the System and Finder files. Its icns art must beat the System
    # file's older low-depth members; reading only System left the hard
    # disk a blank grey box and the Apple menu's stripes olive.
    root = tempfile.mkdtemp()
    os.environ["HOME"] = root
    sys_dir = os.path.join(root, "Classic", "System Folder", ".rsrc")
    os.makedirs(sys_dir)
    with open(os.path.join(sys_dir, "System"), "wb") as f:
        f.write(build_resource_fork([
            (b"ics4", -3995, bytes([2]) * 128),
            (b"ics#", -3995, b"\xff" * 64),
            (b"ics8", -16386, bytes([2]) * 256),
            (b"ics#", -16386, b"\xff" * 64),
        ]))
    with open(os.path.join(sys_dir, "System Resources"), "wb") as f:
        f.write(build_resource_fork([
            (b"icns", -3995, _icns_rgb_icon((0, 200, 0))),
            (b"icns", -16386, _icns_indexed_icon(1)),
        ]))
    theme = build_resource_fork([(b"thme", 1, b"thmedata")])
    theme_path = os.path.join(root, "Theme")
    with open(theme_path, "wb") as f:
        f.write(theme)
    out = tempfile.mkdtemp() + "/theme"
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--file", theme_path, "--output", out, "--name", "T"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    disk = _png_pixels(os.path.join(out, "icons", "disk-32.png"))
    assert disk[1:5] == bytes((0, 200, 0, 255)), \
        "System Resources' 32px hard disk must win: " + disk[1:5].hex()
    apple = _png_pixels(os.path.join(out, "apple-menu.png"))
    assert apple[1:5] == bytes((255, 255, 204, 255)), \
        "the Apple menu must decode through the standard 256-colour table: " + apple[1:5].hex()
    # A --source tree takes the same System Resources helper route.
    tree_out = tempfile.mkdtemp() + "/tree"
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--source",
         os.path.join(root, "Classic", "System Folder"),
         "--output", tree_out, "--name", "Tree"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    tree_disk = _png_pixels(os.path.join(tree_out, "icons", "disk-32.png"))
    assert tree_disk[1:5] == bytes((0, 200, 0, 255)), \
        "--source must collect System Resources too: " + tree_disk[1:5].hex()
    # Apple Platinum's own path (--platinum) takes the same helper route.
    platinum_out = tempfile.mkdtemp() + "/platinum"
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--platinum",
         "--system", os.path.join(sys_dir, "System"),
         "--output", platinum_out, "--name", "P"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    platinum_disk = _png_pixels(os.path.join(platinum_out, "icons", "disk-32.png"))
    assert platinum_disk[1:5] == bytes((0, 200, 0, 255)), \
        "--platinum must collect System Resources too: " + platinum_disk[1:5].hex()
    print("ok    System Resources' icon suites beat the System file's low-depth art")


def _png_pixels(path):
    import zlib as _z
    with open(path, "rb") as f:
        blob = f.read()
    pos, raw = 8, b""
    while pos + 8 <= len(blob):
        (length,) = struct.unpack(">I", blob[pos:pos + 4])
        if blob[pos + 4:pos + 8] == b"IDAT":
            raw += blob[pos + 8:pos + 8 + length]
        pos += 12 + length
    return _z.decompress(raw)


def test_file_icon_decodes():
    # The theme file's own Finder icon (family 1024) lands in the bundle
    # so the Sniffer can wear it; files without one stay silent.
    root = tempfile.mkdtemp()
    os.environ["HOME"] = root
    sys_dir = os.path.join(root, "Classic", "System Folder", ".rsrc")
    os.makedirs(sys_dir)
    gray256 = struct.pack(">IHH", 0, 0, 255)
    for i in range(256):
        gray256 += struct.pack(">HHHH", i, i * 257, i * 257, i * 257)
    with open(os.path.join(sys_dir, "System"), "wb") as f:
        f.write(build_resource_fork([(b"clut", 9, gray256)]))
    theme = build_resource_fork([
        (b"icl8", 1024, b"\x05" * 1024),
        (b"ICN#", 1024, b"\xff" * 256),
        (b"clut", 800, _red_clut()),
    ])
    theme_path = os.path.join(root, "Theme")
    with open(theme_path, "wb") as f:
        f.write(theme)
    out = tempfile.mkdtemp() + "/theme"
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--file", theme_path, "--output", out, "--name", "T"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    icon = os.path.join(out, "file-icon.png")
    assert os.path.isfile(icon), "the theme file's own icon decodes"
    assert _png_pixels(icon)[1:5] == bytes((255, 255, 0, 255)), \
        "index 5 is caution yellow in the standard table"
    # No 1024 family: no file icon, no failure.
    bare = build_resource_fork([(b"clut", 800, _red_clut())])
    bare_path = os.path.join(root, "Bare")
    with open(bare_path, "wb") as f:
        f.write(bare)
    out2 = tempfile.mkdtemp() + "/theme"
    r = subprocess.run(
        [sys.executable, sys.argv[1], "--file", bare_path, "--output", out2, "--name", "B"],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert not os.path.isfile(os.path.join(out2, "file-icon.png"))
    print("ok    the theme file's own icon rides along for the Sniffer")


def _make_cicn(w, h):
    # 4-bit PixMap with an opaque mask and two-entry table (index 1 white).
    row_bytes = ((w * 4 + 15) // 16) * 2
    mask_rb = ((w + 15) // 16) * 2
    pixmap = struct.pack(">IHhhhhHHIIIHHHHIII", 0, 0x8000 | row_bytes,
                         0, 0, h, w, 0, 0, 0, 72 << 16, 72 << 16,
                         0, 4, 1, 4, 0, 0, 0)
    bit_hdr = struct.pack(">IHhhhh", 0, mask_rb, 0, 0, h, w)
    handle = struct.pack(">I", 0)
    mask = b"\xff" * (mask_rb * h)
    bitmap = b"\x00" * (mask_rb * h)
    ctab = (struct.pack(">IHH", 0, 0, 1) +
            struct.pack(">HHHH", 0, 0, 0, 0) +
            struct.pack(">HHHH", 1, 0xFFFF, 0xFFFF, 0xFFFF))
    pixel = b"\x11" * (row_bytes * h)
    return pixmap + bit_hdr + bit_hdr + handle + mask + bitmap + ctab + pixel


def _layo_resource(coords, items):
    # layo: 6 zero bytes, coordinate count, 16-byte entries, item count,
    # then 40-byte items (visible/invisible/attributes, rect refs, image).
    out = b"\x00" * 6 + struct.pack(">H", len(coords))
    for typ, offset, ref, stip, secondary_offset, secondary_ref in coords:
        out += struct.pack(">HhhHhh", typ, offset, ref, stip,
                           secondary_offset, secondary_ref) + b"\x00" * 4
    out += struct.pack(">H", len(items))
    for visible, invisible, attrs, rect, rtype, rid, align, index in items:
        out += struct.pack(">IIIhhhh", visible, invisible, attrs, *rect)
        out += b"\x00" * 4 + rtype
        out += struct.pack(">hHH", rid, align, index) + b"\x00" * 6
    return out


def _wnd_body(rects, top):
    out = struct.pack(">h", len(rects) - 1)
    for part, (t, l, b, r) in rects:
        out += struct.pack(">hhhhh", part, t, l, b, r)
    lists = [top, [], [], []]
    for side in lists:
        out += struct.pack(">h", len(side) - 1) if side else struct.pack(">h", -1)
        for part, border in side:
            out += struct.pack(">hh", part, border)
    return out


def test_wnd_chrome():
    # A Kaleidoscope scheme with no layo uses wnd# + cicn: the title band
    # supplies the bar fill, and the rectangle list supplies the widget art.
    w, h = 48, 32
    bar_h = tool.ZACOS_BAR_HEIGHT
    wnd = _wnd_body([
        (0, (12, 4, 30, 44)),
        (1, (2, 2, 8, 10)),
        (2, (2, 30, 8, 38)),
        (3, (2, 40, 8, 48)),
    ], [(0, 0), (1, 4), (8, 20), (1, 48)])
    fork = build_resource_fork([
        (b"wnd#", -14336, wnd),
        (b"cicn", -14336, _make_cicn(w, h)),
        (b"cicn", -14335, _make_cicn(w, h)),
    ])
    with tempfile.TemporaryDirectory() as out:
        keys = tool.write_wnd_chrome(fork, out, [])
        assert keys.get("bar-middle", "").endswith("chrome/bar-middle.argb"), keys
        expected = {
            "bar-left": (2, bar_h), "bar-middle": (1, bar_h), "bar-right": (8, bar_h),
            "button-close": (8, 6), "button-zoom": (8, 6), "button-grow": (8, 6),
        }
        for key, size in expected.items():
            assert key in keys, (key, keys)
            with open(os.path.join(out, "chrome", key + ".png"), "rb") as f:
                head = f.read(24)
            assert (struct.unpack(">I", head[16:20])[0],
                    struct.unpack(">I", head[20:24])[0]) == size, (key, size)
        # Widgets grouped in the middle are left to the full kDEF walk.
        middle = _wnd_body([
            (0, (12, 4, 30, 44)),
            (1, (2, 20, 8, 26)),
            (2, (2, 26, 8, 32)),
            (3, (2, 32, 8, 38)),
        ], [(0, 0), (1, 4), (8, 20), (1, 48)])
        fork2 = build_resource_fork([
            (b"wnd#", -14336, middle),
            (b"cicn", -14336, _make_cicn(w, h)),
            (b"cicn", -14335, _make_cicn(w, h)),
        ])
        out2 = tempfile.mkdtemp()
        assert tool.write_wnd_chrome(fork2, out2, []) == {}, "mid-bar widgets keep the tint"
    print("ok    a wnd# scheme's title band and widgets become chrome")


def test_k2_scrollbars():
    # A Kaleidoscope scrollbar is one cicn per track: two arrow ends and a
    # stretchable middle. Split it into the slots the desktop paints, and
    # split the thumb into three-pixel caps with the stretch between.
    fork = build_resource_fork([
        (b"cicn", -8278, _make_cicn(16, 41)),
        (b"cicn", -8286, _make_cicn(41, 16)),
        (b"cicn", -10208, _make_cicn(16, 19)),
        (b"cicn", -10206, _make_cicn(19, 16)),
    ])
    with tempfile.TemporaryDirectory() as out:
        keys = tool.write_k2_scrollbars(fork, out, [])
        assert keys.get("scroll-arrow-dec") == "15", keys
        assert keys.get("scroll-arrow-inc") == "15", keys
        expected = {
            "scroll-track-vert": (14, 11),
            "scroll-arrow-decrement-vert": (14, 15),
            "scroll-arrow-increment-vert": (14, 15),
            "scroll-track-horz": (11, 14),
            "scroll-arrow-decrement-horz": (15, 14),
            "scroll-arrow-increment-horz": (15, 14),
            "scroll-thumb-vert-top": (16, 3),
            "scroll-thumb-vert-stretch": (16, 13),
            "scroll-thumb-vert-bottom": (16, 3),
            "scroll-thumb-horz-left": (3, 16),
            "scroll-thumb-horz-stretch": (13, 16),
            "scroll-thumb-horz-right": (3, 16),
        }
        for key, size in expected.items():
            assert key in keys, (key, keys)
            with open(os.path.join(out, "chrome", key + ".png"), "rb") as f:
                head = f.read(24)
            assert (struct.unpack(">I", head[16:20])[0],
                    struct.unpack(">I", head[20:24])[0]) == size, (key, size)
    assert tool.write_k2_scrollbars(
        build_resource_fork([(b"Colr", 129, b"\x00" * 16)]),
        tempfile.mkdtemp(), []) == {}
    print("ok    a scheme's scrollbar cicns become track, arrows and thumb")


def test_layo_title_items():
    # The first three drawable title-bar items are cap/middle/cap. Their
    # resolved tops tell the extractor how much decoration sits above the
    # window (Drawing Board's caps carry 5 and 10 such rows).
    coords = [
        (0, -5, -1, 0, 0, 0),   # top -5
        (0, 0, -1, 0, 0, 0),    # top 0
        (0, -10, -1, 0, 0, 0),  # top -10
    ]
    items = [
        (0, 0, 1, (1, -2, -1, -4), b"pxm#", 6176, 1, 0),
        (0, 0, 1, (2, -2, -1, -4), b"pxm#", 6177, 1, 0),
        (0, 0, 1, (3, -2, -1, -4), b"pxm#", 6178, 2, 0),
        (0x20, 0, 0x125, (1, -2, -1, -4), b"pxm#", 200, 1, 0),
    ]
    body = _layo_resource(coords, items)
    parsed_coords, parsed_items = tool.decode_layo(body)
    assert len(parsed_coords) == 3 and len(parsed_items) == 4, parsed_items
    assert tool.layo_coord(1, parsed_coords) == 17, tool.layo_coord(1, parsed_coords)
    titles = tool.layo_title_items(body)
    assert [item["id"] for item, _top, _bottom in titles] == [6176, 6177, 6178], titles
    assert [top for _item, top, _bottom in titles] == [17, 22, 12], titles
    print("ok    layo title items and their above-window rows resolve")


def _pxm_layers(w, h, layers):
    # A correctly bounded pxm# with `layers` identical white layers.
    head = struct.pack(">12H", 1, 1, 0, 0, h, w, 16, 0, 0, 0, 0, layers)
    mask_rb = ((w + 15) // 16) * 2
    pix_rb = ((w * 16 + 15) // 16) * 2
    mask = b"\xff" * (mask_rb * h)
    pix = struct.pack(">H", 0x7FFF) * (pix_rb // 2 * h) * layers
    return head + mask + pix


def _pxm_body(w=13, h=13, layers=2):
    head = struct.pack(">HHIHHH", 1, 1, 0, w, h, 16) + b"\x00" * 6 + b"\x07\xda" + struct.pack(">H", layers)
    assert len(head) == 24, len(head)
    mask = b"\xff" * (h * 2)
    px = struct.pack(">H", 0x7FFF) * (w * h)
    return head + mask + px * layers


def _pxm_edged(w, h, left=0, right=0):
    # A correctly laid out pxm# (bounds top 0, left 0, bottom h, right w),
    # white where the mask is set and transparent outside the art.
    head = struct.pack(">12H", 1, 1, 0, 0, h, w, 16, 0, 0, 0, 0, 1)
    mask_rb = ((w + 15) // 16) * 2
    mask = bytearray(mask_rb * h)
    for y in range(h):
        for x in range(left, w - right):
            mask[y * mask_rb + x // 8] |= 0x80 >> (x % 8)
    return head + bytes(mask) + struct.pack(">H", 0x7FFF) * (w * h)


def test_theme_chrome_decodes():
    # pxm# layers decode with their mask; the lined-up theme's bar tiles
    # resolve to its pattern files and its buttons land in chrome/.
    rows = tool.decode_pxm(_pxm_body(2, 2, 1), 0)
    assert rows == [[(255, 255, 255, 255)] * 2, [(255, 255, 255, 255)] * 2], rows
    try:
        tool.decode_pxm(_pxm_body(2, 2, 1), 1)
        assert False, "only one layer here"
    except ValueError:
        pass
    out = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out, "patterns"))
    pxm = {200: [_pxm_body()], 210: [_pxm_body()], 220: [_pxm_body()]}
    # Minimal 8x8 ppat bodies stand in for the bar tiles; only ids matter.
    ppats = [(1010, _ppat_body()), (3102, _ppat_body()),
        (1014, _ppat_body()), (20609, _ppat_body())]
    keys = tool.write_theme_chrome("Aqua v2", pxm, ppats, out)
    assert keys.get("bar-middle", "").endswith("chrome/bar-middle.argb"), keys
    assert keys.get("button-close", "") == "chrome/button-close.argb", keys
    assert keys.get("button-close-pressed", "").endswith("-pressed.argb"), keys
    assert os.path.isfile(os.path.join(out, "chrome", "button-grow.argb"))
    assert tool.write_theme_chrome("No Such Theme", pxm, ppats, out) == {}
    print("ok    lined-up window art decodes into chrome/")


def test_layo_title_items_out_of_order():
    # Hi-Tech's layo 128 stores its title pieces as left cap, right cap,
    # then the full-width fill, not cap/middle/cap. The fill must not be
    # saved as a cap and tiled across the bar.
    coords = [
        (0, 18, 0, 0, 0, 0),      # 1: bar top
        (0, -1, -2, 0, 0, 0),     # 2: left cap left = 5
        (0, 22, 0, 0, 0, 0),      # 3: bar bottom
        (0, 12, 0, 0, 0, 0),      # 4: left cap right = 12
        (0, 1000, 0, 0, 0, 0),    # 5: right cap left
        (0, 1007, 0, 0, 0, 0),    # 6: right cap right
        (0, 6, 0, 0, 0, 0),       # 7: fill left
        (0, 1000, 0, 0, 0, 0),    # 8: fill right
    ]
    items = [
        (0, 0, 1, (1, 2, 3, 4), b"pxm#", 6176, 1, 0),   # left cap
        (0, 0, 1, (1, 5, 3, 6), b"pxm#", 6173, 1, 0),   # right cap
        (0, 0, 1, (1, 7, 3, 8), b"plut", -137, 1, 0),   # full-width fill
    ]
    titles = tool.layo_title_items(_layo_resource(coords, items))
    assert [item["id"] for item, _top, _bottom in titles] == [6176, -137, 6173], titles
    print("ok    title pieces are ordered by their left edge, so the fill is the middle")


def test_layo_title_items_named_right_tab():
    # Aqua names only its right title tab (DocWinTopTabRight, 14 px): a
    # 54 px left cap, a 911 px fill and the named tab. The tab is a cap,
    # never the middle, even though its name contains "tab".
    coords = [
        (0, 0, 0, 0, 0, 0),       # 1: bar top
        (0, 0, 0, 0, 0, 0),       # 2: left cap left
        (0, 22, 0, 0, 0, 0),      # 3: bar bottom
        (0, 54, 0, 0, 0, 0),      # 4: left cap right
        (0, 54, 0, 0, 0, 0),      # 5: fill left
        (0, 965, 0, 0, 0, 0),     # 6: fill right
        (0, 965, 0, 0, 0, 0),     # 7: right tab left
        (0, 979, 0, 0, 0, 0),     # 8: right tab right
    ]
    items = [
        (0, 0, 1, (1, 2, 3, 4), b"plut", -90, 1, 0),    # 54 px left
        (0, 0, 1, (1, 5, 3, 6), b"plut", -86, 1, 0),    # 911 px fill
        (0, 0, 1, (1, 7, 3, 8), b"pxm#", 6173, 1, 0),   # named right tab
    ]
    titles = tool.layo_title_items(_layo_resource(coords, items),
        {6173: "DocWinTopTabRight"})
    assert [item["id"] for item, _top, _bottom in titles] == [-90, -86, 6173], titles
    print("ok    a named right title tab stays the right cap")


def test_layo_title_items_named_left_corner():
    # Aqua's DocWinTopLeft sits outside the title-group bit, and its
    # "document window top" fill is an 8 px band under the 22 px caps.
    # Both caps are full height, so the 54 px tab centre is the middle;
    # picking the wide 8 px band left the top of the title row blank.
    coords = [
        (0, 0, 0, 0, 0, 0),       # 1: top 0
        (0, 22, 0, 0, 0, 0),      # 2: bottom 22
        (0, 0, 0, 0, 0, 0),       # 3: x 0
        (0, 20, 0, 0, 0, 0),      # 4: x 20
        (0, 74, 0, 0, 0, 0),      # 5: x 74
        (0, 985, 0, 0, 0, 0),     # 6: x 985
        (0, 999, 0, 0, 0, 0),     # 7: x 999
        (0, 14, 0, 0, 0, 0),      # 8: top 14 (the short band)
    ]
    items = [
        (0, 0, 0x120, (1, 3, 2, 4), b"pxm#", 6176, 1, 0),  # named left
        (0, 0, 0x121, (1, 4, 2, 5), b"plut", -90, 1, 0),    # tab centre
        (0, 0, 0x121, (8, 5, 2, 6), b"plut", -86, 1, 0),    # 8 px band
        (0, 0, 0x121, (1, 6, 2, 7), b"pxm#", 6173, 1, 0),   # named right
    ]
    titles = tool.layo_title_items(_layo_resource(coords, items),
        {6176: "DocWinTopLeft", 6173: "DocWinTopTabRight"})
    assert [item["id"] for item, _top, _bottom in titles] == [6176, -90, 6173], titles
    print("ok    a named left corner and a full-height tab centre are the title bar")


def test_named_scrollbar_parts():
    # Aqua's layo 400/405 names its thumb parts (HThumbLeft 7 px,
    # HThumbStretch 1 px, HThumbRight 8 px; VThumbTop 7 px,
    # VThumbStretch 1 px, VThumbBottom 8 px) and draws the track as a
    # fram record (frme 800/801) instead of a plut fill. The old fixed
    # pxm# 500-503 slices found none of them.
    plut = {387: _plut_body({0: (0, (200, 200, 200)),
                             1: (0, (100, 100, 100))})}
    frme = {800: _frme_body([-1, -2]), 801: _frme_body([-1, -2]),
            802: _frme_body([-1, -2]), 803: _frme_body([-1, -2])}
    layo = {
        128: _layo_resource([], []),
        400: _layo_resource([], [
            (0, 0, 0x100, (1, -2, -1, -4), b"fram", 801, 1, 0),
            (2, 0, 0x100, (1, -2, -1, -4), b"fram", 803, 1, 0),
            (0x30, 0, 0x100, (1, -2, -1, -4), b"pxm#", 1113, 1, 0),
            (0x30, 0, 0x100, (1, -2, -1, -4), b"pxm#", 1114, 1, 0),
            (0x30, 0, 0x100, (1, -2, -1, -4), b"pxm#", 1112, 1, 0),
        ]),
        405: _layo_resource([], [
            (0, 0, 0x100, (1, -2, -1, -4), b"fram", 800, 1, 0),
            (2, 0, 0x100, (1, -2, -1, -4), b"fram", 802, 1, 0),
            (0x30, 0, 0x100, (1, -2, -1, -4), b"pxm#", 1116, 1, 0),
            (0x30, 0, 0x100, (1, -2, -1, -4), b"pxm#", 1118, 1, 0),
            (0x30, 0, 0x100, (1, -2, -1, -4), b"pxm#", 1117, 1, 0),
        ]),
    }
    pxm = {
        1113: [_pxm_layers(7, 14, 1)],
        1114: [_pxm_layers(1, 14, 1)],
        1112: [_pxm_layers(8, 14, 1)],
        1116: [_pxm_layers(14, 7, 1)],
        1118: [_pxm_layers(14, 1, 1)],
        1117: [_pxm_layers(14, 8, 1)],
        331: [_pxm_layers(16, 16, 1)], 332: [_pxm_layers(16, 16, 1)],
        321: [_pxm_layers(16, 16, 1)], 322: [_pxm_layers(16, 16, 1)],
    }
    names = {1113: "HThumbLeft", 1114: "HThumbStretch",
             1112: "HThumbRight", 1116: "VThumbTop",
             1118: "VThumbStretch", 1117: "VThumbBottom"}
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("Synthetic Aqua", pxm, [], out, [], layo,
        plut, names, frme)

    def size(key):
        return _png_size(os.path.join(out, "chrome", key + ".png"))

    assert keys.get("scroll-track-horz") == "chrome/scroll-track-horz.argb", keys
    assert size("scroll-track-horz") == (64, 14), size("scroll-track-horz")
    assert size("scroll-track-horz-disabled") == (64, 14)
    assert size("scroll-thumb-horz-left") == (7, 14)
    assert size("scroll-thumb-horz-stretch") == (1, 14)
    assert size("scroll-thumb-horz-right") == (8, 14)
    assert size("scroll-track-vert") == (14, 64)
    assert size("scroll-track-vert-disabled") == (14, 64)
    assert size("scroll-thumb-vert-top") == (14, 7)
    assert size("scroll-thumb-vert-stretch") == (14, 1)
    assert size("scroll-thumb-vert-bottom") == (14, 8)
    print("ok    named scrollbar caps and stretch come from the layout, not fixed slices")


def test_dark_menu_bar_gets_dark_face():
    # Hi-Tech's menu bar image is near black. Without a menu-bar face the
    # palette keeps Platinum's light face and the bar titles come out black
    # on the dark art. The extractor records the art's own dark face, so the
    # menu bar picks white ink.
    out = tempfile.mkdtemp() + "/theme"
    layo = {
        128: _layo_body([]),
        256: _layo_resource([], [
            (0, 0, 0x300, (1, -2, -1, -4), b"plut", -1, 1, 0),
        ]),
    }
    plut = {387: _plut_body({0: (0, (10, 10, 10))})}
    keys = tool.write_theme_chrome("Dark", {}, [], out, [], layo, plut)
    assert keys.get("menu-bar") == "0a0a0a", keys
    print("ok    a dark menu bar image records a dark menu-bar face")


def test_bar_tiles_align():
    # A cap resource can carry rows above the bar (or the frame below it):
    # every bar tile is saved at the middle's height from its first inked
    # row, so the ends are not shorter than the middle.
    pxm = {pid: [_pxm_body()] for pid in (200, 210, 220)}
    pxm[6176] = [_pxm_body(13, 22)]  # left cap: 13 rows, 22 columns
    pxm[6173] = [_pxm_body(13, 22)]  # right cap
    pxm[6170] = [_pxm_body(6, 22)]   # middle: 6 rows
    layo = {128: _layo_body([
        (b"pxm#", 6176, 256, 0),
        (b"pxm#", 6170, 256, 0),
        (b"pxm#", 6173, 256, 0),
        (b"pxm#", 200, 0, 10), (b"pxm#", 210, 10, 10), (b"pxm#", 220, 20, 10),
    ])}
    out = tempfile.mkdtemp() + "/theme"
    tool.write_theme_chrome("Bar", pxm, [], out, layo=layo)
    heights = {}
    for key in ("bar-left", "bar-middle", "bar-right"):
        with open(os.path.join(out, "chrome", key + ".png"), "rb") as f:
            head = f.read(24)
        heights[key] = struct.unpack(">I", head[20:24])[0]
    bar_h = tool.ZACOS_BAR_HEIGHT
    assert heights == {"bar-left": bar_h, "bar-middle": bar_h, "bar-right": bar_h}, heights
    print("ok    bar caps are aligned to the middle's height and the title row")


def test_frame_left_rail():
    # Appearance layouts also carry a left frame rail as a plut/ppat strip
    # inside the content rectangle (Hi-Tech's left rail is the first such
    # record). Without it the themed frame leaves the window's left edge
    # transparent, since the theme draws its own frame.
    plut = {387: _plut_body({48: (9001, (255, 255, 255))})}
    ppats = [(9001, _ppat_body_wide(16, 8))]
    layo = {128: _layo_resource([], [
        (0, 0, 0, (-1, 1, -3, -2), b"plut", -49, 1, 0),
    ])}
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("Left", {}, ppats, out, [], layo, plut)
    assert keys.get("frame-left") == "6", keys
    assert _png_size(os.path.join(out, "chrome", "document-left.png")) == (6, 1)
    print("ok    a themed window's left frame rail is extracted like its right")


def test_frame_rails_trim_clear_outer_edge():
    # A theme's side art can carry the window's shadow outside the rail:
    # iBook's left strip starts with one clear column and its right strip
    # ends with four. Saving them as-is leaves the black outline inside the
    # window while the title bar's corner sits on the edge, so the frame
    # steps in at every corner. Trim the outer side and record the ink's
    # width as the frame margin.
    clear = (0, 0, 0, 0)
    ink = (0, 0, 0, 255)
    assert tool.trim_frame_rail([[clear, ink, ink]], "left") == [[ink, ink]]
    assert tool.trim_frame_rail([[ink, ink, clear, clear]], "right") == [[ink, ink]]
    assert tool.trim_frame_rail([[ink], [ink], [clear]], "bottom") == [[ink], [ink]]

    pxm = {700: [_pxm_edged(10, 12, left=2)],
        701: [_pxm_edged(14, 12, right=4)],
        710: [_pxm_edged(24, 22)], 711: [_pxm_edged(128, 22)],
        712: [_pxm_edged(8, 22)]}
    names = {700: "Document Window Left", 701: "Document Window Right",
        710: "Title Left", 711: "Title Middle", 712: "Title Right"}
    layo = {128: _layo_resource([], [
        (2, 0, 0, (0, 0, 0, 0), b"pxm#", 700, 1, 0),
        (2, 0, 0, (0, 0, 0, 0), b"pxm#", 701, 1, 0),
        (0, 0, 1, (0, 0, 0, 0), b"pxm#", 710, 1, 0),
        (0, 0, 1, (0, 0, 0, 0), b"pxm#", 711, 1, 0),
        (0, 0, 1, (0, 0, 0, 0), b"pxm#", 712, 1, 0),
    ])}
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("Rails", pxm, [], out, [], layo,
        None, names)
    assert keys.get("frame-left") == "8", keys
    assert keys.get("frame-right") == "10", keys
    assert _png_size(os.path.join(out, "chrome", "document-left.png")) == (8, 12)
    assert _png_size(os.path.join(out, "chrome", "document-right.png")) == (10, 12)
    print("ok    frame rails lose their clear outer shadow and keep the outline on the edge")


def test_frame_pxm_bottom_rail():
    # iBook and Drawing Board draw the bottom rail as one pxm# picture
    # (6181), 14 px tall, not as a plut/ppat strip. It must fill the
    # window bottom instead of leaving it transparent.
    pxm = {6181: [_pxm_edged(20, 14)]}
    coords = [(0, 36, 0, 0, 0, 0)]
    layo = {128: _layo_resource(coords, [
        (0, 0, 0, (-3, -2, 1, -4), b"pxm#", 6181, 1, 0),
    ])}
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("Bottom", pxm, [], out, [], layo)
    assert keys.get("frame-bottom") == "14", keys
    assert _png_size(os.path.join(out, "chrome", "document-bottom.png")) == (20, 14)
    print("ok    a pxm# bottom rail fills the themed window's bottom")


def test_frame_corners_are_caps_not_rails():
    # Hi-Tech draws a "Document Window Corners" pxm# beside the plut/ppat
    # edge strips. The picture is the bottom-left/right corner art, not a
    # tile: using it as the rail repeated a corner along the bottom and
    # right edges. The strip fills the rail; the picture becomes the caps.
    pxm = {7565: [_pxm_edged(16, 12)]}
    ppats = [(9001, _ppat_body_wide(16, 8)), (9002, _ppat_body_wide(8, 16))]
    plut = {387: _plut_body({0: (9001, (255, 255, 255)),
                             1: (9002, (255, 255, 255))})}
    names = {7565: "Document Window Corners"}
    coords = [
        (0, 6, -1, 0, 0, 0),  # 1: top + 6
        (0, 6, -2, 0, 0, 0),  # 2: left + 6
        (0, 6, -3, 0, 0, 0),  # 3: bottom + 6
        (0, 7, -4, 0, 0, 0),  # 4: right + 7 (corner art)
        (0, 6, -4, 0, 0, 0),  # 5: right + 6 (edge strip)
    ]
    layo = {128: _layo_resource(coords, [
        (0, 0, 0, (-3, -4, 3, 4), b"pxm#", 7565, 4, 0),
        (0, 0, 0, (-1, -4, -3, 5), b"plut", -1, 1, 0),
        (0, 0, 0, (-3, 2, 3, -2), b"pxm#", 7565, 3, 0),
        (0, 0, 0, (-3, -2, 3, -4), b"plut", -2, 1, 0),
    ])}
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("Corners", pxm, ppats, out, [], layo,
        plut, names)
    assert keys.get("frame-right") == "6", keys
    assert keys.get("frame-bottom") == "6", keys
    assert _png_size(os.path.join(out, "chrome", "document-right.png")) == (6, 1)
    # The 16 px corner picture is 6 px left cap + 4 px bottom fill +
    # 6 px right cap; only the 4 px middle may tile.
    assert _png_size(os.path.join(out, "chrome", "document-bottom.png")) == (4, 6)
    assert _png_size(os.path.join(out, "chrome", "document-left-cap.png")) == (6, 6)
    assert _png_size(os.path.join(out, "chrome", "document-right-cap.png")) == (6, 6)
    print("ok    corner art becomes the frame caps, not the tiled rail")


def test_small_grow_box():
    # System 7 does not list its grow box in layo 128/129. Its right-hand
    # corner art is pxm# 458 "SmallGrowBoxRight", with an active and an
    # inactive layer. Without it the document window falls back to
    # Platinum's grey corner, which does not belong to the theme.
    pxm = {458: [_pxm_layers(14, 14, 2)]}
    layo = {128: _layo_body([]), 129: _layo_body([])}
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("System 7", pxm, [], out, [], layo)
    assert _png_size(os.path.join(out, "chrome", "grow-box.png")) == (14, 14), keys
    assert _png_size(os.path.join(out, "chrome", "grow-box-inactive.png")) == (14, 14), keys
    print("ok    a theme's small right grow box is extracted without a layo item")


def test_bar_tiles_fit_window():
    # Paper's middle is a 32-row pattern for a 22-row bar, and Slate
    # Board's caps carry transparent columns: the saved bar must be the
    # caps' height, and each cap trimmed on the side that meets the window
    # edge, or it draws shorter and narrower than the frame.
    pxm = {6176: [_pxm_edged(24, 22, left=4)],
        6173: [_pxm_edged(8, 22, right=3)]}
    plut = {387: _plut_body({48: (9001, (255, 255, 255))})}
    ppats = [(9001, _ppat_body_wide(128, 32))]
    layo = {128: _layo_body([
        (b"pxm#", 6176, 256, 0),
        (b"plut", -49, 256, 0),
        (b"pxm#", 6173, 256, 0),
    ])}
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("Paper", pxm, ppats, out, {}, layo, plut)
    sizes = {key: _png_size(os.path.join(out, "chrome", key + ".png"))
        for key in ("bar-left", "bar-middle", "bar-right")}
    bar_h = tool.ZACOS_BAR_HEIGHT
    assert sizes == {"bar-left": (20, bar_h), "bar-middle": (128, bar_h),
        "bar-right": (5, bar_h)}, sizes
    assert keys.get("bar-middle", "").endswith("chrome/bar-middle.argb"), keys
    print("ok    bar tiles fill the window's width and the bar's height")


def test_short_bar_pattern_repeats():
    # Aqua's document-window top is a 64x8 pinstripe ppat. A short fill
    # repeats to the 22 px title row; stretching four pinstripes into 22 px
    # thickened the theme's lines.
    pxm = {6176: [_pxm_edged(24, 22)], 6173: [_pxm_edged(8, 22)]}
    plut = {387: _plut_body({48: (9001, (255, 255, 255))})}
    ppats = [(9001, _ppat_body_wide(64, 8))]
    layo = {128: _layo_body([
        (b"pxm#", 6176, 256, 0),
        (b"plut", -49, 256, 0),
        (b"pxm#", 6173, 256, 0),
    ])}
    out = tempfile.mkdtemp() + "/theme"
    tool.write_theme_chrome("Pinstripe", pxm, ppats, out, {}, layo, plut)
    assert _png_size(os.path.join(out, "chrome", "bar-middle.png")) == \
        (64, tool.ZACOS_BAR_HEIGHT)
    print("ok    a short title-bar pattern repeats to the title row")


def _layo_body(entries):
    # entries: [(tag, rid, group, lead)]; one 40-byte record each.
    out = b"\x00" * 20
    for tag, rid, group, lead in entries:
        pre = [0] * 10
        pre[1] = group
        pre[4] = lead
        out += struct.pack(">10h", *pre) + tag + struct.pack(">h", rid) + struct.pack(">7h", 0, 0, 0, 0, 0, 0, 0)
    return out


def _plut_body(mapping):
    # mapping: idx -> (ppat_id, (r, g, b)); idx = ~rid.
    n = max(mapping) + 1 if mapping else 0
    out = b"\x00" * 6 + struct.pack(">H", n)
    for k in range(n):
        pid, rgb = mapping.get(k, (0, (255, 255, 255)))
        out += struct.pack(">HHHH", pid, rgb[0] << 8, rgb[1] << 8, rgb[2] << 8)
    return out


def _frme_body(refs):
    # A real small frme: 12-byte header (type 2, base brush, item count)
    # then per item: flags, inset, brush and four side masks.
    out = struct.pack(">HHBBBBhH", 2, 0, 0, 0, 0, 1, refs[0], len(refs))
    for r in refs:
        out += struct.pack(">BBh4B", 0, 0, r, 0xFF, 0xFF, 0xFF, 0xFF)
    return out


def test_decode_frme():
    body = struct.pack(">HHBBBBhH", 2, 0, 0, 1, 0, 3, -73, 2)
    body += struct.pack(">BBh4B", 0, 0, -74, 0x3E, 0x3E, 0x41, 0x41)
    body += struct.pack(">BBh4B", 0x80, 1, -78, 0x7F, 0x7F, 0, 0)
    frame = tool.decode_frme(body)
    assert frame["type"] == 2 and frame["base"] == -73
    assert frame["min_inset"] == 1 and frame["max_inset"] == 3
    assert frame["items"][0]["inset"] == 0
    assert frame["items"][0]["plut"] == -74
    assert frame["items"][0]["masks"] == (0x3E, 0x3E, 0x41, 0x41)
    assert frame["items"][1]["flags"] == 0x80
    assert frame["items"][1]["masks"] == (0x7F, 0x7F, 0, 0)

    # The masks are part of the frame recipe, not a flat list of brushes:
    # a truncated item table is rejected instead of silently misread.
    try:
        tool.decode_frme(body[:-1])
    except ValueError:
        pass
    else:
        raise AssertionError("truncated frme accepted")
    print("ok    frme header, insets, brushes and side masks decode")


def test_frme_button_face():
    # A push button's face is the base brush of the frme frame its layout
    # (layo 500) names under each state, resolved through plut. The bevel
    # items paint over it; the base is the face colour.
    plut = {387: _plut_body({72: (0, (221, 221, 221)),   # -73
                             73: (0, (187, 187, 187)),   # -74
                             74: (0, (238, 238, 238)),   # -75
                             75: (0, (136, 136, 136)),   # -76
                             77: (0, (255, 255, 255))})} # -78
    frme = {
        547: _frme_body([-75, -73, -78]),   # active: base brush = 238
        548: _frme_body([-74, -76]),        # pressed: base = 187
        549: _frme_body([-73, -78]),        # inactive: base = 221
    }
    layo = {128: _layo_resource([], []),
            500: _layo_resource([], [
        (0, 0x21, 0x100, (1, -2, -1, -4), b"fram", 547, 1, 0),
        (0x1, 0x20, 0x100, (1, -2, -1, -4), b"fram", 549, 1, 0),
        (0x20, 0x1, 0x100, (1, -2, -1, -4), b"fram", 548, 1, 0),
    ])}
    out = tempfile.mkdtemp() + "/theme"
    chrome = tool.write_theme_chrome("Synthetic", {}, [], out, [], layo, plut, {}, frme)

    def face(key):
        with open(os.path.join(out, "chrome", key + ".argb"), "rb") as f:
            return f.read()[8:12]

    assert face("button") == bytes((238, 238, 238, 255)), face("button")
    assert face("button-pressed") == bytes((187, 187, 187, 255)), face("button-pressed")
    assert face("button-inactive") == bytes((221, 221, 221, 255)), face("button-inactive")
    assert chrome.get("button-frame-inset") == "2", chrome.get("button-frame-inset")
    with open(os.path.join(out, "chrome", "button-frame.argb"), "rb") as f:
        frame = f.read()
    center = 8 + (10 * 80 + 40) * 4
    assert frame[center:center + 4] == bytes((238, 238, 238, 255)), frame[center:center + 4]
    print("ok    a push button's face comes from its frme frame")


def test_button_frame_follows_layout_pattern():
    # Aqua's push-button frames are frme 600/601/602 named by layo 500,
    # not the standard 547/548/549, and their base brush is a ppat texture.
    # The whole frame must keep that pattern rather than flatten it.
    plut = {387: _plut_body({0: (9001, (0, 0, 0))})}
    frme = {600: _frme_body([-1, -1]), 601: _frme_body([-1, -1]),
            602: _frme_body([-1, -1])}
    layo = {128: _layo_resource([], []),
            500: _layo_resource([], [
        (0, 0x21, 0x100, (1, -2, -1, -4), b"fram", 600, 1, 0),
        (0x1, 0x20, 0x100, (1, -2, -1, -4), b"fram", 602, 1, 0),
        (0x20, 0x1, 0x100, (1, -2, -1, -4), b"fram", 601, 1, 0),
    ])}
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("Aqua-like", {}, [(9001, _ppat_body_wide(8, 8))],
        out, [], layo, plut, {}, frme)
    assert keys.get("button-frame-inset") == "2", keys
    for key in ("button-frame", "button-frame-pressed", "button-frame-inactive"):
        path = os.path.join(out, "chrome", key + ".png")
        assert _png_size(path) == (80, 20), (key, _png_size(path))
        with open(os.path.join(out, "chrome", key + ".argb"), "rb") as f:
            data = f.read()
        pixels = {data[i:i + 4] for i in range(8, len(data), 4)}
        assert len(pixels) > 1, key + " lost its pattern"
    print("ok    the layout's button frme and its ppat face are rendered tiled")


def test_menu_background_from_layout_frame():
    # A ppat named "Menu background" can be the menu-bar skin; layo 257's
    # own frame names the pull-down face. Tiling the menu-bar pinstripe
    # produced horizontal bands, so the layout's base brush must win.
    layo = {128: _layo_resource([], []),
            257: _layo_resource([], [
        (0, 0, 0x300, (1, -2, -1, -4), b"fram", 700, 1, 0),
    ])}
    plut = {387: _plut_body({0: (4100, (0, 0, 0)),
                             1: (4101, (255, 255, 255))})}
    frme = {700: _frme_body([-1])}
    ppats = [(4100, _ppat_body_wide(8, 4)), (4101, _ppat_body_wide(64, 16))]
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("Menu", {}, ppats, out, [], layo, plut, {}, frme)
    assert _png_size(os.path.join(out, "chrome", "menu-background.png")) == (8, 4)
    assert os.path.exists(os.path.join(out, "chrome", "menu-background.argb"))
    assert "menu-background" not in keys, keys
    print("ok    the pull-down menu face comes from layo 257's own brush")


def test_control_faces():
    # Appearance control layouts: push button (layo 500), progress
    # (520), checkbox (pxm 300) and radio (pxm 310). The button face is
    # the solid plut entry, not one of its border strips.
    plut = {387: _plut_body({10: (0, (206, 198, 181)),
                             11: (0, (182, 173, 165)),
                             30: (0, (210, 210, 210)),
                             33: (0, (200, 200, 200)),
                             42: (0, (180, 180, 180)),
                             45: (0, (170, 170, 170))})}
    layo = {
        128: _layo_resource([], [
            (0, 0, 1, (1, -2, -1, -4), b"pxm#", 6176, 1, 0),
            (0, 0, 1, (1, -2, -1, -4), b"pxm#", 6177, 1, 0),
            (0, 0, 1, (1, -2, -1, -4), b"pxm#", 6178, 1, 0),
        ]),
        500: _layo_resource([], [
            (0, 0x21, 0x102, (1, -2, -1, -4), b"plut", -11, 1, 0),
            (0x20, 0x1, 0x102, (1, -2, -1, -4), b"plut", -11, 1, 0),
            (0x1, 0, 0x100, (1, -2, -1, -4), b"plut", -11, 1, 0),
        ]),
        520: _layo_resource([], [
            (0, 0x21, 0x100, (1, -2, -1, -4), b"pxm#", 1150, 1, 0),
        ]),
        400: _layo_resource([], [
            (0, 0, 0x100, (1, -2, -1, -4), b"plut", -31, 1, 0),
            (0, 0, 0x100, (1, -2, -1, -4), b"pxm#", 500, 1, 0),
            (0, 0, 0x100, (1, -2, -1, -4), b"pxm#", 501, 1, 0),
            (0x30, 0, 0x100, (1, -2, -1, -4), b"plut", -43, 1, 0),
        ]),
        405: _layo_resource([], [
            (0, 0, 0x100, (1, -2, -1, -4), b"plut", -34, 1, 0),
            (0, 0, 0x100, (1, -2, -1, -4), b"pxm#", 502, 1, 0),
            (0, 0, 0x100, (1, -2, -1, -4), b"pxm#", 503, 1, 0),
            (0x30, 0, 0x100, (1, -2, -1, -4), b"plut", -46, 1, 0),
        ]),
    }
    pxm = {
        6176: [_pxm_body()], 6177: [_pxm_body()], 6178: [_pxm_body()],
        1150: [_pxm_layers(14, 14, 1)],
        300: [_pxm_layers(14, 11, 4)],
        310: [_pxm_layers(16, 12, 2)],
        500: [_pxm_layers(5, 12, 1)], 501: [_pxm_layers(5, 12, 1)],
        502: [_pxm_layers(12, 5, 1)], 503: [_pxm_layers(12, 5, 1)],
        331: [_pxm_layers(16, 16, 1)], 332: [_pxm_layers(16, 16, 1)],
        321: [_pxm_layers(16, 16, 1)], 322: [_pxm_layers(16, 16, 1)],
    }
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("Synthetic", pxm, [], out, [], layo, plut)
    for key in ("button", "button-pressed", "button-inactive",
                "progress-fill", "checkbox-off", "checkbox-on",
                "checkbox-mixed", "radio-off", "radio-on",
                "scroll-arrow-decrement-horz", "scroll-arrow-increment-horz",
                "scroll-track-horz", "scroll-thumb-horz-left",
                "scroll-thumb-horz-right", "scroll-thumb-horz-stretch",
                "scroll-arrow-decrement-vert", "scroll-arrow-increment-vert",
                "scroll-track-vert", "scroll-thumb-vert-top",
                "scroll-thumb-vert-bottom", "scroll-thumb-vert-stretch"):
        assert os.path.isfile(os.path.join(out, "chrome", key + ".png")), key
        assert key in keys, (key, keys)
    assert keys.get("scroll-arrow-dec") == "14", keys
    assert keys.get("scroll-arrow-inc") == "14", keys
    assert _png_size(os.path.join(out, "chrome", "scroll-arrow-decrement-horz.png")) == (14, 14)
    with open(os.path.join(out, "chrome", "button.argb"), "rb") as f:
        blob = f.read()
        assert struct.unpack("<II", blob[:8]) == (8, 8), blob[:8]
        assert blob[8:12] == bytes((206, 198, 181, 255)), blob[8:12]
    print("ok    Appearance control faces become chrome skins")


def _ppat_body_wide(w=64, h=16):
    # Checkerboard pixmap pattern of any size (macpat reads geometry
    # from the PixMap header).
    pixmap = struct.pack(">H4HHHI", 0x8000 | w, 0, 0, h, w, 0, 0, 0)
    pixmap += struct.pack(">IIHHHHIII", 0x00480000, 0x00480000, 0, 8, 1, 8, 0, 0, 0)
    assert len(pixmap) == 46
    pixels = bytes((x + y) % 2 for y in range(h) for x in range(w))
    clut_off = 78 + len(pixels)
    pixmap = pixmap[:38] + struct.pack(">I", clut_off) + pixmap[42:]
    clut = struct.pack(">IHH", 0, 0, 1) + struct.pack(">HHHH", 0, 0, 0, 0) + \
        struct.pack(">HHHH", 1, 0xFFFF, 0xFFFF, 0xFFFF)
    return struct.pack(">H", 1) + struct.pack(">I", 28) + struct.pack(">I", 78) + b"\x00" * 10 + \
        b"\x00" * 8 + b"\x00" * 4 + pixmap + pixels + clut


def _chrome_layo_128(lead):
    # First-block records: left cap, patch fill, right cap, then the
    # title buttons sharing one zone each.
    return _layo_body([
        (b"pxm#", 6176, 256, 0),
        (b"plut", -90, 256, 0),
        (b"pxm#", 6173, 256, 0),
        (b"pxm#", 200, 0, 38),
        (b"pxm#", 210, 24, lead),
        (b"pxm#", 220, 0, lead),
    ])


def test_theme_chrome_twopart():
    # A left-clustered theme (all button zones 38) gains a bar-span from
    # the frame layout's active/inactive groups plus title-cluster=left;
    # a mixed-zone theme keeps its single span.
    pxm = {pid: [_pxm_body()] for pid in (200, 210, 220)}
    pxm.update({pid: [_pxm_body(22, 13)] for pid in (6176, 6173)})
    pxm.update({6185: [_pxm_body()], 211: [_pxm_body()], 221: [_pxm_body()]})
    plut = {387: _plut_body({89: (9001, (255, 255, 255)),
        112: (9002, (255, 255, 255)), 28: (9003, (255, 255, 255))})}
    ppats = [(9001, _ppat_body()), (9002, _ppat_body_wide()),
        (9003, _ppat_body_wide(48, 8))]
    layo = {128: _chrome_layo_128(38), 129: _chrome_layo_128(38),
        134: _chrome_layo_128(38), 135: _chrome_layo_128(38),
        430: _layo_body([(b"plut", -113, 1, 0), (b"plut", -29, 0, 0)])}
    out = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out, "patterns"))
    keys = tool.write_theme_chrome("Aqua v2", pxm, ppats, out, {}, layo, plut)
    assert keys.get("title-cluster") == "left", keys
    assert keys.get("bar-span", "").endswith("chrome/bar-span.argb"), keys
    assert keys.get("bar-span-inactive", "").endswith("chrome/bar-span-inactive.argb"), keys
    assert os.path.isfile(os.path.join(out, "chrome", "bar-span.argb"))
    assert os.path.isfile(os.path.join(out, "chrome", "bar-span-inactive.argb"))
    assert keys.get("bar-dialog-middle", "").endswith("chrome/bar-dialog-middle.argb"), keys
    assert keys.get("bar-dialog-middle-inactive", "").endswith("chrome/bar-dialog-middle-inactive.argb"), keys
    assert keys.get("button-dialog-close", "").endswith("chrome/button-dialog-close.argb"), keys
    assert keys.get("button-dialog-zoom", "").endswith("chrome/button-dialog-zoom.argb"), keys
    assert os.path.isfile(os.path.join(out, "chrome", "bar-dialog-left.argb"))
    # Same art, but a right-pinned zoom box: no span, no cluster.
    layo2 = dict(layo)
    layo2[128] = _chrome_layo_128(5)
    out2 = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out2, "patterns"))
    keys2 = tool.write_theme_chrome("Plain", pxm, ppats, out2, {}, layo2, plut)
    assert "title-cluster" not in keys2, keys2
    assert "bar-span" not in keys2, keys2
    assert "bar-span-inactive" not in keys2, keys2
    print("ok    left-clustered themes gain a bar span; others keep one span")


test_parse()
test_end_to_end()
test_sound_set_from_theme_file()
test_clut_positional()
test_wctb()
test_cicn()
test_chrome_slots()
test_wnd_chrome()
test_k2_scrollbars()
test_layo_title_items()
test_control_faces()
test_decode_frme()
test_frme_button_face()
test_button_frame_follows_layout_pattern()
test_menu_background_from_layout_frame()
test_scen()
test_pointers()
test_system_sounds()
test_apple_menu()
test_standard_icon_ids()
test_apple_menu_reads_icon_suite()
test_scen_patt_epic()
test_wallpaper_size_filter()
test_theme_icons_share_system_palette()
test_theme_art_writes_no_boot()
test_sfnt_to_ttf()
test_file_mode_finds_apple_menu()
test_file_mode_finds_system_fallback_layouts()
test_write_theme_pfonts()
test_filtered_png_reads()
test_theme_own_icons_win()
test_write_unique_reuses_identical()
test_auto_colours_need_true_gray()
test_pattern_chrome_approximates()
test_fonts_dir_follows_system_folder()
test_file_mode_uses_explicit_fonts_without_pillow()
test_theme_system_folder()
test_system_resources_icons_win()
test_file_icon_decodes()
test_theme_chrome_decodes()
test_theme_chrome_twopart()
test_bar_tiles_align()
test_bar_tiles_fit_window()
test_frame_left_rail()
test_frame_rails_trim_clear_outer_edge()
test_frame_pxm_bottom_rail()
test_frame_corners_are_caps_not_rails()
test_small_grow_box()


def test_theme_chrome_reordered_layout():
    # Gizmo lists its frame and grow-box records before the title bar, and
    # carries both LTR and RTL title caps. Taking the first three drawable
    # records skins the bar with the bottom corners and left planter; the
    # title group's attribute bit and the pxm# names keep the bar's own
    # left/middle/right pieces.
    pxm = {
        6170: [_pxm_edged(8, 4)],     # bottom corners, first in the file
        6173: [_pxm_edged(15, 19)],   # left planter
        6177: [_pxm_edged(14, 38)],   # left vine
        6174: [_pxm_edged(15, 19)],   # right planter
        6178: [_pxm_edged(14, 38)],   # right vine
        6181: [_pxm_edged(14, 13)],   # titlebar left
        6185: [_pxm_edged(7, 13)],    # titlebar right
        6182: [_pxm_edged(13, 13)],   # RTL left, not the bar
        6183: [_pxm_edged(8, 13)],    # RTL right, not the bar
        6155: [_pxm_edged(64, 8)],    # title placard
        200: [_pxm_edged(13, 13)],    # close box
        356: [_pxm_layers(7, 10, 1)], # progress fill, not pxm 1150
    }
    layo = {128: _layo_resource([], [
        (0, 259, 0x120, (1, -2, -1, -4), b"pxm#", 6170, 1, 0),
        (0, 258, 0x120, (1, -2, -1, -4), b"plut", -64, 1, 0),
        (0, 258, 0x120, (1, -2, -1, -4), b"plut", -63, 1, 0),
        (0, 258, 0x120, (1, -2, -1, -4), b"pxm#", 6173, 1, 0),
        (0, 258, 0x120, (1, -2, -1, -4), b"pxm#", 6177, 1, 0),
        (2, 256, 0x120, (1, -2, -1, -4), b"pxm#", 6174, 1, 0),
        (2, 256, 0x120, (1, -2, -1, -4), b"pxm#", 6178, 1, 0),
        (0, 290, 0x121, (1, -2, -1, -4), b"pxm#", 6181, 1, 0),
        (0, 258, 0x121, (1, -2, -1, -4), b"pxm#", 6185, 1, 0),
        (0, 290, 0x121, (1, -2, -1, -4), b"pxm#", 6182, 1, 0),
        (0, 258, 0x121, (1, -2, -1, -4), b"pxm#", 6183, 1, 0),
        (0, 250, 0x121, (1, -2, -1, -4), b"plut", -65, 1, 0),
        (0x80, 0, 0x121, (1, -2, -1, -4), b"plut", -65, 1, 0),
        (0x80, 0, 0x121, (1, -2, -1, -4), b"plut", -66, 1, 0),
        (0x80, 0, 0x121, (1, -2, -1, -4), b"pxm#", 6155, 1, 0),
        (32, 2, 0x125, (1, -2, -1, -4), b"pxm#", 200, 1, 0),
    ]), 256: _layo_resource([], [
        (0, 32, 0x300, (1, -2, -1, -4), b"plut", -28, 1, 0),
        (0, 32, 0x300, (1, -2, -1, -4), b"plut", -28, 1, 0),
    ]), 257: _layo_resource([], [
        (0, 0, 0x100, (1, -2, -1, -4), b"plut", -72, 1, 0),
    ]), 520: _layo_resource([], [
        (0, 0x21, 0x100, (1, -2, -1, -4), b"pxm#", 356, 1, 0),
    ])}
    plut = {387: _plut_body({64: (9001, (255, 255, 255)),
        65: (9005, (255, 255, 255)), 61: (9006, (255, 255, 255)),
        27: (9002, (255, 255, 255)), 71: (0, (255, 255, 255)),
        63: (9003, (255, 255, 255)), 62: (9004, (255, 255, 255))})}
    ppats = [(9001, _ppat_body_wide(16, 16)), (9002, _ppat_body_wide(1, 16)),
        (9003, _ppat_body_wide(8, 8)), (9004, _ppat_body_wide(8, 8)),
        (9005, _ppat_body_wide(8, 16)), (9006, _ppat_body_wide(8, 16))]
    names = {6170: "Doc Win Bottom Corners",
        6173: "Doc Win Left Planter", 6177: "Doc Win L Vine",
        6174: "Dow Win Right Planter", 6178: "Doc Win R Vine",
        6181: "Doc Win TItlebar Left No Close",
        6185: "Doc Win Titlebar Right",
        6182: "Doc Win TItlebar RTL L No Close",
        6183: "Doc Win TItlebar RTL Right"}
    out = tempfile.mkdtemp() + "/theme"
    keys = tool.write_theme_chrome("Gizmo", pxm, ppats, out, [], layo, plut, names)
    assert keys.get("menu-bar-image", "").endswith("chrome/menu-bar-image.argb"), keys
    assert keys.get("menu-background") == "ffffff", keys
    assert _png_size(os.path.join(out, "chrome", "bar-left.png")) == (14, tool.ZACOS_BAR_HEIGHT)
    # A plut/ppat bar fill keeps its natural pattern height; the compositor
    # scales it to the title row, so a 16-row gradient is not flattened.
    assert _png_size(os.path.join(out, "chrome", "bar-middle.png")) == (16, 16)
    assert _png_size(os.path.join(out, "chrome", "bar-span.png")) == (8, 16)
    assert _png_size(os.path.join(out, "chrome", "bar-title.png")) == (64, 8)
    assert _png_size(os.path.join(out, "chrome", "bar-right.png")) == (7, tool.ZACOS_BAR_HEIGHT)
    assert _png_size(os.path.join(out, "chrome", "document-left.png")) == (14, 38)
    # The active right edge is the plut fill (the red rail), not the named
    # RTL "right vine" variant, so the sides stay asymmetric.
    assert _png_size(os.path.join(out, "chrome", "document-right.png")) == (8, 8)
    assert _png_size(os.path.join(out, "chrome", "document-left-cap.png")) == (15, 19)
    assert _png_size(os.path.join(out, "chrome", "document-right-cap.png")) == (15, 19)
    assert _png_size(os.path.join(out, "chrome", "document-bottom.png")) == (8, 8)
    assert _png_size(os.path.join(out, "chrome", "progress-fill.png")) == (7, 10)
    print("ok    title-bar and frame-side records keep their named art when reordered")


def test_window_layouts():
    # Window layouts keep the layout's transparent gaps and title-variable
    # edges, and write the tiles the compositor draws.
    coords = [
        (0, -16, -1, 0, 0, 0),   # 1: top - 16
        (2, 0, -2, 0, 0, -4),    # 2: title centre
        (0, -5, -1, 0, 0, 0),    # 3: top - 5
        (0, 4, -2, 0, 0, 0),     # 4: left + 4
        (0, -4, -4, 0, 0, 0),    # 5: right - 4
        (0, -16, -2, 0, 0, 0),   # 6: left - 16
        (1, -2, 2, 0, 0, 0),     # 7: centre - 2 (title variable)
        (1, 2, 2, 0, 0, 0),      # 8: centre + 2 (title variable)
        (1, -8, -1, 0, 0, 0),    # 9: top - 8 (title variable)
        (1, -10, 2, 0, 0, 0),    # 10: centre - 10 (title variable)
        (1, 10, 2, 0, 0, 0),     # 11: centre + 10 (title variable)
    ]
    items = [
        (0x80, 0, 0x123, (9, 7, 3, 8), b"NULL", 0, 1, 0),
        (0x80, 0, 0x121, (9, 7, -1, 8), b"plut", -3, 1, 0),
        (0x80, 0, 0x121, (1, 4, -1, 10), b"plut", -1, 1, 0),
        (0x80, 0, 0x121, (1, 11, -1, 5), b"plut", -2, 1, 0),
        (0x20, 0x2, 0x125, (1, 6, -1, -2), b"pxm#", 200, 1, 0),
    ]
    layo = {128: _layo_resource(coords, items)}
    plut = {387: _plut_body({0: (0, (255, 0, 0)),
                             1: (0, (0, 0, 255)),
                             2: (0, (0, 0, 0))})}
    pxm = {200: [_pxm_edged(16, 16)]}
    out = tempfile.mkdtemp() + "/theme"
    os.makedirs(os.path.join(out, "chrome"))
    keys = tool.write_theme_layouts(out, pxm, [], layo, plut, {}, [], 15)
    assert keys.get("layouts") == "chrome/layouts.txt", keys
    manifest = open(os.path.join(out, "chrome", "layouts.txt")).read()
    assert "margins document 16 20 0 0" in manifest, manifest
    assert "item color #000000 0x80 0x0 1 9 7 -1 8 7" in manifest, manifest
    assert "item color #ff0000 0x80 0x0 1 1 4 -1 10 4" in manifest, manifest
    assert "item color #0000ff 0x80 0x0 1 1 11 -1 5 1" in manifest, manifest
    assert "box close 0x20 0x2 1 6 -1 -2" in manifest, manifest
    assert "slot 0x80 0x0 9 7 3 8" in manifest, manifest
    assert os.path.isfile(os.path.join(out, "chrome", "layout", "pxm-200-0.png"))
    print("ok    window layouts keep title-variable edges and transparent gaps")



def test_theme_icons_scale_and_clear_stale():
    palette = [(i, (i, i, i)) for i in range(256)]
    out = tempfile.mkdtemp() + "/theme"
    icons = os.path.join(out, "icons")
    os.makedirs(icons)
    stale = os.path.join(icons, "disk-32.png")
    with open(stale, "wb") as f:
        f.write(b"old")
    tool.write_theme_icons({}, [(9, palette)], out)
    assert not os.path.exists(stale), "a stale icon is removed when the source lacks it"
    assert not os.path.exists(os.path.join(icons, "disk-16.png"))
    # Without System Resources, the System file has only the flat 16px
    # generic -3995 disk; the Finder's desktop drive (29010) fills in.
    tool.write_theme_icons({
        (b"icl8", 29010): [bytes([1]) * 1024],
        (b"ics8", 29010): [bytes([2]) * 256],
        (b"ics4", -3995): [bytes([3]) * 128],
    }, [(9, palette)], out)
    assert _png_size(os.path.join(icons, "disk-16.png")) == (16, 16)
    assert _png_size(os.path.join(icons, "disk-32.png")) == (32, 32), \
        "the Finder's desktop drive fills the disk kind"
    assert _png_pixels(os.path.join(icons, "disk-32.png"))[1:4] == bytes((255, 255, 204)), \
        "the Finder's desktop drive is used when -3995 has only 16px art"
    # System Resources' high-depth -3995 icon suite is the drive Mac OS 9
    # actually draws; it wins over the Finder's low-depth 29010.
    tool.write_theme_icons({
        (b"icl8", -3995): [bytes([4]) * 1024],
        (b"icl8", 29010): [bytes([1]) * 1024],
    }, [(9, palette)], out)
    assert _png_pixels(os.path.join(icons, "disk-32.png"))[1:4] == \
        bytes(tool.macicons.resolve_palette([])[4][1]), \
        "System Resources' hard disk suite wins over the Finder's drive"
    # A theme's own -3995 art still wins over both helpers.
    tool.write_theme_icons({
        (b"icl4", -3995): [bytes([0x33]) * 512],
        (b"icl8", 29010): [bytes([1]) * 1024],
    }, [(9, palette)], out, theme_keys={(b"icl4", -3995)})
    assert _png_pixels(os.path.join(icons, "disk-32.png"))[1:4] == bytes((221, 0, 0)), \
        "the theme's own hard disk art wins"
    # Without the Finder family, the System's 16px disk still scales up.
    tool.write_theme_icons({(b"ics4", -3995): [bytes([1]) * 128],
                            (b"ics#", -3995): [b"\xff" * 64]}, [(9, palette)], out)
    assert _png_size(os.path.join(icons, "disk-32.png")) == (32, 32), \
        "the System's small hard disk is the fallback"
    print("ok    System Resources' hard disk wins; 29010 and the 16px icon fall back")


def test_resource_map_bounds():
    # A corrupt map can name thousands of types that all read the same
    # 100 KB body: without a byte budget the parser copies it until memory
    # runs out (an AppleDouble header once did this on a 365 KB file).
    body = struct.pack(">I", 100000) + b"\x00" * 100000
    data_offset = 256
    data_length = len(body)
    map_offset = data_offset + data_length
    types = 3000
    type_list = struct.pack(">H", types - 1)
    shared_ref = 2 + types * 8
    for _ in range(types):
        type_list += struct.pack(">4sHH", b"icl8", 0, shared_ref)
    type_list += struct.pack(">hH", 0, 0xFFFF) + b"\x00" + struct.pack(">I", 0)[1:] + struct.pack(">I", 0)
    map_length = 28 + len(type_list)
    data = struct.pack(">IIII", data_offset, map_offset, data_length, map_length)
    data += b"\x00" * (data_offset - 16) + body
    data += struct.pack(">IHH", 0, 0, 0) + struct.pack(">HH", 28, 0) + type_list
    items = tool.parse_resource_fork(data)
    assert len(items) < types, "the map was not followed to the end"
    assert sum(len(b) for _t, _i, b in items) <= 64 * 1024 * 1024, "byte budget enforced"
    print("ok    a corrupt resource map cannot copy one body without bound")


test_layo_title_items_out_of_order()
test_layo_title_items_named_right_tab()
test_layo_title_items_named_left_corner()
test_named_scrollbar_parts()
test_dark_menu_bar_gets_dark_face()
test_theme_chrome_reordered_layout()
test_window_layouts()
test_short_bar_pattern_repeats()
test_theme_icons_scale_and_clear_stale()
test_resource_map_bounds()
print("OK")
