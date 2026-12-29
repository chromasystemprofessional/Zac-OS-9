#!/usr/bin/env python3
"""Copy a Mac OS 9 folder, with both forks, out of an HFS or HFS+ image.

Old Dog keeps the user's Mac OS 9 install on an HFS or HFS+ disk image. The
kernel's HFS driver exposes only the data fork (resource forks disappeared
from Linux's HFS driver long ago), so a mounted copy loses the System file's
Apple menu icon, fonts and other resources. Read the image directly instead.

The reader is intentionally small: one volume (raw or in an Apple partition
map), the catalog and extents-overflow B-trees, and the file forks. It never
writes to the image.
"""

import argparse
import json
import os
import struct
import sys

BLOCK = 512


class MacVolumeError(Exception):
	"""A disk image that could not be read as an HFS volume."""


def _u16(data, offset):
	return struct.unpack(">H", data[offset:offset + 2])[0]


def _u32(data, offset):
	return struct.unpack(">I", data[offset:offset + 4])[0]


def _u64(data, offset):
	return struct.unpack(">Q", data[offset:offset + 8])[0]


def _extents(data, offset, count):
	"""HFS+ fork extents: a 32-bit start block and block count."""
	out = []
	for i in range(count):
		start = _u32(data, offset + i * 8)
		blocks = _u32(data, offset + i * 8 + 4)
		if blocks:
			out.append((start, blocks))
	return out


def _extents16(data, offset, count):
	"""Classic HFS fork extents: a 16-bit start block and block count."""
	out = []
	for i in range(count):
		start = _u16(data, offset + i * 4)
		blocks = _u16(data, offset + i * 4 + 2)
		if blocks:
			out.append((start, blocks))
	return out


def _stream_size(stream):
	"""The stream's size; a block device reports 0 in stat, so ask it."""
	size = os.fstat(stream.fileno()).st_size
	if size:
		return size
	position = stream.tell()
	try:
		end = os.lseek(stream.fileno(), 0, os.SEEK_END)
	except OSError:
		end = 0
	if not end:
		# BLKGETSIZE64, which a CD/DVD drive answers even where lseek fails.
		try:
			import fcntl
			raw = fcntl.ioctl(stream.fileno(), 0x80081272, b"\0" * 8)
			end = struct.unpack("Q", raw)[0]
		except (OSError, ImportError, struct.error):
			end = 0
	stream.seek(position)
	return end


def stream_size(stream):
	"""The size of an open image or block-device stream."""
	return _stream_size(stream)


def _safe_name(name):
	# Classic Mac names may contain a slash; the Finder and Linux's HFS
	# driver show it as a colon. Use the same name in the copy.
	name = name.replace("/", ":")
	if not name or name in (".", "..") or "\0" in name:
		raise MacVolumeError("unsafe Mac file name: " + repr(name))
	return name


class _Volume:
	"""Common B-tree walking and file copying for HFS and HFS+."""

	def __init__(self, stream, base):
		self.stream = stream
		self.base = base
		self.image_size = _stream_size(stream)
		self.children = {}
		if not hasattr(self, "overflows"):
			self.overflows = {}
		self._read_tree()

	def _read(self, offset, size):
		self.stream.seek(self.base + offset)
		data = self.stream.read(size)
		if len(data) != size:
			raise MacVolumeError("truncated disk image")
		return data

	def _fork(self, extents, size):
		if size <= 0:
			return b""
		if size > self.image_size:
			raise MacVolumeError("fork is larger than the disk image")
		out = bytearray()
		remaining = size
		for start, blocks in extents:
			if remaining <= 0:
				break
			take = min(blocks * self.block_size, remaining)
			out += self._read(self.blocks_start + start * self.block_size, take)
			remaining -= take
		if remaining:
			raise MacVolumeError("fork extents end before its size")
		return bytes(out)

	def _btree_records(self, tree, node_size, first_leaf):
		"""Yield (node, record_offset) for every leaf record."""
		seen = set()
		node_number = first_leaf
		while node_number and node_number not in seen:
			seen.add(node_number)
			node = tree[node_number * node_size:(node_number + 1) * node_size]
			if len(node) != node_size or node[8] != 0xFF:
				break
			count = _u16(node, 10)
			if count > (node_size - 14) // 2:
				raise MacVolumeError("invalid B-tree record count")
			table = node_size - 2 * count
			for index in range(count):
				offset = _u16(node, node_size - 2 * (index + 1))
				if offset < 14 or offset >= table:
					raise MacVolumeError("invalid B-tree record offset")
				yield node, offset
			node_number = _u32(node, 0)

		# A catalog last written by the emulator can have a stale forward
		# leaf link, hiding whole folders even though their records are in
		# the tree.  Visit the remaining leaf nodes directly so a folder
		# whose link was lost still lists its children.
		for node_number in range(len(tree) // node_size):
			if node_number in seen:
				continue
			node = tree[node_number * node_size:(node_number + 1) * node_size]
			if len(node) != node_size or node[8] != 0xFF:
				continue
			count = _u16(node, 10)
			if count > (node_size - 14) // 2:
				continue
			table = node_size - 2 * count
			for index in range(count):
				offset = _u16(node, node_size - 2 * (index + 1))
				if offset < 14 or offset >= table:
					continue
				yield node, offset

	def _folder(self, parent, name):
		for entry in self.children.get(parent, []):
			if entry["name"].casefold() == name.casefold() and entry["folder"]:
				return entry
		return None

	def _file(self, folder_id, name):
		for entry in self.children.get(folder_id, []):
			if entry["name"].casefold() == name.casefold() and not entry["folder"]:
				return entry
		return None

	def find_folder(self, path):
		parent = 2
		for part in [part for part in path.split("/") if part]:
			entry = self._folder(parent, part)
			if entry is None:
				raise MacVolumeError("no folder " + repr(part) + " in " + repr(path))
			parent = entry["id"]
		return parent

	def find_entry(self, path):
		"""The catalog entry (file or folder) at a slash-separated path."""
		parts = [part for part in path.split("/") if part]
		if not parts:
			raise MacVolumeError("empty path")
		parent = 2
		for part in parts[:-1]:
			entry = self._folder(parent, part)
			if entry is None:
				raise MacVolumeError("no folder " + repr(part) + " in " + repr(path))
			parent = entry["id"]
		for entry in self.children.get(parent, []):
			if entry["name"].casefold() == parts[-1].casefold():
				return entry
		raise MacVolumeError("no file or folder " + repr(parts[-1]) + " in " + repr(path))

	def copy_tree(self, source, destination, merge=False):
		root = self.find_folder(source)
		self._copy_folder(root, destination, merge, set())

	def copy_entry(self, source, destination, merge=False):
		"""Copy one catalog entry (file or folder) into destination."""
		entry = self.find_entry(source)
		name = _safe_name(entry["name"])
		if name in (".rsrc", ".finf", ".DS_Store"):
			raise MacVolumeError("unsafe Mac file name: " + repr(entry["name"]))
		if entry["folder"]:
			self._copy_folder(entry["id"], os.path.join(destination, name), merge, set())
		else:
			self._copy_file(entry, destination, name, merge)

	def _entry_size(self, entry, seen=None, depth=0):
		if not entry["folder"]:
			return entry.get("data_size", 0) + entry.get("rsrc_size", 0)
		if depth >= 100:
			return 0
		seen = set() if seen is None else seen
		if entry["id"] in seen:
			return 0
		seen.add(entry["id"])
		total = 0
		for child in self.children.get(entry["id"], []):
			total += self._entry_size(child, seen, depth + 1)
		seen.remove(entry["id"])
		return total

	def copy_siblings(self, source, destination, merge=False, max_bytes=64 * 1024 * 1024,
			volume_install=False):
		"""Copy the named entry and the support files in its folder.

		An old Mac app such as The Print Shop keeps its data files beside the
		application and looks for them on the same disk. Copy the contents of
		the entry's folder, keeping the named entry even if the folder has
		more than max_bytes of other files.

		For a volume install, a disc with a large companion data folder
		(TIME Almanac's TIME folder, for example) keeps that data on the disc,
		so only the application itself is extracted. The desktop database,
		Finder Desktop files and other APPL applications are never support
		files.
		"""
		entry = self.find_entry(source)
		parent = entry.get("parent", 2)
		entries = sorted(self.children.get(parent, []),
				key=lambda item: item["name"].casefold())
		if volume_install and parent == 2 and any(
				item["folder"] and item is not entry and
				self._entry_size(item) > max_bytes for item in entries):
			ordered = [entry]
		else:
			ordered = [entry] + [item for item in entries if item is not entry]
		standard = {
			"Desktop", "Desktop Folder", "Desktop DB", "Desktop DF",
			"DesktopPrinters DB", "Icon\r", "OpenFolderListDF",
			"OpenFolderListDF\r", "SpaceSaver Temporary Items",
			"Temporary Items", "Trash",
		}
		used = 0
		for item in ordered:
			name = _safe_name(item["name"])
			if name in (".rsrc", ".finf", ".DS_Store"):
				continue
			if item is not entry:
				if name in standard:
					continue
				if not item["folder"] and item.get("finfo", b"")[:4] == b"APPL":
					continue
				size = self._entry_size(item)
				if used + size > max_bytes:
					continue
				used += size
			if item["folder"]:
				self._copy_folder(item["id"], os.path.join(destination, name), merge, set())
			else:
				self._copy_file(item, destination, name, merge)

	def applications(self, max_depth=8):
		"""The volume's classic Mac APPL files, as a list for --list-apps."""
		found = []
		seen = set()

		def walk(folder_id, prefix, depth):
			if folder_id in seen or depth > max_depth:
				return
			seen.add(folder_id)
			for entry in sorted(self.children.get(folder_id, []),
					key=lambda item: item["name"].casefold()):
				name = entry["name"]
				path = prefix + "/" + name if prefix else name
				if entry["folder"]:
					walk(entry["id"], path, depth + 1)
				elif entry.get("finfo", b"")[:4] == b"APPL":
					found.append({
						"path": path,
						"name": name,
						"type": "APPL",
						"creator": entry["finfo"][4:8].decode("mac_roman", "replace"),
						"size": self._entry_size(entry),
					})
			seen.remove(folder_id)

		walk(2, "", 0)
		return found

	def _copy_file(self, entry, destination, name, merge):
		os.makedirs(destination, exist_ok=True)
		target = os.path.join(destination, name)
		if not merge or not os.path.exists(target):
			with open(target, "wb") as stream:
				stream.write(self.fork(entry, resource=False))
		resource = self.fork(entry, resource=True)
		if resource:
			forks = os.path.join(destination, ".rsrc")
			os.makedirs(forks, exist_ok=True)
			with open(os.path.join(forks, name), "wb") as stream:
				stream.write(resource)
		finfo = entry.get("finfo")
		if finfo:
			info = os.path.join(destination, ".finf")
			os.makedirs(info, exist_ok=True)
			with open(os.path.join(info, name), "wb") as stream:
				stream.write(finfo)

	def _copy_folder(self, folder_id, destination, merge, seen):
		if folder_id in seen:
			raise MacVolumeError("folder loop in the catalog")
		if len(seen) >= 100:
			raise MacVolumeError("folder nesting is too deep")
		seen.add(folder_id)
		os.makedirs(destination, exist_ok=True)
		for entry in sorted(self.children.get(folder_id, []),
				key=lambda item: item["name"].casefold()):
			name = _safe_name(entry["name"])
			if name in (".rsrc", ".finf", ".DS_Store"):
				continue
			if entry["folder"]:
				self._copy_folder(entry["id"], os.path.join(destination, name), merge, seen)
			else:
				self._copy_file(entry, destination, name, merge)
		seen.remove(folder_id)


class HFSVolume(_Volume):
	"""Classic HFS (the format Old Dog's blank 2 GB disk usually becomes)."""

	def __init__(self, stream, base):
		self.stream = stream
		self.base = base
		self.image_size = _stream_size(stream)
		self.stream.seek(base + 1024)
		mdb = self.stream.read(162)
		if len(mdb) != 162 or mdb[:2] != b"BD":
			raise MacVolumeError("not an HFS volume")
		self.block_size = _u32(mdb, 20)
		self.blocks_start = _u16(mdb, 28) * BLOCK
		if self.block_size < BLOCK or self.block_size % BLOCK:
			raise MacVolumeError("invalid HFS allocation block size")
		catalog_size = _u32(mdb, 146)
		extents_size = _u32(mdb, 130)
		# The extents overflow B-tree must be read before the catalog,
		# because a catalog larger than its three MDB extents continues
		# in the overflow tree.
		self.overflows = {}
		self.extents = self._fork(_extents16(mdb, 134, 3), extents_size)
		self._read_extents_tree()
		catalog_extents = list(_extents16(mdb, 150, 3))
		for _start, more in sorted(self.overflows.get((0, 4), [])):
			catalog_extents.extend(more)
		self.catalog = self._fork(catalog_extents, catalog_size)
		super().__init__(stream, base)

	def _read_extents_tree(self):
		if not self.extents:
			return
		node_size = _u16(self.extents, 32)
		first_leaf = _u32(self.extents, 24)
		if node_size < 512 or node_size % 2:
			return
		for node, offset in self._btree_records(self.extents, node_size, first_leaf):
			length = node[offset]
			# HFS extents keys are seven bytes: fork type, file ID
			# and the first logical block in the overflow fork.
			if length < 7 or offset + 1 + length > node_size:
				continue
			file_id = _u32(node, offset + 2)
			record = offset + 1 + length
			if record & 1:
				record += 1
			self.overflows.setdefault((node[offset + 1], file_id), []).append(
				(_u16(node, offset + 6), _extents16(node, record, 3)))

	def _read_tree(self):
		if len(self.catalog) < 512:
			raise MacVolumeError("missing HFS catalog")
		node_size = _u16(self.catalog, 32)
		first_leaf = _u32(self.catalog, 24)
		if node_size < 512 or node_size % 2 or len(self.catalog) < node_size:
			raise MacVolumeError("invalid HFS catalog node size")
		for node, offset in self._btree_records(self.catalog, node_size, first_leaf):
			length = node[offset]
			if length < 7 or offset + 1 + length > node_size:
				continue
			parent = _u32(node, offset + 2)
			name_length = node[offset + 6]
			if name_length > 31 or offset + 7 + name_length > node_size:
				continue
			name = node[offset + 7:offset + 7 + name_length].decode("mac_roman")
			record = offset + 1 + length
			if record & 1:
				record += 1
			if record + 2 > node_size:
				continue
			kind = _u16(node, record)
			if kind == 0x0100 and record + 10 <= node_size:
				self.children.setdefault(parent, []).append({
					"name": name, "folder": True,
					"id": _u32(node, record + 6), "parent": parent})
			elif kind == 0x0200 and record + 98 <= node_size:
				self.children.setdefault(parent, []).append({
					"name": name, "folder": False,
					"id": _u32(node, record + 20),
					"parent": parent,
					"data_size": _u32(node, record + 26),
					"rsrc_size": _u32(node, record + 36),
					"data_extents": _extents16(node, record + 74, 3),
					"rsrc_extents": _extents16(node, record + 86, 3),
					"finfo": bytes(node[record + 4:record + 20]) + bytes(16)})

	def fork(self, entry, resource):
		if resource:
			extents = list(entry["rsrc_extents"])
			size = entry["rsrc_size"]
			kind = 0xFF
		else:
			extents = list(entry["data_extents"])
			size = entry["data_size"]
			kind = 0
		extra = self.overflows.get((kind, entry["id"]), [])
		# The catalog holds the first extents; the overflow records follow
		# in logical-block order, which need not match physical order.
		for _start, more in sorted(extra):
			extents.extend(more)
		return self._fork(extents, size)


class HFSPlusVolume(_Volume):
	"""HFS+ and HFSX, which Mac OS 9 can also start from."""

	def __init__(self, stream, base):
		self.stream = stream
		self.base = base
		self.image_size = _stream_size(stream)
		self.stream.seek(base + 1024)
		header = self.stream.read(512)
		if len(header) != 512 or header[:2] not in (b"H+", b"HX"):
			raise MacVolumeError("not an HFS+ volume")
		self.block_size = _u32(header, 40)
		self.blocks_start = 0
		if self.block_size < BLOCK or self.block_size % BLOCK:
			raise MacVolumeError("invalid HFS+ allocation block size")
		catalog_size, catalog_extents = self._fork_descriptor(header, 272)
		extents_size, extents_extents = self._fork_descriptor(header, 192)
		self.overflows = {}
		self.extents = self._fork(extents_extents, extents_size)
		self._read_extents_tree()
		for _start, more in sorted(self.overflows.get((0, 4), [])):
			catalog_extents.extend(more)
		self.catalog = self._fork(catalog_extents, catalog_size)
		super().__init__(stream, base)

	@staticmethod
	def _fork_descriptor(header, offset):
		descriptor = header[offset:offset + 80]
		return _u64(descriptor, 0), _extents(descriptor, 16, 8)

	def _read_extents_tree(self):
		if not self.extents:
			return
		node_size = _u16(self.extents, 32)
		first_leaf = _u32(self.extents, 24)
		if node_size < 512 or node_size % 2:
			return
		for node, offset in self._btree_records(self.extents, node_size, first_leaf):
			length = _u16(node, offset)
			if length < 10 or offset + 2 + length > node_size:
				continue
			file_id = _u32(node, offset + 4)
			record = offset + 2 + length
			if record & 1:
				record += 1
			self.overflows.setdefault((node[offset + 2], file_id), []).append(
				(_u32(node, offset + 8), _extents(node, record, 8)))

	def _read_tree(self):
		if len(self.catalog) < 512:
			raise MacVolumeError("missing HFS+ catalog")
		node_size = _u16(self.catalog, 32)
		first_leaf = _u32(self.catalog, 24)
		if node_size < 512 or node_size % 2 or len(self.catalog) < node_size:
			raise MacVolumeError("invalid HFS+ catalog node size")
		for node, offset in self._btree_records(self.catalog, node_size, first_leaf):
			if offset + 8 > node_size:
				continue
			length = _u16(node, offset)
			parent = _u32(node, offset + 2)
			name_length = _u16(node, offset + 6)
			if name_length > 255 or offset + 8 + name_length * 2 > node_size:
				continue
			name = node[offset + 8:offset + 8 + name_length * 2].decode("utf-16-be")
			record = offset + 2 + length
			if record & 1:
				record += 1
			if record + 2 > node_size:
				continue
			kind = _u16(node, record)
			if kind == 0x0001 and record + 12 <= node_size:
				self.children.setdefault(parent, []).append({
					"name": name, "folder": True,
					"id": _u32(node, record + 8), "parent": parent})
			elif kind == 0x0002 and record + 248 <= node_size:
				self.children.setdefault(parent, []).append({
					"name": name, "folder": False,
					"id": _u32(node, record + 8),
					"parent": parent,
					"data_size": _u64(node, record + 88),
					"rsrc_size": _u64(node, record + 168),
					"data_extents": _extents(node, record + 104, 8),
					"rsrc_extents": _extents(node, record + 184, 8),
					"finfo": bytes(node[record + 48:record + 80])})

	def fork(self, entry, resource):
		if resource:
			extents = list(entry["rsrc_extents"])
			size = entry["rsrc_size"]
			kind = 0xFF
		else:
			extents = list(entry["data_extents"])
			size = entry["data_size"]
			kind = 0
		extra = self.overflows.get((kind, entry["id"]), [])
		# As for HFS: append overflow extents by their key's logical block,
		# not by where they happen to sit on the volume.
		for _start, more in sorted(extra):
			extents.extend(more)
		return self._fork(extents, size)


def _volume_at(stream, base):
	"""Open the volume whose master directory block starts at `base`."""
	stream.seek(base + 1024)
	header = stream.read(162)
	if len(header) < 162:
		return None
	if header[:2] == b"BD":
		# HFS+ volumes are sometimes wrapped in a small HFS volume so
		# older Macs can start from them; read the embedded volume.
		if _u16(header, 124) == 0x482B:
			block_size = _u32(header, 20)
			if block_size >= BLOCK:
				start = _u16(header, 126)
				embedded = (_u16(header, 28) + start * (block_size // BLOCK)) * BLOCK
				stream.seek(embedded + 1024)
				if stream.read(2) in (b"H+", b"HX"):
					return HFSPlusVolume(stream, embedded)
		return HFSVolume(stream, base)
	if header[:2] in (b"H+", b"HX"):
		return HFSPlusVolume(stream, base)
	return None


def open_volume(path):
	"""Return an HFS or HFS+ volume reader for `path`.

	`path` may also be an open binary stream (a reader that survives bad
	sectors, say); the caller keeps ownership of it then.
	"""
	owns_stream = not hasattr(path, "read")
	if owns_stream:
		try:
			stream = open(path, "rb")
		except OSError as error:
			raise MacVolumeError(str(error)) from error
	else:
		stream = path
	try:
		stream.seek(0)
		head = stream.read(1026)
		if len(head) < 1026:
			raise MacVolumeError("image is too small to hold a Mac volume")
		volume = _volume_at(stream, 0)
		if volume:
			return volume
		if head[:2] == b"ER":
			for index in range(1, 64):
				stream.seek(index * BLOCK)
				entry = stream.read(80)
				if len(entry) != 80 or entry[:2] != b"PM":
					break
				kind = entry[48:80].split(b"\0", 1)[0]
				if kind not in (b"Apple_HFS", b"Apple_HFSX"):
					continue
				volume = _volume_at(stream, _u32(entry, 8) * BLOCK)
				if volume:
					return volume
			raise MacVolumeError("no HFS volume in the partition map")
		raise MacVolumeError("not an HFS or HFS+ volume")
	except (IndexError, UnicodeDecodeError, struct.error) as error:
		stream.close()
		raise MacVolumeError("invalid disk image: " + str(error)) from error
	except Exception:
		if owns_stream:
			stream.close()
		raise


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--image", required=True, help="the HFS or HFS+ disk image")
	parser.add_argument("--source", default="System Folder",
		help="folder to copy (default: System Folder)")
	parser.add_argument("--entry",
		help="copy this one file or folder into --destination, keeping its name")
	parser.add_argument("--siblings", action="store_true",
		help="with --entry, also copy the files and folders in the entry's folder")
	parser.add_argument("--volume-support", action="store_true",
		help="with --entry, copy support files for installing from a volume")
	parser.add_argument("--destination", help="where to copy it")
	parser.add_argument("--merge", action="store_true",
		help="keep existing data files and add/repair their resource forks")
	parser.add_argument("--list", action="store_true", help="list the volume instead of copying")
	parser.add_argument("--list-apps", action="store_true",
		help="list the classic Mac applications (APPL files) as JSON")
	parser.add_argument("--list-folder", metavar="FOLDER",
		help="with --list, list this folder instead of the volume root")
	args = parser.parse_args()
	try:
		volume = open_volume(args.image)
		if args.list_apps:
			print(json.dumps(volume.applications(), ensure_ascii=True))
			return 0
		if args.list:
			folder = 2
			if args.list_folder:
				folder = volume.find_folder(args.list_folder)
			for entry in sorted(volume.children.get(folder, []), key=lambda item: item["name"].casefold()):
				print(entry["name"])
			return 0
		if not args.destination:
			raise MacVolumeError("--destination is required when copying")
		if args.entry:
			if args.siblings or args.volume_support:
				volume.copy_siblings(args.entry, args.destination, args.merge,
					volume_install=args.volume_support)
			else:
				volume.copy_entry(args.entry, args.destination, args.merge)
		else:
			volume.copy_tree(args.source, args.destination, args.merge)
		return 0
	except MacVolumeError as error:
		print("mac-hfs: " + str(error), file=sys.stderr)
		return 2


if __name__ == "__main__":
	sys.exit(main())
