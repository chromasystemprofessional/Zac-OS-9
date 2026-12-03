#!/usr/bin/env python3
"""The CUPS rule that turns Adobe PostScript into PDF, and the filter it names.

usage: test_mime_convs.py CONVS
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

path = Path(sys.argv[1])
rules = [line.split() for line in path.read_text().splitlines()
         if line.strip() and not line.lstrip().startswith("#")]
expected = ["application/vnd.adobe-reader-postscript", "application/pdf", "0", "gstopdf"]
if expected not in rules:
    raise SystemExit(f"mime.convs: expected {expected}, found {rules}")

gstopdf = Path("/usr/lib/cups/filter/gstopdf")
gstoraster = Path("/usr/lib/cups/filter/gstoraster")
if not gstopdf.exists() or not gstoraster.exists():
    print("note: cups-filters isn't installed; checked the rule only")
    sys.exit(0)

postscript = (
    b"%!PS-Adobe-3.0\n"
    b"%%Creator: Adobe Acrobat\n"
    b"/Helvetica findfont 24 scalefont setfont\n"
    b"72 720 moveto (ZacOS printing test) show\n"
    b"showpage\n")
with tempfile.TemporaryDirectory() as directory:
    sample = Path(directory) / "test.ps"
    sample.write_bytes(postscript)
    result = subprocess.run(
        [str(gstopdf), "1", "test", "test", "1", "media=na_letter_8.5x11in", str(sample)],
        capture_output=True, timeout=60,
        env={**os.environ, "CUPS_SERVERBIN": str(gstopdf.parent.parent)})
    if result.returncode != 0 or not result.stdout.startswith(b"%PDF"):
        raise SystemExit(f"gstopdf failed: exit {result.returncode}: "
                         f"{result.stderr.decode(errors='replace')[-200:]}")

print("ok    Adobe PostScript is converted to PDF")
