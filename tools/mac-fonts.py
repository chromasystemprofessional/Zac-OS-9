#!/usr/bin/env python3
"""Read the fonts on a Mac HFS or HFS+ disc into a cache ZacOS can browse.

Font Folio-era Mac CDs keep each Type 1 font in its resource fork as POST
resources: a 2-byte segment tag (0x0100 ASCII, 0x0200 binary, 0x0500 end)
before each part of the font program. Concatenating the parts gives the
font program a Macintosh Type 1 rasterizer expects; wrapping them as PFB
segments gives a file FreeType, Fontconfig and ZacOS can install. OpenType
and TrueType `sfnt` resources, and loose font files in a data fork, are
written as they are.

The disc is read directly rather than through its mount: the kernel's HFS
driver exposes data forks only, and a Mac suitcase's fonts live in the
resource fork. The catalog is read by scanning its leaf nodes, so a scratch
or a bad sector that breaks the leaf chain does not hide the rest of the
disc.

Nothing from Adobe or Apple ships with ZacOS: this only runs on the user's
own disc.

Usage:
    tools/mac-fonts.py --image /dev/sr0 --cache ~/.cache/zacos9/font-case/...
"""

import argparse
import hashlib
import importlib.util
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import macfont


def _load(name, filename):
	"""Load a sibling module whose name is not an identifier (mac-hfs.py)."""
	spec = importlib.util.spec_from_file_location(name, os.path.join(HERE, filename))
	module = importlib.util.module_from_spec(spec)
	spec.loader.exec_module(module)
	return module


mac_hfs = _load("mac_hfs", "mac-hfs.py")


class FontReadError(Exception):
	"""A file or fork that could not be read."""


class SafeStream:
	"""A read-only stream for a disc that may have bad sectors.

	When a read fails, the offending 2048-byte sector is returned as
	zeros and skipped. The catalog scanner can then recover the leaves on
	either side instead of the whole disc failing.
	"""

	SECTOR = 2048
	# A failed read loses the whole request, so keep it small enough that
	# one bad sector does not take a whole catalog node with it.
	CHUNK = 16 * 1024

	def __init__(self, path, errors):
		self._file = open(path, "rb", buffering=0)
		self._errors = errors

	def fileno(self):
		return self._file.fileno()

	def seek(self, offset, whence=0):
		return self._file.seek(offset, whence)

	def tell(self):
		return self._file.tell()

	def close(self):
		self._file.close()

	def read(self, size=-1):
		if size is None or size < 0:
			here = self._file.tell()
			end = os.lseek(self._file.fileno(), 0, os.SEEK_END)
			self._file.seek(here)
			size = max(0, end - here)
		out = bytearray()
		while len(out) < size:
			want = min(size - len(out), self.CHUNK)
			try:
				data = self._file.read(want)
			except OSError:
				data = None
			if data is None:
				at = self._file.tell()
				pad = min(self.SECTOR, size - len(out))
				try:
					self._file.seek(at + pad)
				except OSError:
					pass
				out += b"\0" * pad
				if len(self._errors) < 100:
					self._errors.append(at)
				continue
			if not data:
				out += b"\0" * (size - len(out))
				break
			out += data
		return bytes(out)


def _u16(data, offset):
	return struct.unpack(">H", data[offset:offset + 2])[0]


def _u32(data, offset):
	return struct.unpack(">I", data[offset:offset + 4])[0]


def _u64(data, offset):
	return struct.unpack(">Q", data[offset:offset + 8])[0]


def _extents16(data, offset, count):
	out = []
	for i in range(count):
		start = _u16(data, offset + i * 4)
		blocks = _u16(data, offset + i * 4 + 2)
		if blocks:
			out.append((start, blocks))
	return out


def _extents(data, offset, count):
	out = []
	for i in range(count):
		start = _u32(data, offset + i * 8)
		blocks = _u32(data, offset + i * 8 + 4)
		if blocks:
			out.append((start, blocks))
	return out


def _catalog_records(volume):
	"""Every live catalog record, scanning all leaf nodes.

	The HFS catalog is a B-tree whose leaves are linked. A bad sector in
	one node breaks that link, and a walk from the first leaf then stops
	early. Every leaf node still carries its own records and parent IDs,
	so scanning the fork directly recovers the rest of the disc.
	"""
	catalog = volume.catalog
	if len(catalog) < 512:
		raise FontReadError("the disc has no readable catalog")
	node_size = _u16(catalog, 32)
	if node_size < 512 or node_size % 2 or len(catalog) < node_size:
		raise FontReadError("the disc's catalog node size is invalid")
	plus = isinstance(volume, mac_hfs.HFSPlusVolume)
	records = []
	seen = set()
	for start in range(0, len(catalog) - node_size + 1, node_size):
		node = catalog[start:start + node_size]
		if len(node) != node_size or node[8] != 0xFF:
			continue  # not a leaf
		count = _u16(node, 10)
		if count > (node_size - 14) // 2:
			continue
		for index in range(count):
			offset = _u16(node, node_size - 2 * (index + 1))
			if offset <= 0 or offset >= node_size:
				continue
			try:
				if plus:
					length = _u16(node, offset)
					parent = _u32(node, offset + 2)
					name_length = _u16(node, offset + 6)
					if name_length > 255 or offset + 8 + name_length * 2 > node_size:
						continue
					name = node[offset + 8:offset + 8 + name_length * 2].decode(
						"utf-16-be", "replace")
					record_at = offset + 2 + length
				else:
					length = node[offset]
					parent = _u32(node, offset + 2)
					name_length = node[offset + 6]
					if name_length > 31 or offset + 7 + name_length > node_size:
						continue
					name = node[offset + 7:offset + 7 + name_length].decode(
						"mac_roman", "replace")
					record_at = offset + 1 + length
				if record_at & 1:
					record_at += 1
				if record_at + 2 > node_size:
					continue
				kind = _u16(node, record_at)
				if (plus and kind == 0x0001) or (not plus and kind == 0x0100):
					if record_at + 12 > node_size:
						continue
					entry = {"name": name, "parent": parent, "folder": True,
						"id": _u32(node, record_at + (8 if plus else 6))}
				elif (plus and kind == 0x0002) or (not plus and kind == 0x0200):
					if record_at + (248 if plus else 98) > node_size:
						continue
					if plus:
						entry = {"name": name, "parent": parent, "folder": False,
							"id": _u32(node, record_at + 8),
							"data_size": _u64(node, record_at + 88),
							"rsrc_size": _u64(node, record_at + 168),
							"data_extents": _extents(node, record_at + 104, 8),
							"rsrc_extents": _extents(node, record_at + 184, 8)}
					else:
						entry = {"name": name, "parent": parent, "folder": False,
							"id": _u32(node, record_at + 20),
							"data_size": _u32(node, record_at + 26),
							"rsrc_size": _u32(node, record_at + 36),
							"data_extents": _extents16(node, record_at + 74, 3),
							"rsrc_extents": _extents16(node, record_at + 86, 3)}
				else:
					continue
			except (struct.error, IndexError):
				continue
			key = (entry["parent"], entry["name"], entry["folder"])
			if key not in seen:
				seen.add(key)
				records.append(entry)
	return records


def _mac_path(entry, folders):
	parts = [entry["name"]]
	parent = entry["parent"]
	seen = set()
	while parent not in (1, 2) and parent in folders and parent not in seen:
		seen.add(parent)
		folder = folders[parent]
		parts.append(folder["name"])
		parent = folder["parent"]
	if parent not in (1, 2) and parent not in folders:
		parts.append("#%d" % parent)
	return "/".join(reversed(parts))


def _parse_ps_string(text, key):
	match = re.search(r"/%s\s+(?:/([^\s/\[\]{}()<>]+)|\(((?:\\.|[^)])*)\))" % key, text)
	if not match:
		return ""
	value = match.group(1) if match.group(1) is not None else match.group(2)
	value = value.replace(r"\(", "(").replace(r"\)", ")").replace(r"\\", "\\")
	return value.strip()


def _pretty_style(style):
	"""BlackItalic -> Black Italic, PhoneticIPA -> Phonetic IPA."""
	style = re.sub(r"(?<=[a-z])(?=[A-Z])", " ", style)
	style = re.sub(r"(?<=[A-Za-z])(?=[0-9])", " ", style)
	return " ".join(style.split())


def _type1_names(header, fallback):
	text = header.decode("latin-1", "replace")
	family = _parse_ps_string(text, "FamilyName")
	full = _parse_ps_string(text, "FullName")
	font_name = _parse_ps_string(text, "FontName")
	weight = _parse_ps_string(text, "Weight")
	angle = re.search(r"/ItalicAngle\s+(-?[0-9.]+)", text)
	italic = bool(angle and float(angle.group(1)) != 0)
	if weight.lower() in ("italic", "oblique"):
		italic = True
		weight = "Regular"
	style = _pretty_style(weight) if weight else ""
	if italic:
		style = "Italic" if style in ("", "Regular", "Roman", "Book", "Normal") else style + " Italic"
	elif style.lower() in ("roman", "book", "normal", ""):
		style = "Regular"
	if not family:
		if full:
			family = re.sub(
				r"\s+(Regular|Normal|Roman|Book|Bold|Italic|Oblique|Light|Medium|Black|"
				r"Semibold|Demi|Heavy|Thin|Ultra|Condensed|Extended)\b.*$", "", full,
				flags=re.IGNORECASE).strip()
		if not family and "-" in font_name:
			family, style_part = font_name.split("-", 1)
			if not style:
				style = _pretty_style(style_part)
		if not family:
			family = fallback
	if not family:
		family = fallback
	if not style:
		style = "Regular"
	if not full:
		full = (family + " " + style).strip()
	return family, style, full


def _pfb_segment(kind, data):
	return bytes((0x80, kind)) + struct.pack("<I", len(data)) + data


def _pfb_from_posts(posts):
	"""Rebuild a PFB from a suitcase's POST resources.

	The Mac segments are tagged 0x0100 (ASCII), 0x0200 (binary eexec) and
	0x0500 (end), but carry no lengths: each resource's own length does
	that. The first ASCII run is the clear-text dictionary, the binary run
	is the encrypted program, and the final ASCII run is the trailer.
	"""
	header = bytearray()
	binary = bytearray()
	trailer = bytearray()
	in_binary = False
	in_trailer = False
	for resource_id in sorted(posts):
		body = posts[resource_id][1]
		if len(body) < 2:
			# An empty resource in the middle of a font program adds
			# nothing; a scratched disc often has a run of them.
			continue
		kind = _u16(body, 0)
		data = body[2:]
		if kind == 0x0100:
			if in_binary:
				in_trailer = True
			(trailer if in_trailer else header).extend(data)
		elif kind == 0x0200:
			if in_trailer:
				raise FontReadError("POST segments are out of order")
			in_binary = True
			binary.extend(data)
		elif kind == 0x0500:
			break
		else:
			raise FontReadError("unknown POST segment 0x%04x" % kind)
	if not header.startswith(b"%!PS"):
		raise FontReadError("the POST resources are not a Type 1 font")
	if not binary:
		raise FontReadError("the Type 1 font has no encrypted program")
	if not trailer.strip():
		trailer.extend(b"0" * 512 + b"\rcleartomark\r")
	if not header.endswith(b"\n") and not header.endswith(b"\r"):
		header.extend(b"\r")
	out = _pfb_segment(1, bytes(header))
	out += _pfb_segment(2, bytes(binary))
	out += _pfb_segment(1, bytes(trailer))
	out += b"\x80\x03"
	return bytes(out)


def _sfnt_format(data):
	if len(data) < 4:
		return ""
	if data[:4] == b"OTTO":
		return "OpenType"
	if data[:4] in (b"\x00\x01\x00\x00", b"true", b"ttcf"):
		return "TrueType"
	return ""


def _type1_data_format(data):
	if data.startswith(b"\x80\x01"):
		return "Type 1"
	if data.startswith(b"%!PS-AdobeFont") or data.startswith(b"%!PS-Resource-Font"):
		return "Type 1"
	return ""


def _safe_stem(text):
	stem = "".join(c if c.isalnum() or c in "-_ " else "_" for c in text)
	stem = "_".join(stem.split())
	return stem or "Font"


def _unique_name(stem, suffix, taken):
	name = stem + suffix
	number = 2
	while name.casefold() in taken:
		name = "%s-%d%s" % (stem, number, suffix)
		number += 1
	taken.add(name.casefold())
	return name


def _fontconfig_names(paths):
	"""{path: (family, style, fullname)} from one fc-scan, when available."""
	out = {}
	if not paths or not shutil.which("fc-scan"):
		return out
	for start in range(0, len(paths), 200):
		chunk = paths[start:start + 200]
		try:
			result = subprocess.run(
				["fc-scan", "--format", "%{file}\t%{family}\t%{style}\t%{fullname}\n"] + chunk,
				capture_output=True, text=True, timeout=180)
		except (OSError, subprocess.SubprocessError):
			continue
		for line in result.stdout.splitlines():
			parts = line.split("\t", 3)
			if len(parts) != 4 or not parts[0]:
				continue
			family = parts[1].split(",")[0].strip()
			style = parts[2].split(",")[0].strip()
			if family:
				out[os.path.abspath(parts[0])] = (family, style, parts[3].strip())
	return out


def _copy_disc(image, destination, errors, progress):
	"""Read a block device once, sequentially, into a cache image.

	Random reads of two thousand resource forks make an optical drive
	seek constantly, and a bad sector costs its retry time every time it
	is crossed. One sequential pass, with bad sectors zeroed, gives the
	rest of the work a local file and leaves the drive alone.
	"""
	source = SafeStream(image, errors)
	try:
		total = mac_hfs.stream_size(source)
		if not total:
			raise FontReadError("the disc's size could not be read")
		done = 0
		reported = -1
		with open(destination, "wb") as out:
			while done < total:
				chunk = source.read(min(1 << 20, total - done))
				out.write(chunk)
				done += len(chunk)
				if progress:
					step = done * 20 // total
					if step != reported:
						reported = step
						print("progress %d %d" % (done, total), file=sys.stderr, flush=True)
	finally:
		source.close()


def _write_manifest(cache, manifest):
	path = os.path.join(cache, "manifest.json")
	temporary = path + ".new"
	with open(temporary, "w") as stream:
		json.dump(manifest, stream, indent=1, ensure_ascii=False)
		stream.write("\n")
	os.replace(temporary, path)
	return path


def read_fonts(image, cache, progress=True):
	"""Read `image` and write its fonts and manifest under `cache`."""
	source_image = image
	read_errors = []
	os.makedirs(cache, exist_ok=True)
	try:
		os.remove(os.path.join(cache, "manifest.json"))
	except OSError:
		pass
	temporary = None
	if stat.S_ISBLK(os.stat(image).st_mode):
		# A drive, not a file: rip it once rather than seeking all over it.
		temporary = os.path.join(cache, "disc.img")
		try:
			os.remove(temporary)
		except OSError:
			pass
		_copy_disc(image, temporary, read_errors, progress)
		image = temporary
	stream = SafeStream(image, read_errors)
	volume = mac_hfs.open_volume(stream)
	records = _catalog_records(volume)
	folders = {entry["id"]: entry for entry in records if entry["folder"]}
	root = folders.get(2)
	volume_name = root["name"] if root and root["parent"] == 1 else os.path.basename(image)
	files = sorted((entry for entry in records if not entry["folder"]),
		key=lambda entry: _mac_path(entry, folders).casefold())
	# A rescan starts clean: stale files from an older disc must not look
	# like part of this one.
	fonts_dir = os.path.join(cache, "fonts")
	shutil.rmtree(fonts_dir, ignore_errors=True)
	os.makedirs(fonts_dir)

	fonts = []
	bitmap_files = 0
	seen_blobs = set()
	unreadable = []
	written = []

	def keep(blob, family, style, full, source, fmt, suffix):
		digest = hashlib.sha256(blob).digest()
		if digest in seen_blobs:
			return
		seen_blobs.add(digest)
		temp = "tmp-%s%s" % (digest.hex()[:16], suffix)
		path = os.path.join(cache, "fonts", temp)
		with open(path, "wb") as stream:
			stream.write(blob)
		fonts.append({
			"family": family,
			"style": style,
			"fullname": full,
			"source": source,
			"format": fmt,
			"file": temp,
			"bytes": len(blob),
			"index": 0,
			"installable": True,
		})
		written.append(path)

	for number, entry in enumerate(files, 1):
		if progress and (number == 1 or number % 20 == 0 or number == len(files)):
			print("progress %d %d" % (number, len(files)), file=sys.stderr, flush=True)
		source = _mac_path(entry, folders)
		resource_fork = b""
		data_fork = b""
		font_suffix = os.path.splitext(entry["name"])[1].lower()
		try:
			if entry.get("rsrc_size"):
				resource_fork = volume.fork(entry, resource=True)
			# Loose font files (a Windows folder on a hybrid disc) live in
			# the data fork; system files do too, and are not worth a read.
			if entry.get("data_size") and entry["data_size"] <= 32 * 1024 * 1024 and \
					font_suffix in (".ttf", ".otf", ".ttc", ".otc", ".pfb", ".pfa"):
				data_fork = volume.fork(entry, resource=False)
		except Exception as error:  # a bad sector, a truncated fork
			if entry.get("rsrc_size") > 64:
				unreadable.append("%s (%s)" % (source, error))
			continue
		resources = {}
		if resource_fork:
			try:
				resources = macfont.resources(resource_fork)
			except Exception as error:
				# A file that is not a resource fork is not a font; only a
				# font-shaped fork whose map is broken is worth reporting.
				if entry.get("rsrc_size", 0) > 64 and (
						b"POST" in resource_fork or b"FOND" in resource_fork or
						b"sfnt" in resource_fork):
					unreadable.append("%s (resource map: %s)" % (source, error))
		posts = resources.get("POST")
		sfnt_resources = resources.get("sfnt") or resources.get("true")
		added = False
		if posts:
			try:
				blob = _pfb_from_posts(posts)
				header_length = _u32(blob, 2)
				header = blob[6:6 + header_length]
				family, style, full = _type1_names(header, entry["name"])
				keep(blob, family, style, full, source, "Type 1", ".pfb")
				added = True
			except (FontReadError, struct.error) as error:
				unreadable.append("%s (%s)" % (source, error))
		if sfnt_resources and not added:
			for resource_id in sorted(sfnt_resources):
				body = sfnt_resources[resource_id][1]
				try:
					blob = macfont.sanitize_sfnt(body)
					family, style = macfont.parse_sfnt_names(blob)
				except (ValueError, struct.error):
					continue
				suffix = ".otf" if blob[:4] == b"OTTO" else ".ttf"
				keep(blob, family, style, family + " " + style, source,
					_sfnt_format(blob), suffix)
				added = True
		if not added and data_fork:
			fmt = _sfnt_format(data_fork)
			if fmt:
				try:
					family, style = macfont.parse_sfnt_names(data_fork)
					suffix = ".otf" if data_fork[:4] == b"OTTO" else ".ttf"
					keep(data_fork, family, style, family + " " + style, source, fmt, suffix)
					added = True
				except (ValueError, struct.error):
					pass
			else:
				fmt = _type1_data_format(data_fork)
				if fmt:
					family, style, full = _type1_names(data_fork[:8192], entry["name"])
					keep(data_fork, family, style, full, source, fmt,
						".pfb" if data_fork.startswith(b"\x80\x01") else ".pfa")
					added = True
		if not added and not posts and not sfnt_resources and resources and (
				resources.get("FOND") or resources.get("NFNT") or resources.get("FONT")):
			# A Mac bitmap-only suitcase (FOND/NFNT): readable by Classic,
			# but it has no scalable outlines to install. Its FOND names
			# are strike names, not family names, so only count the file.
			bitmap_files += 1

	# Fontconfig knows the names better than a quick dictionary scan
	# (some Type 1 fonts carry only a FontName): ask it once, in batches.
	refined = _fontconfig_names(written)
	for font in fonts:
		path = os.path.join(cache, "fonts", font["file"])
		names = refined.get(os.path.abspath(path))
		if names:
			family, style, full = names
			if family:
				font["family"] = family
			if style:
				font["style"] = style
			if full:
				font["fullname"] = full
	# The same face can sit in two folders on a collection disc; one copy
	# is enough to offer. Keep the first (the letter folders sort before
	# the "~" ones), then name each file the way a person would expect.
	unique = []
	seen_faces = set()
	for font in fonts:
		face = (font["family"].casefold(), font["style"].casefold())
		if face in seen_faces:
			continue
		seen_faces.add(face)
		unique.append(font)
	fonts = unique
	final_taken = set()
	for font in sorted(fonts, key=lambda item: (item["family"].casefold(), item["style"].casefold())):
		if not font["file"]:
			continue
		temp = os.path.join(cache, "fonts", font["file"])
		suffix = os.path.splitext(font["file"])[1]
		stem = _safe_stem(font["family"])
		if font["style"].casefold() not in ("regular", "normal", "roman", "book", ""):
			stem += "-" + _safe_stem(font["style"])
		name = _unique_name(stem, suffix, final_taken)
		final = os.path.join(cache, "fonts", name)
		if os.path.abspath(temp) != os.path.abspath(final):
			os.replace(temp, final)
		font["file"] = name
	kept = {font["file"] for font in fonts}
	for name in os.listdir(fonts_dir):
		if name not in kept:
			os.remove(os.path.join(fonts_dir, name))

	fonts.sort(key=lambda item: (item["family"].casefold(), item["style"].casefold(),
		item["fullname"].casefold()))
	manifest = {
		"version": 1,
		"image": os.path.abspath(source_image),
		"volume": volume_name,
		"created": int(time.time()),
		"total_files": len(files),
		"font_count": len(fonts),
		"family_count": len({font["family"] for font in fonts}),
		"bitmap_count": bitmap_files,
		"unreadable_count": len(unreadable),
		"unreadable": unreadable[:50],
		"read_error_count": len(read_errors),
		"read_errors": read_errors[:50],
		"fonts": fonts,
	}
	path = _write_manifest(cache, manifest)
	stream.close()
	if temporary:
		try:
			os.remove(temporary)
		except OSError:
			pass
	return manifest, path


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--image", required=True, help="the HFS/HFS+ disc or image")
	parser.add_argument("--cache", required=True, help="where to write fonts and manifest.json")
	parser.add_argument("--quiet", action="store_true", help="no progress on stderr")
	args = parser.parse_args()
	try:
		manifest, path = read_fonts(args.image, args.cache, progress=not args.quiet)
	except mac_hfs.MacVolumeError as error:
		print("mac-fonts: " + str(error), file=sys.stderr)
		return 2
	except (OSError, FontReadError) as error:
		print("mac-fonts: " + str(error), file=sys.stderr)
		return 2
	print(json.dumps({
		"manifest": path,
		"volume": manifest["volume"],
		"fonts": manifest["font_count"],
		"families": manifest["family_count"],
		"bitmap": manifest["bitmap_count"],
		"unreadable": manifest["unreadable_count"],
	}, ensure_ascii=False))
	return 0


if __name__ == "__main__":
	sys.exit(main())
