import os
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

TOOL = Path(sys.argv[1])


def build_resource_fork(resources):
    """Build a valid resource fork from [(type, id, body)]."""
    data_offset = 256
    data = b""
    offsets = []
    for rtype, res_id, body in resources:
        offsets.append((rtype, res_id, len(data)))
        data += struct.pack(">I", len(body)) + body

    from collections import OrderedDict
    type_counts = OrderedDict()
    for rtype, _res_id, _body in resources:
        type_counts[rtype] = type_counts.get(rtype, 0) + 1

    header_size = 2 + 8 * len(type_counts)
    cursor = header_size
    type_list = struct.pack(">H", len(type_counts) - 1)
    for rtype, count in type_counts.items():
        type_list += struct.pack(">4sHH", rtype, count - 1, cursor)
        cursor += 12 * count

    for rtype, count in type_counts.items():
        for rt, rid, off in offsets:
            if rt != rtype:
                continue
            type_list += struct.pack(">h", rid)
            type_list += struct.pack(">H", 0xFFFF)
            type_list += bytes([0])
            type_list += struct.pack(">I", off)[1:]
            type_list += struct.pack(">I", 0)

    map_size = 28 + len(type_list)
    map_header = struct.pack(">IIII", data_offset, data_offset + len(data),
                             len(data), map_size)
    map_info = struct.pack(">IHH", 0, 0, 0)
    map_ = map_header + map_info + struct.pack(">HH", 28, 28 + len(type_list)) + type_list
    return (struct.pack(">IIII", data_offset, data_offset + len(data), len(data), map_size)
            + b"\x00" * (data_offset - 16) + data + map_)


def icon_32():
    # A 32x32 1-bit bitmap (all black) and a mask with an opaque square.
    bitmap = bytes(128)
    mask = bytearray(128)
    for y in range(8, 24):
        for x in range(8, 24):
            mask[y * 4 + x // 8] |= 0x80 >> (x % 8)
    return bitmap + bytes(mask)


def icon_16():
    bitmap = bytes(32)
    mask = bytearray(32)
    for y in range(4, 12):
        for x in range(4, 12):
            mask[y * 2 + x // 8] |= 0x80 >> (x % 8)
    return bitmap + bytes(mask)


def colour_32():
    # Index 5 is a warm colour in the system palette, 0 black, 255 white.
    return bytes([0, 5, 5, 0] * 256)


def colour_16():
    return bytes([0, 5, 5, 0] * 64)


def strings(*values):
    body = struct.pack(">H", len(values))
    for value in values:
        encoded = value.encode("mac_roman")
        body += bytes([len(encoded)]) + encoded
    return body


def pict(width, height):
    # The version-1 BitsRect shape the decoder accepts (see
    # tests/tools/test_extract_macos9.py).  It is black and white, so the
    # colour picker keeps the Emailer defaults.
    rowbytes = (width + 7) // 8
    return (struct.pack(">H", 0) + struct.pack(">hhhh", 0, 0, height, width)
            + b"\x11\x01" + bytes((0x90,)) + struct.pack(">H", rowbytes)
            + struct.pack(">hhhh", 0, 0, height, width)
            + struct.pack(">hhhh", 0, 0, height, width) * 2
            + struct.pack(">H", 0) + b"\x00" * (rowbytes * height) + b"\xff")


with tempfile.TemporaryDirectory(prefix="zacos9-claris-emailer-") as temporary:
    root = Path(temporary)
    source = root / "Claris Emailer Folder"
    source.mkdir()
    forks = source / ".rsrc"
    forks.mkdir()
    fork = build_resource_fork([
        (b"ICN#", 32, icon_32()),
        (b"icl8", 32, colour_32()),
        (b"ICN#", 34, icon_32()),
        (b"icl8", 34, colour_32()),
        (b"ICN#", 204, icon_32()),
        (b"ics#", 204, icon_16()),
        (b"ics8", 204, colour_16()),
        (b"ICN#", 404, icon_32()),
        (b"icl8", 404, colour_32()),
        (b"ICN#", 411, icon_32()),
        (b"icl8", 411, colour_32()),
        (b"ICN#", 402, icon_32()),
        (b"icl8", 402, colour_32()),
        (b"ICN#", 405, icon_32()),
        (b"icl8", 405, colour_32()),
        (b"ICN#", 406, icon_32()),
        (b"icl8", 406, colour_32()),
        (b"ICN#", 407, icon_32()),
        (b"icl8", 407, colour_32()),
        (b"ICN#", 408, icon_32()),
        (b"icl8", 408, colour_32()),
        (b"ICN#", 414, icon_32()),
        (b"icl8", 414, colour_32()),
        (b"ics#", 131, icon_16()),
        (b"ics#", 401, icon_16()),
        (b"ics#", 803, icon_16()),
        (b"ics#", 152, icon_16()),
        (b"STR#", 522, strings(
            "Address Book", "New Message", "Connect Now",
            "Folders with Unprocessed Mail", "Find", "Connection Log",
            "Reply", "Forward", "File Message", "Print", "Delete")),
        (b"PICT", 128, pict(8, 8)),
        (b"PICT", 132, pict(8, 8)),
        (b"PICT", 135, pict(8, 8)),
    ])
    (forks / "Claris Emailer").write_bytes(fork)

    base = root / "base-theme"
    (base / "gtk-3.0").mkdir(parents=True)
    (base / "gtk-3.0" / "gtk.css").write_text(
        "@define-color theme_selected_bg_color #9999cc;\n"
        "@define-color theme_selected_fg_color #000000;\n"
        "button { background-color: #cccccc; }\n")
    (base / "index.theme").write_text("[Desktop Entry]\nName=ZacOS9\n")

    profile = root / "profile"
    themes = root / "themes"
    icon = root / "icons" / "claris-emailer.png"
    result = subprocess.run(
        [sys.executable, str(TOOL), "--source", str(source), "--profile", str(profile),
         "--themes-dir", str(themes), "--base-theme", str(base), "--icon", str(icon)],
        capture_output=True, text=True)
    assert result.returncode == 0, result.stderr

    theme = profile / "themes" / "ClarisEmailer"
    # Toolbar buttons use Emailer's large 32 px icons so the icon fills the
    # button; the folder tree and other widgets keep Claws Mail's 24 px size.
    for name in ("address_book.png", "mail_compose.png", "mail_attach.png",
                 "connection_log.png", "file_message.png", "find.png"):
        path = theme / name
        assert path.is_file(), f"missing {name}"
        with Image.open(path) as image:
            assert image.size == (32, 32), (name, image.size)
    with Image.open(theme / "mail_receive.png") as image:
        assert image.size == (24, 24), image.size
    assert (theme / ".claws_themeinfo").read_text().count("\n") == 3

    toolbar = (profile / "toolbar_main.xml").read_text()
    assert re.findall(r'action="([^"]+)"', toolbar) == [
        "A_RECEIVE_ALL", "A_GO_FOLDERS", "A_CONNECTION_LOG",
        "A_COMPOSE_EMAIL", "A_REPLY_MESSAGE", "A_FORWARD", "A_FILE_MESSAGE",
        "A_ADDRBOOK", "A_PRINT", "A_FIND", "A_TRASH",
    ], toolbar
    for label, action in (("Address Book", "A_ADDRBOOK"),
                          ("New Message", "A_COMPOSE_EMAIL"),
                          ("Connect Now", "A_RECEIVE_ALL"),
                          ("Connection Log", "A_CONNECTION_LOG"),
                          ("File Message", "A_FILE_MESSAGE"),
                          ("Find", "A_FIND"),
                          ("Delete", "A_TRASH")):
        assert f'text="{label}"' in toolbar, toolbar
        assert f'action="{action}"' in toolbar, toolbar

    clawsrc = (profile / "clawsrc").read_text()
    assert f"pixmap_theme_path={theme}" in clawsrc, clawsrc
    assert "toolbar_style=1" in clawsrc, clawsrc
    for setting in (
        "mainwin_menubar=0", "show_searchbar=0", "show_statusbar=0",
        "show_col_headers=0", "messageview_visible=0",
        "folder_col_show_folder=1", "folder_col_show_new=0",
        "folder_col_show_unread=0", "folder_col_show_total=0",
        "summary_col_show_mark=1", "summary_col_show_subject=1",
        "summary_col_show_from=1", "summary_col_show_to=1",
        "summary_col_show_date=1", "summary_col_show_tags=1",
        "summary_col_pos_mark=0", "summary_col_pos_subject=1",
        "summary_col_pos_from=2", "summary_col_pos_date=3",
        "summary_col_pos_tags=4", "summary_col_pos_to=5",
    ):
        assert setting in clawsrc, (setting, clawsrc)
    assert (profile / "ready").is_file()
    assert (profile / "splash.png").is_file(), "the splash was not written"
    assert (profile / "about.png").is_file(), "the About artwork was not written"
    assert (profile / "app_icon.png").is_file(), "the wizard icon was not written"

    assert icon.is_file(), "application icon was not written"
    with Image.open(icon) as image:
        assert image.size == (128, 128), image.size

    css = (themes / "ClarisEmailer" / "gtk-3.0" / "gtk.css").read_text()
    assert "@define-color theme_selected_bg_color #0000cc;" in css, css
    assert "Claris Emailer 2.0 workspace" in css, css
    assert "button { background-color: #cccccc; }" in css, "base theme was not kept"

    # The installer may pass a folder one level above the app; the same fork
    # must still be found.
    result = subprocess.run(
        [sys.executable, str(TOOL), "--source", str(root), "--profile", str(root / "p2"),
         "--themes-dir", str(root / "t2"), "--base-theme", str(base),
         "--icon", str(root / "i2.png")],
        capture_output=True, text=True)
    assert result.returncode == 0, result.stderr

    # A profile from an older install used the text-below toolbar.  Running
    # the asset setup again upgrades that old default without disturbing the
    # rest of the file.
    old_profile = root / "p3"
    old_profile.mkdir()
    old_theme = old_profile / "themes" / "ClarisEmailer"
    (old_profile / "clawsrc").write_text(
        "[Common]\n"
        f"pixmap_theme_path={old_theme}\n"
        "toolbar_style=3\n"
        "layout_mode=0\n"
        "mainwin_maximised=1\n")
    (old_profile / "toolbar_main.xml").write_text(
        '<?xml version="1.0" encoding="UTF-8" ?>\n'
        "<toolbar>\n"
        '\t<item file="address_book" text="Address Book" action="A_ADDRBOOK"/>\n'
        "\t<separator/>\n"
        '\t<item file="mail_compose" text="New Message" action="A_COMPOSE_EMAIL"/>\n'
        '\t<item file="mail_receive_all" text="Connect Now" action="A_RECEIVE_ALL"/>\n'
        '\t<item file="go_folders" text="Folders with Unprocessed Mail" action="A_GO_FOLDERS"/>\n'
        "\t<separator/>\n"
        '\t<item file="mail_reply" text="Reply" action="A_REPLY_MESSAGE"/>\n'
        '\t<item file="mail_forward" text="Forward" action="A_FORWARD"/>\n'
        "\t<separator/>\n"
        '\t<item file="printer_btn" text="Print" action="A_PRINT"/>\n'
        '\t<item file="trash_btn" text="Delete" action="A_TRASH"/>\n'
        "</toolbar>\n")
    result = subprocess.run(
        [sys.executable, str(TOOL), "--source", str(source), "--profile", str(old_profile),
         "--themes-dir", str(root / "t3"), "--base-theme", str(base),
         "--icon", str(root / "i3.png")],
        capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
    old_clawsrc = (old_profile / "clawsrc").read_text()
    assert "toolbar_style=1" in old_clawsrc, old_clawsrc
    assert "mainwin_maximised=1" in old_clawsrc, "the rest of the file was lost"
    assert "mainwin_menubar=0" not in old_clawsrc, "an existing layout was changed"
    old_toolbar = (old_profile / "toolbar_main.xml").read_text()
    assert "A_CONNECTION_LOG" in old_toolbar, old_toolbar
    assert "A_FILE_MESSAGE" in old_toolbar, old_toolbar

print("ok    Claris Emailer artwork, large toolbar icons, theme and profile")
