"""The AI9 shortcut reader and the workspace keymap.

usage: test_shortcuts.py AI9-SHORTCUTS KEYMAP

No Illustrator data is needed: the resource fork is built here, with only the
strings the reader needs. The real report reads the user's own AI9 install.
"""
import importlib.util
import os
import struct
import sys
import tempfile
from collections import OrderedDict
from pathlib import Path


def build_resource_fork(resources):
    """A minimal valid resource fork from [(type, id, body)]."""
    data_offset = 256
    data = b""
    offsets = []
    for rtype, res_id, body in resources:
        offsets.append((rtype, res_id, len(data)))
        data += struct.pack(">I", len(body)) + body

    type_counts = OrderedDict()
    for rtype, _res_id, _body in resources:
        type_counts[rtype] = type_counts.get(rtype, 0) + 1

    header_size = 2 + 8 * len(type_counts)
    cursor = header_size
    type_list = struct.pack(">H", len(type_counts) - 1)
    for rtype, count in type_counts.items():
        type_list += struct.pack(">4sHH", rtype, count - 1, cursor)
        cursor += 12 * count

    for rtype in type_counts:
        for rt, rid, off in offsets:
            if rt != rtype:
                continue
            type_list += struct.pack(">h", rid)
            type_list += struct.pack(">H", 0xFFFF)
            type_list += bytes([0])
            type_list += struct.pack(">I", off)[1:]
            type_list += struct.pack(">I", 0)

    map_size = 28 + len(type_list)
    map_header = struct.pack(">IIII", data_offset, data_offset + len(data), len(data), map_size)
    map_info = struct.pack(">IHH", 0, 0, 0)
    name_list_offset = 28 + len(type_list)
    map_ = map_header + map_info + struct.pack(">HH", 28, name_list_offset) + type_list
    return (struct.pack(">IIII", data_offset, data_offset + len(data), len(data), map_size)
            + b"\x00" * (data_offset - 16) + data + map_)


def str_list(strings):
    body = struct.pack(">H", len(strings))
    for text in strings:
        raw = text.encode("mac_roman")
        body += bytes([len(raw)]) + raw
    return body


def main():
    shortcut_tool, keymap_path = sys.argv[1], sys.argv[2]
    spec = importlib.util.spec_from_file_location("ai9_shortcuts", shortcut_tool)
    tool = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tool)

    fork = build_resource_fork([(b"STR#", 275, str_list([
        "Selection Tool (V)",
        "Pen Tool (P)",
        "Scale Tool (S)",
        "Hand Tool (H)",
        "Measure Tool (H)",
        "Page Tool (H)",
        "Rectangle Tool (M)",
    ]))])
    with tempfile.NamedTemporaryFile(delete=False) as stream:
        stream.write(fork)
        fork_path = stream.name
    try:
        tools = tool.ai9_tools(fork_path)
    finally:
        os.unlink(fork_path)
    names = {name: key for name, key, _source in tools}
    assert names["Selection Tool"] == "V", names
    assert names["Page Tool"] == "H", names
    assert "Rectangle Tool" in names, "the known tool list fills out STR# 275"
    print("ok    STR# 275 and the known tool list are read")

    action_keys, mapping = {}, {}
    tool.apply_binds(tool.load_keymap(keymap_path), False, action_keys, mapping)
    for key, action in {
        "v": "win.tool-switch('Select')",
        "s": "win.tool-switch('Select')",
        "a": "win.tool-switch('Node')",
        "p": "win.tool-switch('Pen')",
        "c": "win.tool-switch('Eraser')",
        "w": "win.tool-switch('LPETool')",
        "j": "win.tool-switch('Pages')",
        "<shift>s": "win.tool-switch('Spray')",
        "<shift>m": "win.tool-switch('Booleans')",
    }.items():
        assert mapping.get(key) == action, (key, mapping.get(key), action)
    print("ok    the keymap binds the AI9 tool keys")

    rows, exact, proxy, missing, absent, none = tool.report(tools, mapping)
    assert missing == 0, rows
    print("ok    the report has no missing or wrong tool shortcuts")

    # A user keymap replaces an action's whole accelerator list.
    user = tempfile.NamedTemporaryFile("w", suffix=".xml", delete=False)
    user.write('<keys name="user"><bind gaction="win.tool-switch(\'Select\')" keys="v"/></keys>')
    user.close()
    try:
        tool.apply_binds(tool.load_keymap(user.name), True, action_keys, mapping)
    finally:
        os.unlink(user.name)
    assert mapping.get("v") == "win.tool-switch('Select')", mapping
    assert "s" not in mapping, "the user override replaced Select's default keys"
    print("ok    a user keymap replaces the action's defaults")

    # A profile-local keymap (as installed for a root-owned package) is found
    # even when the default keys directory is elsewhere.
    with tempfile.TemporaryDirectory() as profile_dir:
        profile = Path(profile_dir)
        (profile / "keys").mkdir()
        (profile / "preferences.xml").write_text(
            '<inkscape><group id="kbshortcuts" shortcutfile="local.xml"/></inkscape>')
        (profile / "keys" / "local.xml").write_text(
            '<keys><bind gaction="win.tool-switch(\'Select\')" keys="v"/></keys>')
        fallback, _, note = tool.keymap_from_profile(profile, profile / "missing")
        assert fallback.get("v") == "win.tool-switch('Select')", (fallback, note)
    print("ok    a keymap in the profile's keys folder is found")


main()
