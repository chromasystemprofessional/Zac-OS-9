#!/usr/bin/env python3
"""The AI9 setup helper ships and installs the keymap, cursors and launcher.

The release package only contains the application; these user-level pieces
must come from ZacOS's own tools and package lists so a fresh computer gets
the same workspace as a developer checkout.
"""

import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

root = Path(sys.argv[1])

installer = (root / "tools/ai9/install-illustrator9.sh").read_text(encoding="utf-8")
for needed in (
    "ai9-assets.py",
    "ai9-cursors.py",
    "preferences-template.xml",
    "dialogs-state-ai9.ini",
):
    assert needed in installer, f"the installer does not run or copy {needed}"

assert re.search(r"^KEYMAP=adobe-illustrator-ai9\.xml$", installer, re.MULTILINE), \
    "the installer does not name the AI9 keymap"
assert "$HERE/$KEYMAP" in installer, "the installer does not copy the AI9 keymap"
assert "ZACOS9_GTK_PORTAL=0" in installer, "the generated launcher lacks the GTK portal setting"
assert "ai9tool-shapebuilder" in installer, "the borrowed toolbox icons are not installed"
assert "Using the packaged launcher and Applications entry" not in installer, \
    "a packaged install would keep the package's stale launcher and desktop entry"
assert "exec \"@PREFIX@/bin/inkscape\"" in installer, "the launcher does not run the detected app"
print("ok    the installer sets up cursors, keymap, toolbox icons and the user launcher")

preferences = ET.parse(root / "tools/ai9/preferences-template.xml").getroot()
shortcut = None
for group in preferences.iter("group"):
    if group.get("id") == "kbshortcuts":
        shortcut = group.get("shortcutfile")
        break
assert shortcut == "adobe-illustrator-ai9.xml", shortcut
print("ok    a fresh profile selects the AI9 keymap")

meson = (root / "meson.build").read_text(encoding="utf-8")
debian = (root / "debian/zacos9-session.install").read_text(encoding="utf-8")
baseline = (root / "tests/baseline/installed-files.txt").read_text(encoding="utf-8")
for name in ("adobe-illustrator-ai9.xml", "ai9-cursors.py", "ai9-shortcuts.py"):
    assert f"tools/ai9/{name}" in meson, f"meson.build does not install {name}"
    assert f"usr/share/zacos9/tools/ai9/{name}" in debian, \
        f"zacos9-session.install does not package {name}"
    assert f"{{prefix}}/share/zacos9/tools/ai9/{name}" in baseline, \
        f"installed-files.txt does not list {name}"
print("ok    the AI9 keymap and helper scripts are installed and packaged")
