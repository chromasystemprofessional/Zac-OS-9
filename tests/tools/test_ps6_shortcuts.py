"""The Photoshop 6 shortcut audit.

usage: test_ps6_shortcuts.py PS6-SHORTCUTS
"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path


def run(tool, template, live, check=True):
    with tempfile.TemporaryDirectory(prefix="ps6-shortcuts-") as directory:
        root = Path(directory)
        (root / "template").write_text(template)
        (root / "live").write_text(live)
        args = [sys.executable, tool, "--template", str(root / "template"),
                "--live", str(root / "live"), "--json"]
        if check:
            args.append("--check")
        return subprocess.run(args, capture_output=True, text=True)


def main():
    tool = str(Path(sys.argv[1]).resolve())
    template = Path(tool).with_name("shortcutsrc-template").read_text()

    result = run(tool, template, template)
    assert result.returncode == 0, result.stderr
    rows = {row["tool"]: row for row in json.loads(result.stdout)}
    assert rows["Move"]["live"] == "exact", rows["Move"]
    assert rows["Elliptical Marquee"]["live"] == "exact", \
        rows["Elliptical Marquee"]
    assert rows["Hand"]["live"] == "none", rows["Hand"]
    assert rows["Hand"]["template"] == "cleared", rows["Hand"]
    print("ok    the complete workspace passes --check")

    missing = template.replace('(action "tools-move" "v")\n', "")
    result = run(tool, missing, missing)
    assert result.returncode == 1, result.stdout
    assert "Move" in result.stderr, result.stderr
    print("ok    a missing tool shortcut fails --check")

    conflict = template.replace(
        '(action "tools-ellipse-select" "<Shift>m")\n', "")
    conflict = conflict.replace('(action "tools-measure" "<Shift>i")\n', "")
    result = run(tool, conflict, conflict)
    assert result.returncode == 1, result.stdout
    rows = {row["tool"]: row for row in json.loads(result.stdout)}
    assert rows["Elliptical Marquee"]["live"] == "conflict:tools-measure", \
        rows["Elliptical Marquee"]
    print("ok    GIMP's Shift+M default is reported as a conflict")

    uncleared = template.replace('(action "tools-measure" "<Shift>i")\n', "")
    result = run(tool, uncleared, uncleared)
    assert result.returncode == 1, result.stdout
    rows = {row["tool"]: row for row in json.loads(result.stdout)}
    assert rows["Elliptical Marquee"]["template"].startswith("pinned+"), \
        rows["Elliptical Marquee"]
    print("ok    a conflicting default left on the key is reported")

    override = ('(action "quick-mask-toggle" "q")\n'
                '# (action "tools-align" "q")\n')
    result = run(tool, override, override, check=False)
    rows = {row["tool"]: row for row in json.loads(result.stdout)}
    assert rows["Quick Mask"]["live"] == "exact", rows["Quick Mask"]
    print("ok    an active binding wins over a commented GIMP default")


main()
