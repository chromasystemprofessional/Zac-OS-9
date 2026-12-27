#!/usr/bin/env python3
"""The Photoshop 6 setup helper installs GIMP, detects its process and ships
the shortcut audit.

GIMP is Debian's gimp package, not a separate workspace package; the helper
installs it when missing and the Classic Applications entry waits until the
workspace profile has actually been created.
"""

import json
import sys
from pathlib import Path

root = Path(sys.argv[1])

installer = (root / "tools/photoshop6/install-photoshop6.sh").read_text(encoding="utf-8")
assert "APPSTORE_HELPER" in installer and "install gimp" in installer, \
    "the installer does not install GIMP when it is missing"
assert "apt-get install -y gimp" in installer, \
    "the installer has no apt fallback when Software's helper is absent"
for process in ("gimp", "gimp-3.0", "gimp-3"):
    assert f"pgrep -x {process}" in installer, \
        f"the launcher does not detect a running {process} process"
assert "exec_quote(launcher)" in installer, \
    "the generated desktop entry does not quote the launcher path"
print("ok    the installer installs GIMP, detects GIMP 3 and quotes its desktop entry")

registry = json.loads((root / "share/zacos9/classic-apps.json").read_text(encoding="utf-8"))
ps6 = next(app for app in registry["apps"] if app["id"] == "photoshop-6")
native = ps6["native"]
assert native.get("package") == "gimp", native
assert native.get("ready") == "~/.config/gimp-photoshop6/icons/Photoshop6/index.theme", native
print("ok    the Classic Applications entry requires gimp and waits for the profile")

meson = (root / "meson.build").read_text(encoding="utf-8")
debian = (root / "debian/zacos9-session.install").read_text(encoding="utf-8")
baseline = (root / "tests/baseline/installed-files.txt").read_text(encoding="utf-8")
assert "tools/photoshop6/ps6-shortcuts.py" in meson, "meson.build does not install ps6-shortcuts.py"
assert "usr/share/zacos9/tools/photoshop6/ps6-shortcuts.py" in debian, \
    "zacos9-session.install does not package ps6-shortcuts.py"
assert "{prefix}/share/zacos9/tools/photoshop6/ps6-shortcuts.py" in baseline, \
    "installed-files.txt does not list ps6-shortcuts.py"
print("ok    the Photoshop 6 shortcut audit is installed and packaged")
