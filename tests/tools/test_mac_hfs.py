import importlib.util
import json
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hfs_fixture import leaf_node, make_hfs_catalog_overflow_image, make_hfs_image, make_hfs_overflow_image, make_hfs_siblings_image, make_hfs_volume_support_image

tool = sys.argv[1]


def main():
    root = tempfile.mkdtemp()
    image = os.path.join(root, "Test.dsk")
    with open(image, "wb") as stream:
        stream.write(make_hfs_image())
    out = os.path.join(root, "System Folder")
    result = subprocess.run([sys.executable, tool, "--image", image,
                             "--source", "System Folder", "--destination", out],
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    with open(os.path.join(out, "System"), "rb") as stream:
        assert stream.read() == b"DATA", "the data fork is copied"
    with open(os.path.join(out, ".rsrc", "System"), "rb") as stream:
        assert stream.read() == b"RSRC", "the resource fork is copied beside it"
    with open(os.path.join(out, ".finf", "System"), "rb") as stream:
        info = stream.read()
    assert len(info) == 32 and info[:8] == b"zsysMACS", \
        "Finder type and creator are copied in the .finf sidecar"

    # One file can be copied by its path when opening an app from a mounted
    # read-only Mac disk image.
    entry = os.path.join(root, "Entry")
    result = subprocess.run([sys.executable, tool, "--image", image,
                             "--entry", "System Folder/System",
                             "--destination", entry],
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    with open(os.path.join(entry, "System"), "rb") as stream:
        assert stream.read() == b"DATA", "the named file's data fork is copied"
    with open(os.path.join(entry, ".rsrc", "System"), "rb") as stream:
        assert stream.read() == b"RSRC", "the named file's resource fork is copied"
    with open(os.path.join(entry, ".finf", "System"), "rb") as stream:
        assert stream.read()[:8] == b"zsysMACS", "the named file's Finder info is copied"

    # --list-apps reports APPL entries (and not other files) for Finder
    # drag-to-Applications installation from a mounted image.
    listed = subprocess.run([sys.executable, tool, "--image", image,
                             "--list-apps"], capture_output=True, text=True, timeout=60)
    assert listed.returncode == 0, listed.stderr
    apps = json.loads(listed.stdout)
    assert [app["path"] for app in apps] == [], \
        "an image with no APPL files has an empty application list"

    # --siblings also copies the files beside the requested one (an old Mac
    # app keeps its data files in the same folder).
    siblings_image = os.path.join(root, "Siblings.dsk")
    with open(siblings_image, "wb") as stream:
        stream.write(make_hfs_siblings_image())
    siblings_out = os.path.join(root, "Siblings")
    listed = subprocess.run([sys.executable, tool, "--image", siblings_image,
                             "--list-apps"], capture_output=True, text=True, timeout=60)
    assert listed.returncode == 0, listed.stderr
    apps = json.loads(listed.stdout)
    assert [app["path"] for app in apps] == ["The App"], apps
    result = subprocess.run([sys.executable, tool, "--image", siblings_image,
                             "--entry", "The App", "--siblings",
                             "--destination", siblings_out],
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    with open(os.path.join(siblings_out, "The App"), "rb") as stream:
        assert stream.read() == b"APP1", "the named app is copied"
    with open(os.path.join(siblings_out, "Support"), "rb") as stream:
        assert stream.read() == b"SUP2", "a file beside the app is copied too"
    with open(os.path.join(siblings_out, ".rsrc", "Support"), "rb") as stream:
        assert stream.read() == b"SRS2", "the sibling's resource fork is copied"
    with open(os.path.join(siblings_out, ".finf", "The App"), "rb") as stream:
        assert stream.read()[:8] == b"APPLPSHP", "the app's Finder info is copied"

    # A volume install copies an app's support files, but not other APPLs,
    # Finder Desktop files, or a huge companion data folder left on the disc.
    support_image = os.path.join(root, "VolumeSupport.dsk")
    with open(support_image, "wb") as stream:
        stream.write(make_hfs_volume_support_image())
    support_out = os.path.join(root, "VolumeSupport")
    result = subprocess.run([sys.executable, tool, "--image", support_image,
                             "--entry", "The App", "--siblings", "--volume-support",
                             "--destination", support_out],
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    assert os.path.isfile(os.path.join(support_out, "The App")), "the app is copied"
    assert os.path.isfile(os.path.join(support_out, "Support")), "support files are copied"
    assert not os.path.exists(os.path.join(support_out, "Extra App")), \
        "another APPL application is not a support file"
    assert not os.path.exists(os.path.join(support_out, "Desktop")), \
        "the Finder Desktop file is not a support file"

    huge_image = os.path.join(root, "VolumeHuge.dsk")
    with open(huge_image, "wb") as stream:
        stream.write(make_hfs_volume_support_image(huge=True))
    huge_out = os.path.join(root, "VolumeHuge")
    result = subprocess.run([sys.executable, tool, "--image", huge_image,
                             "--entry", "The App", "--siblings", "--volume-support",
                             "--destination", huge_out],
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    assert os.path.isfile(os.path.join(huge_out, "The App"))
    assert not os.path.exists(os.path.join(huge_out, "Support")), \
        "a large companion data folder leaves support files on the disc too"
    assert not os.path.exists(os.path.join(huge_out, "Data")), \
        "a large companion data folder stays on the disc"

    # An older copy has data forks only; --merge repairs the forks without
    # replacing the user's data file.
    merged = os.path.join(root, "Merged")
    os.makedirs(merged)
    with open(os.path.join(merged, "System"), "wb") as stream:
        stream.write(b"OLD!")
    result = subprocess.run([sys.executable, tool, "--image", image,
                             "--source", "System Folder", "--destination", merged,
                             "--merge"], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    with open(os.path.join(merged, "System"), "rb") as stream:
        assert stream.read() == b"OLD!", "merge keeps the existing data fork"
    with open(os.path.join(merged, ".rsrc", "System"), "rb") as stream:
        assert stream.read() == b"RSRC", "merge adds the missing resource fork"

    # A file larger than its three catalog extents continues in the extents
    # overflow B-tree.  Both forks use extents that are deliberately out of
    # physical order, so they must be joined in logical-block order.
    overflow = os.path.join(root, "Overflow.dsk")
    with open(overflow, "wb") as stream:
        stream.write(make_hfs_overflow_image())
    out = os.path.join(root, "Overflow")
    result = subprocess.run([sys.executable, tool, "--image", overflow,
                             "--source", "System Folder", "--destination", out],
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    with open(os.path.join(out, "System"), "rb") as stream:
        assert stream.read() == b"A" * 512 + b"B" * 512 + b"C" * 512 + \
            b"D" * 512 + b"E" * 512, "overflow extents follow the data fork"
    with open(os.path.join(out, ".rsrc", "System"), "rb") as stream:
        assert stream.read() == b"r" * 512 + b"s" * 512 + b"t" * 512 + \
            b"u" * 512, "overflow extents follow the resource fork"

    # A catalog larger than its three MDB extents continues in the
    # extents overflow B-tree; it has to be read before the catalog.
    catalog_overflow = os.path.join(root, "CatalogOverflow.dsk")
    with open(catalog_overflow, "wb") as stream:
        stream.write(make_hfs_catalog_overflow_image())
    out = os.path.join(root, "CatalogOverflow")
    result = subprocess.run([sys.executable, tool, "--image", catalog_overflow,
                             "--source", "System Folder", "--destination", out],
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    with open(os.path.join(out, "System"), "rb") as stream:
        assert stream.read() == b"DATA", "the catalog in overflow extents was read"
    with open(os.path.join(out, ".rsrc", "System"), "rb") as stream:
        assert stream.read() == b"RSRC", "its resource fork was copied"

    # A catalog leaf whose forward link is stale must not hide the other
    # leaves; an emulator can leave the link pointing at an old node.
    spec = importlib.util.spec_from_file_location("mac_hfs", tool)
    mac_hfs = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mac_hfs)
    tree = bytearray(1024)
    tree[0:512] = leaf_node([(b"", b"")])
    tree[512:1024] = leaf_node([(b"", b"")])
    tree[0:4] = b"\x00\x00\x00\x00"
    records = list(mac_hfs._Volume._btree_records(
        None, bytes(tree), 512, 1))
    assert len(records) == 2, "the unlinked catalog leaf was not read"

    print("ok    HFS data and resource forks copy out of an image")


main()
