import importlib.util
import glob
import hashlib
import json
import re
import os
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
from hfs_fixture import make_hfs_image
import macicons

binary = sys.argv[1]


def png_first_rgb(path):
    """The RGB of a PNG's first pixel (the writers use filter 0)."""
    import zlib
    blob = open(path, "rb").read()
    pos, raw = 8, b""
    while pos + 8 <= len(blob):
        length = struct.unpack(">I", blob[pos:pos + 4])[0]
        if blob[pos + 4:pos + 8] == b"IDAT":
            raw += blob[pos + 8:pos + 8 + length]
        pos += 12 + length
    pixels = zlib.decompress(raw)
    return pixels[1:4]


# A valid HFS resource fork: 16-byte header, the resource data section
# (each resource prefixed by a 4-byte length), then the resource map whose
# reference entries carry each resource's real data offset.
def build_fork(resources):
    data_offset = 256
    data = b""
    offsets = []
    for rtype, res_id, body in resources:
        offsets.append((rtype, res_id, len(data)))
        data += struct.pack(">I", len(body)) + body

    from collections import OrderedDict
    counts = OrderedDict()
    for rtype, res_id, body in resources:
        counts.setdefault(rtype, 0)
        counts[rtype] += 1

    header_size = 2 + 8 * len(counts)
    cursor = header_size
    type_list = struct.pack(">H", len(counts) - 1)
    for rtype, n in counts.items():
        type_list += struct.pack(">4sHH", rtype, n - 1, cursor)
        cursor += 12 * n
    for rtype, n in counts.items():
        for rt, rid, off in offsets:
            if rt != rtype:
                continue
            type_list += struct.pack(">h", rid)
            type_list += struct.pack(">H", 0xFFFF)
            type_list += bytes([0])
            type_list += struct.pack(">I", off)[1:]
            type_list += struct.pack(">I", 0)

    map_offset = data_offset + len(data)
    map_size = 28 + len(type_list)
    header = struct.pack(">IIII", data_offset, map_offset, len(data), map_size)
    name_list = 28 + len(type_list)
    return header + b"\x00" * (data_offset - 16) + data + \
        struct.pack(">IIII", data_offset, map_offset, len(data), map_size) + \
        struct.pack(">IHH", 0, 0, 0) + struct.pack(">HH", 28, name_list) + type_list


def make_snd(samples=b"\x80\x40\xc0\x80"):
    """A format 1 snd: one buffer command, a standard header, PCM samples."""
    head = struct.pack(">HHHI", 1, 1, 5, 0) + struct.pack(">H", 1)
    head += struct.pack(">HHI", 0x8051, 0, len(head) + 8)
    header = struct.pack(">IIIII", 0, len(samples), 22050 << 16, 0, 0) + struct.pack(">BB", 0, 60)
    return head + header + samples


def make_theme_file(directory):
    icl8 = b"\x00" * 1024
    icn = b"\xff" * 128 + b"\xff" * 128
    clut = struct.pack(">I", 0) + struct.pack(">HH", 0, 0)
    for i in range(1):
        clut += struct.pack(">HHHH", i, i * 255, i * 255, i * 255)
    fork = build_fork([(b"icl8", 1024, icl8), (b"ICN#", 1024, icn), (b"clut", 200, clut)])
    path = os.path.join(directory, "Test Theme copy")
    with open(path, "wb") as f:
        f.write(fork)
    return path


def make_system_file(directory):
    """A minimal System fork: an Apple menu icon, a standard icon and a clut,
    enough for the Platinum-from-System-Folder mode."""
    clut = struct.pack(">I", 0) + struct.pack(">HH", 0, 0)
    clut += struct.pack(">HHHH", 0, 0, 0, 0)
    fork = build_fork([
        (b"icl8", 1024, b"\x00" * 1024),
        (b"ICN#", 1024, b"\xff" * 128 + b"\xff" * 128),
        (b"icl8", -3999, b"\x00" * 1024),
        (b"ICN#", -3999, b"\xff" * 128),
        (b"ics8", -16386, b"\x00" * 256),
        (b"ics#", -16386, b"\xff" * 128),
        (b"clut", 200, clut),
    ])
    path = os.path.join(directory, "System")
    with open(path, "wb") as f:
        f.write(fork)
    return path


def run(binary, file, name, env):
    return subprocess.run([binary, "--file", file, "--name", name],
                          env=env, capture_output=True, text=True, timeout=60)


# 1. A file with no Mac OS 9 artwork: the installer says so.
empty = tempfile.mkdtemp()
with open(os.path.join(empty, "a.png"), "wb") as f:
    f.write(b"png")
env = dict(os.environ)
env["XDG_CONFIG_HOME"] = tempfile.mkdtemp()
env["XDG_DATA_HOME"] = tempfile.mkdtemp()
env["HOME"] = tempfile.mkdtemp()
env["QT_QPA_PLATFORM"] = "offscreen"
r = run(binary, os.path.join(empty, "a.png"), "Test", env)
assert r.returncode != 0, "an artless file is refused"
assert "no Mac OS 9 artwork" in r.stderr, "the message names the cause"
print("ok    artless file is refused with instructions")

# 1b. Apple Platinum is Mac OS 9's built-in appearance, not a theme file:
# its file is a stub, so say so and install nothing.
plat = tempfile.mkdtemp()
plat_file = os.path.join(plat, "Apple Platinum")
os.replace(make_theme_file(plat), plat_file)
envp = dict(os.environ)
pconfig = tempfile.mkdtemp()
envp["XDG_CONFIG_HOME"] = pconfig
envp["XDG_DATA_HOME"] = tempfile.mkdtemp()
envp["HOME"] = tempfile.mkdtemp()
envp["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--file", plat_file], env=envp,
                   capture_output=True, text=True, timeout=60)
assert r.returncode == 0, r.stderr
assert "not a theme file" in r.stderr, "the message explains Apple Platinum"
assert "Silver Coat" in r.stderr, "and points at the built-in Platinum"
assert not os.path.exists(os.path.join(pconfig, "zacos9", "themes", "Apple Platinum")), \
    "no theme bundle is written for the stub"
print("ok    Apple Platinum stub is explained, not installed")

# 1c. Apple Platinum from the user's own System Folder: no theme file, the
# built-in chrome and Pewter desktop, with the System's own artwork.
src = tempfile.mkdtemp()
system = make_system_file(src)
# System Resources' -3995 suite is the Mac OS 9 desktop drive. The
# Finder's 29010 is only the fallback for older copies without it.
with open(os.path.join(src, "System Resources"), "wb") as f:
    f.write(build_fork([(b"icl8", -3995, b"\x04" * 1024)]))
with open(os.path.join(src, "Finder"), "wb") as f:
    f.write(build_fork([(b"icl8", 29010, b"\x01" * 1024)]))
envp = dict(os.environ)
pconfig = tempfile.mkdtemp()
pdata = tempfile.mkdtemp()
envp["XDG_CONFIG_HOME"] = pconfig
envp["XDG_DATA_HOME"] = pdata
envp["HOME"] = tempfile.mkdtemp()
envp["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--platinum", "--system", system, "--batch"],
                   env=envp, capture_output=True, text=True, timeout=60)
assert r.returncode == 0, r.stderr
bundle = os.path.join(pconfig, "zacos9", "themes", "Apple Platinum")
conf = open(os.path.join(bundle, "theme.conf")).read()
assert "name=Apple Platinum" in conf and "pattern=pewter" in conf, conf
assert "source=" not in conf, "a built theme must not be rebuilt as an imported one"
assert os.path.isfile(os.path.join(bundle, "apple-menu.png")), "Apple menu icon written"
assert os.path.isfile(os.path.join(bundle, "menu-icon.png")), "Zac menu icon written"
assert png_first_rgb(os.path.join(bundle, "icons", "disk-32.png")) == \
    bytes(macicons.resolve_palette([])[4][1]), \
    "System Resources' drive icon wins over the Finder's 29010"
presets = glob.glob(os.path.join(pdata, "zacos9", "appearance", "Theme Files", "*.json"))
platinum = [json.load(open(p)) for p in presets]
platinum = [p for p in platinum if p.get("name") == "Apple Platinum"]
assert len(platinum) == 1, presets
settings = platinum[0]["settings"]
assert settings.get("theme-bundle") == "Apple Platinum" and settings.get("pattern") == "pewter", settings
desktop = open(os.path.join(pconfig, "zacos9", "desktop.conf")).read()
assert "theme-bundle=Apple Platinum" in desktop and "pattern=pewter" in desktop, desktop
assert "appearance-theme=" in desktop, desktop
print("ok    Apple Platinum is built from the System Folder with Pewter")

# 1c-2. An older copy can have the System file but no System Resources.
# Apple Platinum merges the missing fork out of Old Dog's startup disk,
# then draws the drive from its -3995 suite instead of the Finder's 29010.
homeSR = tempfile.mkdtemp()
os.makedirs(os.path.join(homeSR, "Classic"))
bareSR = os.path.join(homeSR, "Classic", "System")
os.replace(make_system_file(os.path.join(homeSR, "Classic")), bareSR)
with open(os.path.join(homeSR, "Classic", "Finder"), "wb") as f:
    f.write(build_fork([(b"icl8", 29010, b"\x01" * 1024)]))
# A data-only System Resources is no better than none: its fork must be
# merged from the disk too.
with open(os.path.join(homeSR, "Classic", "System Resources"), "wb") as f:
    f.write(b"data fork only")
with open(os.path.join(homeSR, "Classic", "Macintosh HD.dsk"), "wb") as f:
    f.write(b"\x00" * 1024 + b"BD" + b"\x00" * 2048)
mountSR = tempfile.mkdtemp()
macsfSR = os.path.join(mountSR, "System Folder")
os.makedirs(os.path.join(macsfSR, ".rsrc"))
with open(os.path.join(macsfSR, ".rsrc", "System"), "wb") as f:
    f.write(open(bareSR, "rb").read())
with open(os.path.join(macsfSR, ".rsrc", "System Resources"), "wb") as f:
    f.write(build_fork([(b"icl8", -3995, b"\x04" * 1024)]))
fakebinSR = tempfile.mkdtemp()
toolSR = os.path.join(fakebinSR, "zacos9-mac-disks")
with open(toolSR, "w") as f:
    f.write('#!/bin/sh\nif [ "$1" = mount ]; then\n'
            '  printf \'{"paths":["%s"],"devices":["fake0"]}\\n\' "$FAKE_MOUNT"\nfi\nexit 0\n')
os.chmod(toolSR, 0o755)
envSR = dict(os.environ)
configSR = tempfile.mkdtemp()
envSR["HOME"] = homeSR
envSR["XDG_CONFIG_HOME"] = configSR
envSR["XDG_DATA_HOME"] = tempfile.mkdtemp()
envSR["PATH"] = fakebinSR + ":" + envSR["PATH"]
envSR["FAKE_MOUNT"] = mountSR
envSR["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--platinum", "--system", bareSR, "--batch"],
                   env=envSR, capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
copiedSR = os.path.join(homeSR, "Classic", "System Folder")
assert os.path.isfile(os.path.join(copiedSR, ".rsrc", "System Resources")), \
    "the missing System Resources fork is copied from Old Dog's disk"
bundleSR = os.path.join(configSR, "zacos9", "themes", "Apple Platinum")
assert png_first_rgb(os.path.join(bundleSR, "icons", "disk-32.png")) == \
    bytes(macicons.resolve_palette([])[4][1]), \
    "the copied System Resources drive wins over the Finder's 29010"
assert "without System Resources" not in r.stderr, r.stderr
print("ok    a missing System Resources fork is merged from Old Dog's disk")

# 1c-3. When Old Dog's disk is not available either, the theme still builds
# with the Finder fallback, but says so and points at Startup Disk.
homeWarn = tempfile.mkdtemp()
os.makedirs(os.path.join(homeWarn, "Classic"))
bareWarn = os.path.join(homeWarn, "Classic", "System")
os.replace(make_system_file(os.path.join(homeWarn, "Classic")), bareWarn)
with open(os.path.join(homeWarn, "Classic", "Finder"), "wb") as f:
    f.write(build_fork([(b"icl8", 29010, b"\x01" * 1024)]))
envWarn = dict(os.environ)
configWarn = tempfile.mkdtemp()
envWarn["HOME"] = homeWarn
envWarn["XDG_CONFIG_HOME"] = configWarn
envWarn["XDG_DATA_HOME"] = tempfile.mkdtemp()
envWarn["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--platinum", "--system", bareWarn, "--batch"],
                   env=envWarn, capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
assert "System Resources" in r.stderr and "Startup Disk" in r.stderr, r.stderr
bundleWarn = os.path.join(configWarn, "zacos9", "themes", "Apple Platinum")
assert png_first_rgb(os.path.join(bundleWarn, "icons", "disk-32.png")) == \
    bytes(macicons.resolve_palette([])[1][1]), \
    "without either source the Finder's 29010 remains the fallback"
print("ok    a missing System Resources warns and points at Startup Disk")

# 1d. A Netatalk/Old Dog copy: System and Finder are data forks with their
# resource forks in .rsrc. The resource fork must win, or the Apple menu
# icon and standard icons are lost.
src = tempfile.mkdtemp()
os.makedirs(os.path.join(src, ".rsrc"))
os.replace(make_system_file(src), os.path.join(src, ".rsrc", "System"))
with open(os.path.join(src, "System"), "wb") as f:
    f.write(b"data fork only")
envp = dict(os.environ)
pconfig = tempfile.mkdtemp()
pdata = tempfile.mkdtemp()
envp["XDG_CONFIG_HOME"] = pconfig
envp["XDG_DATA_HOME"] = pdata
envp["HOME"] = tempfile.mkdtemp()
envp["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--platinum", "--system", src, "--batch"],
                   env=envp, capture_output=True, text=True, timeout=60)
assert r.returncode == 0, r.stderr
bundle = os.path.join(pconfig, "zacos9", "themes", "Apple Platinum")
conf = open(os.path.join(bundle, "theme.conf")).read()
assert "source=" not in conf, conf
assert os.path.isfile(os.path.join(bundle, "apple-menu.png")), "the .rsrc Apple menu icon is used"
assert os.path.isdir(os.path.join(bundle, "icons")) and os.listdir(os.path.join(bundle, "icons")), \
    "the .rsrc standard icons are used"
print("ok    the .rsrc System fork wins over the data fork")

# 2. A theme file's resource fork: the installer succeeds and names it.
src = tempfile.mkdtemp()
theme = make_theme_file(src)
env2 = dict(os.environ)
config = tempfile.mkdtemp()
data = tempfile.mkdtemp()
env2["XDG_CONFIG_HOME"] = config
env2["XDG_DATA_HOME"] = data
env2["HOME"] = tempfile.mkdtemp()
env2["QT_QPA_PLATFORM"] = "offscreen"
# No --name: the name is inherited from the file ("Test Theme").
r = subprocess.run([binary, "--file", theme], env=env2,
                   capture_output=True, text=True, timeout=60)
assert r.returncode == 0, r.stderr
out = os.path.join(config, "zacos9", "themes", "Test Theme")
assert os.path.isfile(os.path.join(out, "menu-icon.png")), "menu icon written"
assert os.path.isfile(os.path.join(out, "theme.conf")), "theme.conf written"

# 2b. Version dots survive naming; a leading ._ is stripped; " copy" is
# dropped. NeXTheme 1.0.1 and 1.0.2 must land in distinct bundles.
def theme_bytes():
    icl8 = b"\x00" * 1024
    icn = b"\xff" * 128 + b"\xff" * 128
    clut = struct.pack(">I", 0) + struct.pack(">HH", 0, 0)
    clut += struct.pack(">HHHH", 0, 0, 0, 0)
    return build_fork([(b"icl8", 1024, icl8), (b"ICN#", 1024, icn), (b"clut", 200, clut)])

# 2a. --no-apply rebuilds a bundle without making it the current theme:
# the Appearance catalogue uses it when an extractor update rebuilds the
# installed themes, so one import cannot cycle the desktop through them.
srcNo = tempfile.mkdtemp()
themeNo = make_theme_file(srcNo)
configNo = tempfile.mkdtemp()
dataNo = tempfile.mkdtemp()
envNo = dict(os.environ)
envNo["XDG_CONFIG_HOME"] = configNo
envNo["XDG_DATA_HOME"] = dataNo
envNo["HOME"] = tempfile.mkdtemp()
envNo["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--file", themeNo, "--name", "No Apply",
                    "--no-apply"], env=envNo, capture_output=True, text=True,
                   timeout=120)
assert r.returncode == 0, r.stderr
assert os.path.isfile(os.path.join(configNo, "zacos9", "themes", "No Apply",
                                   "theme.conf")), "the bundle is rebuilt"
desktopNo = os.path.join(configNo, "zacos9", "desktop.conf")
if os.path.exists(desktopNo):
    with open(desktopNo) as f:
        desktop_text = f.read()
    assert "theme-bundle=No Apply" not in desktop_text, desktop_text
    assert "appearance-theme=" not in desktop_text, desktop_text

envN = dict(os.environ)
configN = tempfile.mkdtemp()
dataN = tempfile.mkdtemp()
envN["XDG_CONFIG_HOME"] = configN
envN["XDG_DATA_HOME"] = dataN
envN["QT_QPA_PLATFORM"] = "offscreen"
srcdir = tempfile.mkdtemp()
for filename, expected in [("NeXTheme 1.0.1", "NeXTheme 1.0.1"),
                           ("NeXTheme 1.0.2", "NeXTheme 1.0.2"),
                           ("Aqua v2.0.1", "Aqua v2.0.1"),
                           ("._Foo", "Foo"),
                           ("Bar copy", "Bar")]:
    with open(os.path.join(srcdir, filename), "wb") as f:
        f.write(theme_bytes())
    r = subprocess.run([binary, "--file", os.path.join(srcdir, filename)], env=envN,
                       capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, (filename, r.stderr)
    out = os.path.join(configN, "zacos9", "themes", expected)
    assert os.path.isfile(os.path.join(out, "theme.conf")), "bundle kept full name: " + expected
assert os.path.isdir(os.path.join(configN, "zacos9", "themes", "NeXTheme 1.0.1")), \
    "1.0.1 keeps its own bundle"
assert os.path.isdir(os.path.join(configN, "zacos9", "themes", "NeXTheme 1.0.2")), \
    "1.0.2 keeps its own bundle"
assert not os.path.exists(os.path.join(configN, "zacos9", "themes", "NeXTheme 1.0")), \
    "no version-stripped bundle collides"
print("ok    theme names keep version dots and drop ._ prefixes")
# 3. A Mac OS 9 tree: fonts install, the program font applies, and the
# theme works without the real ~/Classic (HOME points at the temp tree).
def build_scen(items):
    header = struct.pack(">III", 0x00010000, 0x40000000, len(items))
    headers, pool = b"", b""
    for tag, value in items:
        headers += struct.pack(">4sIII", tag, 0, 0x40000000, len(pool))
        pool += value
    return header + headers + struct.pack(">I", len(pool)) + pool


# 2c. Mac OS 9 sound sets keep their resource fork through the import. The
# System Folder copy keeps every fork in .rsrc/NAME; copying only the data
# fork left every set "no supported sound events" in the Sound Sets window.
sound_root = tempfile.mkdtemp()
sound_system = os.path.join(sound_root, "Classic", "System Folder")
os.makedirs(os.path.join(sound_system, ".rsrc"))
with open(os.path.join(sound_system, ".rsrc", "System"), "wb") as f:
    f.write(build_fork([(b"ics8", -16386, b"\x07" * 256),
                        (b"ics#", -16386, b"\x00" * 64)]))
sound_sets = os.path.join(sound_system, "Appearance", "Sound Sets")
os.makedirs(os.path.join(sound_sets, ".rsrc"))
with open(os.path.join(sound_sets, "Test Set"), "wb") as f:
    f.write(b"data fork")
sound_set_fork = build_fork([(b"snd ", 1, make_snd()),
                             (b"sdid", 1, b"btnp#Press#ui#Button press")])
with open(os.path.join(sound_sets, ".rsrc", "Test Set"), "wb") as f:
    f.write(sound_set_fork)
# The kernel HFS mount exposes a resource fork as NAME/rsrc: a set then
# looks like a folder holding only that fork.
kernel_set = os.path.join(sound_sets, "Kernel Set")
os.makedirs(kernel_set)
with open(os.path.join(kernel_set, "rsrc"), "wb") as f:
    f.write(sound_set_fork)
sound_scen = build_scen([(b"name", b"\x0bSound Theme"),
                         (b"sndt", b"\x08Test Set")])
sound_theme = os.path.join(sound_root, "Sound Theme")
with open(sound_theme, "wb") as f:
    f.write(build_fork([
        (b"icl8", 1024, b"\x00" * 1024),
        (b"ICN#", 1024, b"\xff" * 128 + b"\xff" * 128),
        (b"clut", 200, struct.pack(">I", 0) + struct.pack(">HH", 0, 0) +
                   struct.pack(">HHHH", 0, 0, 0, 0)),
        (b"scen", 2000, sound_scen),
    ]))
envS = dict(os.environ)
configS = tempfile.mkdtemp()
dataS = tempfile.mkdtemp()
envS["HOME"] = sound_root
envS["XDG_CONFIG_HOME"] = configS
envS["XDG_DATA_HOME"] = dataS
envS["QT_QPA_PLATFORM"] = "offscreen"
r = run(binary, sound_theme, "Sound Theme", envS)
assert r.returncode == 0, r.stderr
sound_themes = os.path.join(dataS, "zacos9", "appearance", "Sound Sets")
with open(os.path.join(sound_themes, "Test Set"), "rb") as f:
    assert f.read() == sound_set_fork, "the set's resource fork is imported, not its data fork"
with open(os.path.join(sound_themes, "Kernel Set"), "rb") as f:
    assert f.read() == sound_set_fork, "a NAME/rsrc fork becomes the set file"
expected_id = "user:" + hashlib.sha256(b"Test Set").hexdigest()[:32]
preset = json.load(open(glob.glob(os.path.join(
    dataS, "zacos9", "appearance", "Theme Files", "*.json"))[0]))
assert preset["settings"].get("sound-theme") == expected_id, preset
with open(os.path.join(configS, "zacos9", "desktop.conf")) as f:
    assert "sound-theme=" + expected_id in f.read(), "the theme's set is selected"
catalog = json.loads(subprocess.check_output([
    sys.executable,
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                 "shell", "panels", "zacos9-soundthemes"),
    sound_themes, tempfile.mkdtemp()], text=True))
assert any(theme["name"] == "Test Set" and "button-click" in theme["events"]
           for theme in catalog["themes"]), catalog
print("ok    a System Folder sound set keeps its fork and reaches Sound Sets")


# 2d. A Kaleidoscope scheme's own WindowShade sounds become a folder set,
# so they are selectable in Sound Sets instead of only as alert sounds.
scheme_root = tempfile.mkdtemp()
scheme_path = os.path.join(scheme_root, "Scheme")
with open(scheme_path, "wb") as f:
    f.write(build_fork([
        (b"icl8", 1024, b"\x00" * 1024),
        (b"ICN#", 1024, b"\xff" * 128 + b"\xff" * 128),
        (b"clut", 200, struct.pack(">I", 0) + struct.pack(">HH", 0, 0) +
                   struct.pack(">HHHH", 0, 0, 0, 0)),
        (b"snd ", -14336, make_snd()),
        (b"snd ", -14335, make_snd()),
    ]))
envScheme = dict(os.environ)
configScheme = tempfile.mkdtemp()
dataScheme = tempfile.mkdtemp()
envScheme["HOME"] = tempfile.mkdtemp()
envScheme["XDG_CONFIG_HOME"] = configScheme
envScheme["XDG_DATA_HOME"] = dataScheme
envScheme["QT_QPA_PLATFORM"] = "offscreen"
r = run(binary, scheme_path, "Scheme", envScheme)
assert r.returncode == 0, r.stderr
scheme_set = os.path.join(dataScheme, "zacos9", "appearance", "Sound Sets",
                          "Scheme Sounds")
with open(os.path.join(scheme_set, "theme.json")) as f:
    events = json.load(f)["events"]
assert set(events) == {"window-collapse", "window-expand"}, events
scheme_catalog = json.loads(subprocess.check_output([
    sys.executable,
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                 "shell", "panels", "zacos9-soundthemes"),
    os.path.dirname(scheme_set), tempfile.mkdtemp()], text=True))
assert any(theme["name"] == "Scheme Sounds" for theme in scheme_catalog["themes"]), \
    scheme_catalog
preset = json.load(open(glob.glob(os.path.join(
    dataScheme, "zacos9", "appearance", "Theme Files", "*.json"))[0]))
assert "sound-theme" not in preset["settings"], \
    "a scheme's partial set is offered, not selected over the current sounds"
print("ok    a scheme's WindowShade sounds become a selectable set")


# 2e. A theme's own full sound set (sdid/snd# metadata) belongs in Sound
# Sets, not in the personal alert sounds. The theme's snd resources were
# copied to both places, so its interface sounds appeared as alerts too.
full_root = tempfile.mkdtemp()
full_theme = os.path.join(full_root, "Full Set")
full_snd_record = (b"btnp" + b"\x00" * 6 + struct.pack(">i", 1) + b"\x00" * 4 +
                   b"\x00" * 24 + b"\x00" * 2)
assert len(full_snd_record) == 44
full_snd_hash = struct.pack(">HH", 1, 1) + full_snd_record
full_icl8 = b"\x00" * 1024
full_icn = b"\xff" * 128 + b"\xff" * 128
full_clut = struct.pack(">I", 0) + struct.pack(">HH", 0, 0) + struct.pack(">HHHH", 0, 0, 0, 0)
with open(full_theme, "wb") as f:
    f.write(build_fork([
        (b"icl8", 1024, full_icl8),
        (b"ICN#", 1024, full_icn),
        (b"clut", 200, full_clut),
        (b"snd ", 1, make_snd()),
        (b"sdid", 1, b"btnp#Press#ui#Button press"),
        (b"snd#", 128, full_snd_hash),
    ]))
envFull = dict(os.environ)
configFull = tempfile.mkdtemp()
dataFull = tempfile.mkdtemp()
envFull["HOME"] = tempfile.mkdtemp()
envFull["XDG_CONFIG_HOME"] = configFull
envFull["XDG_DATA_HOME"] = dataFull
envFull["QT_QPA_PLATFORM"] = "offscreen"
# An older import left the set's sounds in Alert Sounds; reinstalling the
# theme must remove them.
old_alerts = os.path.join(dataFull, "zacos9", "sounds")
os.makedirs(old_alerts, exist_ok=True)
with open(os.path.join(old_alerts, "Full_Set-sound-1.wav"), "wb") as f:
    f.write(b"old alert")
r = run(binary, full_theme, "Full Set", envFull)
assert r.returncode == 0, r.stderr
full_set = os.path.join(dataFull, "zacos9", "appearance", "Sound Sets",
                        "Full Set Sounds")
with open(os.path.join(full_set, "theme.json")) as f:
    full_events = json.load(f)["events"]
assert set(full_events) == {"button-click"}, full_events
full_alerts = os.path.join(dataFull, "zacos9", "sounds")
alerts = os.listdir(full_alerts) if os.path.isdir(full_alerts) else []
assert not any(name.lower().endswith(".wav") for name in alerts), \
    "a theme's sound-set sounds stay out of Alert Sounds: %r" % alerts
print("ok    a theme's sound set is not imported as alert sounds")


def build_sfnt(family, subfamily):
    recs, strings, off = b"", b"", 0
    for name_id, text in ((1, family), (2, subfamily)):
        raw = text.encode("utf-16-be")
        recs += struct.pack(">HHHHHH", 3, 1, 0x409, name_id, len(raw), off)
        strings += raw
        off += len(raw)
    table = struct.pack(">HHH", 0, 2, 6 + 24) + recs + strings
    head = struct.pack(">II", 0x00010000, 0) + struct.pack(">I", 0) + \
        struct.pack(">IHH", 0x5F0F3CF5, 0, 2048) + b"\x00" * 16 + \
        struct.pack(">hhhhhhhhh", 0, 0, 0, 0, 0, 8, 2, 0, 0)
    tables = [(b"head", head), (b"name", table)]
    out = struct.pack(">IHHHH", 0x00010000, len(tables), 0, 0, 0)
    pos = 12 + 16 * len(tables)
    for tag, body in tables:
        out += tag + struct.pack(">III", 0, pos, len(body))
        pos += len(body)
    for _tag, body in tables:
        out += body
    return out


root = tempfile.mkdtemp()
sysdir = os.path.join(root, "System Folder", ".rsrc")
os.makedirs(sysdir)
apple = build_fork([
    (b"ics8", -16386, b"\x07" * 256),
    (b"ics#", -16386, b"\x00" * 64),
])
with open(os.path.join(sysdir, "System"), "wb") as f:
    f.write(apple)
fontsdir = os.path.join(root, "System Folder", "Fonts")
os.makedirs(fontsdir)
with open(os.path.join(fontsdir, "Charcoal"), "wb") as f:
    f.write(build_fork([(b"sfnt", 1, build_sfnt("Charcoal", "Regular"))]))
themedir = os.path.join(root, "System Folder", "Appearance", "Theme Files")
os.makedirs(themedir)
scen = build_scen([
    (b"name", b"\x0bTest Theme"),
    (b"lgsf", b"\x08Charcoal"),
])
theme2 = build_fork([
    (b"icl8", 1024, b"\x00" * 1024),
    (b"ICN#", 1024, b"\xff" * 128 + b"\xff" * 128),
    (b"clut", 200, struct.pack(">I", 0) + struct.pack(">HH", 0, 0) + struct.pack(">HHHH", 0, 0, 0, 0)),
    (b"scen", 2000, scen),
])
aquapath = os.path.join(themedir, "Aqua")
with open(aquapath, "wb") as f:
    f.write(theme2)
env3 = dict(os.environ)
config3 = tempfile.mkdtemp()
data3 = tempfile.mkdtemp()
env3["HOME"] = root
env3["XDG_CONFIG_HOME"] = config3
env3["XDG_DATA_HOME"] = data3
env3["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--file", aquapath], env=env3,
                   capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
bundle = os.path.join(config3, "zacos9", "themes", "Aqua")
assert os.path.isfile(os.path.join(bundle, "fonts", "Charcoal.ttf")), "decoded face kept"
installed = os.path.join(data3, "fonts", "zacos9", "Charcoal.ttf")
assert os.path.isfile(installed), "program fonts install where fontconfig looks"
with open(os.path.join(bundle, "theme.conf")) as f:
    conf = f.read()
assert "font-families=Charcoal" in conf, "bundle records its families"
import glob as _glob
import json as _json
presets = _glob.glob(os.path.join(data3, "zacos9", "appearance", "Theme Files", "*.json"))
assert len(presets) == 1, presets
with open(presets[0]) as f:
    settings = _json.load(f)["settings"]
assert settings.get("font-family") == "Charcoal", "theme font picked from system font"
with open(os.path.join(config3, "zacos9", "desktop.conf")) as f:
    assert "font-family=Charcoal" in f.read(), "program font applies at install"
print("ok    imported fonts install and the program font applies")

# 3a. An older layout splits the System file (~/Classic/System/._System)
# from the full System Folder's Fonts. The theme must still get the
# program font and the views font from the full folder.
root3a = tempfile.mkdtemp()
os.makedirs(os.path.join(root3a, "Classic", "System"))
with open(os.path.join(root3a, "Classic", "System", "._System"), "wb") as f:
    f.write(build_fork([(b"ics8", -16386, b"\x07" * 256),
                        (b"ics#", -16386, b"\x00" * 64)]))
fonts3a = os.path.join(root3a, "Classic", "System Folder", "Fonts")
os.makedirs(fonts3a)
with open(os.path.join(fonts3a, "Charcoal"), "wb") as f:
    f.write(build_fork([(b"sfnt", 1, build_sfnt("Charcoal", "Regular"))]))
themedir3a = os.path.join(root3a, "Classic", "System Folder", "Appearance", "Theme Files")
os.makedirs(themedir3a)
scen3a = build_scen([
    (b"name", b"\x0aSplit Font"),
    (b"lgsf", b"\x08Charcoal"),
    (b"vfnt", b"\x06Geneva"),
    (b"vfsz", struct.pack(">h", 10)),
])
theme3a = os.path.join(themedir3a, "Split Font")
with open(theme3a, "wb") as f:
    f.write(build_fork([(b"icl8", 1024, b"\x00" * 1024),
                        (b"ICN#", 1024, b"\xff" * 256),
                        (b"scen", 2000, scen3a)]))
env3a = dict(os.environ)
config3a = tempfile.mkdtemp()
data3a = tempfile.mkdtemp()
env3a["HOME"] = root3a
env3a["XDG_CONFIG_HOME"] = config3a
env3a["XDG_DATA_HOME"] = data3a
env3a["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--file", theme3a], env=env3a,
                   capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
bundle3a = os.path.join(config3a, "zacos9", "themes", "Split Font")
assert os.path.isfile(os.path.join(bundle3a, "fonts", "Charcoal.ttf")), \
    "a bare System file still uses the full System Folder's Fonts"
with open(os.path.join(bundle3a, "theme.conf")) as f:
    assert "views-font-size=10" in f.read(), "the theme's own views size is kept"
print("ok    split System file and System Folder still supply the fonts")

# 3b. A theme file inside Theme Files keeps its preset next to itself.
import shutil as _shutil
inner = os.path.join(data3, "zacos9", "appearance", "Theme Files", "Aqua")
os.makedirs(inner)
_shutil.copy(aquapath, os.path.join(inner, "Aqua"))
env3b = dict(env3)
r = subprocess.run([binary, "--file", os.path.join(inner, "Aqua")], env=env3b,
                   capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
inner_presets = _glob.glob(os.path.join(inner, "*.json"))
assert len(inner_presets) == 1, inner_presets
assert len(_glob.glob(os.path.join(data3, "zacos9", "appearance", "Theme Files", "*.json"))) == 1, \
    "the earlier out-of-tree preset stays the only one in the root"
with open(inner_presets[0]) as f:
    assert _json.load(f)["name"] == "Aqua"
bundle_icon = os.path.join(config3, "zacos9", "themes", "Aqua", "file-icon.png")
assert os.path.isfile(bundle_icon), "the theme's own icon rides along for the Sniffer"
print("ok    the preset lives with its theme, with its icon")

# 4. Raw resource dumps (*.bin) never install as desktop assets: the
# preset references only decodable PNGs and WAVs.
src4 = tempfile.mkdtemp()
junkppat = b"\x00" * 100
fork4 = build_fork([
    (b"icl8", 1024, b"\x00" * 1024),
    (b"ICN#", 1024, b"\xff" * 128 + b"\xff" * 128),
    (b"clut", 200, struct.pack(">I", 0) + struct.pack(">HH", 0, 0) + struct.pack(">HHHH", 0, 0, 0, 0)),
    (b"PAT ", 100, b"\xaa" * 8),
    (b"ppat", 1000, junkppat),
    (b"snd ", 1, b"junk"),
])
theme4 = os.path.join(src4, "Filter")
with open(theme4, "wb") as f:
    f.write(fork4)
env4 = dict(os.environ)
config4 = tempfile.mkdtemp()
data4 = tempfile.mkdtemp()
env4["XDG_CONFIG_HOME"] = config4
env4["XDG_DATA_HOME"] = data4
env4["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--file", theme4], env=env4,
                   capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
bundle4 = os.path.join(config4, "zacos9", "themes", "Filter")
assert os.path.isfile(os.path.join(bundle4, "patterns", "ppat_1000.bin")), \
    "raw dumps stay in the bundle for reference"
installed_patterns = os.listdir(os.path.join(data4, "zacos9", "appearance", "Desktop Patterns"))
assert installed_patterns, "the decodable PAT installs"
assert all(p.endswith(".png") for p in installed_patterns), \
    f"no raw dumps install as patterns: {installed_patterns}"
installed_sounds = os.listdir(os.path.join(data4, "zacos9", "sounds"))
assert all(p.endswith(".wav") for p in installed_sounds), \
    f"no raw dumps install as sounds: {installed_sounds}"
with open(_glob.glob(os.path.join(data4, "zacos9", "appearance", "Theme Files", "*.json"))[0]) as f:
    settings4 = _json.load(f)["settings"]
assert re.fullmatch(r"user:[0-9a-f]{64}:image", settings4.get("pattern", "") or ""), \
    f"preset references the decoded tile by catalog id: {settings4}"
assert settings4.get("alert-sound", "") == "", \
    "the preset names no alert without a decodable sound (and clears an older one)"
with open(os.path.join(config4, "zacos9", "desktop.conf")) as f:
    desktop = {}
    for line in f:
        if "=" in line and not line.lstrip().startswith(("[", ";", "#")):
            key, _, value = line.partition("=")
            desktop[key.strip()] = value.strip()
assert re.fullmatch(r"user:[0-9a-f]{64}:image", desktop.get("pattern", "") or ""), \
    f"installing applies the theme's desktop pattern by catalog id: {desktop}"
print("ok    raw dumps stay out of the installed assets")

# The installer applies the desktop settings itself: theme.conf and
# desktop.conf agree, and the background falls back to pattern.
def conf_dict(path):
    out = {}
    with open(path) as f:
        for line in f.read().splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                out[k.strip()] = v.strip()
    return out
conf = conf_dict(os.path.join(out, "theme.conf"))
desktop = conf_dict(os.path.join(config, "zacos9", "desktop.conf"))
assert desktop.get("theme-bundle") == "Test Theme", desktop
assert desktop.get("background") == "pattern", desktop
assert "background" not in conf, conf  # no desktop art in this theme
assert "sound-theme" not in desktop, desktop  # its sound set is not installed
print("ok    installed theme is applied to theme.conf and desktop.conf")

# The preset names pattern and wallpaper by the Appearance panel's catalog ids:
# the prefix, the SHA-256 of the file name, then ":image".
import glob, json, re
presets = [json.load(open(f)) for f in glob.glob(os.path.join(data, "zacos9", "appearance", "Theme Files", "**", "*.json"), recursive=True)]
themed = [p["settings"] for p in presets if p["settings"].get("theme-bundle") == "Test Theme"]
assert themed, "a preset for the theme"
catalog = re.compile(r"\A(user|wallpaper):[0-9a-f]{64}:image\Z")
for key in ("pattern", "wallpaper"):
    if themed[0].get(key):
        assert catalog.match(themed[0][key]), (key, themed[0][key])
print("ok    preset names pattern and wallpaper by catalog id")

# The bundle records the extractor that built it, so a ZacOS update that can
# decode more rebuilds it instead of keeping the old, partial bundle.
with open(os.path.join(bundle, "theme.conf")) as f:
    assert "extractor-sha256=" in f.read(), "bundle records the extractor"
print("ok    the bundle records the extractor that built it")

# Installing a theme with no desktop picture drops the previous one instead
# of leaving it underneath the new chrome.
with open(os.path.join(config3, "zacos9", "desktop.conf"), "a") as f:
    f.write("wallpaper=wallpaper:old:image\npattern=old-pattern\nbackground=wallpaper\n")
r = subprocess.run([binary, "--file", aquapath], env=env3,
                   capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
with open(os.path.join(config3, "zacos9", "desktop.conf")) as f:
    conf = f.read()
assert "wallpaper=" not in conf, conf
assert "old-pattern" not in conf, conf
assert "background=pattern" in conf, conf
print("ok    a theme with no desktop picture drops the previous one")

# A desktop picture in any format the Desktop Pictures folder holds installs
# as PNG: the desktop loads wallpapers as PNG only, so JPEG, GIF, TIFF and
# BMP are converted on the way in.
pics = os.path.join(root, "System Folder", "Appearance", "Desktop Pictures")
os.makedirs(pics, exist_ok=True)
def bmp_2x2():
    header = struct.pack("<2sIHHI", b"BM", 54 + 16, 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, 2, 2, 1, 24, 0, 16, 2835, 2835, 0, 0)
    pixels = b"\x00\x00\xff" * 2 + b"\x00\x00" + b"\xff\x00\x00" * 2 + b"\x00\x00"
    return header + info + pixels
with open(os.path.join(pics, "Test Picture"), "wb") as f:
    f.write(bmp_2x2())
scen6 = build_scen([(b"name", b"\x0cTest Picture"),
                    (b"dpnm", b"\x0cTest Picture")])
fork6 = build_fork([
    (b"icl8", 1024, b"\x00" * 1024),
    (b"ICN#", 1024, b"\xff" * 128 + b"\xff" * 128),
    (b"clut", 200, struct.pack(">I", 0) + struct.pack(">HH", 0, 0) + struct.pack(">HHHH", 0, 0, 0, 0)),
    (b"scen", 2000, scen6),
])
picture = os.path.join(src, "Picture Theme")
with open(picture, "wb") as f:
    f.write(fork6)
r = subprocess.run([binary, "--file", picture], env=env3,
                   capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
wallpapers = _glob.glob(os.path.join(data3, "zacos9", "appearance", "Wallpaper", "*.png"))
assert wallpapers, "the BMP desktop picture installed as PNG"
with open(os.path.join(config3, "zacos9", "desktop.conf")) as f:
    conf = f.read()
assert "background=wallpaper" in conf, conf
print("ok    a desktop picture in any format installs as PNG")

# Old Dog's System Folder can be copied out of its disk image: the installer
# mounts it read-only through zacos9-mac-disks and keeps the resource forks
# as the .rsrc companions the extractor reads.
mount = tempfile.mkdtemp()
macsf = os.path.join(mount, "System Folder")
os.makedirs(os.path.join(macsf, ".rsrc"))
with open(os.path.join(macsf, "System"), "wb") as f:
    f.write(b"data fork")
with open(os.path.join(macsf, ".rsrc", "System"), "wb") as f:
    f.write(b"resource fork")
pics = os.path.join(macsf, "Appearance", "Desktop Pictures")
os.makedirs(pics)
with open(os.path.join(pics, "Picture"), "wb") as f:
    f.write(b"picture")
home6 = tempfile.mkdtemp()
os.makedirs(os.path.join(home6, "Classic"))
with open(os.path.join(home6, "Classic", "Macintosh HD.dsk"), "wb") as f:
    f.write(b"\x00" * 1024 + b"BD" + b"\x00" * 2048)
fakebin = tempfile.mkdtemp()
tool = os.path.join(fakebin, "zacos9-mac-disks")
with open(tool, "w") as f:
    f.write('#!/bin/sh\nif [ "$1" = mount ]; then\n'
            '  printf \'{"paths":["%s"],"devices":["fake0"]}\\n\' "$FAKE_MOUNT"\nfi\nexit 0\n')
os.chmod(tool, 0o755)
env6 = dict(os.environ)
env6["HOME"] = home6
env6["PATH"] = fakebin + ":" + env6["PATH"]
env6["FAKE_MOUNT"] = mount
env6["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--copy-system-folder"], env=env6,
                   capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
copied = os.path.join(home6, "Classic", "System Folder")
with open(os.path.join(copied, "System"), "rb") as f:
    assert f.read() == b"data fork", "the data fork is copied"
with open(os.path.join(copied, ".rsrc", "System"), "rb") as f:
    assert f.read() == b"resource fork", "the resource fork lands in .rsrc"
assert os.path.isfile(os.path.join(copied, "Appearance", "Desktop Pictures", "Picture"))
print("ok    Old Dog's System Folder copies out of its disk with its forks")

# 7. A batch import (the desktop's drop path) with no System Folder copies
# one from Old Dog's disk first, so a theme such as Apple Platinum still
# gets its Apple menu icon instead of the theme's own document icon.
mount7 = tempfile.mkdtemp()
macsf7 = os.path.join(mount7, "System Folder")
os.makedirs(os.path.join(macsf7, ".rsrc"))
with open(os.path.join(macsf7, "System"), "wb") as f:
    f.write(b"data fork")
clut7 = struct.pack(">I", 0) + struct.pack(">HH", 0, 0)
for i in range(256):
    clut7 += struct.pack(">HHHH", i, i, i, i)
apple7 = build_fork([
    (b"ics8", -16386, b"\x07" * 256),
    (b"ics#", -16386, b"\x00" * 64),
    (b"clut", 9, clut7),
])
with open(os.path.join(macsf7, ".rsrc", "System"), "wb") as f:
    f.write(apple7)
home7 = tempfile.mkdtemp()
os.makedirs(os.path.join(home7, "Classic"))
with open(os.path.join(home7, "Classic", "Macintosh HD.dsk"), "wb") as f:
    f.write(b"\x00" * 1024 + b"BD" + b"\x00" * 2048)
fakebin7 = tempfile.mkdtemp()
tool7 = os.path.join(fakebin7, "zacos9-mac-disks")
with open(tool7, "w") as f:
    f.write('#!/bin/sh\nif [ "$1" = mount ]; then\n'
            '  printf \'{"paths":["%s"],"devices":["fake0"]}\\n\' "$FAKE_MOUNT"\nfi\nexit 0\n')
os.chmod(tool7, 0o755)
env7 = dict(os.environ)
config7 = tempfile.mkdtemp()
data7 = tempfile.mkdtemp()
env7["HOME"] = home7
env7["XDG_CONFIG_HOME"] = config7
env7["XDG_DATA_HOME"] = data7
env7["PATH"] = fakebin7 + ":" + env7["PATH"]
env7["FAKE_MOUNT"] = mount7
env7["QT_QPA_PLATFORM"] = "offscreen"
theme7 = make_theme_file(tempfile.mkdtemp())
r = subprocess.run([binary, "--file", theme7], env=env7,
                   capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
copied7 = os.path.join(home7, "Classic", "System Folder")
assert os.path.isfile(os.path.join(copied7, ".rsrc", "System")), \
    "the batch import copied the System Folder"
bundle7 = os.path.join(config7, "zacos9", "themes", "Test Theme")
assert os.path.isfile(os.path.join(bundle7, "apple-menu.png")), \
    "the Apple menu icon came from the copied System file"
assert os.path.isfile(os.path.join(bundle7, "menu-icon.png")), "menu icon written"
print("ok    a batch drop import copies the System Folder and keeps the Apple")

# 7b. A partial System Folder of the user's own is never replaced by the
# automatic batch copy; it is left alone and the theme still installs.
home7b = tempfile.mkdtemp()
partial = os.path.join(home7b, "Classic", "System Folder")
os.makedirs(partial)
with open(os.path.join(partial, "Keep Me"), "wb") as f:
    f.write(b"user data")
with open(os.path.join(home7b, "Classic", "Macintosh HD.dsk"), "wb") as f:
    f.write(b"\x00" * 1024 + b"BD" + b"\x00" * 2048)
env7b = dict(env7)
env7b["HOME"] = home7b
env7b["XDG_CONFIG_HOME"] = tempfile.mkdtemp()
env7b["XDG_DATA_HOME"] = tempfile.mkdtemp()
r = subprocess.run([binary, "--file", theme7], env=env7b,
                   capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
assert os.path.isfile(os.path.join(partial, "Keep Me")), \
    "the batch copy did not replace the user's partial System Folder"
assert not os.path.isfile(os.path.join(partial, ".rsrc", "System"))
bundle7b = os.path.join(env7b["XDG_CONFIG_HOME"], "zacos9", "themes", "Test Theme")
assert not os.path.isfile(os.path.join(bundle7b, "apple-menu.png")), \
    "without a usable System file the theme keeps its own icon"
print("ok    a batch import leaves a partial System Folder alone")

# 8. The System Folder copy reads the image directly, so it keeps both
# forks without mounting the disk (the kernel's HFS driver drops them).
home8 = tempfile.mkdtemp()
os.makedirs(os.path.join(home8, "Classic"))
with open(os.path.join(home8, "Classic", "Test.dsk"), "wb") as f:
    f.write(make_hfs_image())
env8 = dict(os.environ)
env8["HOME"] = home8
env8["XDG_CONFIG_HOME"] = tempfile.mkdtemp()
env8["XDG_DATA_HOME"] = tempfile.mkdtemp()
env8["QT_QPA_PLATFORM"] = "offscreen"
r = subprocess.run([binary, "--copy-system-folder"], env=env8,
                   capture_output=True, text=True, timeout=120)
assert r.returncode == 0, r.stderr
copied8 = os.path.join(home8, "Classic", "System Folder")
with open(os.path.join(copied8, "System"), "rb") as f:
    assert f.read() == b"DATA", "the System data fork is copied"
with open(os.path.join(copied8, ".rsrc", "System"), "rb") as f:
    assert f.read() == b"RSRC", "the System resource fork is copied"
print("ok    the System Folder copy keeps resource forks from the image")

print("OK")
