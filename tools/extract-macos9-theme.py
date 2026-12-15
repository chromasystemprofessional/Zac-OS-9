#!/usr/bin/env python3
"""Build a ZacOS theme bundle from a user-supplied Mac OS 9 tree.

Nothing from Apple ships with ZacOS: this tool only runs on the user's own
copy of Mac OS 9. It expects Old Dog to be set up already — the Mac OS 9
install (System Folder) is in ~/Classic, which is the default --source.

It walks the tree and, for each file, extracts artwork and sounds:
  - loose PNG/JPEG/ICNS images, .pat patterns and WAV/AIFF sounds are copied;
  - files with a resource fork (raw forks, or AppleDouble "._" files) have
    their icons, patterns, sounds and pictures pulled out.

Usage:
    tools/extract-macos9-theme.py --output ~/.config/zacos9/themes/MyTheme

Revision 2: NFNT strikes honor kernMax, so views.pfont keeps its strokes
(issue 349). The Appearance panel rebuilds a bundle when this file's hash
changes, so bump this note when a helper (macfont.py) changes the bundle.
"""

import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

# Find the decoder modules beside this script (source tree or installed).
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import macfont
import macicons
import macfont
import macpat
import macpict
import macsnd
import pngwrite

# Loose files are copied straight across.
ASSET_EXTS = {".icns", ".png", ".jpg", ".jpeg", ".wav", ".aiff", ".aif", ".pat"}

# Resource-fork types and where they land.
ICON_TYPES = {b"ICN#", b"icl8", b"icl4", b"ics#", b"ics8", b"ics4", b"icns", b"ICON",
	b"icm#", b"icm4", b"icm8"}
PATTERN_TYPES = {b"PAT ", b"PAT#", b"ppat"}
SOUND_TYPES = {b"snd "}
FONT_TYPES = {b"sfnt", b"FOND", b"nfnt"}

# Classic sound-set metadata: sdid names each sound's event, snd# supplies
# defaults. These are the public Carbon HIToolbox kThemeSound* FourCCs
# (docs/themes.md); window drags keep their phases in slots 1 and 3.
CLASSIC_SOUND_EVENTS = {
	b"btnp": "button-click", b"chkp": "checkbox-toggle",
	b"mnuo": "menu-open", b"mnus": "menu-command",
	b"wopn": "window-open", b"wcls": "window-close",
	b"wcol": "window-collapse", b"wexp": "window-expand",
	b"wmov": "window-drag", b"ftrs": "trash-empty",
}
SOUND_SLOT_OFFSET, SOUND_SLOT_SIZE = 10, 8
# Kaleidoscope schemes carry their WindowShade pair as ordinary snd
# resources, with no sdid/snd# metadata to name the events.
KALEIDOSCOPE_SOUNDS = {-14336: "window-collapse", -14335: "window-expand"}
CURSOR_TYPES = {b"CURS", b"crsr", b"acur"}
PICT_TYPES = {b"PICT"}
THEME_TYPES = {b"thme", b"clut", b"pltt", b"WIND", b"scen", b"pxm#", b"layo", b"plut",
	b"frme", b"cicn", b"crsr", b"CURS", b"wctb",
	# Kept raw for the audit and future decoding: text/metrics/dialog
	# information and creator-specific theme markers.
	b"tdat", b"tic#", b"tinf", b"dftb", b"dlgx", b"dctb", b"ictb", b"ftag",
	b"tvar", b"tthm", b"ntek", b"jthm", b"pthm", b"fthm", b"zthm", b"sys7",
	b"TMDA", b"ckid", b"Wpos", b"Mngl", b"MSco", b"hiro", b"iSNP"}

# The desktop's title row (compositor/src/decor.c DECOR_TOP). Theme bar
# art is written at this height so the compositor never resamples it,
# which shifted a source line by a pixel or two on 19/23 px themes.
ZACOS_BAR_HEIGHT = 22


def trim_frame_rail(rows, edge):
	"""Crop a frame rail's fully transparent margin from its window edge.

	An Appearance theme's side art can carry the window's shadow outside
	the rail itself: iBook's left strip starts with one clear column and
	its right strip ends with four. Drawn as-is, the rail's black outline
	sits inside the window while the title bar's corner sits on the edge,
	so the frame steps in at every corner. The outer side is the one that
	must meet the edge: left strips lose their leading columns, right
	strips their trailing ones, bottom strips their lowest rows. Ink on
	the inner side is kept because it can be part of the design."""
	if not rows or not rows[0]:
		return rows
	if edge == "bottom":
		inked = [y for y, row in enumerate(rows) if any(px[3] for px in row)]
		return rows[:inked[-1] + 1] if inked else rows
	inked = [x for x in range(len(rows[0])) if any(row[x][3] for row in rows)]
	if not inked:
		return rows
	if edge == "left":
		return [row[inked[0]:] for row in rows]
	if edge == "right":
		return [row[:inked[-1] + 1] for row in rows]
	return rows


# Mac OS 9 pointer shapes that become the desktop's cursors, as
# (bundle name, file, resource type, id). 16x16 1-bit with a hotspot,
# verified against a running Mac OS 9 desktop. The arrow pointer lives
# only in the Mac ROM, so it is captured from a boot screenshot instead
# (like the Happy Mac); everything else decodes here.
CURSOR_MAP = [
    ("xterm", "System", b"CURS", 1),
    ("crosshair", "System", b"CURS", 2),
    ("move", "System", b"CURS", 3),
    ("watch", "System", b"CURS", 4),
    ("hand1", "Finder", b"CURS", 6603),
    ("hand2", "Finder", b"CURS", 6604),
]
CURSOR_IDS = frozenset((rtype, rid) for _kind, _src, rtype, rid in CURSOR_MAP)

# Mac OS 9 System Folder files that supply the desktop's own art: the
# System and Finder files, plus System Resources, which holds the icon
# suites (icns) the Finder and menu bar actually draw. A copy without
# System Resources falls back to the System file's low-depth families.
HELPER_FILES = ("System", "Finder", "System Resources")

# Mac OS 9 icon families that become the desktop's icons, as
# (bundle kind name, colour type, id). Decoded at 32 and 16 px from the
# System Resources icon suites, then the System file (and the Finder file,
# for alerts), in both modes; every entry was verified against a running
# Mac OS 9 desktop (docs/themes.md).
THEME_ICON_MAP = [
    ("folder", b"icl8", -3999),
    ("system-folder", b"icl8", -3983),
    ("trash-empty", b"icl8", -3993),
    ("trash-full", b"icl8", -3984),
    ("document", b"icl8", -4000),
    # Apple's generic hard disk. Finder 400 is the desktop printer; the
    # Finder's own desktop drive is family 29010, used when the theme
    # supplies no -3995 art of its own. The System's -3995 is only the
    # flat generic disk (and, on Old Dog's System file, 16px only).
    ("disk", b"icl8", -3995),
    ("network-disk", b"icl8", -3972),
    ("disk-image", b"icl8", -3998),
    ("caution", b"icl8", 7202),
]
# Mask resource for each colour icon type.
ICON_MASKS = {b"icl8": b"ICN#", b"icl4": b"ICN#", b"ics8": b"ics#", b"ics4": b"ics#"}

# Window chrome lined up per theme from the catalog sheets (verified
# renders): ppat ids for the title-bar tiles, pxm# ids for the buttons.
# Keys are bundle names as derived from the file (Qt's completeBaseName
# strips the dotted tail, so "Aqua v2.0" arrives as "Aqua v2"). Only
# listed themes get art; everything else keeps flat chrome colours.
# Bar middles stretch edge to edge (caps are optional and currently
# unmapped); buttons are 16-bit pxm# layers, layer 1 normal, layer 0 pressed.
THEME_CHROME = {
	"Aqua v2": {
		"bar-middle": 3102,
		"bar-middle-inactive": 20609,
		"button-close": 200, "button-close-pressed": 200,
		"button-zoom": 210, "button-zoom-pressed": 210,
		"button-grow": 220, "button-grow-pressed": 220,
	},
	"Aqua  v2.0": {
		"bar-middle": 3102,
		"bar-middle-inactive": 20609,
		"button-close": 200, "button-close-pressed": 200,
		"button-zoom": 210, "button-zoom-pressed": 210,
		"button-grow": 220, "button-grow-pressed": 220,
	},
}

THEME_ICON_IDS = frozenset(
    [(rtype, rid) for _kind, rtype, rid in THEME_ICON_MAP] +
    [(ICON_MASKS[rtype], rid) for _kind, rtype, rid in THEME_ICON_MAP] +
    [(b"icns", rid) for _kind, _rtype, rid in THEME_ICON_MAP] +
    [(b"ics8", rid) for _kind, _rtype, rid in THEME_ICON_MAP] +
    [(b"ics4", rid) for _kind, _rtype, rid in THEME_ICON_MAP] +
    [(b"ics#", rid) for _kind, _rtype, rid in THEME_ICON_MAP] +
    # The Finder's desktop drive family (hard disk 29010, floppy 29011,
    # CD 29012, locked 29013), not in THEME_ICON_MAP.
    [(t, 29010) for t in (b"icl8", b"icl4", b"icns", b"ics8", b"ics4", b"ics#", b"ICN#")]
)


def decode_standard_icon(theme_icons, palette, rid, size):
	"""One standard icon at `size` (16 or 32) from whatever the file holds.

	A Mac OS 9 file may carry an icon suite (icns) or any of the colour
	families (icl8/icl4, ics8/ics4) for the same id; the maps name one
	type, but the art can be in another. Same order everywhere: suite,
	then the colour family, then 4-bit, each with its 1-bit mask.
	The decoders pick the standard 8- or 16-colour table by depth."""
	if (b"icns", rid) in theme_icons:
		try:
			return macicons.decode_icns(theme_icons[(b"icns", rid)][0], palette, size=size)
		except (ValueError, IndexError, struct.error):
			pass
	if size >= 32:
		families = ((b"icl8", 1024, macicons.decode_icl8), (b"icl4", 512, macicons.decode_icl4))
	else:
		families = ((b"ics8", 256, macicons.decode_icl8), (b"ics4", 128, macicons.decode_icl4))
	for rtype, expect, decode in families:
		bodies = theme_icons.get((rtype, rid))
		if not bodies or len(bodies[0]) != expect:
			continue
		try:
			rows = decode(bodies[0], palette, size=size)
		except (ValueError, IndexError):
			continue
		mask = theme_icons.get((ICON_MASKS[rtype], rid))
		if mask:
			try:
				_, mask_rows = macicons.decode_icn1(mask[0], size=size)
				rows = macicons.combine_icon(rows, mask_rows)
			except (ValueError, IndexError):
				pass
		return rows
	return None


def decode_theme_icon(theme_icons, palette, color_type, rid, size, expect, prefer_icns=True):
	"""Decode one mapped icon family to rows of RGBA, or None."""
	if prefer_icns:
		icns_bodies = theme_icons.get((b"icns", rid))
		if icns_bodies:
			try:
				return macicons.decode_icns(icns_bodies[0], palette, size=size)
			except (ValueError, IndexError, struct.error):
				pass
	bodies = theme_icons.get((color_type, rid))
	if not bodies or len(bodies[0]) != expect:
		return None
	try:
		if len(bodies[0]) in (1024, 256):
			rows = macicons.decode_icl8(bodies[0], palette, size=size)
		else:
			rows = macicons.decode_icl4(bodies[0], palette, size=size)
	except (ValueError, IndexError):
		return None
	mask = theme_icons.get((ICON_MASKS[color_type], rid))
	if mask:
		try:
			_, mask_rows = macicons.decode_icn1(mask[0], size=size)
			rows = macicons.combine_icon(rows, mask_rows)
		except (ValueError, IndexError):
			return None
	return rows


def write_file_icon(file_icon, cluts, theme_cluts, out):
	"""Decode the theme file's own Finder icon (family 1024, the mini
	window art Mac OS 9 shows for the file) into the bundle's
	file-icon.png. The Sniffer stamps it onto the dropped file so the
	theme sits in Theme Files wearing its own art. Missing silently
	when the file carries none (Aqua, Liquid); the generic document
	icon stays."""
	sys_palette = macicons.resolve_palette(cluts[len(theme_cluts):] or cluts)
	icns_bodies = file_icon.get(b"icns")
	if icns_bodies:
		try:
			rows = macicons.decode_icns(icns_bodies[0], sys_palette, size=32)
			pngwrite.write_png(os.path.join(out, "file-icon.png"), 32, 32, rows)
			return rows
		except (ValueError, IndexError, struct.error):
			pass
	bodies = file_icon.get(b"icl8")
	if not bodies or len(bodies[0]) != 1024:
		return None
	try:
		rows = macicons.decode_icl8(bodies[0], sys_palette, size=32)
	except (ValueError, IndexError):
		return None
	mask = file_icon.get(b"ICN#")
	if mask:
		try:
			_, mask_rows = macicons.decode_icn1(mask[0], size=32)
			rows = macicons.combine_icon(rows, mask_rows)
		except (ValueError, IndexError):
			return None
	pngwrite.write_png(os.path.join(out, "file-icon.png"), 32, 32, rows)
	return rows


def write_theme_icons(theme_icons, cluts, out, theme_keys=frozenset(), theme_cluts=()):
	"""Decode the mapped Mac icon families into the bundle's icons/.

	All icon art — a Kaleidoscope scheme's own as well as the System,
	Finder and System Resources kinds — decodes through the standard Mac
	tables: icon families are authored against the palette they display
	through, and a file's own colour tables describe its window chrome,
	not its icons (using one dyed Aqua's folder brown or turned the
	Apple menu's stripes olive).
	"""
	sys_palette = macicons.resolve_palette(cluts[len(theme_cluts):] or cluts)
	icons_dir = os.path.join(out, "icons")
	# A rebuild must not keep an old extractor's icon when this one cannot
	# find that kind: the desktop would show the wrong art forever.
	for kind, _rtype, _rid in THEME_ICON_MAP:
		for size in (16, 32):
			stale = os.path.join(icons_dir, "%s-%d.png" % (kind, size))
			try:
				os.remove(stale)
			except FileNotFoundError:
				pass
	for kind, _rtype, rid in THEME_ICON_MAP:
		use = rid
		if kind == "disk":
			# A theme's own hard disk art (family -3995) wins. Then the
			# System Folder's System Resources icon suite (-3995 icns),
			# the drive Mac OS 9 actually draws. Only an older copy
			# without System Resources, whose System file holds just the
			# flat 16px generic disk, falls back to the Finder's desktop
			# drive family 29010.
			theme_disk = any((t, rid) in theme_keys for t in
				(b"icns", b"icl8", b"icl4", b"ics8", b"ics4", b"ics#"))
			suite_disk = any((t, rid) in theme_icons for t in
				(b"icns", b"icl8", b"icl4"))
			finder_disk = any((t, 29010) in theme_icons for t in
				(b"icns", b"icl8", b"icl4", b"ics8", b"ics4", b"ics#"))
			if not theme_disk and not suite_disk and finder_disk:
				use = 29010
		big = decode_standard_icon(theme_icons, sys_palette, use, 32)
		if big is None and kind == "disk":
			# Older System files supply only the 16px generic hard disk;
			# give it the desktop's 32px size from that small art.
			small = decode_standard_icon(theme_icons, sys_palette, use, 16)
			if small is not None:
				big = pngwrite.nearest_scale(small, 16, 16, 32, 32)
		if big is None:
			continue
		pngwrite.write_png(os.path.join(icons_dir, kind + "-32.png"), 32, 32, big)
		small = decode_standard_icon(theme_icons, sys_palette, use, 16)
		if small is None:
			small = pngwrite.nearest_scale(big, 32, 32, 16, 16)
		pngwrite.write_png(os.path.join(icons_dir, kind + "-16.png"), 16, 16, small)


def parse_resource_fork(data):
	"""Yield (type, id, bytes) for each resource in a raw resource fork.

	The Mac OS 9 resource-fork format: a 16-byte header (data offset, map
	offset, data length, map length), then the resource data section (each
	resource prefixed by a 4-byte length), then the resource map. The map
	names each resource's type, id and offset, so we read each body from its
	offset; where a fork's map is missing or odd, we fall back to reading the
	data section in order, matching the map's type counts. Returns a list of
	(type, id, body) tuples."""
	MAX_MAP_TYPES = 4096
	MAX_MAP_RESOURCES = 20000
	MAX_MAP_BYTES = 64 * 1024 * 1024
	if len(data) < 16:
		return []
	data_offset, map_offset, data_length, map_length = struct.unpack(">IIII", data[:16])

	def from_map():
		if not (0 < map_offset + 28 <= len(data) and data_offset + data_length <= len(data)):
			return []
		if map_offset + 28 > len(data):
			return []
		type_list_off, _name_list_off = struct.unpack(">HH", data[map_offset + 24:map_offset + 28])
		tl = map_offset + type_list_off
		if tl + 2 > len(data):
			return []
		items = []
		total = 0
		num_types = struct.unpack(">H", data[tl:tl + 2])[0] + 1
		# A file that is not a resource fork (an AppleDouble header, say)
		# can still satisfy the offsets above and then name tens of
		# thousands of types whose reference list reads the same bytes.
		# Real forks hold far fewer: stop before copying the same body
		# until the memory runs out.
		if num_types > MAX_MAP_TYPES:
			return []
		pos = tl + 2
		for _ in range(num_types):
			if pos + 8 > len(data):
				break
			rtype = data[pos:pos + 4]
			num_res = struct.unpack(">H", data[pos + 4:pos + 6])[0] + 1
			ref_list_off = struct.unpack(">H", data[pos + 6:pos + 8])[0]
			pos += 8
			# The reference list is just `num_res` 12-byte entries (no
			# leading count): offset points straight at the first entry,
			# and it must lie inside the map section.
			rp = tl + ref_list_off
			if num_res > MAX_MAP_RESOURCES or rp + 12 * num_res > map_offset + map_length:
				continue
			for _ in range(num_res):
				if rp + 12 > len(data) or len(items) >= MAX_MAP_RESOURCES:
					break
				res_id = struct.unpack(">h", data[rp:rp + 2])[0]
				abs_data_off = data_offset + int.from_bytes(data[rp + 5:rp + 8], "big")
				rp += 12
				if abs_data_off + 4 > len(data):
					continue
				length = struct.unpack(">I", data[abs_data_off:abs_data_off + 4])[0]
				if length == 0 or length > 100000 or abs_data_off + 4 + length > len(data):
					continue
				if total + length > MAX_MAP_BYTES:
					return items
				items.append((rtype, res_id, data[abs_data_off + 4:abs_data_off + 4 + length]))
				total += length
		return items

	def sequential():
		if not (0 < map_offset < len(data) and 0 < data_length and 0 < map_length):
			map_offset2 = struct.unpack(">I", data[-4:])[0]
			if not (0 < map_offset2 + 28 <= len(data)):
				return []
			data_offset2 = 0
			data_length2 = map_offset2
			tl = map_offset2 + 28
		else:
			data_offset2 = data_offset
			data_length2 = data_length
			tl = map_offset + 28
		if tl + 2 > len(data):
			return []
		num_types = struct.unpack(">H", data[tl:tl + 2])[0] + 1
		types = []
		pos = tl + 2
		for _ in range(num_types):
			if pos + 8 > len(data):
				break
			rtype = data[pos:pos + 4]
			num_res = struct.unpack(">H", data[pos + 4:pos + 6])[0] + 1
			types.append((rtype, num_res))
			pos += 8
		items = []
		data_pos = data_offset2
		data_end = data_offset2 + data_length2
		type_idx = 0
		res_count_in_type = 0
		while data_pos < data_end:
			if data_pos + 4 > len(data):
				break
			length = struct.unpack(">I", data[data_pos:data_pos + 4])[0]
			if length == 0 or length > 100000 or data_pos + 4 + length > len(data):
				break
			body = data[data_pos + 4:data_pos + 4 + length]
			while type_idx < len(types) and res_count_in_type >= types[type_idx][1]:
				type_idx += 1
				res_count_in_type = 0
			if type_idx < len(types):
				items.append((types[type_idx][0], res_count_in_type, body))
				res_count_in_type += 1
			data_pos += 4 + length
		return items

	items = from_map()
	return items if items else sequential()


def extract_apple_double(data):
	"""Return the resource fork from an AppleDouble (._file) stream, or None.

	AppleDouble: a 4-byte magic (0x00051607), a version, a 16-byte filler, a
	u16 entry count, then 12-byte entries (id, offset, length). The resource
	fork has id 2."""
	if len(data) < 26 or data[:4] != b"\x00\x05\x16\x07":
		return None
	num = struct.unpack(">H", data[24:26])[0]
	pos = 26
	for _ in range(num):
		if pos + 12 > len(data):
			break
		entry_id, off, length = struct.unpack(">III", data[pos:pos + 12])
		pos += 12
		if entry_id == 2:
			return data[off:off + length]
	return None


def looks_like_resource_fork(data):
	if len(data) < 16:
		return False
	data_off, map_off, data_len, map_len = struct.unpack(">IIII", data[:16])
	# Standard format: data starts at data_off, map at map_off.
	if (data_off >= 0 and 0 < map_off < len(data) and
			0 < data_len and 0 < map_len and
			data_off + data_len + map_len == len(data)):
		return True
	# Fallback: last 4 bytes are the map offset (some variants).
	map_offset = struct.unpack(">I", data[-4:])[0]
	return 0 < map_offset + 28 <= len(data)


def write_unique(out_dir, fn, blob):
	"""Write blob to out_dir/fn, uniquifying the name when taken.

	Re-importing the same theme reuses the file when the bytes match, so
	repeated imports do not pile up _1, _2 duplicates."""
	os.makedirs(out_dir, exist_ok=True)
	dest = os.path.join(out_dir, fn)
	base, ext = os.path.splitext(fn)
	n = 1
	while os.path.exists(dest):
		try:
			with open(dest, "rb") as f:
				if f.read() == blob:
					return dest
		except OSError:
			pass
		dest = os.path.join(out_dir, "%s_%d%s" % (base, n, ext))
		n += 1
	with open(dest, "wb") as f:
		f.write(blob)
	return dest


def bucket_for(rtype):
	if rtype in ICON_TYPES or rtype in PICT_TYPES:
		return "icons"
	if rtype in PATTERN_TYPES:
		return "patterns"
	if rtype in SOUND_TYPES:
		return "sounds"
	if rtype in THEME_TYPES:
		return "theme"
	if rtype in FONT_TYPES:
		return "fonts"
	if rtype in CURSOR_TYPES:
		return "cursors"
	return None


def parse_clut(body):
    """Parse a clut resource body into a list of (index, (r, g, b)) tuples."""
    if len(body) < 8:
        return []
    # ctSeed(4) + ctFlags(2) + ctSize(2) + colours
    ct_size = struct.unpack(">H", body[6:8])[0]
    colours = []
    off = 8
    for i in range(ct_size + 1):
        if off + 8 > len(body):
            break
        idx = struct.unpack(">H", body[off:off+2])[0]
        r = struct.unpack(">H", body[off+2:off+4])[0] >> 8
        g = struct.unpack(">H", body[off+4:off+6])[0] >> 8
        b = struct.unpack(">H", body[off+6:off+8])[0] >> 8
        colours.append((idx, (r, g, b)))
        off += 8
    return colours


def decode_scen_collection(data):
	"""Decode a flattened Appearance Manager collection (a 'scen' resource).

	The collection flattens to: version (0x00010000), default attributes
	(0x40000000), an item count, then one 16-byte header per item (tag, id,
	attributes, value offset), then the value pool. Each header's last word
	is the value's offset into the pool. Returns a tag -> typed value dict."""
	tags = {}
	if len(data) < 12:
		return tags
	try:
		ver, _attrs, count = struct.unpack(">III", data[:12])
	except struct.error:
		return tags
	if ver != 0x00010000 or count <= 0 or count > 1000:
		return tags
	pos = 12
	items = []
	for _ in range(count):
		if pos + 16 > len(data):
			return tags
		tag, _iid, _attrs, off = struct.unpack(">4sIII", data[pos:pos + 16])
		items.append((tag.decode("latin1"), off))
		pos += 16
	if pos + 4 > len(data):
		return tags
	total = struct.unpack(">I", data[pos:pos + 4])[0]
	pool = pos + 4
	if pool + total > len(data) + 4:
		return tags
	# Item lengths come from the next item's offset (the last runs to total).
	lengths = {}
	for tag, off in items:
		nxt = min([o for _, o in items if o > off] + [total])
		lengths.setdefault((tag, off), max(0, nxt - off))
	patt = [(off, lengths[(tag, off)]) for tag, off in items if tag == "patt"]
	if patt:
		off, ln = patt[0]
		if pool + off + ln <= len(data):
			tags["patt"] = data[pool + off:pool + off + ln]
	strings = ("name", "varn", "dpnm", "hcnm", "lgsf", "smsf", "sndt", "vfnt", "patn")
	for tag, off in items:
		p = pool + off
		if p >= len(data):
			continue
		if tag in strings:
			ln = data[p]
			tags[tag] = data[p + 1:p + 1 + ln].decode("latin1", "replace")
		elif tag in ("coll", "smoo", "snds", "user"):
			tags[tag] = bool(data[p])
		elif tag in ("epic", "vfsz"):
			if p + 2 <= len(data):
				tags[tag] = struct.unpack(">h", data[p:p + 2])[0]
		elif tag == "smos":
			if p + 2 <= len(data):
				tags[tag] = struct.unpack(">H", data[p:p + 2])[0]
		elif tag == "smsk":
			if p + 4 <= len(data):
				tags[tag] = struct.unpack(">I", data[p:p + 4])[0]
		elif tag in ("sbar", "sbth"):
			if p + 2 <= len(data):
				tags[tag] = struct.unpack(">H", data[p:p + 2])[0]
		elif tag == "hcol":
			if p + 6 <= len(data):
				r, g, b = struct.unpack(">HHH", data[p:p + 6])
				tags[tag] = (r, g, b)
	return tags


WCTB_PARTS = {
	0: "window-content", 1: "window-frame", 2: "window-text", 3: "window-hilite",
	4: "window-titlebar", 5: "window-hilite-light", 6: "window-hilite-dark",
	7: "window-titlebar-light", 8: "window-titlebar-dark", 9: "window-dialog-light",
	10: "window-dialog-dark", 11: "window-tinge-light", 12: "window-tinge-dark",
}


def decode_wctb(data):
	"""Decode a window colour table ('wctb') to {part-name: "#rrggbb"}.

	Format: 6 unused bytes, then a u16 count-minus-one, then (count) records
	of {part id (u16), r (u16), g (u16), b (u16)}."""
	if len(data) < 8:
		return {}
	count = struct.unpack(">H", data[6:8])[0] + 1
	out = {}
	pos = 8
	for _ in range(count):
		if pos + 8 > len(data):
			break
		part, r, g, b = struct.unpack(">HHHH", data[pos:pos + 8])
		name = WCTB_PARTS.get(part, "window-part-%d" % part)
		out[name] = "%02x%02x%02x" % (r >> 8, g >> 8, b >> 8)
		pos += 8
	return out


# Window-chrome skins: theme ppat names (any capitalisation) to bundle files.
# Only frame strips are used; buttons, scroll bars and menus keep ZacOS's drawing.
CHROME_PARTS = {
	"document-top": ("document window top", "window title", "doc window top"),
	"document-bottom": ("document window bottom", "window bottom", "doc window bottom"),
	"document-left": ("document window left", "window left", "doc window left"),
	"document-right": ("document window right", "window right", "doc window right"),
	"modal-top": ("modal top",),
	"modal-bottom": ("modal bottom",),
	"modal-left": ("modal left",),
	"modal-right": ("modal right",),
	"popup-tab": ("document window tab center",),
	"menu-background": ("menu background", "menu bar background",
		"list & menu background"),
	"menu-highlight": ("menu highlight", "menu(selected)"),
	"button": ("button",),
	"button-inactive": ("button inactive",),
	"button-pressed": ("button pressed",),
	"scroll-track-vert": ("vertical scroll track", "v scroll track",
		"vert scroll track"),
	"scroll-track-horz": ("horizontal scroll track", "h scroll track",
		"horz scroll track"),
	"scroll-thumb-horz-left": ("horz thumb left", "h thumb left"),
	"scroll-thumb-horz-stretch": ("horz thumb stretch", "h thumb stretch"),
	"scroll-thumb-horz-right": ("horz thumb right", "h thumb right"),
	"scroll-thumb-vert-top": ("vert thumb top", "v thumb top"),
	"scroll-thumb-vert-stretch": ("vert thumb stretch", "v thumb stretch"),
	"scroll-thumb-vert-bottom": ("vert thumb bottom", "v thumb bottom"),
	"progress-fill": ("progress bar innards", "progress bar innards active"),
	"progress-fill-inactive": ("progress bar innards inactive",),
}


def chrome_slot(name):
	"""The chrome file for a ppat resource name, or None (with -inactive)."""
	lower = name.lower()
	inactive = lower.endswith(" inactive")
	if inactive:
		lower = lower[:-len(" inactive")]
	for slot, names in CHROME_PARTS.items():
		if lower in names:
			return slot + ("-inactive" if inactive else "")
	return None


def process_resource_fork(data, out, counts, cluts, icons, assets, scen_tags, apple_menu, wctb, raw_icons, epics,
		theme_icons=None, system_file=False, cursors=None, file_icon=None, pxm=None,
		layo=None, plut=None, frme=None):
	for rtype, res_id, body in parse_resource_fork(data):
		bucket = bucket_for(rtype)
		if not bucket:
			continue
		# The raw resource stays in the bundle for reference beside the
		# decoded files write_assets makes from it.
		write_unique(os.path.join(out, bucket), "%s_%d.bin" % (rtype.decode("latin1"), res_id), body)
		counts[bucket] += 1
		if rtype == b"clut":
			cols = parse_clut(body)
			if cols:
				cluts.append((res_id, cols))
		if rtype == b"scen":
			collection = decode_scen_collection(body)
			if "epic" in collection:
				epics.add(collection["epic"])
			if "patt" in collection and "patt" not in assets:
				assets["patt"] = collection["patt"]
			for tag, value in collection.items():
				if tag not in scen_tags and tag != "patt":
					scen_tags[tag] = value
		if rtype in (b"icl8", b"icl4", b"ICN#", b"icns"):
			if rtype != b"icns":
				icons.setdefault(rtype, []).append(body)
			# The theme file's own Finder icon (family 1024, the mini
			# window art): recorded only on the theme file's own pass,
			# never from the helpers.
			if file_icon is not None and res_id == 1024:
				file_icon.setdefault(rtype, []).append(body)
		# Kaleidoscope window art, same pass rule: the helpers carry none.
		if pxm is not None and rtype == b"pxm#":
			pxm.setdefault(res_id, []).append(body)
			if "pxm_names" not in assets:
				try:
					named = macfont.resources(data).get("pxm#", {})
				except (ValueError, struct.error, IndexError):
					named = {}
				assets["pxm_names"] = {rid: pname for rid, (pname, _pbody) in named.items()
					if pname}
		if layo is not None and rtype == b"layo":
			layo[res_id] = body
		if plut is not None and rtype == b"plut":
			plut[res_id] = body
		if frme is not None and rtype == b"frme":
			frme[res_id] = body
		if rtype in (b"icns", b"ics8", b"ics4", b"ics#") and res_id == -16386:
			apple_menu.setdefault(rtype, []).append(body)
		if rtype == b"wctb" and res_id == 0 and not wctb:
			wctb.update(decode_wctb(body))
		if rtype in (b"cicn", b"crsr", b"CURS"):
			raw_icons.setdefault(rtype, {})[res_id] = body
		if rtype == b"PICT":
			assets.setdefault("pict", []).append((res_id, body))
		if rtype in (b"PAT ", b"PAT#"):
			assets.setdefault("pat", []).append(body)
		if rtype == b"ppat":
			assets.setdefault("ppat", []).append((res_id, body))
			if "chrome" not in assets:
				# The ppat names live in the resource map, which
				# parse_resource_fork drops; read them here instead.
				# Several resources can match one slot (full-size and
				# "small" variants); the first alias listed wins.
				assets["chrome"] = {}
				try:
					named = macfont.resources(data).get("ppat", {})
				except (ValueError, struct.error, IndexError):
					named = {}
				lowered = {}
				for _rid, (pname, pbody) in named.items():
					lowered.setdefault(pname.lower(), pbody)
				for slot, names in CHROME_PARTS.items():
					for alt in names:
						if alt in lowered:
							assets["chrome"][slot] = lowered[alt]
							break
					if slot + "-inactive" not in assets["chrome"]:
						for alt in names:
							if alt + " inactive" in lowered:
								assets["chrome"][slot + "-inactive"] = lowered[alt + " inactive"]
								break
		if rtype == b"snd ":
			assets.setdefault("snd", []).append((res_id, body))
		if rtype in FONT_TYPES:
			assets.setdefault("font", []).append(body)
		# Theme icon families come from the System and Finder files only:
		# other files' same-numbered icons are unrelated.
		if system_file and theme_icons is not None and (rtype, res_id) in THEME_ICON_IDS:
			theme_icons.setdefault((rtype, res_id), []).append(body)
		if system_file and cursors is not None and (rtype, res_id) in CURSOR_IDS:
			cursors.setdefault((rtype, res_id), []).append(body)


def _is_appledouble_path(path):
	"""Whether `path` names an AppleDouble companion (a `._Name` file)."""
	return os.path.basename(path).startswith("._")


def _fork_from_path(path):
	"""Read `path` and return its resource fork, unpacking AppleDouble.

	A `._Name` companion normally holds AppleDouble; a raw fork kept
	under such a name (as the tests do) is used as-is."""
	with open(path, "rb") as f:
		raw = f.read()
	if _is_appledouble_path(path) or raw[:4] == b"\x00\x05\x16\x07":
		fork = extract_apple_double(raw)
		return fork if fork else raw
	return raw


def _mac_file_candidates(directory, name):
	"""Where a Mac file's resource fork may be, in every copy layout:
	a raw fork or data file, an AppleDouble companion, a Netatalk
	`.rsrc` folder, or the kernel HFS/Old Dog Unix volume's NAME/rsrc."""
	for candidate in (os.path.join(directory, name),
			os.path.join(directory, "._" + name),
			os.path.join(directory, ".rsrc", name),
			os.path.join(directory, name, "rsrc")):
		yield candidate


def _existing_fork(path):
	"""Read `path` as a resource fork, or return None when it is absent
	or is a plain data fork (an empty System file, for example)."""
	try:
		fork = _fork_from_path(path)
	except OSError:
		return None
	return fork if fork and looks_like_resource_fork(fork) else None


# The Theme Installer supplies --system from tools/mac-hfs.py, which reads
# the disk image directly: the kernel's HFS driver exposes only data forks,
# so a mounted System Folder has no Apple menu icon or standard icons.
def find_mac_file(fork_path, name):
	"""Locate a Mac OS 9 System Folder file (System, Finder, System
	Resources, ...) for a theme file's fork.

	Climbs from the theme file to a folder holding `name`, then falls back
	to the places Old Dog keeps a Mac OS 9 install: ~/Classic/System
	Folder, ~/System Folder, ~/Classic/System and ~/Classic itself, plus
	$ZACOS9_CLASSIC_DIR. Every copy layout is accepted (raw, AppleDouble,
	Netatalk `.rsrc`, and NAME/rsrc). Returns the fork's path, or None."""
	seen = set()
	d = os.path.abspath(os.path.dirname(fork_path))
	for _ in range(10):
		if d in seen:
			break
		seen.add(d)
		for candidate in _mac_file_candidates(d, name):
			if _existing_fork(candidate):
				return candidate
		parent = os.path.dirname(d)
		if parent == d:
			break
		d = parent
	home = os.path.expanduser("~")
	classic = os.environ.get("ZACOS9_CLASSIC_DIR") or os.path.join(home, "Classic")
	roots = [os.path.join(classic, "System Folder"),
		os.path.join(home, "System Folder"),
		os.path.join(classic, "System"),
		classic]
	for directory in roots:
		if directory in seen:
			continue
		seen.add(directory)
		for candidate in _mac_file_candidates(directory, name):
			if _existing_fork(candidate):
				return candidate
	return None


def fonts_dir_for(system_fork):
	"""The System Folder's Fonts folder, or None.

	First beside the System fork; older installs keep a bare System file in
	~/Classic/System while the Fonts folder sits in ~/Classic/System Folder,
	so the usual System Folder roots are searched as well."""
	d = os.path.dirname(os.path.abspath(system_fork))
	if os.path.basename(d) == ".rsrc" or os.path.basename(system_fork) == "rsrc":
		d = os.path.dirname(d)
	home = os.path.expanduser("~")
	classic = os.environ.get("ZACOS9_CLASSIC_DIR") or os.path.join(home, "Classic")
	roots = [d, os.path.join(classic, "System Folder"),
		os.path.join(home, "System Folder"),
		os.path.join(classic, "System"), classic]
	seen = set()
	for root in roots:
		candidate = os.path.join(root, "Fonts")
		if candidate in seen:
			continue
		seen.add(candidate)
		if os.path.isdir(candidate):
			return candidate
	return None


def collect_fonts_dir(fonts_dir, assets):
	"""Add a Fonts folder's sfnt/FOND/nfnt resources, for --file mode."""
	def take(data):
		for rtype, res_id, body in parse_resource_fork(data):
			if rtype in FONT_TYPES:
				assets.setdefault("font", []).append(body)
	for root, _dirs, files in os.walk(fonts_dir):
		for fn in files:
			full = os.path.join(root, fn)
			try:
				with open(full, "rb") as f:
					raw = f.read()
			except OSError:
				continue
			if fn.startswith("._"):
				fork = extract_apple_double(raw)
				if fork:
					take(fork)
			elif looks_like_resource_fork(raw):
				take(raw)


def collect_helper_fork(path, cluts, apple_menu, theme_icons, cursors):
	"""Add a System/Finder/System Resources file's Apple menu icon
	(ics -16386), colour tables, theme icon families and pointer shapes,
	for --file mode which otherwise never sees them. System Resources is
	where Mac OS 9 keeps the icon suites the desktop actually draws."""
	try:
		fork = _fork_from_path(path)
	except OSError:
		return
	if not fork:
		return
	for rtype, res_id, body in parse_resource_fork(fork):
		if rtype in (b"icns", b"ics8", b"ics4", b"ics#") and res_id == -16386:
			apple_menu.setdefault(rtype, []).append(body)
		elif rtype == b"clut":
			try:
				cols = parse_clut(body)
			except (ValueError, IndexError, struct.error):
				continue
			if cols:
				cluts.append((res_id, cols))
		elif (rtype, res_id) in THEME_ICON_IDS:
			theme_icons.setdefault((rtype, res_id), []).append(body)
		elif (rtype, res_id) in CURSOR_IDS:
			cursors.setdefault((rtype, res_id), []).append(body)


def write_apple_menu(apple_menu, cluts, out, theme_apple=None, theme_cluts=()):
	"""Write apple-menu.png from the menu-bar Apple icon (id -16386).

	Whoever supplies the icon, it decodes through the standard 256-colour
	system table; a gray ramp or file clut would flatten the rainbow
	stripes."""
	# The icon decodes through the standard system tables even when the
	# theme file supplies it (a scheme's own tables describe its chrome).
	# The rainbow stripes need the standard 256-colour table; a file clut
	# turns them olive and dark red.
	helpers = cluts[len(theme_cluts):] or cluts
	palette = macicons.resolve_palette(helpers)
	# The theme's own Apple menu icon (an icon suite, usually) wins, as it
	# does for every other standard icon; the System's low-depth ics8/ics4
	# is the fallback. One resolver for both.
	icons = {(rtype, -16386): bodies for rtype, bodies in apple_menu.items()}
	rows = decode_standard_icon(icons, palette, -16386, 16)
	if rows is None:
		return
	pngwrite.write_png(os.path.join(out, "apple-menu.png"), 16, 16, rows)
	return rows


# Desktop pictures are screen-sized; icon-sized PICTs (window art, logo
# pictures, thumbnails) are not wallpapers and stay out of the Wallpaper
# folder. The raw resources are still saved under icons/ for reference.
WALLPAPER_MIN_SIDE = 128


def write_icon_dump(raw_icons, cluts, out):
	"""Decode cicn/crsr/CURS resources for visual checking (--dump-icons)."""
	# Indexed icons pick their palette by depth: 4-bit uses the 16-entry
	# system table, 8-bit the 256-entry table.
	cluts_by_size = {}
	for _rid, cols in cluts:
		cluts_by_size.setdefault(len(cols), cols)
	lines = []
	for rtype in (b"cicn", b"crsr", b"CURS"):
		for res_id, body in sorted(raw_icons.get(rtype, {}).items()):
			tag = rtype.decode("latin1")
			try:
				if rtype == b"cicn":
					rows = macicons.decode_cicn(body, cluts=cluts_by_size)
					sub = "icons"
					name = "cicn_%d.png" % res_id
				elif rtype == b"crsr":
					rows, hot = macicons.decode_crsr(body, cluts=cluts_by_size)
					sub = "cursors"
					name = "crsr_%d.png" % res_id
					lines.append("%s %d hotspot=%d,%d" % (tag, res_id, hot[0], hot[1]))
				else:
					continue
				pngwrite.write_png(os.path.join(out, sub, name), len(rows[0]), len(rows), rows)
				lines.append("%s %d -> %s/%s" % (tag, res_id, sub, name))
			except (ValueError, IndexError, struct.error) as e:
				lines.append("%s %d skipped: %s" % (tag, res_id, e))
	with open(os.path.join(out, "icons-dump.txt"), "w") as f:
		f.write("\n".join(lines) + "\n")
	print("Wrote icons-dump.txt (%d resources decoded)" % len(lines))


# Pointer roles. The System file supplies the busy, resize, move, hand and
# crosshair pointers; a theme file supplies the arrow family (its colour
# 'crsr' 128-131). Every name listed is written as the same cursor file.
SYSTEM_POINTERS = (
	("CURS", range(-20721, -20714), ("watch", "wait")),        # busy: wristwatch
	("CURS", range(-20708, -20700), ("progress",)),           # busy: spinning wheel
	("CURS", (-20852,), ("left_side", "w-resize")),
	("CURS", (-20851,), ("right_side", "e-resize")),
	("CURS", (-20850,), ("fleur", "move")),
	("CURS", (3,), ("crosshair", "cross")),
	("CURS", (-5760,), ("not-allowed", "no-drop")),
	("crsr", (-20877,), ("pointer", "hand2")),
	("crsr", (-20876,), ("grabbing",)),
)
THEME_POINTERS = (
	(128, ("default", "left_ptr", "arrow")),
	(129, ("copy", "dnd-copy")),
	(130, ("alias", "link", "dnd-link")),
	(131, ("context-menu",)),
)
POINTER_SIZES = (16, 32, 48)  # 1x, 2x, 3x; scaled nearest-neighbour from 16 px
POINTER_FRAME_MS = 100


def write_xcursor(path, frames, hot, delay, sizes):
	"""Write an Xcursor file: each frame at each nominal size, in order."""
	chunks = []
	toc = []
	pos = 16 + 12 * len(sizes) * len(frames)
	for size in sizes:
		k = size // 16
		for rows in frames:
			pixels = bytearray()
			for y in range(size):
				for x in range(size):
					r, g, b, a = rows[y // k][x // k]
					pixels += struct.pack("<I", (a << 24) | (r << 16) | (g << 8) | b if a else 0)
			header = struct.pack("<IIIIIIIII", 36, 0xFFFD0002, size, 1, size, size,
				hot[0] * k, hot[1] * k, delay)
			toc.append((0xFFFD0002, size, pos))
			chunks.append(header + bytes(pixels))
			pos += len(header) + len(pixels)
	out = b"Xcur" + struct.pack("<III", 16, 0x10000, len(toc))
	for typ, subtype, offset in toc:
		out += struct.pack("<III", typ, subtype, offset)
	with open(path, "wb") as f:
		f.write(out + b"".join(chunks))


def decode_pointer(kind, body, cluts):
	if kind == "CURS":
		return macicons.decode_curs(body)
	return macicons.decode_crsr(body, cluts=cluts)


def write_theme_fonts(scen_tags, system_path, fonts_dir, out):
	"""Write the fonts the theme asks for: fonts/views.pfont (its views font at
	its views size) and fonts/system.pfont (its system font at 12 points). A
	bitmap strike is used when there is one for that size; otherwise the
	family's TrueType font is rasterised at that size. Families not found are
	left to ZacOS's own fonts. Family names come from the System file and the Fonts
	folder's resource forks (<Fonts>/.rsrc/<name>)."""
	sources = []
	if system_path:
		fork = _fork_from_path(system_path)
		sources.append(fork)
	rsrc = os.path.join(fonts_dir, ".rsrc") if fonts_dir else None
	if rsrc and os.path.isdir(rsrc):
		for name in sorted(os.listdir(rsrc)):
			try:
				with open(os.path.join(rsrc, name), "rb") as f:
					sources.append(f.read())
			except OSError:
				continue
	families = {}  # family name -> every resource map that holds it
	for fork in sources:
		try:
			res = macfont.resources(fork)
		except (ValueError, struct.error, IndexError):
			continue
		for family in macfont.families(res):
			families.setdefault(family, []).append(res)
	wants = (("views.pfont", scen_tags.get("vfnt"), scen_tags.get("vfsz", 10)),
		("system.pfont", scen_tags.get("lgsf"), 12))
	for filename, family, size in wants:
		if not family or family not in families:
			continue
		text = None
		for res in families[family]:
			strike = macfont.strikes(res, family).get((size, 0))
			try:
				if strike is not None:
					text = macfont.pfont_text(family, size, strike)
				else:
					sfnt = macfont.scalable(res, family)
					if sfnt is not None:
						text = macfont.pfont_from_sfnt(family, size, sfnt)
			except (ValueError, IndexError, struct.error, OSError):
				text = None
			if text is not None:
				break
		if text is None:
			continue
		os.makedirs(os.path.join(out, "fonts"), exist_ok=True)
		with open(os.path.join(out, "fonts", filename), "w", encoding="utf-8") as f:
			f.write(text)


def write_system_sounds(system_raw, out):
	"""Write the System file's alert sounds as sounds/system-sound-N.wav, in
	resource ID order. The installer never picks these as the default alert."""
	for i, (_rid, body) in enumerate(sorted(system_raw.get("snd ", {}).items())):
		try:
			macsnd.snd_to_wav(body, os.path.join(out, "sounds", "system-sound-%d.wav" % (i + 1)))
		except (ValueError, struct.error):
			continue


def classic_sound_events(records):
	"""Map a theme's or scheme's own snd resources to ZacOS events.

	The shell's sound-theme importer reads the same sdid/snd# metadata
	(shell/panels/zacos9-soundthemes). A theme that carries a complete
	sound set therefore keeps its event identities; Kaleidoscope's
	WindowShade pair has no metadata and is mapped by its documented
	resource IDs. Alert sounds without either stay alert sounds only."""
	identities, candidates, defaults = {}, {}, {}
	for (rtype, res_id), body in records.items():
		if rtype != b"sdid":
			continue
		fields = body.split(b"#")
		if len(fields) < 2 or len(fields[0]) != 4:
			continue
		identities[res_id] = fields[0]
		event = CLASSIC_SOUND_EVENTS.get(fields[0])
		if event:
			candidates.setdefault(event, set()).add(res_id)
	for (rtype, _res_id), body in records.items():
		if rtype != b"snd#":
			continue
		if len(body) < 4:
			continue
		version, count = struct.unpack(">HH", body[:4])
		if version == 0:
			record_size = 20
		elif version == 1:
			record_size = 44
		else:
			continue
		if count > 512 or len(body) != 4 + count * record_size:
			continue
		for i in range(count):
			record = body[4 + i * record_size:4 + (i + 1) * record_size]
			code = record[:4]
			if version == 0:
				slots = struct.unpack(">4H", record, 4)
				release = slots[2]
			else:
				slots = [struct.unpack(">i", record[
					SOUND_SLOT_OFFSET + slot * SOUND_SLOT_SIZE:
					SOUND_SLOT_OFFSET + slot * SOUND_SLOT_SIZE + 4])[0]
					for slot in range(4)]
				release = slots[3]
			if code == b"wmov":
				for event, number in (("window-drag", slots[1] or slots[0]),
						("window-drag-end", release)):
					if not number:
						continue
					if event in defaults and defaults[event] != number:
						return {}
					defaults[event] = number
				continue
			number = slots[0]
			event = CLASSIC_SOUND_EVENTS.get(code)
			if not event or not number:
				continue
			# An sdid may deliberately label a shared sound for another
			# event; it wins over the snd# record that borrows it.
			if number in identities and identities[number] != code:
				continue
			if event in defaults and defaults[event] != number:
				return {}
			defaults[event] = number
	selected = {}
	for event in candidates.keys() | defaults.keys():
		choices = candidates.get(event, set())
		default = defaults.get(event)
		if default is not None and (not choices or default in choices):
			number = default
		elif len(choices) == 1:
			number = next(iter(choices))
		else:
			continue  # No authoritative choice: leave an ambiguous event silent.
		if (b"snd ", number) in records:
			selected[event] = number
	for number, event in KALEIDOSCOPE_SOUNDS.items():
		if (b"snd ", number) in records and event not in selected:
			selected[event] = number
	return selected


def write_sound_set(fork, out, name):
	"""Write the theme's own interface sounds as a Sound Sets folder.

	A Kaleidoscope scheme (or a theme that carries its set) has its event
	sounds in the same fork as its artwork. The installer copies this
	folder into System Folder > Appearance > Sound Sets so the set
	appears in the Sound Sets window, with its events already named.
	Returns the snd resource IDs the set uses, so they are not copied a
	second time as alert sounds."""
	dest = os.path.join(out, "soundset")
	shutil.rmtree(dest, ignore_errors=True)
	try:
		records = {(rtype, res_id): body
			for rtype, res_id, body in parse_resource_fork(fork)}
		events = classic_sound_events(records)
	except (ValueError, struct.error, IndexError):
		return set()
	if not events:
		return set()
	os.makedirs(dest, exist_ok=True)
	written = {}
	for event in sorted(events):
		try:
			macsnd.snd_to_wav(records[(b"snd ", events[event])],
				os.path.join(dest, event + ".wav"))
		except (ValueError, struct.error):
			continue
		written[event] = event + ".wav"
	if not written:
		shutil.rmtree(dest, ignore_errors=True)
		return set()
	set_name = (name.strip() or "Mac OS 9 Theme") + " Sounds"
	with open(os.path.join(dest, "theme.json"), "w", encoding="utf-8") as f:
		json.dump({"version": 1, "name": set_name[:128], "events": written}, f)
	return set(events.values())


def write_pointers(theme_raw, theme_cluts, system_raw, system_cluts, out):
	"""Write cursors/<name> for every pointer the two sources supply, and an
	index.theme that inherits everything else from ZacOS9. Returns False when
	neither source has a pointer (the bundle then keeps ZacOS9's cursors).

	The theme directory's name is the Xcursor theme name the compositor uses."""
	entries = [(system_raw, system_cluts, kind, ids, names) for kind, ids, names in SYSTEM_POINTERS]
	entries += [(theme_raw, theme_cluts, "crsr", (rid,), names) for rid, names in THEME_POINTERS]
	cursor_dir = os.path.join(out, "cursors")
	written = 0
	for raw, cluts, kind, ids, names in entries:
		bodies = raw.get(kind, {})
		if not all(i in bodies for i in ids):
			continue
		frames = []
		hot = None
		try:
			for i in ids:
				rows, spot = decode_pointer(kind, bodies[i], cluts)
				frames.append(rows)
				hot = hot or spot
		except (ValueError, IndexError, struct.error):
			continue
		os.makedirs(cursor_dir, exist_ok=True)
		delay = POINTER_FRAME_MS if len(frames) > 1 else 0
		for name in names:
			write_xcursor(os.path.join(cursor_dir, name), frames, hot, delay, POINTER_SIZES)
		written += 1
	if not written:
		return False
	with open(os.path.join(out, "index.theme"), "w") as f:
		f.write("[Icon Theme]\nName=%s\nInherits=ZacOS9\n" % os.path.basename(out.rstrip("/")))
	return True


def pointer_resources(path):
	"""The pointer resources and colour tables of a System or theme file,
	as ({type: {id: body}}, {colour count: colours})."""
	fork = _fork_from_path(path)
	items = parse_resource_fork(fork)
	res = {}
	cluts = {}
	for rtype, rid, body in items:
		res.setdefault(rtype.decode("latin1"), {})[rid] = body
		if rtype == b"clut":
			cols = parse_clut(body)
			cluts.setdefault(len(cols), cols)
	return res, cluts


def write_desktop_wallpaper(scen_tags, pictures_dir, out):
	"""The desktop picture a theme names (scen dpnm): find it under the Desktop
	Pictures folder and write wallpapers/desktop-wallpaper.<ext>. A JPEG/PNG
	data fork is copied as-is; otherwise the .rsrc companion's PICT is decoded."""
	name = scen_tags.get("dpnm")
	if not name or not pictures_dir or not os.path.isdir(pictures_dir):
		return False
	found = None
	for root, _dirs, files in os.walk(pictures_dir):
		if os.path.basename(root) in (".finf", ".rsrc"):
			continue
		if name in files:
			found = os.path.join(root, name)
			break
	if not found:
		return False
	try:
		with open(found, "rb") as f:
			data = f.read()
	except OSError:
		return False
	os.makedirs(os.path.join(out, "wallpapers"), exist_ok=True)
	# Recognise the picture formats a Mac OS 9 Desktop Pictures folder can
	# hold. Anything but PNG is converted by the Theme Installer when it
	# installs: the desktop loads wallpapers as PNG.
	if data[:2] == b"\xff\xd8":
		ext = "jpg"
	elif data[:8] == b"\x89PNG\r\n\x1a\n":
		ext = "png"
	elif data[:6] in (b"GIF87a", b"GIF89a"):
		ext = "gif"
	elif data[:4] in (b"II*\x00", b"MM\x00*"):
		ext = "tif"
	elif data[:2] == b"BM":
		ext = "bmp"
	else:
		ext = None
	if ext:
		with open(os.path.join(out, "wallpapers", "desktop-wallpaper." + ext), "wb") as f:
			f.write(data)
		return True
	# A PICT whose picture is the data fork (no .rsrc companion): the
	# 512-byte PICT file header precedes the same opcodes a resource body
	# holds, so try the body with and without it.
	for body in ([data[512:]] if len(data) > 512 else []) + [data]:
		try:
			w, h, rows = macpict.decode_pict(body)
		except (ValueError, IndexError, struct.error):
			continue
		if w >= WALLPAPER_MIN_SIDE and h >= WALLPAPER_MIN_SIDE:
			pngwrite.write_png(os.path.join(out, "wallpapers", "desktop-wallpaper.png"),
				w, h, rows)
			return True
	rsrc = os.path.join(os.path.dirname(found), ".rsrc", name)
	try:
		with open(rsrc, "rb") as f:
			fork = f.read()
	except OSError:
		return False
	try:
		items = parse_resource_fork(fork)
	except (ValueError, struct.error, IndexError):
		return False
	picts = [b for t, _i, b in items if t == b"PICT"]
	if not picts:
		return False
	try:
		w, h, rows = macpict.decode_pict(picts[0])
	except (ValueError, IndexError, struct.error):
		return False
	pngwrite.write_png(os.path.join(out, "wallpapers", "desktop-wallpaper.png"), w, h, rows)
	return True


def write_assets(assets, epics, out, sound_set_ids=frozenset()):
	"""Decode PICT/PAT/snd resources into wallpapers, patterns and sounds."""
	# Other PICTs in a theme file are its credit splash (id 128) and the Appearance
	# panel's preview thumbnails (the scen epic ids), never desktop wallpapers.
	for res_id, body in assets.get("pict", []):
		if res_id == 128 or res_id in epics:
			continue
		try:
			w, h, rows = macpict.decode_pict(body)
			if w < WALLPAPER_MIN_SIDE or h < WALLPAPER_MIN_SIDE:
				continue
			pngwrite.write_png(os.path.join(out, "wallpapers", "picture-%d.png" % res_id), w, h, rows)
		except (ValueError, IndexError, struct.error):
			continue
	# The desktop pattern lives inside the scen collection ('patt'), not in the
	# theme's widget-skin ppat resources.
	if assets.get("patt"):
		try:
			w, h, rows = macpat.decode_ppat(assets["patt"])
			pngwrite.write_png(os.path.join(out, "patterns", "desktop-pattern.png"), w, h, rows)
		except (ValueError, IndexError, struct.error):
			pass
	# Desktop pattern tiles from PAT.
	for i, body in enumerate(assets.get("pat", [])):
		try:
			rows = macpat.decode_pat(body)
			pngwrite.write_png(os.path.join(out, "patterns", "pattern-%d.png" % (i + 1)), 8, 8, rows)
		except (ValueError, IndexError):
			continue
	# Window-chrome frame strips from the named ppat skins.
	for slot, body in sorted(assets.get("chrome", {}).items()):
		try:
			w, h, rows = macpat.decode_ppat(body)
			pngwrite.write_png(os.path.join(out, "chrome", "%s.png" % slot), w, h, rows)
		except (ValueError, IndexError, struct.error):
			continue
	# Colour pattern tiles from ppat.
	for i, (_pid, body) in enumerate(assets.get("ppat", [])):
		try:
			w, h, rows = macpat.decode_ppat(body)
			pngwrite.write_png(os.path.join(out, "patterns", "colour-pattern-%d.png" % (i + 1)), w, h, rows)
		except (ValueError, IndexError, struct.error):
			continue
	# Pixel patterns from ppat (Kaleidoscope colour tiles, same format
	# as the System file's own desktop ppats), numbered on after PATs.
	base = len(assets.get("pat", []))
	for j, (_pid, body) in enumerate(assets.get("ppat", [])):
		try:
			w, h, rows = macpat.decode_ppat(body)
			pngwrite.write_png(os.path.join(out, "patterns", "pattern-%d.png" % (base + j + 1)),
				w, h, rows)
		except (ValueError, IndexError, struct.error):
			continue
	# Alert sounds from snd, except the theme's own Sound Set events: those
	# are offered in Sound Sets, not again as alerts.
	for i, (res_id, body) in enumerate(assets.get("snd", [])):
		if res_id in sound_set_ids:
			continue
		try:
			macsnd.snd_to_wav(body, os.path.join(out, "sounds", "sound-%d.wav" % (i + 1)))
		except (ValueError, struct.error):
			continue
	# TrueType faces from sfnt, named by the font itself (FOND/nfnt-only
	# suitcases stay raw under fonts/ for reference). Suitcases repeat
	# the same face, so identical bodies install once. Returns the sorted
	# family names, recorded in theme.conf.
	taken = set()
	seen = set()
	families = set()
	files = {}
	font_dir = os.path.join(out, "fonts")
	for body in assets.get("font", []):
		try:
			# Shaper-safe bytes: Apple's AAT layout tables break HarfBuzz
			# shaping, so programs would get no text at all. Names survive.
			blob = macfont.sanitize_sfnt(body)
			digest = hashlib.sha256(blob).digest()
			if digest in seen:
				continue
			seen.add(digest)
			family, subfamily = macfont.parse_sfnt_names(blob)
			dest = write_unique(font_dir, macfont.ttf_filename(family, subfamily, taken), blob)
			families.add(family)
			files.setdefault(family, dest)
		except (ValueError, struct.error, UnicodeDecodeError):
			continue
	return sorted(families), files


def decode_pxm(body, layer=0, cluts=None):
	"""Decode one layer of a Kaleidoscope pxm# tile to RGBA rows.

	Layout: a 24-byte header (version, mask count, QuickDraw bounds
	top/left/bottom/right, bit depth 2/4/8/16, flags, 0, clut id, layer
	count), then `masks` 1-bit masks (16-bit word-aligned rows), then
	`layerCount` pixel layers (16-bit word-aligned rows)."""
	if len(body) < 24:
		raise ValueError("pxm# is too short")
	_ver, nmask, top, left, bot, right, bpp, _fl, _z0, _z1, cid, nl = struct.unpack(">12H", body[:24])
	h = bot - top
	w = right - left
	if w <= 0 or h <= 0 or layer < 0 or layer >= nl or bpp not in (2, 4, 8, 16):
		raise ValueError("pxm# has invalid geometry or layer")
	masks = nl if nmask == 0 else nmask
	mask_rb = ((w + 15) // 16) * 2
	pix_rb = ((w * bpp + 15) // 16) * 2
	mlayer = min(layer, max(0, masks - 1))
	moff = 24 + mlayer * mask_rb * h
	poff = 24 + masks * mask_rb * h + layer * pix_rb * h
	if len(body) < poff + pix_rb * h:
		raise ValueError("pxm# layer is too short")
	pal = (cluts or {}).get(cid, {})
	rows = []
	for y in range(h):
		row = []
		mbase = moff + y * mask_rb
		pbase = poff + y * pix_rb
		for x in range(w):
			if not (body[mbase + (x // 8)] & (0x80 >> (x % 8))):
				row.append((0, 0, 0, 0))
				continue
			if bpp == 16:
				v = struct.unpack(">H", body[pbase + x * 2:pbase + x * 2 + 2])[0]
				rgb = (((v >> 10) & 31) * 255 // 31,
					((v >> 5) & 31) * 255 // 31, (v & 31) * 255 // 31)
			elif bpp == 8:
				idx = body[pbase + x]
				rgb = pal.get(idx, (idx, idx, idx))
			elif bpp == 4:
				byte = body[pbase + (x // 2)]
				idx = (byte >> 4) if (x % 2 == 0) else (byte & 0xF)
				rgb = pal.get(idx, (idx * 17,) * 3)
			else:
				byte = body[pbase + (x // 4)]
				idx = (byte >> (6 - 2 * (x % 4))) & 3
				rgb = pal.get(idx, (idx * 85,) * 3)
			row.append(rgb + (255,))
		rows.append(row)
	return rows


def _parse_layo_records(body):
	"""Return the sequence of ('pxm#'|'plut', signed_id) records from a layo body."""
	first = -1
	for off in range(len(body) - 4):
		if body[off:off + 4] in (b"pxm#", b"plut", b"NULL", b"ppat"):
			first = off
			break
	if first < 20:
		return []
	recs = []
	off = first - 20
	while off + 40 <= len(body):
		tag = body[off + 20:off + 24]
		rid = struct.unpack(">h", body[off + 24:off + 26])[0]
		if tag in (b"pxm#", b"plut"):
			recs.append((tag, rid))
		off += 40
	return recs


def _parse_layo_records_ex(body):
	"""Like _parse_layo_records, but keeping each record's group word
	(pre[1]: the frame layout's active/inactive selector) and lead word
	(pre[4]: the title buttons' zone — 38 follows the title group)."""
	first = -1
	for off in range(len(body) - 4):
		if body[off:off + 4] in (b"pxm#", b"plut", b"NULL", b"ppat"):
			first = off
			break
	if first < 20:
		return []
	recs = []
	off = first - 20
	while off + 40 <= len(body):
		pre = struct.unpack(">10h", body[off:off + 20])
		tag = body[off + 20:off + 24]
		rid = struct.unpack(">h", body[off + 24:off + 26])[0]
		if tag in (b"pxm#", b"plut"):
			recs.append((tag, rid, pre[1], pre[4]))
		off += 40
	return recs


def _title_buttons_follow_group(layo_body):
	"""Whether the theme's zoom/grow boxes ride with the title group
	(left cluster) rather than pinning to the bar's right edge: every
	zoom/grow record in layo 128 sits in the title group's zone (38).
	Mixed zones keep the Platinum right-hand boxes."""
	recs = _parse_layo_records_ex(layo_body)
	zones = set()
	for tag, rid, group, lead in recs:
		if tag == b"pxm#" and (rid & 0xFFFF) in (210, 220):
			zones.add(lead)
	return bool(zones) and zones == {38}


def _parse_plut_entries(body):
	"""Return [(ppat_id, (r, g, b)), ...] from a plut 387 resource."""
	if not body or len(body) < 8:
		return []
	n = struct.unpack(">H", body[6:8])[0]
	out = []
	for k in range(n):
		off = 8 + k * 8
		if off + 8 > len(body):
			break
		pid, r, g, b = struct.unpack(">HHHH", body[off:off + 8])
		out.append((pid, (r >> 8, g >> 8, b >> 8)))
	return out


def decode_frme(body):
	"""Decode an Appearance theme 'frme' control frame.

	The Resorcerer Theme Templates 0.5.1 describe a 12-byte header —
	frame type (2 small, 3 big), reserved, align-bottom/align-right
	flags, minimum and maximum inset, base brush and item count — then
	one record per item: its own flags, inset, brush and four side masks
	(left, top, right, bottom). A small frame's masks are one byte each
	and a big frame's are two; each mask selects the corner pixel, the
	edge pixels and the stretchable line segment on that side.

	Brush indices are the same as `layo`'s: a negative value indexes
	plut 387's theme brushes, a positive one plut 386's regular brushes.
	See render_frme() for the painting order."""
	if not body or len(body) < 12:
		raise ValueError("frme is too short")
	typ, _reserved, flags, min_inset, _unused, max_inset, base, count = \
		struct.unpack(">HHBBBBhH", body[:12])
	if typ not in (2, 3):
		raise ValueError("frme has an unknown frame type")
	item_size = 8 if typ == 2 else 12
	if len(body) < 12 + count * item_size:
		raise ValueError("frme item table is truncated")
	items = []
	off = 12
	for _ in range(count):
		item_flags, inset, brush = struct.unpack(">BBh", body[off:off + 4])
		if typ == 2:
			masks = tuple(body[off + 4:off + 8])
		else:
			masks = struct.unpack(">HHHH", body[off + 4:off + 12])
		items.append({"flags": item_flags, "inset": inset,
			"plut": brush, "masks": masks})
		off += item_size
	return {"type": typ, "flags": flags, "min_inset": min_inset,
		"max_inset": max_inset, "base": base, "items": items}


def _frme_side(big, side, x0, y0, xn, yn):
	"""The 8 (small) or 16 (big) positions of one frame side, in mask
	bit order (most significant first): corner pixel, edge pixels, the
	stretchable line, then the pixels up to the next corner. Each entry
	is ('p', x, y) or ('l', x0, y0, x1, y1)."""
	end = 7 if big else 3
	steps = []

	def pixel(x, y):
		steps.append(("p", x, y))

	def line(ax, ay, bx, by):
		steps.append(("l", ax, ay, bx, by))

	if side == "left":
		pixel(x0, yn)
		for k in range(1, end + 1):
			pixel(x0, yn - k)
		line(x0, yn - end - 1, x0, end + 1)
		for k in range(end, 0, -1):
			pixel(x0, k)
	elif side == "top":
		pixel(x0, y0)
		for k in range(1, end + 1):
			pixel(x0 + k, y0)
		line(x0 + end + 1, y0, xn - end - 1, y0)
		for k in range(end, 0, -1):
			pixel(xn - k, y0)
	elif side == "right":
		pixel(xn, y0)
		for k in range(1, end + 1):
			pixel(xn, y0 + k)
		line(xn, y0 + end + 1, xn, yn - end - 1)
		for k in range(end, 0, -1):
			pixel(xn, yn - k)
	else:  # bottom: from the bottom-right corner back to the left
		pixel(xn, yn)
		for k in range(1, end + 1):
			pixel(xn - k, yn)
		line(xn - end - 1, yn, x0 + end + 1, yn)
		for k in range(end, 0, -1):
			pixel(x0 + k, yn)
	return steps


def _paint_frme(body, width, height, pixel_for):
	"""Paint a decoded `frme` frame, asking pixel_for for every brush pixel.

	`pixel_for(brush, x, y)` returns an (r, g, b, a) pixel or None. The
	header's base brush fills the whole control; each item then paints
	its selected side pixels and line segments at its inset. Painting
	follows the frame's own item order, so a later item can correct an
	earlier one."""
	frame = decode_frme(body)
	rows = [[(0, 0, 0, 0) for _ in range(width)] for _ in range(height)]
	base = frame["base"]
	for y in range(height):
		for x in range(width):
			pixel = pixel_for(base, x, y)
			if pixel:
				rows[y][x] = pixel
	big = frame["type"] == 3
	for item in frame["items"]:
		inset = item["inset"]
		x0 = inset
		y0 = inset
		xn = width - 1 - inset
		yn = height - 1 - inset
		if xn < x0 or yn < y0:
			continue
		for side, mask in zip(("left", "top", "right", "bottom"), item["masks"]):
			steps = _frme_side(big, side, x0, y0, xn, yn)
			bits = len(steps)
			for bit, step in enumerate(steps):
				if not (mask & (1 << (bits - 1 - bit))):
					continue
				if step[0] == "p":
					_, x, y = step
					if 0 <= x < width and 0 <= y < height:
						pixel = pixel_for(item["plut"], x, y)
						if pixel:
							rows[y][x] = pixel
				else:
					_, ax, ay, bx, by = step
					if ax == bx:
						lo, hi = sorted((ay, by))
						for y in range(max(0, lo), min(height - 1, hi) + 1):
							pixel = pixel_for(item["plut"], ax, y)
							if pixel:
								rows[y][ax] = pixel
					else:
						lo, hi = sorted((ax, bx))
						for x in range(max(0, lo), min(width - 1, hi) + 1):
							pixel = pixel_for(item["plut"], x, ay)
							if pixel:
								rows[ay][x] = pixel
	return rows


def render_frme(body, width, height, color_for):
	"""Paint a decoded `frme` frame into width x height RGBA rows.

	The header's base brush fills the whole control; each item then
	paints its selected side pixels and line segments at its inset.
	`color_for(brush)` returns an (r, g, b, a) pixel for a brush index,
	or None. Patterns and gradients are the caller's job; this is the
	frame geometry the theme itself defines."""
	def pixel_for(brush, _x, _y):
		return color_for(brush)
	return _paint_frme(body, width, height, pixel_for)


def render_frme_tiled(body, width, height, tile_for):
	"""Paint a `frme` whose brushes are tiles, not single colours.

	`tile_for(brush)` returns rows of RGBA pixels or None. Each brush is
	repeated at its own scale, so a frame's base pattern keeps its
	pinstripes inside the control instead of flattening to one colour.
	This is how Appearance scrollbar tracks are painted: their `fram`
	record is a `frme` whose base brush is a ppat."""
	def pixel_for(brush, x, y):
		tile = tile_for(brush)
		if not tile or not tile[0]:
			return None
		return tile[y % len(tile)][x % len(tile[0])]
	return _paint_frme(body, width, height, pixel_for)


def decode_layo(body):
	"""Decode an Appearance theme 'layo' resource.

	Layout: 6 zero bytes, a u16 coordinate count, 16-byte coordinate
	entries (type, offset, reference, stipulation, secondary offset and
	reference), a u16 item count, then 40-byte items: visible and
	invisible flag masks, attribute bits, a rectangle of coordinate
	references, a 4-byte resource type, id, alignment and image layer.
	Returns (coordinates, items); see layo.h in the Mac Themes Project's
	scheme2theme for the field names."""
	if len(body) < 8:
		raise ValueError("layo is too short")
	coord_n = struct.unpack(">H", body[6:8])[0]
	off = 8
	if off + coord_n * 16 + 2 > len(body):
		raise ValueError("layo coordinate table is truncated")
	coords = []
	for _ in range(coord_n):
		typ, po, pr, stip, so, sr = struct.unpack(">HhhHhh", body[off:off + 12])
		coords.append({"type": typ, "offset": po, "ref": pr, "stip": stip,
			"secondary_offset": so, "secondary_ref": sr})
		off += 16
	item_n = struct.unpack(">H", body[off:off + 2])[0]
	off += 2
	if off + item_n * 40 > len(body):
		raise ValueError("layo item table is truncated")
	items = []
	for _ in range(item_n):
		visible, invisible, attrs = struct.unpack(">III", body[off:off + 12])
		top, left, bottom, right = struct.unpack(">hhhh", body[off + 12:off + 20])
		rtype = body[off + 24:off + 28]
		rid = struct.unpack(">h", body[off + 28:off + 30])[0]
		align = struct.unpack(">H", body[off + 30:off + 32])[0]
		index = struct.unpack(">H", body[off + 32:off + 34])[0]
		items.append({"visible": visible, "invisible": invisible, "attrs": attrs,
			"rect": (top, left, bottom, right), "type": rtype, "id": rid,
			"align": align, "index": index})
		off += 40
	return coords, items


def layo_coord(ref, coords, seen=None):
	"""Resolve a layo coordinate reference to a window-relative pixel.

	Negative references are the content area's top, left, bottom and
	right (the title bar lies above it), positive ones index the
	coordinate table. The resolver only needs the title-axis values;
	the content top is the desktop's 22 px title row. Coordinate type 3
	("Size-o-matic") resolves like a standard offset; the frame art we
	read does not need its precise constraint behaviour."""
	defaults = { -1: 22, -2: 6, -3: 22, -4: 1000 }
	if ref < 0:
		return defaults.get(ref, 0)
	if ref == 0:
		return 0
	if seen is None:
		seen = set()
	if ref in seen or ref > len(coords):
		return 0
	seen.add(ref)
	entry = coords[ref - 1]
	value = layo_coord(entry["ref"], coords, seen) + entry["offset"]
	if entry["type"] == 2:
		other = layo_coord(entry["secondary_ref"], coords, seen) + entry["secondary_offset"]
		value = (value + other) // 2
	return value


def layo_title_items(body, names=None):
	"""The title-bar items of a layo, with resolved top and bottom.

	The title-bar group is marked by attribute bit 0 (the same bit used by
	the frame layout's title group), not by its position: Gizmo puts the
	frame and grow-box records first, so taking the first three drawable
	records would skin its bar with the bottom corners and left planter.
	Visible state 0 is the active window; the inactive layout is a separate
	layo resource. When the theme names its pxm# resources, use the names
	to keep the left-to-right order for schemes whose records also carry
	RTL or tab variants; otherwise the first three records are the usual
	cap/middle/cap."""
	coords, items = decode_layo(body)

	def named(entry):
		item = entry[0]
		if item["type"] != b"pxm#":
			return ""
		return names.get(item["id"] & 0xFFFF, "").lower() if names else ""

	candidates = []
	extras = []
	for item in items:
		if item["visible"] or item["type"] not in (b"pxm#", b"plut", b"ppat"):
			continue
		top = layo_coord(item["rect"][0], coords)
		bottom = layo_coord(item["rect"][2], coords)
		entry = (item, top, bottom)
		if item["attrs"] & 1:
			candidates.append(entry)
			continue
		# A named title corner can sit outside the layout's title-group
		# bit (Aqua's DocWinTopLeft is part of the window's top edge,
		# not the tab group). Keep it as a cap candidate, never a fill.
		name = named(entry)
		if name and "rtl" not in name and \
				any(word in name for word in ("title", "tab", "top")) and \
				("left" in name or "right" in name):
			extras.append(entry)
	if not candidates:
		return []

	def span(entry):
		item = entry[0]
		return (layo_coord(item["rect"][1], coords),
			layo_coord(item["rect"][3], coords))

	def width(entry):
		left, right = span(entry)
		return max(0, right - left)

	def height(entry):
		return entry[2] - entry[1]

	if names:
		# Names are the strongest role: DocWinTopTabRight, Doc Win Titlebar
		# Left, ... A right tab is a cap even when its name also says "tab".
		# A named left corner outside the title-group bit (Aqua's
		# DocWinTopLeft) is still the left cap.
		left = next((entry for entry in candidates
			if "left" in named(entry) and "rtl" not in named(entry)), None)
		if left is None:
			left = next((entry for entry in extras
				if "left" in named(entry) and "rtl" not in named(entry)), None)
		right = next((entry for entry in candidates
			if "right" in named(entry) and "tab" in named(entry) and
			"rtl" not in named(entry)), None)
		if right is None:
			right = next((entry for entry in candidates
				if "right" in named(entry) and "rtl" not in named(entry)), None)
		if right is None:
			right = next((entry for entry in extras
				if "right" in named(entry) and "rtl" not in named(entry)), None)
		pool = [entry for entry in candidates
			if entry is not left and entry is not right]
		middle = next((entry for entry in pool
			if any(word in named(entry) for word in ("middle", "center", "fill")) and
			"rtl" not in named(entry)), None)
		if middle is None and pool:
			# Prefer a full-height fill. Aqua's "document window top" is
			# an 8 px band under the 22 px caps; tiled as the middle it
			# left the title row blank above it.
			cap_height = max((height(entry) for entry in (left, right) if entry),
				default=0)
			full = [entry for entry in pool if height(entry) >= cap_height - 1]
			middle = max(full or pool, key=width)
		if left and right:
			if middle is not None:
				return [left, middle, right]
			# No fill: a middle record between the caps, then a plut after
			# them (Gizmo's fill is not a named middle pxm#).
			left_index = candidates.index(left) if left in candidates else -1
			right_index = candidates.index(right) if right in candidates \
				else len(candidates)
			lo, hi = sorted((left_index, right_index))
			middle = next((entry for entry in candidates[lo + 1:hi]
				if entry is not left and entry is not right), None)
			if middle is None:
				after = candidates[max(left_index, right_index) + 1:]
				middle = next((entry for entry in after
					if entry[0]["type"] == b"plut"), None)
			if middle is not None:
				return [left, middle, right]
			return [left, right]
		if left or right:
			# Only one cap is named. Its opposite is the remaining
			# record whose edge is nearest, and the fill is the widest
			# remaining full-height record.
			cap = left or right
			rest = [entry for entry in candidates
				if entry is not cap and entry is not middle]
			if middle is None and rest:
				full = [entry for entry in rest if height(entry) >= height(cap) - 1]
				middle = max(full or rest, key=width)
			rest = [entry for entry in rest if entry is not middle]
			if left is None and rest:
				left = min(rest, key=lambda entry: span(entry)[0])
			if right is None and rest:
				right = max(rest, key=lambda entry: span(entry)[1])
			if left and middle and right:
				return [left, middle, right]
			if left and right:
				return [left, right]
	# No useful names: the title-bar records are usually cap/middle/cap, but
	# some themes draw cap, opposite cap, then one full-width fill (Hi-Tech),
	# and Aqua puts a named right tab before its wide fill. The wide record is
	# the middle; the remaining records are the caps. Equal widths keep the
	# records' own order.
	if len(candidates) >= 3:
		widest = max(candidates, key=width)
		others = [entry for entry in candidates if entry is not widest]
		second = max((width(entry) for entry in others), default=0)
		if second == 0 or width(widest) > second * 2:
			left = min(others, key=lambda entry: span(entry)[0])
			right = max(others, key=lambda entry: span(entry)[1])
			return [left, widest, right]
	ordered = sorted(candidates[:3], key=lambda entry: span(entry)[0])
	return ordered


def decode_wnd(body):
	"""Decode a Kaleidoscope 'wnd#' window recipe.

	The five lists are a rectangle list (part -> rect in the chrome
	cicn) and the top, bottom, left and right side lists (part ->
	border along that edge). Counts are signed 16-bit minus one.
	Returns (rectangles, sides); rectangles is {part: (top, left,
	bottom, right)} and sides maps "top"/"bottom"/"left"/"right" to
	[(part, border), ...]."""
	if len(body) < 2:
		raise ValueError("wnd# is too short")

	def count(off, stride):
		stored = struct.unpack(">h", body[off:off + 2])[0]
		if stored < -1:
			raise ValueError("wnd# has an invalid list count")
		n = stored + 1
		if off + 2 + n * stride > len(body):
			raise ValueError("wnd# list is truncated")
		return n, off + 2

	n, off = count(0, 10)
	rectangles = {}
	for _ in range(n):
		part = struct.unpack(">h", body[off:off + 2])[0]
		rectangles[part] = struct.unpack(">hhhh", body[off + 2:off + 10])
		off += 10
	sides = {}
	for name in ("top", "bottom", "left", "right"):
		n, off = count(off, 4)
		sides[name] = [struct.unpack(">hh", body[off + i * 4:off + i * 4 + 4])
			for i in range(n)]
		off += n * 4
	return rectangles, sides


def write_wnd_chrome(fork, out, cluts=()):
	"""Skin a Kaleidoscope scheme that uses 'wnd#' window recipes.

	Most schemes draw a document window from a small chrome 'cicn'
	template plus a wnd# recipe: the body rectangle gives the title band,
	and the rectangle list names the close, zoom and collapse boxes.
	ZacOS keeps its own title geometry, so this builds a left cap, a
	one-column fill and a right cap from the template's title band, and
	crops the scheme's widget art for the boxes. The result is an
	approximation of the recipe's composition, not a full kDEF walk."""
	items = parse_resource_fork(fork)
	wnd = {rid: body for rtype, rid, body in items if rtype == b"wnd#"}
	cicns = {rid: body for rtype, rid, body in items if rtype == b"cicn"}
	clut_map = {}
	for _rid, cols in cluts:
		clut_map.setdefault(len(cols), cols)
	if -14336 not in wnd or -14336 not in cicns or -14335 not in cicns:
		return {}
	try:
		rects, _sides = decode_wnd(wnd[-14336])
		active = macicons.decode_cicn(cicns[-14335], cluts=clut_map)
	except (ValueError, IndexError, struct.error):
		return {}
	body = rects.get(0)
	if not body or not active or body[0] <= 0:
		return {}
	height = min(body[0], len(active))
	width = len(active[0])
	if width <= 0:
		return {}
	chrome_dir = os.path.join(out, "chrome")
	keys = {}

	def save(key, rows, bar=False):
		if not rows or not rows[0]:
			return
		if bar:
			rows = rows[:ZACOS_BAR_HEIGHT]
			while len(rows) < ZACOS_BAR_HEIGHT:
				rows.append(list(rows[-1]))
		os.makedirs(chrome_dir, exist_ok=True)
		pngwrite.write_png(os.path.join(chrome_dir, key + ".png"),
			len(rows[0]), len(rows), rows)
		pngwrite.write_argb(os.path.join(chrome_dir, key + ".argb"), rows)
		keys[key] = "chrome/" + key + ".argb"

	def crop(rows, x0, x1):
		return [row[max(0, x0):min(width, x1)] for row in rows]

	def widget(part):
		rect = rects.get(part)
		if not rect:
			return None
		top, left, bottom, right = rect
		if top < 0 or left < 0 or bottom > height or right > width or right <= left:
			return None
		return (top, left, bottom, right)

	widgets = {part: widget(part) for part in (1, 2, 3)}
	widgets = {part: rect for part, rect in widgets.items() if rect}
	left_cap = min((rect[1] for rect in widgets.values()), default=min(8, width))
	right_start = max((rect[3] for rect in widgets.values()), default=max(0, width - 8))
	if left_cap <= 0:
		left_cap = min(8, width)
	if right_start >= width:
		right_start = max(0, width - 8)
	# Widgets at the window's edges are the standard document layout this
	# cap/fill/cap approximation can reproduce. A scheme with its boxes
	# grouped mid-bar needs the full kDEF walk, so keep its flat tint.
	if left_cap > width * 2 // 5 or right_start < width * 3 // 5:
		return {}

	# A one-column fill: a title-bar pinstripe is uniform along x, so
	# repeating one column horizontally keeps its horizontal lines
	# without repeating a picture. Start after the left widget so the
	# column is fill, not widget art.
	mid_x = left_cap
	left_widgets = [rect for rect in widgets.values() if rect[1] < width // 2]
	if left_widgets:
		mid_x = max(rect[3] for rect in left_widgets)
	if mid_x >= right_start:
		mid_x = max(0, min(width - 1, (left_cap + right_start) // 2))

	for cid, suffix in ((-14335, ""), (-14336, "-inactive")):
		if cid not in cicns:
			continue
		try:
			rows = macicons.decode_cicn(cicns[cid], cluts=clut_map)[:height]
		except (ValueError, IndexError, struct.error):
			continue
		if not rows:
			continue
		if left_cap > 0:
			save("bar-left" + suffix, crop(rows, 0, left_cap), bar=True)
		save("bar-middle" + suffix, crop(rows, mid_x, mid_x + 1), bar=True)
		if right_start < width:
			save("bar-right" + suffix, crop(rows, right_start, width), bar=True)

	for part, key in ((1, "close"), (2, "zoom"), (3, "grow")):
		rect = widgets.get(part)
		if not rect:
			continue
		top, left, bottom, right = rect
		save("button-" + key, [row[left:right] for row in active[top:bottom]])
	return keys


def write_k2_scrollbars(fork, out, cluts=()):
	"""Extract Kaleidoscope scrollbar cicns into the bundle's scroll slots.

	A scheme's scrollbar track is one cicn: an arrow at each end and a
	stretchable middle. ZacOS paints the arrows, track and thumb
	separately, so split the track and use the scheme's thumb. The normal
	(size 16) and small (size 11) variants use the IDs in the K2 Scheme
	Reference; the track's own length gives the arrow size (15 or 10).
	"""
	items = parse_resource_fork(fork)
	cicns = {rid: body for rtype, rid, body in items if rtype == b"cicn"}
	if not cicns:
		return {}
	clut_map = {}
	for _rid, cols in cluts:
		clut_map.setdefault(len(cols), cols)
	chrome_dir = os.path.join(out, "chrome")
	keys = {}

	def save(key, rows):
		if not rows or not rows[0]:
			return
		os.makedirs(chrome_dir, exist_ok=True)
		pngwrite.write_png(os.path.join(chrome_dir, key + ".png"),
			len(rows[0]), len(rows), rows)
		pngwrite.write_argb(os.path.join(chrome_dir, key + ".argb"), rows)
		keys[key] = "chrome/" + key + ".argb"

	def decode(cid):
		if cid not in cicns:
			return None
		try:
			return macicons.decode_cicn(cicns[cid], cluts=clut_map)
		except (ValueError, IndexError, struct.error):
			return None

	def crop(rows, x0, x1):
		return [row[x0:x1] for row in rows]

	def one_axis(vertical, track_ids, thumb_ids):
		track = None
		for cid in track_ids:
			track = decode(cid)
			if track:
				break
		if not track:
			return
		total = len(track) if vertical else len(track[0])
		# Normal tracks are 41 px (15 px arrows), small ones 29 px
		# (10 px arrows); 39/34 px disabled and empty states fit the
		# same arrow sizes.
		arrow = 15 if total >= 39 else 10
		if total <= 2 * arrow + 1:
			return
		if vertical:
			mid = crop(track[arrow:total - arrow], 1, 15)
			save("scroll-track-vert", mid)
			save("scroll-arrow-decrement-vert", crop(track[:arrow], 1, 15))
			save("scroll-arrow-increment-vert", crop(track[total - arrow:], 1, 15))
		else:
			mid = crop(track, arrow, total - arrow)[1:15]
			save("scroll-track-horz", mid)
			save("scroll-arrow-decrement-horz", crop(track[1:15], 0, arrow))
			save("scroll-arrow-increment-horz",
				crop(track[1:15], total - arrow, total))
		keys["scroll-arrow-dec"] = str(arrow)
		keys["scroll-arrow-inc"] = str(arrow)

		thumb = None
		for cid in thumb_ids:
			thumb = decode(cid)
			if thumb:
				break
		if not thumb:
			return
		# The scheme's thumb is one cicn; keep a three-pixel cap at each
		# end (the K2 default) and stretch the middle. The renderer reads
		# the cap length from the image, so 3 px caps work.
		cap = 3
		if vertical:
			n = len(thumb)
			if n > 2 * cap + 1:
				save("scroll-thumb-vert-top", thumb[:cap])
				save("scroll-thumb-vert-stretch", thumb[cap:n - cap])
				save("scroll-thumb-vert-bottom", thumb[n - cap:])
			else:
				save("scroll-thumb-vert-stretch", thumb)
		else:
			n = len(thumb[0])
			if n > 2 * cap + 1:
				save("scroll-thumb-horz-left", crop(thumb, 0, cap))
				save("scroll-thumb-horz-stretch", crop(thumb, cap, n - cap))
				save("scroll-thumb-horz-right", crop(thumb, n - cap, n))
			else:
				save("scroll-thumb-horz-stretch", thumb)

	one_axis(True, (-8278, -8262), (-10208, -8252))
	one_axis(False, (-8286, -8270), (-10206, -8250))
	return keys


def write_theme_chrome(name, pxm, ppats, out, cluts=(), layo=None, plut=None, pxm_names=None,
		frme=None, clr=None):
	"""Decode the theme's own window art into the bundle's chrome/.

	Every Kaleidoscope scheme carrying standard window resources gets its
	buttons (pxm# 200 close, 210 collapse/grow, 220 zoom: layer 0 normal,
	layer 1 pressed) and its title-bar tiles from layo 128 (active, layer
	0) and layo 129 (inactive, layer 1) + plut 387. Synthetic fixtures
	without layo fall back to THEME_CHROME[name]."""
	patterns = dict(ppats)
	clut_map = {cid: dict(cols) for cid, cols in cluts}
	chrome_dir = os.path.join(out, "chrome")
	keys = {}

	# Appearance's clr# 384 holds the text colours used by the window
	# recipes. The document title pair is entries 22/23 (the same indices
	# used by Appearance.r / scheme2theme). Keep these separate from the
	# approximated chrome colours: Gizmo's title ink is gold on a black
	# placard, not a contrast colour derived from its purple desktop palette.
	if clr:
		body = clr.get(384)
		if body:
			def clr_rgb(index):
				off = 4 + index * 6
				if off + 6 > len(body):
					return None
				return tuple(body[off + n] for n in (0, 2, 4))
			for index, key in ((22, "title-text"), (23, "title-text-inactive")):
				rgb = clr_rgb(index)
				if rgb:
					keys[key] = "%02x%02x%02x" % rgb

	def save_tile(key, rows):
		if not rows or not rows[0]:
			return
		os.makedirs(chrome_dir, exist_ok=True)
		fn = key + ".png"
		pngwrite.write_png(os.path.join(chrome_dir, fn), len(rows[0]), len(rows), rows)
		pngwrite.write_argb(os.path.join(chrome_dir, key + ".argb"), rows)
		keys[key] = "chrome/" + key + ".argb"

	def save_bar(key, rows, height, trim_left=False, trim_right=False, crop_top=None):
		"""Save a title-bar tile cropped to the bar band and its own edge.

		The frame layout's end caps and middle come from different
		resources, and a cap can carry transparent rows above the bar (or
		the window frame below it). Drawn from row 0, such a cap looks
		shorter than the middle. Start every tile at the first row that
		has ink and keep the bar's height, repeating the last row when the
		art is shorter.

		An end cap can also carry transparent columns outside its art.
		Drawn as-is, they make the bar narrower than the window and leave
		the boxes past its end. A left cap loses the columns before its
		ink; a right cap the columns after it, so each meets its window
		edge. The middle tiles edge to edge and is left alone.

		The desktop's title row is 22 px (DECOR_TOP); art of another
		height is padded or cropped here rather than resampled at draw
		time, which shifted the theme's lines by a pixel or two."""
		if not rows or not rows[0]:
			return
		if crop_top is not None:
			rows = rows[max(0, crop_top):]
			if not rows:
				return
		else:
			top = 0
			for y, row in enumerate(rows):
				if any(px[3] for px in row):
					top = y
					break
			rows = rows[top:top + height]
		if not rows:
			return
		while len(rows) < height:
			rows.append(list(rows[-1]))
		if trim_left or trim_right:
			inked = [x for x in range(len(rows[0])) if any(row[x][3] for row in rows)]
			if inked:
				if trim_left:
					rows = [row[inked[0]:] for row in rows]
				if trim_right:
					rows = [row[:inked[-1] + 1] for row in rows]
		# The compositor's title row is fixed; keep the art's own pixels
		# instead of letting chrome_blit stretch them into it.
		rows = rows[:ZACOS_BAR_HEIGHT]
		while len(rows) < ZACOS_BAR_HEIGHT:
			rows.append(list(rows[-1]))
		save_tile(key, rows)

	# 1. Universal Kaleidoscope title-bar buttons (200 close, 210 collapse, 220 zoom).
	has_any_btn = any(pid in pxm for pid in (200, 210, 220))
	if has_any_btn and (layo or name in THEME_CHROME):
		for short, pid in (("close", 200), ("grow", 210), ("zoom", 220)):
			bodies = pxm.get(pid)
			if not bodies:
				continue
			for layer, suffix in ((0, ""), (1, "-pressed")):
				try:
					rows = decode_pxm(bodies[0], layer, clut_map)
				except (ValueError, IndexError, struct.error):
					continue
				save_tile("button-" + short + suffix, rows)

	# 2. Generic layo 128 (active) and layo 129 (inactive) title-bar assembly.
	if layo and 128 in layo:
		plut_entries = _parse_plut_entries((plut or {}).get(387))
		plut_entries_386 = _parse_plut_entries((plut or {}).get(386))
		mids_by_suffix = {}

		def resolve_rec(tag, rid, layer):
			if tag == b"pxm#":
				bodies = pxm.get(rid & 0xFFFF)
				if not bodies:
					return None
				try:
					return decode_pxm(bodies[0], layer, clut_map)
				except (ValueError, IndexError, struct.error):
					return None
			# Negative ids are theme brushes (plut 387), positive ids
			# regular brushes (plut 386); both are one-based.
			entries, idx = (plut_entries, ~rid) if rid < 0 else \
				(plut_entries_386, rid - 1)
			if 0 <= idx < len(entries):
				pid, rgb = entries[idx]
				if pid and pid in patterns:
					try:
						_, _, rows = macpat.decode_ppat(patterns[pid])
						return rows
					except (ValueError, IndexError, struct.error):
						pass
				return [[rgb + (255,)] * 8 for _ in range(22)]
			return None

		def brush_fill(brush):
			"""A brush's pattern tile and/or flat colour: (rows, None) for a
			ppat brush, (None, rgb) for a solid plut colour."""
			entries, idx = (plut_entries, ~brush) if brush < 0 else \
				(plut_entries_386, brush - 1)
			if not (0 <= idx < len(entries)):
				return None, None
			pid, rgb = entries[idx]
			if pid and pid in patterns:
				try:
					_, _, rows = macpat.decode_ppat(patterns[pid])
					return rows, None
				except (ValueError, IndexError, struct.error):
					pass
			return None, rgb

		def save_frame_sides(lid, layer, suffix):
			"""Named frame strips beside the title bar: Gizmo's wiggly
			left and right vines, and the equivalent edge art in other
			Appearance themes. The title bit is clear on these records;
			the tallest named left/right piece is the edge, while planter
			corners and grow boxes are ignored."""
			body = (layo or {}).get(lid)
			if not body or not pxm_names:
				return
			try:
				_coords, items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				return
			edges = {"left": None, "right": None}
			right_vine = False
			for item in items:
				if item["type"] != b"pxm#" or item["attrs"] & 1 or item["visible"] not in (0, 2):
					continue
				name = pxm_names.get(item["id"] & 0xFFFF, "").lower()
				words = name.replace("-", " ").split()
				if "planter" in words and suffix == "":
					bodies = pxm.get(item["id"] & 0xFFFF)
					if bodies:
						try:
							cap_rows = decode_pxm(bodies[0], item["index"], clut_map)
							side = "left" if "left" in words else "right" if "right" in words else None
							if side and cap_rows:
								save_tile("document-" + side + "-cap", cap_rows)
						except (ValueError, IndexError, struct.error):
							pass
				if not words or any(word in words for word in
						("title", "titlebar", "grow", "tab", "rtl", "button",
						 "box", "close", "zoom", "collapse")):
					continue
				side = "left" if "left" in words or "l" in words else \
					"right" if "right" in words or "r" in words else None
				if side is None:
					continue
				if side == "right" and "vine" in words:
					right_vine = True
				bodies = pxm.get(item["id"] & 0xFFFF)
				if not bodies:
					continue
				try:
					rows = decode_pxm(bodies[0], item["index"], clut_map)
				except (ValueError, IndexError, struct.error):
					continue
				if edges[side] is None or len(rows) > len(edges[side]):
					edges[side] = rows
			# Gizmo's active right edge is a plut fill (the red rail); the
			# named right "vine" record is its inactive/RTL variant. Using
			# that vine made the left and right sides identical.
			if right_vine:
				for item in items:
					if item["type"] != b"plut" or item["attrs"] & 1 or item["visible"] != 0:
						continue
					fill = resolve_rec(item["type"], item["id"], 0)
					if fill:
						edges["right"] = fill
						break
			for side in ("left", "right"):
				rows = trim_frame_rail(edges[side], side)
				key = "document-" + side + suffix
				path = os.path.join(chrome_dir, key + ".png")
				force = side == "right" and right_vine and suffix == ""
				if rows and (force or not os.path.exists(path)):
					save_tile(key, rows)
				if rows and not suffix:
					keys["frame-" + side] = str(len(rows[0]))

		def save_frame_bottom():
			"""A three-piece bottom frame whose first record is named
			"bottom corners" (Gizmo). The next two frame records are its
			fill and opposite corner; the first is the strip that tiles
			under the client area."""
			body = (layo or {}).get(128)
			if not body or not pxm_names:
				return
			try:
				_coords, items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				return
			for index, item in enumerate(items):
				if item["type"] != b"pxm#" or item["attrs"] & 1:
					continue
				words = pxm_names.get(item["id"] & 0xFFFF, "").lower().split()
				if "bottom" not in words or not any(word.startswith("corner") for word in words):
					continue
				following = []
				for nxt in items[index + 1:]:
					if nxt["type"] not in (b"pxm#", b"plut", b"ppat"):
						continue
					if nxt["attrs"] & 1 or nxt["visible"] not in (0, 2):
						continue
					following.append(nxt)
					if len(following) == 2:
						break
				if not following:
					return
				fill = following[0]
				layer = fill["index"] if fill["type"] == b"pxm#" else 0
				rows = trim_frame_rail(resolve_rec(fill["type"], fill["id"], layer), "bottom")
				if rows:
					save_tile("document-bottom", rows)
					keys["frame-bottom"] = str(len(rows))
				return

		def save_menu_bar():
			"""The root menu bar's fill from layo 256. Its middle slice
			is the second drawable active record; the menu bar needs a
			separate skin from pull-down menus, which is why this writes
			the menu-bar-image key rather than menu-background."""
			body = (layo or {}).get(256)
			if not body:
				return
			try:
				_coords, items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				return
			rows = []
			for item in items:
				if item["type"] not in (b"pxm#", b"plut", b"ppat") or item["visible"]:
					continue
				layer = item["index"] if item["type"] == b"pxm#" else 0
				art = resolve_rec(item["type"], item["id"], layer)
				if art and len(art) <= 32 and len(art[0]) <= 64:
					rows.append(art)
			if not rows:
				return
			choice = rows[1] if len(rows) > 1 else rows[0]
			if not os.path.exists(os.path.join(chrome_dir, "menu-bar-image.png")):
				save_tile("menu-bar-image", choice)
			# A dark bar image needs a dark menu-bar face so the bar's ink
			# comes out white. Without it the palette keeps Platinum's light
			# face and picks black text, which disappears on the art (Hi-Tech).
			if "menu-bar" not in keys:
				opaque = [px for row in choice for px in row if px[3] >= 128]
				if opaque:
					r = sum(px[0] for px in opaque) // len(opaque)
					g = sum(px[1] for px in opaque) // len(opaque)
					b = sum(px[2] for px in opaque) // len(opaque)
					if (r * 299 + g * 587 + b * 114) // 1000 < 128:
						keys["menu-bar"] = "%02x%02x%02x" % (r, g, b)

		def save_menu_palette():
			"""The pull-down menu's face from layo 257. Its background is a
			frme frame (Aqua's pinstripe texture, Paper's paper grain) or a
			plut colour; the ppat named "menu background" is the menu-bar
			skin and tiling it in a pull-down produced bands. Save the
			layout's own brush tile, or its flat colour as menu-background."""
			body = (layo or {}).get(257)
			if not body:
				return
			try:
				_coords, items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				return

			def save_tile(rows):
				if not rows or not rows[0]:
					return False
				os.makedirs(chrome_dir, exist_ok=True)
				pngwrite.write_png(os.path.join(chrome_dir, "menu-background.png"),
					len(rows[0]), len(rows), rows)
				pngwrite.write_argb(os.path.join(chrome_dir, "menu-background.argb"), rows)
				return True

			def flat(rgb):
				for ext in (".png", ".argb"):
					try:
						os.remove(os.path.join(chrome_dir, "menu-background" + ext))
					except FileNotFoundError:
						pass
				keys["menu-background"] = "%02x%02x%02x" % rgb

			candidates = [it for it in items
				if not it["visible"] and it["attrs"] & 0x200]
			if not candidates:
				candidates = [it for it in items if not it["visible"]]
			for item in candidates:
				if item["type"] == b"fram":
					frame_body = (frme or {}).get(item["id"] & 0xFFFF)
					if not frame_body:
						continue
					try:
						frame = decode_frme(frame_body)
					except (ValueError, IndexError, struct.error):
						continue
					rows, rgb = brush_fill(frame["base"])
					if save_tile(rows):
						return
					if rgb is not None:
						flat(rgb)
						return
				if item["type"] == b"pxm#":
					bodies = pxm.get(item["id"] & 0xFFFF)
					if not bodies:
						continue
					try:
						rows = decode_pxm(bodies[0], item["index"], clut_map)
					except (ValueError, IndexError, struct.error):
						continue
					if save_tile(rows):
						return
				if item["type"] != b"plut":
					continue
				idx = ~item["id"]
				if not (0 <= idx < len(plut_entries)):
					continue
				pid, rgb = plut_entries[idx]
				if pid and pid in patterns:
					try:
						_, _, rows = macpat.decode_ppat(patterns[pid])
					except (ValueError, IndexError, struct.error):
						rows = None
					if save_tile(rows):
						return
				flat(rgb)
				return

		def save_layout_rails(lid, layer):
			"""The document frame's right and bottom rails.

			The active layout draws them as 4 px plut/ppat strips
			*outside* the content rectangle; the scrollbars sit inside
			and cover most of the strip, leaving the theme's shadow at
			the window edge. The old code used the art's full 8 px tile
			and tiled it in both directions, which turned the strip into
			a checker. Take the strip's cross-section (one column of the
			pattern, one pixel per thickness) and repeat it along the
			edge.

			A theme can also draw a "Document Window Corners" picture
			(a pxm# named for corners) beside the strip. That is the
			corner cap, not a tile: using it as the rail repeats its
			corner/bevel along the whole edge (Hi-Tech). Prefer the
			plut/ppat strip for the rail and keep the picture's bottom
			left and right pieces as document-left-cap/right-cap."""
			body = (layo or {}).get(lid)
			if not body:
				return
			try:
				coords, items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				return
			for vertical, tile_key, key, edge, side in (
					(True, "document-right", "frame-right", -4, "right"),
					(True, "document-left", "frame-left", -2, "left"),
					(False, "document-bottom", "frame-bottom", -3, "bottom")):
				candidates = []
				for item in items:
					if item["type"] not in (b"plut", b"ppat", b"pxm#"):
						continue
					if item["visible"] != 0 or item["attrs"] & 1:
						continue
					top, left, bottom, right = item["rect"]
					if vertical:
						if (edge == -4 and left != -4) or (edge == -2 and right != -2):
							continue
						thickness = layo_coord(right, coords) - layo_coord(left, coords)
					else:
						if top != -3:
							continue
						thickness = layo_coord(bottom, coords) - layo_coord(top, coords)
					if 1 <= thickness <= (8 if vertical else 32):
						name = (pxm_names or {}).get(item["id"] & 0xFFFF, "").lower() \
							if item["type"] == b"pxm#" else ""
						candidates.append((item, thickness, name))
				brushes = [c for c in candidates if c[0]["type"] in (b"plut", b"ppat")]
				# Hi-Tech's "Document Window Corners" is one picture with
				# both bottom corners and the fill between them. Gizmo's
				# "Doc Win Bottom Corners" is a different three-piece
				# record handled by save_frame_bottom(); leave that path
				# alone by asking for the full window-corner name.
				corners = [c for c in candidates
					if c[0]["type"] == b"pxm#" and "window corner" in c[2]]
				if brushes and corners:
					if not vertical:
						# The named corner picture is the bottom edge's
						# cap-and-fill art. Its ends are the caps; the
						# middle tiles between them. Using the whole
						# picture as the rail repeated a corner along the
						# bottom (Hi-Tech). The vertical sides use the
						# plut/ppat strip instead.
						cap_item = corners[0][0]
						bodies = pxm.get(cap_item["id"] & 0xFFFF)
						if bodies:
							try:
								cap_rows = decode_pxm(bodies[0], cap_item["index"], clut_map)
							except (ValueError, IndexError, struct.error):
								cap_rows = None
							if cap_rows and len(cap_rows) >= thickness:
								cap_rows = cap_rows[-thickness:]
								left_w = int(keys.get("frame-left", str(thickness)))
								right_w = int(keys.get("frame-right", str(thickness)))
								if len(cap_rows[0]) > left_w + right_w:
									for cap_item, _cap_thickness, _cap_name in corners:
										bodies = pxm.get(cap_item["id"] & 0xFFFF)
										if not bodies:
											continue
										try:
											cap = decode_pxm(bodies[0],
												cap_item["index"], clut_map)
										except (ValueError, IndexError, struct.error):
											continue
										if len(cap) < thickness:
											continue
										cap = cap[-thickness:]
										right_side = cap_item["rect"][1] == -4
										if right_side:
											cap = [row[-right_w:] for row in cap]
											cap_key = "document-right-cap"
										else:
											cap = [row[:left_w] for row in cap]
											cap_key = "document-left-cap"
										if cap and not os.path.exists(
												os.path.join(chrome_dir, cap_key + ".png")):
											save_tile(cap_key, cap)
									mid = [row[left_w:len(row) - right_w] for row in cap_rows]
									if mid and mid[0]:
										save_tile(tile_key, mid)
										keys[key] = str(len(mid))
										continue
					found = (brushes[0][0], brushes[0][1])
				elif candidates:
					found = (candidates[0][0], candidates[0][1])
				else:
					found = None
				if not found:
					continue
				item, thickness = found
				rows = resolve_rec(item["type"], item["id"], 0)
				if not rows or len(rows) < 1 or not rows[0]:
					continue
				if item["type"] == b"pxm#":
					# A frame rail can be a pxm# picture (iBook's and
					# Drawing Board's 6181 bottom rail), not only a
					# plut/ppat strip. The picture already has the rail's
					# width/height; crop it to the layout's thickness.
					if vertical:
						rows = [row[:thickness] for row in rows]
					else:
						rows = rows[:thickness]
						while len(rows) < thickness:
							rows.append(list(rows[-1]))
				else:
					# The edge pattern's gradient runs across the frame for
					# a vertical rail (row 0) and down it for a horizontal
					# one (column 0); repeat that cross-section along the
					# edge instead of tiling the 8x8 art in both directions.
					if vertical:
						cross = rows[0][:thickness]
						rows = [cross]
					else:
						cross = [rows[y][0] for y in range(min(thickness, len(rows)))]
						rows = [[c] for c in cross]
				rows = trim_frame_rail(rows, side)
				if not rows:
					continue
				save_tile(tile_key, rows)
				keys[key] = str(len(rows[0]) if vertical else len(rows))

		def save_grow_box(lid, suffix):
			"""The theme's bottom-corner grow box (pxm# 450/451)."""
			body = (layo or {}).get(lid)
			if not body:
				return
			try:
				_coords, items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				return
			for item in items:
				if item["type"] != b"pxm#":
					continue
				rid = item["id"] & 0xFFFF
				key = {450: "grow-box", 451: "grow-box-left"}.get(rid)
				if not key:
					continue
				bodies = pxm.get(rid)
				if not bodies:
					continue
				try:
					rows = decode_pxm(bodies[0], item["index"], clut_map)
				except (ValueError, IndexError, struct.error):
					continue
				save_tile(key + suffix, rows)

		save_menu_bar()
		save_menu_palette()
		save_frame_bottom()
		for lid, layer, suffix in ((128, 0, ""), (129, 1, "-inactive")):
			if lid not in layo:
				continue
			recs = _parse_layo_records(layo[lid])
			titles = layo_title_items(layo[lid], pxm_names)
			crops = [max(0, -top) for _item, top, _bottom in titles]
			if len(titles) >= 3:
				left_item = titles[0][0]
				mid_item = titles[1][0]
				right_item = titles[2][0]

				def item_layer(item):
					return item["index"] if item["type"] == b"pxm#" else layer

				left_rows = resolve_rec(left_item["type"], left_item["id"], item_layer(left_item))
				mid_rows = resolve_rec(mid_item["type"], mid_item["id"], item_layer(mid_item))
				right_rows = resolve_rec(right_item["type"], right_item["id"], item_layer(right_item))
				mid_is_pxm = mid_item["type"] == b"pxm#"
				right_is_pxm = right_item["type"] == b"pxm#"
			elif len(recs) >= 3:
				# Fixtures and unmarked layouts: the first three drawable
				# records are still the usual cap/middle/cap.
				left_rows = resolve_rec(recs[0][0], recs[0][1], layer)
				mid_rows = resolve_rec(recs[1][0], recs[1][1], layer)
				right_rec = next(
					(r for r in recs[2:] if r[0] == b"pxm#" and (r[1] & 0xFFFF) == 6173),
					next(
						(r for r in recs[2:] if r[0] == b"pxm#" and (r[1] & 0xFFFF) in (6178, 6134, 6278)),
						recs[2]))
				right_rows = resolve_rec(right_rec[0], right_rec[1], layer)
				mid_is_pxm = recs[1][0] == b"pxm#"
				right_is_pxm = right_rec[0] == b"pxm#"
			else:
				continue
			if not mid_rows:
				bar_h = ZACOS_BAR_HEIGHT
			else:
				bar_h = len(mid_rows)
				if not mid_is_pxm:
					cap_heights = [len(rows) for is_pxm, rows in
						((right_is_pxm, right_rows), (True, left_rows))
						if is_pxm and rows]
					if cap_heights:
						bar_h = min(cap_heights)
			# A cap can extend above the window (Drawing Board's pencil
			# marks are five and ten rows above the bar). The item's
			# resolved top says which source rows are outside; crop them
			# so the cap's bar band starts on the desktop's title row.
			left_crop = crops[0] if len(crops) > 0 else None
			mid_crop = crops[1] if len(crops) > 1 else None
			right_crop = crops[2] if len(crops) > 2 else None
			save_bar("bar-left" + suffix, left_rows, bar_h, trim_left=True,
				crop_top=left_crop)
			if mid_is_pxm:
				save_bar("bar-middle" + suffix, mid_rows, bar_h,
					crop_top=mid_crop if mid_crop else None)
			else:
				# A plut/ppat fill is a repeatable pattern. Repeat a short
				# one vertically (Aqua's is an 8 px pinstripe band), so the
				# compositor's title row gets a full-height tile instead of
				# stretching four pinstripes into 22 px; crop a tall one to
				# the bar's own rows.
				mid = mid_rows[mid_crop:] if mid_crop else mid_rows
				if mid:
					if len(mid) < ZACOS_BAR_HEIGHT:
						mid = [mid[y % len(mid)] for y in range(ZACOS_BAR_HEIGHT)]
					else:
						mid = mid[:ZACOS_BAR_HEIGHT]
					save_tile("bar-middle" + suffix, mid)
			save_bar("bar-right" + suffix, right_rows, bar_h, trim_right=True,
				crop_top=right_crop)
			mids_by_suffix[suffix] = mid_rows
			save_frame_sides(lid, layer, suffix)

		save_layout_rails(128, 0)
		save_grow_box(128, "")
		save_grow_box(129, "-inactive")

		def save_direct_grow_box():
			"""Most themes do not list the grow box in layo 128/129.
			Their right-hand corner art is pxm# 450 ("GrowBoxRight") or,
			in the small-window themes such as System 7, pxm# 458
			("SmallGrowBoxRight"). Save its active layer and, when the
			resource has one, its inactive layer too."""
			if "grow-box" in keys and "grow-box-inactive" in keys:
				return
			for rid in (450, 458):
				bodies = pxm.get(rid)
				if not bodies:
					continue
				if "grow-box" not in keys:
					try:
						rows = decode_pxm(bodies[0], 0, clut_map)
					except (ValueError, IndexError, struct.error):
						continue
					save_tile("grow-box", rows)
				if "grow-box-inactive" not in keys:
					try:
						rows = decode_pxm(bodies[0], 1, clut_map)
					except (ValueError, IndexError, struct.error):
						try:
							rows = decode_pxm(bodies[0], 0, clut_map)
						except (ValueError, IndexError, struct.error):
							rows = None
					if rows:
						save_tile("grow-box-inactive", rows)
				return

		save_direct_grow_box()

		# Gizmo's real title bar is a three-layer composition selected by
		# the has-title-text flag (0x80): red/blue field on the left,
		# black title placard in the middle, and green field on the right.
		# It is not a cap/middle/cap bar. Preserve those three layers for
		# the compositor; choosing the first generic plut made the whole
		# title bar red/blue and lost the placard and green field.
		body = (layo or {}).get(128)
		if body:
			try:
				_coords, title_items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				title_items = []
			for item in title_items:
				if item["visible"] != 0x80:
					continue
				rows = resolve_rec(item["type"], item["id"], 0)
				if item["type"] == b"plut" and item["id"] == -65 and rows:
					save_tile("bar-middle", rows)
				elif item["type"] == b"plut" and item["id"] == -66 and rows:
					save_tile("bar-span", rows)
				elif item["type"] == b"pxm#" and (item["id"] & 0xFFFF) == 6155 and rows:
					save_tile("bar-title", rows)

		# 2b. Two-part bars: the title group rides a pinstripe patch on
		# the left while a span fills the rest of the bar. The span is
		# the wide pattern in the window-frame layout (layo 430,
		# group 1 active / group 0 inactive); the patch stays the
		# layo 128 middle. Gated on the left-cluster rule so themes
		# whose buttons pin right keep their single-span bar.
		def frame_span(layer):
			body = (layo or {}).get(430)
			if not body:
				return None
			best = None
			for tag, rid, group, lead in _parse_layo_records_ex(body):
				if tag != b"plut" or (group != layer and group != 256):
					continue
				idx = ~rid
				if 0 <= idx < len(plut_entries):
					pid, rgb = plut_entries[idx]
					if pid and pid in patterns:
						try:
							_, _, rows = macpat.decode_ppat(patterns[pid])
						except (ValueError, IndexError, struct.error):
							continue
						if len(rows[0]) >= 48 and len(rows) <= 32:
							if best is None or len(rows[0]) > len(best[0]):
								best = rows
			return best

		if 128 in (layo or {}) and _title_buttons_follow_group(layo[128]):
			keys["title-cluster"] = "left"
			for layer, suffix in ((1, ""), (0, "-inactive")):
				span_rows = frame_span(layer)
				mid_key = "bar-middle" + suffix
				if span_rows and keys.get(mid_key) and span_rows != mids_by_suffix.get(suffix):
					save_tile("bar-span" + suffix, span_rows)

		# 2c. Movable-modal dialogs (layo 134 active, 135 inactive):
		# pinstripe bars with their own close box (pxm# 6185) and small
		# zoom/grow boxes (pxm# 211/221). Caps and middle follow the
		# same roles as documents: first full-height side, first wide
		# middle, same right-cap ids.
		def dialog_middle(records, layer):
			for i, (tag, rid) in enumerate(records):
				if i == 0:
					continue
				if tag == b"pxm#":
					bodies = pxm.get(rid & 0xFFFF)
					if not bodies:
						continue
					try:
						rows = decode_pxm(bodies[0], layer, clut_map)
					except (ValueError, IndexError, struct.error):
						continue
					if len(rows[0]) >= 48:
						return rows, True
				else:
					rows = resolve_rec(tag, rid, layer)
					if rows and len(rows[0]) >= 48 and len(rows) >= 16:
						return rows, False
			if len(records) > 1:
				return (resolve_rec(records[1][0], records[1][1], layer),
					records[1][0] == b"pxm#")
			return None, False

		def dialog_side(records, layer, last):
			cands = []
			for i, (tag, rid) in enumerate(records):
				if tag != b"pxm#" or (rid & 0xFFFF) in (200, 210, 220, 6185, 201, 211, 221):
					continue
				bodies = pxm.get(rid & 0xFFFF)
				if not bodies:
					continue
				try:
					rows = decode_pxm(bodies[0], layer, clut_map)
				except (ValueError, IndexError, struct.error):
					continue
				cands.append(rows)
				if i > 2:
					break
			full = [r for r in cands if len(r) >= 16]
			if not full:
				return None
			return full[-1] if last else full[0]

		for lid, layer, suffix in ((134, 0, ""), (135, 1, "-inactive")):
			if lid not in (layo or {}):
				continue
			recs = _parse_layo_records(layo[lid])
			if len(recs) < 2:
				continue
			left_rows = dialog_side(recs, layer, False)
			mid_rows, mid_is_pxm = dialog_middle(recs, layer)
			right_rec = next(
				(r for r in recs[2:] if r[0] == b"pxm#" and (r[1] & 0xFFFF) == 6173),
				next(
					(r for r in recs[2:] if r[0] == b"pxm#" and (r[1] & 0xFFFF) in (6178, 6134, 6278)),
					None))
			right_rows = resolve_rec(right_rec[0], right_rec[1], layer) if right_rec else None
			if not right_rows:
				right_rows = dialog_side(recs, layer, True)
			bar_h = len(mid_rows)
			if not mid_is_pxm:
				cap_heights = [len(rows) for rows in (left_rows, right_rows) if rows]
				if cap_heights:
					bar_h = min(cap_heights)
			save_bar("bar-dialog-left" + suffix, left_rows, bar_h, trim_left=True)
			save_bar("bar-dialog-middle" + suffix, mid_rows, bar_h)
			save_bar("bar-dialog-right" + suffix, right_rows, bar_h, trim_right=True)

		for short, pid in (("dialog-close", 6185), ("dialog-zoom", 211), ("dialog-grow", 221)):
			bodies = pxm.get(pid)
			if not bodies:
				continue
			for layer, suffix in ((0, ""), (1, "-pressed")):
				try:
					rows = decode_pxm(bodies[0], layer, clut_map)
				except (ValueError, IndexError, struct.error):
					continue
				save_tile("button-" + short + suffix, rows)

		# 2d. Control faces: the Appearance theme's own layo control
		# layouts (500 push button, 520 progress) and pxm layers (300
		# checkbox, 310 radio). lib/widgets tiles these inside its
		# control geometry, so only the face changes.
		def control_rows(lid, state):
			body = layo.get(lid)
			if not body:
				return None
			try:
				coords, items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				return None
			best = None
			best_area = -1
			for item in items:
				if item["type"] not in (b"pxm#", b"plut"):
					continue
				if not item["attrs"] & 0x100:
					continue
				if state == "active" and not (item["visible"] == 0 and
						item["invisible"] & 0x20):
					continue
				if state == "pressed" and not (item["visible"] & 0x20):
					continue
				if state == "inactive" and not (item["visible"] & 0x1 and
						not item["invisible"] & 0x20):
					continue
				try:
					if item["type"] == b"pxm#":
						bodies = pxm.get(item["id"] & 0xFFFF)
						if not bodies:
							continue
						rows = decode_pxm(bodies[0], item["index"], clut_map)
					else:
						idx = ~item["id"]
						if not (0 <= idx < len(plut_entries)):
							continue
						pid, rgb = plut_entries[idx]
						if pid and pid in patterns:
							_, _, rows = macpat.decode_ppat(patterns[pid])
						else:
							rows = [[rgb + (255,)] * 8 for _ in range(8)]
				except (ValueError, IndexError, struct.error):
					continue
				# The face is the largest decoded image; border strips
				# can have a longer coordinate rect but only a few pixels.
				area = len(rows[0]) * len(rows)
				if area > best_area:
					best, best_area = rows, area
			return best

		def _frme_plut_ids(body):
			"""The brushes a frme frame paints with, base first."""
			try:
				frame = decode_frme(body)
			except (ValueError, IndexError, struct.error):
				return []
			refs = [frame["base"]]
			refs.extend(item["plut"] for item in frame["items"])
			return [ref for ref in refs if ref < 0]

		def button_face(state):
			# A push button's face is the frme frame its layout (layo 500)
			# references under the state's flags, resolved through plut:
			# the lightest flat colour that is not the white highlight or
			# the black focus ring. Older layouts that put a solid plut
			# fill straight in the layo fall through to that path.
			body = (layo or {}).get(500)
			if not body:
				return None
			try:
				_coords, items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				items = []
			frame_id = None
			for item in items:
				if item["type"] != b"fram":
					continue
				if state == "active" and item["visible"] == 0:
					frame_id = item["id"] & 0xFFFF
					break
				if state == "pressed" and item["visible"] & 0x20:
					frame_id = item["id"] & 0xFFFF
					break
				if state == "inactive" and item["visible"] & 0x1:
					frame_id = item["id"] & 0xFFFF
					break
			if frame_id is not None:
				frme_body = (frme or {}).get(frame_id)
				if frme_body:
					# The frame's base brush is the button's face; the
					# items paint the bevel rings over it. Pressed Gizmo
					# is a black frame, not a darker grey.
					try:
						frame = decode_frme(frme_body)
						base = resolve_rec(b"plut", frame["base"], 0) if frame["base"] else None
					except (ValueError, IndexError, struct.error):
						base = None
					if base:
						return base
					best = None
					best_lum = -1
					best_ppat = None
					best_ppat_area = 0
					for rid in _frme_plut_ids(frme_body):
						idx = ~rid
						if not (0 <= idx < len(plut_entries)):
							continue
						pid, rgb = plut_entries[idx]
						if pid and pid in patterns:
							try:
								_, _, rows = macpat.decode_ppat(patterns[pid])
							except (ValueError, IndexError, struct.error):
								continue
							area = len(rows[0]) * len(rows)
							if area > best_ppat_area:
								best_ppat, best_ppat_area = rows, area
							continue
						if rgb in ((255, 255, 255), (0, 0, 0)):
							continue
						lum = rgb[0] * 299 + rgb[1] * 587 + rgb[2] * 114
						if lum > best_lum:
							best, best_lum = rgb, lum
					if best_ppat is not None:
						return best_ppat
					if best is not None:
						return [[best + (255,)] * 8 for _ in range(8)]
			# Fallback: a solid plut entry laid straight into layo 500.
			for item in items:
				if item["type"] != b"plut" or not item["attrs"] & 0x100:
					continue
				if state == "active" and item["visible"] != 0:
					continue
				if state == "pressed" and not (item["visible"] & 0x20):
					continue
				if state == "inactive" and not (item["visible"] & 0x1):
					continue
				idx = ~item["id"]
				if not (0 <= idx < len(plut_entries)):
					continue
				pid, rgb = plut_entries[idx]
				if pid == 0:
					return [[rgb + (255,)] * 8 for _ in range(8)]
			return None

		for key, state in (("button", "active"), ("button-pressed", "pressed"),
				("button-inactive", "inactive")):
			rows = button_face(state)
			if rows:
				save_tile(key, rows)

		# The full frme frame, not just its face, so the button's bevel
		# and gradient are the theme's own rather than Platinum's. The
		# layout names the frame per state (Aqua uses 600/601/602, not the
		# standard 547/548/549); render the brushes at their own pattern
		# scale so a gradient is not flattened or tiled in stripes.
		def button_tile(brush):
			rows, rgb = brush_fill(brush)
			if rows:
				return rows
			if rgb is not None:
				return [[rgb + (255,)]]
			return None

		layout_frames = {}
		body500 = (layo or {}).get(500)
		if body500:
			try:
				_coords, bitems = decode_layo(body500)
			except (ValueError, IndexError, struct.error):
				bitems = []
			for item in bitems:
				if item["type"] != b"fram":
					continue
				fid = item["id"] & 0xFFFF
				if item["visible"] == 0 and "button-frame" not in layout_frames:
					layout_frames["button-frame"] = fid
				if item["visible"] & 0x20 and "button-frame-pressed" not in layout_frames:
					layout_frames["button-frame-pressed"] = fid
				if item["visible"] & 0x1 and "button-frame-inactive" not in layout_frames:
					layout_frames["button-frame-inactive"] = fid

		for key, default in (("button-frame", 547),
				("button-frame-pressed", 548),
				("button-frame-inactive", 549)):
			fid = layout_frames.get(key, default)
			frame_body = (frme or {}).get(fid)
			if not frame_body and fid != default:
				frame_body = (frme or {}).get(default)
			if not frame_body:
				continue
			try:
				frame = decode_frme(frame_body)
				rows = render_frme_tiled(frame_body, 80, 20, button_tile)
			except (ValueError, IndexError, struct.error):
				continue
			save_tile(key, rows)
			if key == "button-frame":
				keys["button-frame-inset"] = str(max(1, frame["max_inset"] + 1))

		# Themes like iTheme draw the button as eight named pxm# tiles
		# ("Button TL/TR/BR/BL/Top/Bottom/Left/Right") plus a plut centre,
		# not as a frme. Compose the same 9-slice from those names.
		if "button-frame" not in keys and layo and 500 in layo:
			try:
				_coords, bitems = decode_layo(layo[500])
			except (ValueError, IndexError, struct.error):
				bitems = []

			def button_role(name):
				words = name.lower().replace("-", " ").replace("_", " ").split()
				joined = " ".join(words)
				if "tl" in words or "top left" in joined:
					return "tl"
				if "tr" in words or "top right" in joined:
					return "tr"
				if "br" in words or "bottom right" in joined:
					return "br"
				if "bl" in words or "bottom left" in joined:
					return "bl"
				if "top" in words:
					return "top"
				if "bottom" in words:
					return "bottom"
				if "left" in words:
					return "left"
				if "right" in words:
					return "right"
				return None

			def compose_button(tiles, centre):
				w, h = 80, 20
				cw = max(len(tiles[r][0]) for r in ("tl", "tr", "bl", "br"))
				ch = max(len(tiles[r]) for r in ("tl", "tr", "bl", "br"))
				if cw * 2 >= w or ch * 2 >= h:
					return None, 0
				rows = [[centre] * w for _ in range(h)]

				def blit(tile, dx, dy):
					for y, row in enumerate(tile):
						for x, col in enumerate(row):
							if 0 <= dx + x < w and 0 <= dy + y < h:
								rows[dy + y][dx + x] = col

				blit(tiles["tl"], 0, 0)
				blit(tiles["tr"], w - cw, 0)
				blit(tiles["bl"], 0, h - ch)
				blit(tiles["br"], w - cw, h - ch)
				for x in range(cw, w - cw):
					for y in range(ch):
						rows[y][x] = tiles["top"][y][len(tiles["top"][0]) // 2]
						rows[h - ch + y][x] = tiles["bottom"][y][len(tiles["bottom"][0]) // 2]
				for y in range(ch, h - ch):
					for x in range(cw):
						rows[y][x] = tiles["left"][len(tiles["left"]) // 2][x]
						rows[y][w - cw + x] = tiles["right"][len(tiles["right"]) // 2][x]
				return rows, cw

			base_tiles = {}
			base_centre = None
			for key, mask, exact in (("button-frame", 0, True),
					("button-frame-pressed", 0x20, False),
					("button-frame-inactive", 0x1, False)):
				tiles = dict(base_tiles)
				centre = None
				for item in bitems:
					if exact and item["visible"] != 0:
						continue
					if not exact and not (item["visible"] & mask):
						continue
					if item["type"] == b"pxm#":
						role = button_role(pxm_names.get(item["id"] & 0xFFFF, ""))
						if role and role not in tiles:
							bodies = pxm.get(item["id"] & 0xFFFF)
							if not bodies:
								continue
							try:
								tiles[role] = decode_pxm(bodies[0], item["index"], clut_map)
							except (ValueError, IndexError, struct.error):
								pass
					elif item["type"] == b"plut" and centre is None:
						fill = resolve_rec(b"plut", item["id"], 0)
						if fill and fill[0]:
							centre = fill[0][0]
				if key == "button-frame":
					base_tiles = dict(tiles)
					if centre is not None:
						base_centre = centre
				if centre is None:
					centre = base_centre
				if len(tiles) < 4 or centre is None:
					continue
				try:
					rows, corner = compose_button(tiles, centre)
				except (KeyError, IndexError):
					continue
				if rows:
					save_tile(key, rows)
					if key == "button-frame":
						keys["button-frame-inset"] = str(max(1, corner))
		# A progress bar's fill is the widest active pxm# layer; themes
		# use 1150, but Gizmo's is a 7x10 gradient (356). The solid
		# button face and 1 px border strips are narrower.
		rows = None
		body = layo.get(520)
		if body:
			try:
				_coords, items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				items = []
			best_area = 0
			for item in items:
				if item["type"] != b"pxm#" or not item["attrs"] & 0x100:
					continue
				if not (item["visible"] == 0 and item["invisible"] & 0x20):
					continue
				bodies = pxm.get(item["id"] & 0xFFFF)
				if not bodies:
					continue
				try:
					candidate = decode_pxm(bodies[0], item["index"], clut_map)
				except (ValueError, IndexError, struct.error):
					continue
				area = len(candidate[0]) * len(candidate)
				if area > best_area:
					rows, best_area = candidate, area
		if rows:
			save_tile("progress-fill", rows)
		for key, pid, layer in (("checkbox-off", 300, 0),
				("checkbox-on", 300, 1), ("checkbox-mixed", 300, 3),
				("radio-off", 310, 0), ("radio-on", 310, 1)):
			bodies = pxm.get(pid)
			if not bodies:
				continue
			try:
				save_tile(key, decode_pxm(bodies[0], layer, clut_map))
			except (ValueError, IndexError, struct.error):
				continue

		# Scrollbars: layo 400/405 are the normal horizontal and vertical
		# bars. Appearance themes may draw the track as a `fram` record (a
		# `frme` whose base brush is a ppat) and name their thumb parts
		# (HThumbLeft/HThumbRight/HThumbStretch, VThumbTop/VThumbBottom/
		# VThumbStretch). Older schemes use a plut track and pxm# 500-503
		# caps with a plut middle. Resolve the parts by name and resource
		# kind first; the fixed IDs are only the fallback.
		STRIP = 14   # a 16 px bar's inside, within its 1 px frame

		def brush_tile(pid):
			"""A brush's pixels: an 8x8 ppat tile or a 1x1 solid."""
			entries, idx = (plut_entries, ~pid) if pid < 0 else \
				(plut_entries_386, pid - 1)
			if not (0 <= idx < len(entries)):
				return None
			pattern_id, rgb = entries[idx]
			if pattern_id and pattern_id in patterns:
				try:
					_, _, rows = macpat.decode_ppat(patterns[pattern_id])
					return rows
				except (ValueError, IndexError, struct.error):
					pass
			return [[rgb + (255,)]]

		def scroll_axis(lid, vertical, cap_left, cap_right, arrow_dec, arrow_inc):
			body = (layo or {}).get(lid)
			if not body:
				return
			try:
				_coords, items = decode_layo(body)
			except (ValueError, IndexError, struct.error):
				return

			def pxm_rows(item):
				bodies = pxm.get(item["id"] & 0xFFFF)
				if not bodies:
					return None
				try:
					return decode_pxm(bodies[0], item["index"], clut_map)
				except (ValueError, IndexError, struct.error):
					return None

			def track_rows(item):
				"""A track record: a frme frame, or a plut fill."""
				if item["type"] in (b"fram", b"frme"):
					frame_body = (frme or {}).get(item["id"])
					if not frame_body:
						return None
					width, height = (STRIP, 64) if vertical else (64, STRIP)
					try:
						return render_frme_tiled(frame_body, width, height, brush_tile)
					except (ValueError, IndexError, struct.error):
						return None
				if item["type"] == b"plut":
					return resolve_rec(b"plut", item["id"], 0)
				return None

			# The track is the layout's base-state fill. Aqua's is a fram
			# record whose base brush is the pinstripe ppat; Gizmo's is a
			# plut fill. The disabled bar is the flat 0x2 variant (0x1 is
			# the inactive one).
			track = None
			for item in items:
				if item["visible"] == 0 and item["attrs"] & 0x100:
					track = track_rows(item)
					if track:
						break
			disabled = None
			for want_state in (2, 1):
				for item in items:
					if item["visible"] == want_state and item["attrs"] & 0x100:
						disabled = track_rows(item)
						if disabled:
							break
				if disabled:
					break

			# Named thumb parts are the strongest role. Aqua calls them
			# HThumbLeft/HThumbRight/HThumbStretch and VThumbTop/
			# VThumbBottom/VThumbStretch; the caps are 7-8 px along and
			# the stretch is 1 px, so they cannot be sliced from a fixed
			# 8 px guess.
			def thumb_role(item):
				if item["type"] != b"pxm#":
					return None
				name = ((pxm_names or {}).get(item["id"] & 0xFFFF) or "").lower()
				if "thumb" not in name:
					return None
				flat = "".join(ch for ch in name if ch.isalnum())
				if "stretch" in flat:
					return "stretch"
				if vertical:
					if "top" in flat:
						return "side0"
					if "bottom" in flat:
						return "side1"
				else:
					if "left" in flat:
						return "side0"
					if "right" in flat:
						return "side1"
				return None

			groups = {}
			for item in items:
				role = thumb_role(item)
				if role:
					groups.setdefault(item["visible"], {}).setdefault(role, item)
			caps = {}
			thumb_mid = None
			want = 0x10
			state_order = (0x30, 0x10, 0x0, 0x110, 0x20, 0x100, 0x120)
			state_order += tuple(state for state in groups if state not in state_order)
			for state in state_order:
				group = groups.get(state)
				if not group or "side0" not in group or "side1" not in group:
					continue
				caps[0] = pxm_rows(group["side0"])
				caps[1] = pxm_rows(group["side1"])
				if caps[0] and caps[1]:
					want = state
					if "stretch" in group:
						thumb_mid = pxm_rows(group["stretch"])
					break
				caps = {}
			if not caps:
				# Kaleidoscope's pxm# 500-503 caps keep their old IDs. The
				# normal active bar is 0x10; 0x30 is pressed and 0x110 its
				# layer-1 variant.
				for candidate in (0x10, 0x0, 0x30, 0x110):
					caps = {}
					for item in items:
						if item["type"] != b"pxm#":
							continue
						rid = item["id"] & 0xFFFF
						if rid not in (cap_left, cap_right) or \
								item["visible"] != candidate:
							continue
						rows = pxm_rows(item)
						if not rows:
							continue
						if rid == cap_left:
							caps[0] = rows
						else:
							caps[1] = rows
					if caps.get(0) and caps.get(1):
						want = candidate
						break
			if thumb_mid is None:
				for candidate in (want, 0x10, 0x0, 0x30, 0x110):
					for item in items:
						if item["type"] == b"plut" and item["visible"] == candidate:
							thumb_mid = resolve_rec(b"plut", item["id"], 0)
							if thumb_mid:
								break
					if thumb_mid:
						break
			axis = "vert" if vertical else "horz"
			if track:
				save_tile("scroll-track-" + axis, track)
			if disabled:
				save_tile("scroll-track-" + axis + "-disabled", disabled)
			side0 = "-top" if vertical else "-left"
			side1 = "-bottom" if vertical else "-right"
			if caps.get(0):
				save_tile("scroll-thumb-" + axis + side0, caps[0])
			if thumb_mid:
				save_tile("scroll-thumb-" + axis + "-stretch", thumb_mid)
			if caps.get(1):
				save_tile("scroll-thumb-" + axis + side1, caps[1])
			# The arrow box is 16 px with a 1 px border; crop to the 14 px
			# interior ZacOS draws.
			for pid, name in ((arrow_dec, "decrement"), (arrow_inc, "increment")):
				bodies = pxm.get(pid)
				if not bodies:
					continue
				try:
					rows = decode_pxm(bodies[0], 0, clut_map)
				except (ValueError, IndexError, struct.error):
					continue
				if len(rows) >= 16 and len(rows[0]) >= 16:
					rows = [row[1:15] for row in rows[1:15]]
				save_tile("scroll-arrow-" + name + "-" + axis, rows)

		scroll_axis(400, False, 500, 501, 331, 332)
		scroll_axis(405, True, 502, 503, 321, 322)
		keys.setdefault("scroll-arrow-dec", "14")
		keys.setdefault("scroll-arrow-inc", "14")
		return keys

	# 3. Fallback for synthetic unit-test fixtures without layo.
	mapping = THEME_CHROME.get(name)
	if not mapping:
		return keys
	for key, pid in mapping.items():
		if key.startswith("button-"):
			continue
		body = patterns.get(pid)
		if body is None:
			continue
		try:
			_, _, rows = macpat.decode_ppat(body)
		except (ValueError, IndexError, struct.error):
			continue
		save_tile(key, rows)
	return keys


def decode_cursor(body):
	"""Decode a 16-bit CURS resource into (rows of RGBA, (hotx, hoty)).

	Layout: 32 bytes of image, 32 of mask, then the hot spot point
	(v, h as big-endian words). Black where the image is set, white
	where only the mask is, transparent elsewhere."""
	if len(body) < 68:
		raise ValueError("CURS is too short")
	image, mask = body[:32], body[32:64]
	hot_y, hot_x = struct.unpack(">HH", body[64:68])
	rows = []
	for y in range(16):
		row = []
		for x in range(16):
			bit = 0x80 >> (x % 8)
			if image[y * 2 + x // 8] & bit:
				row.append((0, 0, 0, 255))
			elif mask[y * 2 + x // 8] & bit:
				row.append((255, 255, 255, 255))
			else:
				row.append((0, 0, 0, 0))
		rows.append(row)
	return rows, (hot_x, hot_y)


def write_theme_cursors(cursors, out):
	"""Decode the mapped pointer shapes into the bundle's cursors/.

	Hand-placed entries already in cursors.json (the ROM-only arrow) are
	kept: decoded faces overwrite their own names only."""
	import json
	cursors_dir = os.path.join(out, "cursors")
	meta = {}
	try:
		with open(os.path.join(cursors_dir, "cursors.json")) as _f:
			for _key, _value in json.load(_f).items():
				if isinstance(_value, dict) and _value.get("file"):
					meta[_key] = _value
	except (OSError, ValueError):
		pass
	for kind, _src, rtype, rid in CURSOR_MAP:
		bodies = cursors.get((rtype, rid))
		if not bodies:
			continue
		try:
			rows, hot = decode_cursor(bodies[0])
		except (ValueError, IndexError):
			continue
		os.makedirs(cursors_dir, exist_ok=True)
		pngwrite.write_png(os.path.join(cursors_dir, kind + "-16.png"), 16, 16, rows)
		meta[kind] = {"file": kind + "-16.png", "hot": list(hot)}
	if meta:
		with open(os.path.join(cursors_dir, "cursors.json"), "w") as f:
			json.dump(meta, f, indent=2, sort_keys=True)
			f.write("\n")


# Xcursor names each decoded pointer stands in for (aliases from
# assets/cursors/platinum-cursors.pcur, which stays the source of truth).
CURSOR_ALIASES = {
    "arrow": ["default", "left_ptr", "arrow", "top_left_arrow"],
    "xterm": ["text", "vertical-text", "ibeam", "xterm"],
    "crosshair": ["crosshair", "cross", "tcross", "cell", "plus"],
    "move": ["move", "fleur", "all-scroll", "size_all"],
    "watch": ["watch", "wait", "half-busy", "progress",
              "0426c94ea35c87780ff01dc239897213",
              "3ecb610c1fb204f4440ff48c40d99"],
    "hand1": ["hand1", "grab", "grabbing", "hand", "openhand"],
    "hand2": ["pointer", "hand2", "pointing_hand", "link"],
}


def _cursor_builder():
    """The Xcursor writer beside this script: flat beside it when
    installed, under cursors/ in the source tree."""
    import importlib.util
    base = os.path.dirname(os.path.abspath(__file__))
    for rel in ("build_cursors.py", os.path.join("cursors", "build_cursors.py")):
        path = os.path.join(base, rel)
        if os.path.isfile(path):
            spec = importlib.util.spec_from_file_location("zacos9_build_cursors", path)
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            return mod
    raise ImportError("no Xcursor writer beside " + base)


def _read_png_rgba(path):
    """Read an 8-bit RGBA PNG to rows (hand-placed art included).

    The extractor's own writer emits filter 0, but files from other tools
    use the remaining filter types, so unfilter them all here."""
    import struct as _s
    import zlib
    with open(path, "rb") as f:
        blob = f.read()
    assert blob[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    pos, width, height, raw = 8, None, None, b""
    while pos + 8 <= len(blob):
        (length,) = _s.unpack(">I", blob[pos:pos + 4])
        typ = blob[pos + 4:pos + 8]
        data = blob[pos + 8:pos + 8 + length]
        if typ == b"IHDR":
            width, height = _s.unpack(">II", data[:8])
            assert data[8] == 8 and data[9] == 6, "8-bit RGBA expected"
        elif typ == b"IDAT":
            raw += data
        elif typ == b"IEND":
            break
        pos += 12 + length
    px = zlib.decompress(raw)
    rows, stride = [], width * 4 + 1
    prev = bytearray(width * 4)
    for y in range(height):
        line = bytearray(px[y * stride + 1:y * stride + 1 + width * 4])
        kind = px[y * stride]
        if kind == 1:  # Sub: each byte adds its left neighbour.
            for x in range(4, len(line)):
                line[x] = (line[x] + line[x - 4]) & 0xFF
        elif kind == 2:  # Up: each byte adds the row above.
            for x in range(len(line)):
                line[x] = (line[x] + prev[x]) & 0xFF
        elif kind == 3:  # Average: the mean of left and above.
            for x in range(len(line)):
                a = line[x - 4] if x >= 4 else 0
                line[x] = (line[x] + ((a + prev[x]) >> 1)) & 0xFF
        elif kind == 4:  # Paeth: the nearest of left, above, upper-left.
            for x in range(len(line)):
                a = line[x - 4] if x >= 4 else 0
                b, c = prev[x], prev[x - 4] if x >= 4 else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if pa <= pb and pa <= pc else b if pb <= pc else c
                line[x] = (line[x] + pr) & 0xFF
        else:
            assert kind == 0, "unknown filter %d" % kind
        rows.append([tuple(line[x:x + 4]) for x in range(0, len(line), 4)])
        prev = line
    return rows


def write_xcursor_theme(out):
    """Build an Xcursor theme from the bundle's pointers (decoded plus
    hand-placed): cursors/Macintosh/ with index.theme inheriting ZacOS9,
    so unmapped cursors keep the desktop's own art."""
    meta_path = os.path.join(out, "cursors", "cursors.json")
    try:
        with open(meta_path) as f:
            import json as _json
            meta = _json.load(f)
    except (OSError, ValueError):
        return
    if not meta:
        return
    try:
        builder = _cursor_builder()
    except (OSError, ImportError):
        return
    theme_dir = os.path.join(out, "cursors", "Macintosh")
    os.makedirs(os.path.join(theme_dir, "cursors"), exist_ok=True)
    for kind, entry in sorted(meta.items()):
        png = os.path.join(out, "cursors", entry.get("file", ""))
        hot = entry.get("hot", [0, 0])
        if not os.path.isfile(png):
            continue
        try:
            rows = _read_png_rgba(png)
        except (OSError, AssertionError, ValueError):
            continue
        size = len(rows)
        frames = {}
        for scale in builder.SCALES:
            dst = builder.pixels(scale)
            frame = []
            for y in range(dst):
                sy = min(size - 1, y * size // dst)
                for x in range(dst):
                    sx = min(size - 1, x * size // dst)
                    r, g, b, a = rows[sy][sx]
                    frame.append(a << 24 | r << 16 | g << 8 | b)
            frames[scale] = [frame]
        data = builder.xcursor(frames, (int(hot[0]), int(hot[1])), 0)
        for name in [kind] + CURSOR_ALIASES.get(kind, []):
            with open(os.path.join(theme_dir, "cursors", name), "wb") as f:
                f.write(data)
    with open(os.path.join(theme_dir, "index.theme"), "w") as f:
        f.write("[Icon Theme]\nName=Macintosh\nInherits=ZacOS9\n")


def write_theme_art(icons, apple_rows, cluts, out, theme_cluts=()):
	"""Write menu-icon.png for the Zac menu slot.

	The slot shows Mac OS 9's Apple menu icon when the user's System file
	supplied one (`apple_rows`, 16x16), else the theme file's own icon.
	Neither is startup art: Happy Zac and the startup panel's dog keep
	their built-ins until a real Happy Mac / logo source from the user's
	own install is wired up (no Happy Mac ships with ZacOS). Hand-placed
	bundle files (boot/happy-zac-Nx.png, boot/zacos-logo-Nx.png) still
	override them. The fallback icon decodes through the standard table
	like every other icon."""
	if apple_rows is not None:
		pngwrite.write_png(os.path.join(out, "menu-icon.png"), 20, 15,
			pngwrite.fit_scale(apple_rows, 16, 16, 20, 15))
		return
	color = None
	mask = None
	# Prefer icl8 (32x32 colour); fall back to icl4.
	if icons.get(b"icl8"):
		color = icons[b"icl8"][0]
	elif icons.get(b"icl4"):
		color = icons[b"icl4"][0]
	if not color:
		return
	if icons.get(b"ICN#"):
		mask = icons[b"ICN#"][0]

	palette = macicons.resolve_palette(cluts[len(theme_cluts):] or cluts)

	rows = macicons.decode_icl8(color, palette) if len(color) == 1024 else \
		macicons.decode_icl4(color, palette) if len(color) == 512 else None
	if rows is None:
		return
	if mask:
		_, mask_rows = macicons.decode_icn1(mask)
		rows = macicons.combine_icon(rows, mask_rows)

	# Menu icon: 20 x 15.
	pngwrite.write_png(os.path.join(out, "menu-icon.png"), 20, 15,
		pngwrite.fit_scale(rows, 32, 32, 20, 15))


def pattern_average_chrome(out):
	"""Approximate window-chrome colours from the theme's own desktop
	tile (its largest decoded pattern): the average ink, mixed toward
	white so titles stay readable on it.

	Kaleidoscope schemes store no flat chrome colours (their bars are
	composed artwork, which ZacOS does not skin), so this stands in where
	no true gray ramp exists. Returns {} when there is nothing to read.
	"""
	import glob as _glob
	try:
		from PIL import Image as _Image
	except ImportError:
		return {}
	files = [p for p in _glob.glob(os.path.join(out, "patterns", "pattern-*.png"))
		if os.path.isfile(p)]
	if not files:
		return {}
	biggest, area = None, 0
	for path in files:
		try:
			with _Image.open(path) as im:
				im = im.convert("RGB")
				a = im.width * im.height
				if a > area:
					biggest, area = list(im.getdata()), a
		except (OSError, ValueError):
			continue
	if not biggest:
		return {}

	def mix(rgb, other, amount):
		return "%02x%02x%02x" % tuple(
			max(0, min(255, round(c + (o - c) * amount))) for c, o in zip(rgb, other))

	n = len(biggest)
	avg = tuple(sum(px[i] for px in biggest) // n for i in range(3))
	base = mix(avg, (255, 255, 255), 0.5)
	face = mix(avg, (255, 255, 255), 0.25)
	dark = mix(avg, (0, 0, 0), 0.3)
	return {"title-base": base, "frame-face": face,
		"title-stripe-dark": dark, "frame-dark": dark}


# Window layouts emitted for the compositor. The active and inactive document
# and movable-modal layouts are decoded into a small manifest plus the tiles
# they draw, so the compositor can draw any imported Appearance theme from its
# own layo resource rather than from the old cap/middle/cap approximation.
LAYOUT_RESOURCES = {
	(128, ""): ("document", "active"),
	(129, ""): ("document", "inactive"),
	(134, ""): ("modal", "active"),
	(135, ""): ("modal", "inactive"),
}
LAYOUT_SUPPORTED_STATE = 0x01 | 0x08 | 0x10 | 0x20 | 0x40 | 0x80 | 0x100


def _layout_coord_value(coords, ref, width, height, seen=None):
	"""Resolve a layo coordinate reference in a W x H window."""
	if ref == -1 or ref == -2:
		return 0
	if ref == -3:
		return height
	if ref == -4:
		return width
	if ref == 0:
		return 0
	if ref < 0 or ref > len(coords):
		return 0
	if seen is None:
		seen = set()
	if ref in seen:
		return 0
	seen.add(ref)
	c = coords[ref - 1]
	value = _layout_coord_value(coords, c["ref"], width, height, seen) + c["offset"]
	if c["type"] == 2:
		other = _layout_coord_value(coords, c["secondary_ref"],
			width, height, seen) + c["secondary_offset"]
		value = (value + other) // 2
	return value


def _layout_uses_type1(coords, ref, seen=None):
	"""Whether a coordinate edges through a type-1 (title-variable) entry."""
	if ref <= 0 or ref > len(coords):
		return False
	if seen is None:
		seen = set()
	if ref in seen:
		return False
	seen.add(ref)
	c = coords[ref - 1]
	if c["type"] == 1:
		return True
	if _layout_uses_type1(coords, c["ref"], seen):
		return True
	if c["type"] == 2 and _layout_uses_type1(coords, c["secondary_ref"], seen):
		return True
	return False


def _layout_font_height(out):
	"""The theme's 12 px system font line height, or the Platinum default."""
	for rel in ("fonts/theme-system-12.pfont", "fonts/system.pfont"):
		path = os.path.join(out, rel)
		try:
			with open(path, "r", errors="replace") as f:
				for line in f:
					words = line.split()
					if len(words) >= 2 and words[0] == "height":
						return max(1, int(words[1]))
		except (OSError, ValueError):
			pass
	return 15


def write_theme_layouts(out, pxm, ppats, layo, plut, pxm_names=None, cluts=(), font_height=15):
	"""Write chrome/layouts.txt and chrome/layout/ tiles for window frames.

	Each layout keeps the source layo items that can be drawn in a normal
	window state (close, zoom, collapse, grow, title, collapsed), with their
	resource resolved to a tile path or flat colour. The compositor evaluates
	the coordinate table at the real window size, includes the extra room the
	title text takes from title-variable coordinates, and paints the layers in
	order with their transparent parts intact.
	"""
	layout_dir = os.path.join(out, "chrome", "layout")
	manifest = os.path.join(out, "chrome", "layouts.txt")
	try:
		os.makedirs(layout_dir, exist_ok=True)
		for fn in os.listdir(layout_dir):
			if fn.endswith(".png"):
				os.remove(os.path.join(layout_dir, fn))
	except OSError:
		pass
	try:
		os.remove(manifest)
	except OSError:
		pass
	if not layo:
		return {}
	pxm_names = pxm_names or {}
	clut_map = {cid: dict(cols) for cid, cols in cluts}
	pattern_bodies = dict(ppats)
	plut_387 = _parse_plut_entries((plut or {}).get(387))
	plut_386 = _parse_plut_entries((plut or {}).get(386))
	written_images = {}
	written_patterns = {}

	def save_image(key, rows):
		if key in written_images:
			return written_images[key]
		if not rows or not rows[0]:
			return None
		rel = "chrome/layout/" + key + ".png"
		pngwrite.write_png(os.path.join(out, rel), len(rows[0]), len(rows), rows)
		written_images[key] = rel
		return rel

	def save_pattern(pid):
		if pid in written_patterns:
			return written_patterns[pid]
		body = pattern_bodies.get(pid)
		if body is None:
			return None
		try:
			_w, _h, rows = macpat.decode_ppat(body)
		except (ValueError, IndexError, struct.error):
			return None
		if not rows or not rows[0]:
			return None
		rel = "chrome/layout/ppat-%d.png" % pid
		pngwrite.write_png(os.path.join(out, rel), len(rows[0]), len(rows), rows)
		written_patterns[pid] = rel
		return rel

	def brush_of(rid):
		if rid < 0:
			idx = ~rid
			entries = plut_387
		else:
			idx = rid - 1
			entries = plut_386
		if not (0 <= idx < len(entries)):
			return None
		pid, rgb = entries[idx]
		return pid, rgb

	def role_for(item, pxm_names):
		if item["type"] != b"pxm#":
			return None
		rid = item["id"] & 0xFFFF
		name = (pxm_names.get(rid) or "").lower().replace("-", " ")
		if "closebox" in name or "close box" in name:
			return "close"
		if "collapse" in name and "collapsed" not in name:
			return "collapse"
		if "zoom" in name:
			return "zoom"
		if "grow box" in name or "growbox" in name:
			return "grow"
		if rid in (200, 201):
			return "close"
		if rid in (210, 211):
			return "collapse"
		if rid in (220, 221):
			return "zoom"
		if 450 <= rid <= 463 or rid == 10049:
			return "grow"
		return None

	def lhs(kind, path, rgb, item, coords):
		# kind: flat|pattern|image. Returns the manifest payload after role.
		vis = item["visible"]
		inv = item["invisible"]
		align = item["align"]
		t, l, b, r = item["rect"]
		var = 0
		if _layout_uses_type1(coords, l):
			var |= 1
		if _layout_uses_type1(coords, t):
			var |= 2
		if _layout_uses_type1(coords, r):
			var |= 4
		if _layout_uses_type1(coords, b):
			var |= 8
		refs = "%d %d %d %d" % (t, l, b, r)
		if kind == "flat":
			render = "color #%02x%02x%02x" % rgb
		elif kind == "pattern":
			render = "pattern " + path
		else:
			render = "image " + path
		return "%s %#x %#x %d %s %d" % (render, vis, inv, align, refs, var)

	sections = []
	for (lid, _suffix), (family, state_name) in LAYOUT_RESOURCES.items():
		body = (layo or {}).get(lid)
		if not body:
			continue
		try:
			coords, items = decode_layo(body)
		except (ValueError, IndexError, struct.error):
			continue
		draw_lines = []
		slot_lines = []
		box_lines = []
		for item in items:
			vis = item["visible"]
			inv = item["invisible"]
			if vis & ~LAYOUT_SUPPORTED_STATE:
				continue
			tag = item["type"]
			if tag == b"NULL":
				if (item["attrs"] & 0x3) == 0x3 and (vis & 0x80):
					t, l, b, r = item["rect"]
					slot_lines.append("slot %#x %#x %d %d %d %d" %
						(vis, inv, t, l, b, r))
				continue
			if tag not in (b"pxm#", b"plut", b"ppat"):
				continue
			payload = None
			if tag == b"pxm#":
				rid = item["id"] & 0xFFFF
				bodies = pxm.get(rid)
				if not bodies:
					continue
				layer = item["index"]
				try:
					rows = decode_pxm(bodies[0], layer, clut_map)
				except (ValueError, IndexError, struct.error):
					continue
				path = save_image("pxm-%d-%d" % (rid, layer), rows)
				if not path:
					continue
				payload = lhs("image", path, None, item, coords)
				role = role_for(item, pxm_names)
				if role:
					t, l, b, r = item["rect"]
					box_lines.append("box %s %#x %#x %d %d %d %d" %
						(role, vis, inv, t, l, b, r))
			elif tag == b"plut":
				brush = brush_of(item["id"])
				if not brush:
					continue
				pid, rgb = brush
				path = save_pattern(pid) if pid else None
				if path:
					payload = lhs("pattern", path, None, item, coords)
				else:
					payload = lhs("flat", None, rgb, item, coords)
			else:
				continue
			if payload:
				draw_lines.append("item " + payload)
		if not (draw_lines or slot_lines):
			continue
		section = ["layout %s %s" % (family, state_name)]
		for c in coords:
			section.append("coord %d %d %d %d %d %d" %
				(c["type"], c["offset"], c["ref"], c["stip"],
				 c["secondary_offset"], c["secondary_ref"]))
		section.extend(slot_lines)
		section.extend(box_lines)
		section.extend(draw_lines)
		section.append("end")
		sections.append((family, state_name, coords, items, section))

	if not sections:
		return {}

	# Margins: union the frame's overhangs over the active and inactive layouts.
	# The top overhang includes the title band's font-height expansion.
	placeholder_h = 0
	for _fam, _sn, coords, items, _section in sections:
		for item in items:
			if item["type"] == b"NULL" and (item["attrs"] & 0x3) == 0x3:
				ys = [_layout_coord_value(coords, item["rect"][0], 400, 300),
					_layout_coord_value(coords, item["rect"][2], 400, 300)]
				placeholder_h = max(placeholder_h, ys[1] - ys[0])
	dy_max = max(0, font_height - placeholder_h) if placeholder_h else 0
	W0, H0 = 400, 300
	margins = {}
	for family, state_name, coords, items, _section in sections:
		state = 0xF9 if family == "document" else 0x81
		min_x = min_y = 0
		max_x = max_y = 0
		for item in items:
			vis = item["visible"]
			inv = item["invisible"]
			if vis & ~LAYOUT_SUPPORTED_STATE:
				continue
			if (state & vis) != vis or (inv & state):
				continue
			if item["type"] not in (b"pxm#", b"plut", b"ppat"):
				continue
			t, l, b, r = item["rect"]
			x0 = _layout_coord_value(coords, l, W0, H0)
			x1 = _layout_coord_value(coords, r, W0, H0)
			y0 = _layout_coord_value(coords, t, W0, H0)
			y1 = _layout_coord_value(coords, b, W0, H0)
			if _layout_uses_type1(coords, t):
				y0 -= dy_max
			if _layout_uses_type1(coords, b):
				y1 -= dy_max
			min_x = min(min_x, x0)
			min_y = min(min_y, y0)
			max_x = max(max_x, x1)
			max_y = max(max_y, y1)
		cur = (max(0, -min_x), max(0, -min_y),
			max(0, max_x - W0), max(0, max_y - H0))
		old = margins.get(family, (0, 0, 0, 0))
		margins[family] = tuple(max(a, b) for a, b in zip(old, cur))

	lines = ["# ZacOS 9 keyword window layouts v1",
		"font-height %d" % font_height]
	for family in ("document", "modal"):
		if family in margins:
			m = margins[family]
			lines.append("margins %s %d %d %d %d" % (family, m[0], m[1], m[2], m[3]))
	for _family, _state_name, _coords, _items, section in sections:
		lines.extend(section)
	with open(manifest, "w") as f:
		f.write("\n".join(lines) + "\n")
	return {"layouts": "chrome/layouts.txt"}


def write_theme_pfonts(out, scen_tags, font_files):
	"""Rasterize the theme's window-chrome bitmap fonts from its own
	TrueType faces: the system font at text sizes, the views font at
	list sizes, each at 1x and the fractional scales. A face that will
	not rasterize is skipped, leaving the built-in bitmaps in place.
	Returns how many .pfont files were written."""
	written = 0
	for role, scen_key, sizes in (("system", "lgsf", (12, 15, 18, 21)),
			("views", "vfnt", (11, 14, 17, 19))):
		face = scen_tags.get(scen_key, "")
		path = font_files.get(face) if face else None
		if not path:
			continue
		for size in sizes:
			try:
				text = macfont.rasterize_pfont(path, size)
			except (ValueError, OSError):
				continue
			with open(os.path.join(out, "fonts", "theme-%s-%d.pfont" % (role, size)), "w") as f:
				f.write(text)
			written += 1
	return written


ARCHIVE_EXTS = {".sit", ".hqx", ".sea", ".cpt"}


def expand_archives(src):
	"""Expand StuffIt/BinHex archives under `src` with The Unarchiver.

	`unar -forks hidden` writes each resource fork as a "._Name" AppleDouble
	file beside its data fork, which the walker below reads. Returns the list
	of temp directories holding the expanded files (the caller does not need
	to clean them up: they live in the system temp area)."""
	extras = []
	for root, _dirs, files in os.walk(src):
		if "/.finf" in root or "/.rsrc" in root:
			continue
		for fn in files:
			if os.path.splitext(fn)[1].lower() not in ARCHIVE_EXTS:
				continue
			full = os.path.join(root, fn)
			dest = tempfile.mkdtemp(prefix="zacos9-theme-")
			r = subprocess.run(["unar", "-forks", "hidden", "-o", dest, full],
				capture_output=True)
			if r.returncode == 0:
				extras.append(dest)
			else:
				print("unar couldn't expand %s: %s" % (full, r.stderr.decode("utf-8", "replace").strip()), file=sys.stderr)
	return extras


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--source", help="Mac OS 9 tree (defaults to ~/Classic)")
	parser.add_argument("--file", help="A single theme file (resource fork or AppleDouble)")
	parser.add_argument("--output", required=True, help="Destination theme bundle directory")
	parser.add_argument("--name", help="Theme name (defaults to the source folder's name)")
	parser.add_argument("--accent", help="Accent colour id (lavender, graphite, gold, bronze, ivy, ocean, rose, plum)")
	parser.add_argument("--highlight", help="Text highlight colour as RRGGBB")
	parser.add_argument("--pattern", help="Desktop pattern id")
	for key in ("title-base", "title-stripe-light", "title-stripe-dark", "frame-light",
			"frame-dark", "frame-border", "frame-face"):
		parser.add_argument("--" + key, help="Window chrome colour as RRGGBB (else the theme's own)")
	parser.add_argument("--list-cluts", action="store_true", help="Print colour tables from clut resources and exit")
	parser.add_argument("--auto-colours", action="store_true", help="Heuristically pick chrome colours from the clut resources")
	parser.add_argument("--fonts", help="The Fonts folder (its .rsrc folder holds the font resource forks)")
	parser.add_argument("--system",
		help="The System file, for its pointers and the System Resources icons beside it")
	parser.add_argument("--pictures", help="Desktop Pictures folder, for the theme's dpnm wallpaper")
	parser.add_argument("--dump-icons", action="store_true", help="Decode cicn/crsr/CURS resources to PNG and a text dump")
	parser.add_argument("--platinum", action="store_true",
		help="Build a theme from a System Folder alone: the built-in Platinum chrome plus its icons, Apple menu icon, pointers and sounds")
	args = parser.parse_args()

	out = os.path.abspath(args.output)
	for sub in ("icons", "patterns", "sounds", "theme", "boot", "wallpapers", "fonts", "cursors",
		"chrome"):
		os.makedirs(os.path.join(out, sub), exist_ok=True)
	# Re-extracting into an existing bundle must not keep the last run's
	# decoded sounds: one that is now part of the Sound Set (or has gone)
	# would otherwise stay there as an alert sound.
	for stale in os.listdir(os.path.join(out, "sounds")):
		if stale.startswith("sound-") or stale.startswith("system-sound-"):
			try:
				os.remove(os.path.join(out, "sounds", stale))
			except OSError:
				pass

	counts = {"icons": 0, "patterns": 0, "sounds": 0, "theme": 0, "fonts": 0, "cursors": 0}
	cluts = []
	icons = {}
	assets = {}
	scen_tags = {}
	epics = set()
	apple_menu = {}
	wctb = {}
	raw_icons = {}
	theme_icons = {}
	cursors = {}
	# What the theme file itself supplied in --file mode (its families
	# and tables stay first and win); the helpers append after them.
	# --source mode leaves these empty: everything comes from the tree.
	theme_keys = set()
	theme_cluts = []
	theme_apple = {}
	file_icon = {}
	pxm = {}
	layo = {}
	plut = {}
	frme = {}
	theme_fork = None

	if args.platinum:
		# A theme from the user's own System Folder alone. Platinum itself
		# is the compositor's built-in chrome; the bundle supplies the
		# user's Apple menu icon, icons, pointers and alert sounds, and the
		# Mac OS 9 Pewter desktop. No theme file is involved.
		system = args.system
		if not system:
			root = args.source or os.path.expanduser("~/Classic")
			system = (find_mac_file(os.path.join(root, "System"), "System") or
				find_mac_file(os.path.join(root, "System Folder", "System"), "System"))
		if not system or not os.path.isfile(system):
			print("platinum: no System file found (--system PATH)", file=sys.stderr)
			return 2
		system = os.path.abspath(system)
		args.system = system
		src = system
		name = args.name or "Apple Platinum"
		collect_helper_fork(system, cluts, apple_menu, theme_icons, cursors)
		# System Resources holds the icon suites Mac OS 9 draws for the
		# Apple menu, folders, disks and Trash; the Finder adds alerts.
		for helper_name in ("Finder", "System Resources"):
			helper = find_mac_file(system, helper_name)
			if helper:
				collect_helper_fork(helper, cluts, apple_menu, theme_icons, cursors)
		# Mac OS 9's default interface fonts. The user's Fonts folder holds
		# them; write_theme_fonts decodes the faces the theme names.
		scen_tags.setdefault("lgsf", "Charcoal")
		scen_tags.setdefault("vfnt", "Geneva")
		scen_tags.setdefault("vfsz", 9)
		if not args.fonts:
			fonts = fonts_dir_for(system)
			if fonts:
				args.fonts = fonts
		if args.fonts:
			collect_fonts_dir(args.fonts, assets)
	elif args.file:
		# A single theme file the user copied out of Mac OS 9.
		filepath = os.path.abspath(args.file)
		if not os.path.isfile(filepath):
			print("file not found: " + filepath, file=sys.stderr)
			return 2
		base = os.path.basename(filepath)
		if base.startswith("._"):
			base = base[2:]
		for ext in (".rsrc", ".bin", ".theme"):
			if base.lower().endswith(ext):
				base = base[:-len(ext)]
				break
		name = args.name or base.replace(" copy", "").replace(" Copy", "").strip() or "Mac OS 9 Theme"
		src = filepath
		with open(filepath, "rb") as f:
			raw = f.read()
		# AppleDouble files carry the resource fork; a raw resource fork is
		# used as-is.
		if _is_appledouble_path(filepath) or raw[:4] == b"\x00\x05\x16\x07":
			fork = extract_apple_double(raw) or raw
		else:
			fork = raw
		if fork and looks_like_resource_fork(fork):
			# The theme file's own desktop icons and menu icon win over
			# the System/Finder helpers' (a Kaleidoscope scheme ships
			# its own art); the helpers fill the kinds it lacks.
			theme_fork = fork
			process_resource_fork(fork, out, counts, cluts, icons, assets, scen_tags, apple_menu, wctb, raw_icons, epics,
				theme_icons, True, cursors, file_icon, pxm, layo, plut, frme)
			theme_keys = set(theme_icons.keys())
			theme_cluts = list(cluts)
			theme_apple = {key: len(bodies) for key, bodies in apple_menu.items()}
		if any(counts.values()):
			# Single-file mode never walks the tree, so fetch the Apple
			# menu icon and desktop icons from the user's System and
			# Finder files when they are around. Only when the chosen
			# file held artwork itself: an artless file stays refused
			# even with a System file present. The theme file's own
			# entries, if any, stay first and win.
			system = args.system or find_mac_file(filepath, "System")
			if system:
				collect_helper_fork(system, cluts, apple_menu, theme_icons, cursors)
				# The discovered System file also supplies the 1x
				# pointers and alert sounds, not just its icons.
				args.system = system
			# --fonts names the Fonts folder explicitly (the installer
			# finds it even when the System file itself is a bare
			# ~/Classic/System). It feeds both the 1x .pfont and the
			# scaled theme-*.pfont faces.
			fonts = args.fonts or (fonts_dir_for(system) if system else None)
			if fonts:
				collect_fonts_dir(fonts, assets)
				args.fonts = fonts
			# The Finder sits beside the System file, at the same level
			# (or under the same .rsrc folder); it holds the desktop's
			# volume icons. System Resources sits there too and holds the
			# icon suites Mac OS 9 actually draws for the Apple menu,
			# folders, disks and Trash.
			for helper_name in ("Finder", "System Resources"):
				helper = (find_mac_file(system, helper_name) if system else None) or \
					find_mac_file(filepath, helper_name)
				if helper:
					collect_helper_fork(helper, cluts, apple_menu, theme_icons, cursors)
	else:
		src = args.source
		if not src:
			src = os.path.expanduser("~/Classic")
		if not os.path.isdir(src):
			print("source is not a directory: " + src, file=sys.stderr)
			print("Hint: set up Old Dog first (put your Mac OS 9 install in ~/Classic).", file=sys.stderr)
			return 2
		src = os.path.abspath(src)
		name = args.name or os.path.basename(src.rstrip(os.sep)) or "Mac OS 9 Theme"

		def walk_tree(base):
			for root, _dirs, files in os.walk(base):
				for fn in files:
					full = os.path.join(root, fn)
					ext = os.path.splitext(fn)[1].lower()
					# Disk images and ROMs are far larger than any theme asset; skip them.
					if os.path.getsize(full) > 64 * 1024 * 1024:
						continue
					with open(full, "rb") as f:
						raw = f.read()

					# AppleDouble files carry the resource fork.
					if fn.startswith("._"):
						fork = extract_apple_double(raw)
						if fork:
							base = fn[2:]
							helper = base in HELPER_FILES
							process_resource_fork(fork, out, counts, cluts, icons, assets, scen_tags, apple_menu, wctb, raw_icons, epics,
								theme_icons, helper, cursors if helper else None, file_icon, pxm, layo, plut, frme)
							continue
						with open(full, "rb") as f:
							raw = f.read()
						# Not AppleDouble after all: fall through.

					# A raw resource fork (not an AppleDouble) when the tail maps back.
					if looks_like_resource_fork(raw) and not fn.startswith("._"):
						helper = fn in HELPER_FILES
						process_resource_fork(raw, out, counts, cluts, icons, assets, scen_tags, apple_menu, wctb, raw_icons, epics,
							theme_icons, helper, cursors if helper else None, file_icon, pxm, layo, plut, frme)
						continue

					# Loose asset files.
					if ext in ASSET_EXTS:
						if ext in (".icns", ".png", ".jpg", ".jpeg"):
							bucket = "icons"
						elif ext == ".pat":
							bucket = "patterns"
						else:
							bucket = "sounds"
						write_unique(os.path.join(out, bucket), fn, raw)
						counts[bucket] += 1

			# Netatalk / AFP AppleDouble convention: resource forks live in a
			# `.rsrc` directory, finder info in `.finf`, next to the data forks.
			for root, _dirs, files in os.walk(base):
				if os.path.basename(root) != ".rsrc":
					continue
				for fn in files:
					full = os.path.join(root, fn)
					with open(full, "rb") as f:
						raw = f.read()
					if looks_like_resource_fork(raw):
						helper = fn in HELPER_FILES
						process_resource_fork(raw, out, counts, cluts, icons, assets, scen_tags, apple_menu, wctb, raw_icons, epics,
							theme_icons, helper, cursors if helper else None, file_icon, pxm, layo, plut, frme)

		for s in [src] + expand_archives(src):
			walk_tree(s)

	
	# The System file's Apple menu icon (ics8/ics4 id -16386), for themes
	# the user builds from their own Mac OS 9 install: it becomes both
	# apple-menu.png and the Zac menu icon. Without one, the theme file's
	# own icon fills the Zac menu slot instead.
	# A rebuild with a source that has lost an asset must not leave the
	# previous extraction's file in place.
	for stale in ("apple-menu.png", "menu-icon.png", "file-icon.png"):
		try:
			os.remove(os.path.join(out, stale))
		except FileNotFoundError:
			pass
	apple_rows = write_apple_menu(apple_menu, cluts, out, theme_apple, theme_cluts)
	write_theme_art(icons, apple_rows, cluts, out, theme_cluts)
	write_theme_icons(theme_icons, cluts, out, theme_keys, theme_cluts)
	write_file_icon(file_icon, cluts, theme_cluts, out)
	write_theme_cursors(cursors, out)
	write_xcursor_theme(out)
	# Pointers: the arrow family from the theme file, the rest from the System file.
	theme_raw = {k.decode("latin1"): v for k, v in raw_icons.items()}
	pointer_cluts = {}
	for _rid, cols in cluts:
		pointer_cluts.setdefault(len(cols), cols)
	system_raw, system_cluts = pointer_resources(args.system) if args.system else ({}, {})
	write_pointers(theme_raw, pointer_cluts, system_raw, system_cluts, out)
	write_system_sounds(system_raw, out)
	write_theme_fonts(scen_tags, args.system, args.fonts, out)
	sound_set_ids = write_sound_set(theme_fork, out, name) if theme_fork else set()
	if args.dump_icons:
		write_icon_dump(raw_icons, cluts, out)
	# Decode wallpapers, patterns and sounds. The set's own events are left
	# out of the alert sounds.
	font_families, font_files = write_assets(assets, epics, out, sound_set_ids)
	clr = {}
	if theme_fork:
		clr = {res_id: body for rtype, res_id, body in parse_resource_fork(theme_fork)
			if rtype == b"clr#"}
	chrome_keys = write_theme_chrome(name, pxm, assets.get("ppat", []), out,
		theme_cluts or cluts, layo, plut, assets.get("pxm_names", {}), frme, clr)
	if theme_fork and not any(key.startswith("bar-") for key in chrome_keys):
		chrome_keys.update(write_wnd_chrome(theme_fork, out, theme_cluts or cluts))
	if theme_fork and not any(key.startswith("scroll-track-") for key in chrome_keys):
		has_colr = any(rtype == b"Colr"
			for rtype, _rid, _body in parse_resource_fork(theme_fork))
		if has_colr:
			chrome_keys.update(
				write_k2_scrollbars(theme_fork, out, theme_cluts or cluts))
	write_desktop_wallpaper(scen_tags, args.pictures, out)

	if args.list_cluts:
		for res_id, cols in cluts:
			print("clut %d (%d colours):" % (res_id, len(cols)))
			for idx, (r, g, b) in cols:
				print("  %3d: #%02x%02x%02x" % (idx, r, g, b))
		return 0

	# Auto-colour heuristic: pick the first small (8-colour) clut whose
	# first colour is a grey for the window chrome, and the first non-grey
	# clut for the accent.
	auto_accent = None
	auto_highlight = None
	auto_highlight_b = -1
	auto_title_base = None
	auto_title_stripe_light = None
	auto_title_stripe_dark = None
	auto_frame_light = None
	auto_frame_dark = None
	auto_frame_border = None
	auto_frame_face = None
	if args.auto_colours:
		for res_id, cols in cluts:
			if len(cols) != 8:
				continue
			r0, g0, b0 = cols[0][1]
			# A real gray ramp, not a tinted one: entry 0 alone being
			# gray is not enough (a blue ramp starts light gray too and
			# dyes the whole chrome blue).
			if r0 == g0 == b0 and all(v[0] == v[1] == v[2] for _, v in cols):
				# Gray ramp: Platinum window chrome.
				if auto_title_base is None:
					auto_title_base = "%02x%02x%02x" % (r0, g0, b0)
					auto_title_stripe_dark = "%02x%02x%02x" % cols[3][1] if len(cols) > 3 else None
					auto_frame_light = "ffffff"
					auto_frame_dark = "%02x%02x%02x" % cols[2][1] if len(cols) > 2 else None
					auto_frame_border = "%02x%02x%02x" % cols[7][1] if len(cols) > 7 else "000000"
					auto_frame_face = "%02x%02x%02x" % cols[1][1] if len(cols) > 1 else None
			else:
				if auto_highlight is None or (cols[0][1][2] > auto_highlight_b and cols[0][1][2] > cols[0][1][0]):
					# Prefer blue-ish cluts (the default Platinum accent).
					mid = cols[len(cols) // 2][1]
					auto_highlight = "%02x%02x%02x" % mid
					auto_highlight_b = cols[0][1][2]

	scen_name = scen_tags.get("name")
	scen_highlight = None
	if "hcol" in scen_tags:
		r, g, b = scen_tags["hcol"]
		scen_highlight = "%02x%02x%02x" % (r >> 8, g >> 8, b >> 8)

	with open(os.path.join(out, "theme.conf"), "w") as f:
		f.write("name=%s\n" % (name or scen_name or "Mac OS 9 Theme"))
		f.write("source=%s\n" % src)
		# The Appearance panel rebuilds a bundle whose extractor has
		# changed, so an updated ZacOS fills in assets an older one
		# could not decode.
		try:
			with open(os.path.abspath(__file__), "rb") as _self:
				f.write("extractor-sha256=%s\n" % hashlib.sha256(_self.read()).hexdigest())
		except OSError:
			pass
		accent = args.accent or auto_accent
		highlight = args.highlight or scen_highlight or auto_highlight
		pattern = args.pattern
		approx = pattern_average_chrome(out)
		def chrome(key, auto):
			explicit = getattr(args, key.replace("-", "_"), None)
			if explicit:
				return explicit
			return auto or approx.get(key)
		title_base = chrome("title-base", auto_title_base)
		title_stripe_light = chrome("title-stripe-light", auto_title_stripe_light)
		title_stripe_dark = chrome("title-stripe-dark", auto_title_stripe_dark)
		frame_light = chrome("frame-light", auto_frame_light)
		frame_dark = chrome("frame-dark", auto_frame_dark)
		frame_border = chrome("frame-border", auto_frame_border)
		frame_face = chrome("frame-face", auto_frame_face)
		if scen_tags.get("varn"):
			f.write("variant=%s\n" % scen_tags["varn"])
		if scen_tags.get("lgsf"):
			f.write("system-font=%s\n" % scen_tags["lgsf"])
		if scen_tags.get("smsf"):
			f.write("small-system-font=%s\n" % scen_tags["smsf"])
		if scen_tags.get("vfnt"):
			f.write("views-font=%s\n" % scen_tags["vfnt"])
		if "vfsz" in scen_tags:
			f.write("views-font-size=%d\n" % scen_tags["vfsz"])
		if "coll" in scen_tags:
			f.write("double-click-collapse=%d\n" % (1 if scen_tags["coll"] else 0))
		if "smoo" in scen_tags:
			f.write("smooth-fonts=%d\n" % (1 if scen_tags["smoo"] else 0))
		if "smos" in scen_tags:
			f.write("smooth-font-min-size=%d\n" % scen_tags["smos"])
		if font_families:
			f.write("font-families=%s\n" % ",".join(font_families))
		if scen_tags.get("dpnm"):
			f.write("desktop-picture=%s\n" % scen_tags["dpnm"])
		if scen_tags.get("patn"):
			f.write("pattern-name=%s\n" % scen_tags["patn"])
		if scen_tags.get("hcnm"):
			f.write("highlight-name=%s\n" % scen_tags["hcnm"])
		if scen_tags.get("sndt"):
			f.write("sound-set=%s\n" % scen_tags["sndt"])
		if "sbar" in scen_tags:
			f.write("scroll-bar-arrows=%s\n" %
				("double-lower-right" if scen_tags["sbar"] == 1 else "single"))
		if "sbth" in scen_tags:
			f.write("scroll-bar-thumb=%s\n" %
				("proportional" if scen_tags["sbth"] == 1 else "normal"))
		for key in ("window-frame", "window-text", "window-titlebar-light",
				"window-titlebar-dark", "window-dialog-light", "window-dialog-dark"):
			if key in wctb:
				f.write("%s=%s\n" % (key, wctb[key]))
		if accent:
			f.write("accent=%s\n" % accent)
		if highlight:
			f.write("highlight=%s\n" % highlight)
		if pattern:
			f.write("pattern=%s\n" % pattern)
		if title_base:
			f.write("title-base=%s\n" % title_base)
		if title_stripe_light:
			f.write("title-stripe-light=%s\n" % title_stripe_light)
		if title_stripe_dark:
			f.write("title-stripe-dark=%s\n" % title_stripe_dark)
		if frame_light:
			f.write("frame-light=%s\n" % frame_light)
		if frame_dark:
			f.write("frame-dark=%s\n" % frame_dark)
		if frame_border:
			f.write("frame-border=%s\n" % frame_border)
		if frame_face:
			f.write("frame-face=%s\n" % frame_face)
		for key in ("title-text", "title-text-inactive"):
			if chrome_keys.get(key):
				f.write("%s=%s\n" % (key, chrome_keys[key]))
		for key in ("frame-left", "frame-right", "frame-bottom",
				"document-left-cap", "document-right-cap",
				"bar-left", "bar-middle", "bar-right", "bar-span", "bar-title",
				"bar-left-inactive", "bar-middle-inactive", "bar-right-inactive",
				"bar-span-inactive", "bar-dialog-left", "bar-dialog-middle",
				"bar-dialog-right", "bar-dialog-left-inactive",
				"bar-dialog-middle-inactive", "bar-dialog-right-inactive",
				"button-close", "button-close-pressed",
				"button-zoom", "button-zoom-pressed",
				"button-grow", "button-grow-pressed",
				"button-dialog-close", "button-dialog-close-pressed",
				"button-dialog-zoom", "button-dialog-zoom-pressed",
				"button-dialog-grow", "button-dialog-grow-pressed",
				"menu-bar-image",
				"menu-bar",
				"menu-background",
				"button-frame-inset",
				"scroll-arrow-dec", "scroll-arrow-inc"):
			if chrome_keys.get(key):
				f.write("%s=%s\n" % (key, chrome_keys[key]))
		if chrome_keys.get("title-cluster"):
			f.write("title-cluster=%s\n" % chrome_keys["title-cluster"])

	write_theme_pfonts(out, scen_tags, font_files)
	if not args.platinum:
		write_theme_layouts(out, pxm, assets.get("ppat", []), layo, plut,
			assets.get("pxm_names", {}), theme_cluts or cluts, _layout_font_height(out))

	if args.platinum:
		# Last, after the common writer: keep only the identity, the Pewter
		# desktop and the user's own assets. The chrome comes from ZacOS's
		# built-in Platinum; no source file or extractor hash, so the
		# Appearance panel never rebuilds this as an imported theme.
		with open(os.path.join(out, "theme.conf"), "w") as f:
			f.write("name=%s\n" % name)
			f.write("pattern=%s\n" % (args.pattern or "pewter"))
			f.write("background=pattern\n")
			# Keep the faces, so the installer can make the Mac OS 9 system
			# font the program font as well as the interface's .pfonts.
			if scen_tags.get("lgsf"):
				f.write("system-font=%s\n" % scen_tags["lgsf"])
			if scen_tags.get("vfnt"):
				f.write("views-font=%s\n" % scen_tags["vfnt"])
			if "vfsz" in scen_tags:
				f.write("views-font-size=%d\n" % scen_tags["vfsz"])
			if font_families:
				f.write("font-families=%s\n" % ",".join(font_families))

	print("Created theme bundle: " + out)
	print("  icons:    %d" % counts["icons"])
	print("  patterns: %d" % counts["patterns"])
	print("  sounds:   %d" % counts["sounds"])
	if sound_set_ids:
		print("  soundset: %d events" % len(sound_set_ids))
	print("  theme:    %d" % counts["theme"])
	print("  fonts:    %d" % counts["fonts"])
	print("Note: Appearance theme (thme/clut/pltt) resources are saved raw under")
	print("theme/ for analysis; pass --accent/--highlight/--pattern to set")
	print("window chrome colours. Resource-fork assets must be extracted first")
	print("(e.g. with `macunpack` from the macutils package).")
	return 0


if __name__ == "__main__":
	sys.exit(main())
