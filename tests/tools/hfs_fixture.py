"""A tiny classic HFS image with one file and both of its forks.

The image is built from bytes here, not copied from a Mac: it exists only
to test the reader that the Theme Installer uses for Old Dog's disk.
"""

import struct


def catalog_key(parent, name):
    raw = name.encode("mac_roman")
    return bytes([1 + 4 + 1 + len(raw), 0]) + struct.pack(">I", parent) + \
        bytes([len(raw)]) + raw


def extents_key(fork_type, file_id, start_block):
    return bytes([7, fork_type]) + struct.pack(">IH", file_id, start_block)


def extents_record(extents):
    record = bytearray(12)
    for index, (start, count) in enumerate(extents):
        struct.pack_into(">HH", record, index * 4, start, count)
    return bytes(record)


def btree_header(depth, root, leaf_records, first_leaf, last_leaf, node_size,
                 max_key, total_nodes, free_nodes):
    header = bytearray(512)
    header[8] = 1
    header[14:16] = struct.pack(">H", depth)
    header[16:20] = struct.pack(">I", root)
    header[20:24] = struct.pack(">I", leaf_records)
    header[24:28] = struct.pack(">I", first_leaf)
    header[28:32] = struct.pack(">I", last_leaf)
    header[32:34] = struct.pack(">H", node_size)
    header[34:36] = struct.pack(">H", max_key)
    header[36:40] = struct.pack(">I", total_nodes)
    header[40:44] = struct.pack(">I", free_nodes)
    return header


def leaf_node(records):
    node = bytearray(512)
    node[8] = 0xFF
    node[9] = 1
    node[10:12] = struct.pack(">H", len(records))
    offsets = []
    offset = 14
    for key, record in records:
        offsets.append(offset)
        node[offset:offset + len(key)] = key
        record_at = offset + len(key)
        if record_at & 1:
            record_at += 1
        node[record_at:record_at + len(record)] = record
        offset = record_at + len(record)
    for index, offset in enumerate(offsets):
        node[510 - index * 2:512 - index * 2] = struct.pack(">H", offset)
    return node


def make_hfs_image():
    """Return a 4 KiB HFS volume with System Folder/System holding DATA and
    a RSRC resource fork."""
    image = bytearray(4096)
    image[1024:1026] = b"BD"
    image[1024 + 36] = 4
    image[1024 + 37:1024 + 41] = b"Test"
    image[1024 + 18:1024 + 20] = struct.pack(">H", 8)
    image[1024 + 20:1024 + 24] = struct.pack(">I", 512)
    image[1024 + 28:1024 + 30] = struct.pack(">H", 3)
    image[1024 + 130:1024 + 134] = struct.pack(">I", 0)
    image[1024 + 146:1024 + 150] = struct.pack(">I", 1024)
    image[1024 + 150:1024 + 154] = struct.pack(">HH", 0, 2)

    header = bytearray(512)
    header[8] = 1
    header[14:16] = struct.pack(">H", 1)
    header[16:20] = struct.pack(">I", 1)
    header[20:24] = struct.pack(">I", 2)
    header[24:28] = struct.pack(">I", 1)
    header[28:32] = struct.pack(">I", 1)
    header[32:34] = struct.pack(">H", 512)
    header[34:36] = struct.pack(">H", 37)
    header[36:40] = struct.pack(">I", 2)
    header[40:44] = struct.pack(">I", 0)
    image[1536:2048] = header

    folder = struct.pack(">HHHI", 0x0100, 0, 0, 35) + bytes(60)
    data = struct.pack(">HBB", 0x0200, 2, 0) + b"zsysMACS" + bytes(8)
    data += struct.pack(">I", 2220)
    data += bytes(2) + struct.pack(">II", 4, 4)
    data += bytes(2) + struct.pack(">II", 4, 4)
    data += bytes(12 + 16 + 2)
    data += struct.pack(">HH", 2, 1) + bytes(8)
    data += struct.pack(">HH", 3, 1) + bytes(8)
    data += bytes(4)
    data += bytes(102 - len(data))
    image[2048:2560] = leaf_node([
        (catalog_key(2, "System Folder"), folder),
        (catalog_key(35, "System"), data),
    ])

    image[2560:2564] = b"DATA"
    image[3072:3076] = b"RSRC"
    return bytes(image)


def make_hfs_siblings_image():
    """Return a 4 KiB HFS volume with two files at its root, for --siblings."""
    image = bytearray(4096)
    image[1024:1026] = b"BD"
    image[1024 + 36] = 4
    image[1024 + 37:1024 + 41] = b"Test"
    image[1024 + 18:1024 + 20] = struct.pack(">H", 8)
    image[1024 + 20:1024 + 24] = struct.pack(">I", 512)
    image[1024 + 28:1024 + 30] = struct.pack(">H", 3)
    image[1024 + 130:1024 + 134] = struct.pack(">I", 0)
    image[1024 + 146:1024 + 150] = struct.pack(">I", 1024)
    image[1024 + 150:1024 + 154] = struct.pack(">HH", 0, 2)

    image[1536:2048] = btree_header(1, 1, 2, 1, 1, 512, 37, 2, 0)

    def file_record(file_id, data_block, rsrc_block):
        data = bytearray(102)
        struct.pack_into(">H", data, 0, 0x0200)
        data[4:8] = b"APPL" if file_id == 40 else b"PICT"
        data[8:12] = b"PSHP"
        struct.pack_into(">I", data, 20, file_id)
        struct.pack_into(">I", data, 26, 4)
        struct.pack_into(">I", data, 36, 4)
        struct.pack_into(">HH", data, 74, data_block, 1)
        struct.pack_into(">HH", data, 86, rsrc_block, 1)
        return bytes(data)

    image[2048:2560] = leaf_node([
        (catalog_key(2, "Support"), file_record(41, 4, 5)),
        (catalog_key(2, "The App"), file_record(40, 2, 3)),
    ])
    for block, text in ((2, b"APP1"), (3, b"ARS1"), (4, b"SUP2"), (5, b"SRS2")):
        image[(3 + block) * 512:(3 + block) * 512 + 4] = text
    return bytes(image)


def make_hfs_overflow_image():
    """Return a 16 KiB HFS volume whose System Folder/System needs extents
    overflow records for both forks.

    The data fork's logical blocks are stored at physical blocks 20, 6, 14,
    4 and 27 (and the resource fork at 9, 25, 5 and 28), so a reader that
    sorts extents by physical position rather than by the overflow key's
    logical block would scramble the file.
    """
    image = bytearray(3 * 512 + 29 * 512)
    image[1024:1026] = b"BD"
    image[1024 + 36] = 4
    image[1024 + 37:1024 + 41] = b"Test"
    image[1024 + 18:1024 + 20] = struct.pack(">H", 29)
    image[1024 + 20:1024 + 24] = struct.pack(">I", 512)
    image[1024 + 28:1024 + 30] = struct.pack(">H", 3)
    image[1024 + 130:1024 + 134] = struct.pack(">I", 1024)
    image[1024 + 134:1024 + 146] = struct.pack(">HH", 2, 2) + bytes(8)
    image[1024 + 146:1024 + 150] = struct.pack(">I", 1024)
    image[1024 + 150:1024 + 162] = struct.pack(">HH", 0, 2) + bytes(8)

    block_base = 3 * 512

    def block(number, data):
        start = block_base + number * 512
        image[start:start + len(data)] = data

    block(0, btree_header(1, 1, 2, 1, 1, 512, 37, 2, 0))
    folder = struct.pack(">HHHI", 0x0100, 0, 0, 35) + bytes(60)
    data = bytearray(102)
    struct.pack_into(">H", data, 0, 0x0200)
    struct.pack_into(">I", data, 20, 36)
    struct.pack_into(">I", data, 26, 5 * 512)
    struct.pack_into(">I", data, 36, 4 * 512)
    for index, (start, count) in enumerate([(20, 1), (6, 1), (14, 1)]):
        struct.pack_into(">HH", data, 74 + index * 4, start, count)
    for index, (start, count) in enumerate([(9, 1), (25, 1), (5, 1)]):
        struct.pack_into(">HH", data, 86 + index * 4, start, count)
    block(1, leaf_node([
        (catalog_key(2, "System Folder"), folder),
        (catalog_key(35, "System"), bytes(data)),
    ]))

    block(2, btree_header(1, 1, 3, 1, 1, 512, 10, 2, 0))
    block(3, leaf_node([
        (extents_key(0, 36, 3), extents_record([(4, 1)])),
        (extents_key(0, 36, 4), extents_record([(27, 1)])),
        (extents_key(0xFF, 36, 3), extents_record([(28, 1)])),
    ]))

    for number, byte in ((20, b"A"), (6, b"B"), (14, b"C"), (4, b"D"),
                         (27, b"E")):
        block(number, byte * 512)
    for number, byte in ((9, b"r"), (25, b"s"), (5, b"t"), (28, b"u")):
        block(number, byte * 512)
    return bytes(image)


def make_hfs_catalog_overflow_image():
    """Return a 20-block HFS volume whose catalog continues in its extents
    overflow B-tree (the catalog file is always CNID 4)."""
    image = bytearray(20 * 512)
    image[1024:1026] = b"BD"
    image[1024 + 36] = 4
    image[1024 + 37:1024 + 41] = b"Test"
    image[1024 + 18:1024 + 20] = struct.pack(">H", 32)
    image[1024 + 20:1024 + 24] = struct.pack(">I", 512)
    image[1024 + 28:1024 + 30] = struct.pack(">H", 3)
    image[1024 + 130:1024 + 134] = struct.pack(">I", 1024)
    image[1024 + 134:1024 + 146] = struct.pack(">HH", 2, 2) + bytes(8)
    image[1024 + 146:1024 + 150] = struct.pack(">I", 4 * 512)
    image[1024 + 150:1024 + 162] = struct.pack(">HH", 0, 2) + bytes(8)

    base = 3 * 512
    def block(number, data):
        start = base + number * 512
        image[start:start + len(data)] = data

    block(0, btree_header(1, 1, 2, 1, 1, 512, 37, 2, 0))
    folder = struct.pack(">HHHI", 0x0100, 0, 0, 35) + bytes(60)
    data = bytearray(102)
    struct.pack_into(">H", data, 0, 0x0200)
    data[4:8] = b"zsys"
    data[8:12] = b"MACS"
    struct.pack_into(">I", data, 20, 36)
    struct.pack_into(">I", data, 26, 4)
    struct.pack_into(">I", data, 36, 4)
    struct.pack_into(">HH", data, 74, 12, 1)
    struct.pack_into(">HH", data, 86, 13, 1)
    block(1, leaf_node([
        (catalog_key(2, "System Folder"), folder),
        (catalog_key(35, "System"), bytes(data)),
    ]))
    # Logical catalog blocks 2 and 3 live in allocation blocks 8 and 9.
    image[base + 8 * 512:base + 10 * 512] = bytes(1024)
    block(2, btree_header(1, 1, 3, 1, 1, 512, 10, 2, 0))
    block(3, leaf_node([
        (extents_key(0, 4, 2), extents_record([(8, 2)])),
    ]))
    block(12, b"DATA")
    block(13, b"RSRC")
    return bytes(image)


def make_hfs_volume_support_image(huge=False):
    """Return an HFS volume with an app, support files and another APPL.
    With huge, it also has a large companion data folder."""
    image = bytearray(24 * 512)
    image[1024:1026] = b"BD"
    image[1024 + 36] = 4
    image[1024 + 37:1024 + 41] = b"Test"
    image[1024 + 18:1024 + 20] = struct.pack(">H", 40)
    image[1024 + 20:1024 + 24] = struct.pack(">I", 512)
    image[1024 + 28:1024 + 30] = struct.pack(">H", 3)
    image[1024 + 130:1024 + 134] = struct.pack(">I", 0)
    image[1024 + 146:1024 + 150] = struct.pack(">I", 2048)
    image[1024 + 150:1024 + 154] = struct.pack(">HH", 0, 4)

    base = 3 * 512
    def block(number, data):
        start = base + number * 512
        image[start:start + len(data)] = data

    folder = struct.pack(">HHHI", 0x0100, 0, 0, 50) + bytes(60)
    def file_record(file_id, kind, data_size, data_block):
        data = bytearray(102)
        struct.pack_into(">H", data, 0, 0x0200)
        data[4:8] = kind
        data[8:12] = b"TEST"
        struct.pack_into(">I", data, 20, file_id)
        struct.pack_into(">I", data, 26, data_size)
        if data_block:
            struct.pack_into(">HH", data, 74, data_block, 1)
        return bytes(data)
    records = []
    if huge:
        records += [
            (catalog_key(2, "Data"), folder),
            (catalog_key(50, "Big"), file_record(51, b"DATA", 100 * 1024 * 1024, 0)),
        ]
    records += [
        (catalog_key(2, "Desktop"), file_record(42, b"FNDR", 4, 4)),
        (catalog_key(2, "Extra App"), file_record(43, b"APPL", 4, 5)),
        (catalog_key(2, "Support"), file_record(41, b"PICT", 4, 6)),
        (catalog_key(2, "The App"), file_record(40, b"APPL", 4, 7)),
    ]
    # btree_header() wrote a 512-byte node; move it into a 1024-byte node.
    image[base:base + 1024] = bytes(1024)
    header = btree_header(1, 1, len(records), 1, 1, 1024, 37, 2, 0)
    image[base:base + len(header)] = header
    block(2, _leaf(records, 1024))
    for block_number, text in ((4, b"DESK"), (5, b"XAPP"), (6, b"SUPP"),
                               (7, b"APP!")):
        block(block_number, text)
    return bytes(image)


def _leaf(records, size):
    node = bytearray(size)
    node[8] = 0xFF
    node[9] = 1
    node[10:12] = struct.pack(">H", len(records))
    offsets = []
    offset = 14
    for key, record in records:
        offsets.append(offset)
        node[offset:offset + len(key)] = key
        record_at = offset + len(key)
        if record_at & 1:
            record_at += 1
        node[record_at:record_at + len(record)] = record
        offset = record_at + len(record)
    for index, offset in enumerate(offsets):
        node[size - 2 * (index + 1):size - 2 * index] = struct.pack(">H", offset)
    return node


def _resource_fork(resources):
    """A resource fork: [(type, id, name, body)]. Only what the reader needs."""
    data = b""
    placed = []
    for rtype, res_id, name, body in resources:
        placed.append((rtype, res_id, name, len(data)))
        data += struct.pack(">I", len(body)) + body
    types = []
    for rtype, _res_id, _name, _offset in placed:
        if rtype not in [entry[0] for entry in types]:
            types.append((rtype, [entry for entry in placed if entry[0] == rtype]))
    names = b""
    name_offsets = {}
    for rtype, entries in types:
        for _rtype, _res_id, name, _offset in entries:
            if name and name not in name_offsets:
                name_offsets[name] = len(names)
                names += bytes([len(name.encode("mac_roman"))]) + name.encode("mac_roman")
    type_list = struct.pack(">H", len(types) - 1)
    ref_at = 2 + 8 * len(types)
    for rtype, entries in types:
        type_list += struct.pack(">4sHH", rtype, len(entries) - 1, ref_at)
        ref_at += 12 * len(entries)
    for rtype, entries in types:
        for _rtype, res_id, name, offset in entries:
            type_list += struct.pack(">hH", res_id,
                0xFFFF if not name else name_offsets[name])
            type_list += b"\x00" + struct.pack(">I", offset)[1:] + struct.pack(">I", 0)
    data_offset = 256
    map_offset = data_offset + len(data)
    map_size = 28 + len(type_list) + len(names)
    header = struct.pack(">IIII", data_offset, map_offset, len(data), map_size)
    return header + b"\x00" * (data_offset - 16) + data + header + \
        struct.pack(">IHH", 0, 0, 0) + struct.pack(">HH", 28, 28 + len(type_list)) + \
        type_list + names


def _post(kind, body):
    return struct.pack(">H", kind) + body


def make_hfs_font_image():
    """A small HFS volume with one Type 1 font and one bitmap-only font.

    The first catalog leaf's next pointer is zero, while a second leaf holds
    the bitmap font: a walk of the linked leaves finds only the first, and
    the reader's scan of every leaf is what finds both.
    """
    header = (
        b"%!PS-AdobeFont-1.0: TestFont 001.000\r"
        b"/FontName /TestFont def\r"
        b"/FamilyName (Test Family) def\r"
        b"/FullName (Test Family Regular) def\r"
        b"/Weight (Regular) def\r"
        b"/ItalicAngle 0 def\r"
        b"/Encoding StandardEncoding def\r"
        b"currentfile eexec\r"
    )
    binary = bytes(range(64)) * 2
    trailer = b"0" * 512 + b"\rcleartomark\r"
    type1 = _resource_fork([
        (b"POST", 501, "", _post(0x0100, header[:len(header) // 2])),
        (b"POST", 502, "", _post(0x0100, header[len(header) // 2:])),
        (b"POST", 503, "", _post(0x0200, binary)),
        (b"POST", 504, "", _post(0x0100, trailer)),
        (b"POST", 505, "", _post(0x0500, b"")),
    ])
    bitmap = _resource_fork([
        (b"FOND", 128, "Test Bitmap", b"\x00\x00\x00\x80" + bytes(60)),
        (b"NFNT", 128, "", bytes(64)),
    ])

    catalog = bytearray(4096)
    catalog[24:28] = struct.pack(">I", 1)  # first leaf
    catalog[32:34] = struct.pack(">H", 1024)  # node size
    folder = lambda ident: struct.pack(">HHHI", 0x0100, 0, 0, ident) + bytes(60)
    def file_record(ident, rsrc_start, rsrc_blocks, rsrc_size):
        record = struct.pack(">HBB", 0x0200, 0, 0) + b"zsysMACS" + bytes(8)
        record += struct.pack(">I", ident)  # +20 file ID
        record += bytes(2) + struct.pack(">II", 0, 0)  # data size, allocation
        record += bytes(2) + struct.pack(">II", rsrc_size, rsrc_blocks * 512)
        record += bytes(12 + 16 + 2)
        record += struct.pack(">HH", 0, 0) + bytes(8)  # data extents
        record += struct.pack(">HH", rsrc_start, rsrc_blocks) + bytes(8)
        record += bytes(4)
        record += bytes(102 - len(record))
        return record
    records = [
        (catalog_key(1, "Test Fonts"), folder(2)),
        (catalog_key(2, "Fonts"), folder(3)),
        (catalog_key(3, "TestFont"), file_record(4, 8, 4, len(type1))),
    ]
    catalog[1024:2048] = _leaf(records, 1024)
    hidden = [(catalog_key(3, "BitmapFont"), file_record(5, 12, 4, len(bitmap)))]
    catalog[2048:3072] = _leaf(hidden, 1024)
    # The first leaf ends the chain; the second is still a live leaf.

    image = bytearray(20 * 1024)
    image[1024:1026] = b"BD"
    image[1024 + 36:1024 + 36 + 10] = b"Test Fonts"
    image[1024 + 18:1024 + 20] = struct.pack(">H", 32)
    image[1024 + 20:1024 + 24] = struct.pack(">I", 512)
    image[1024 + 28:1024 + 30] = struct.pack(">H", 3)
    image[1024 + 130:1024 + 134] = struct.pack(">I", 0)
    image[1024 + 146:1024 + 150] = struct.pack(">I", len(catalog))
    image[1024 + 150:1024 + 154] = struct.pack(">HH", 0, len(catalog) // 512)
    image[1536:1536 + len(catalog)] = catalog
    image[1536 + 8 * 512:1536 + 8 * 512 + len(type1)] = type1
    image[1536 + 12 * 512:1536 + 12 * 512 + len(bitmap)] = bitmap
    return bytes(image)
