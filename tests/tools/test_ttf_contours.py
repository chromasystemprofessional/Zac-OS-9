#!/usr/bin/env python3
"""The TrueType copies trace each glyph's ink as one contour per piece.

Per-run rectangles left internal edges that met on different pixels at
fractional sizes (striped text). The builder now traces the union of the
ink cells: a plain H is one contour, and O has its outside plus its hole.
"""
import sys
from pathlib import Path

try:
    from fontTools.ttLib import TTFont
except ImportError:
    print("skip: python3-fonttools isn't installed")
    sys.exit(77)

fonts = Path(sys.argv[1])
expected = {"H": 1, "O": 2, "i": 2, "e": 2}
font = TTFont(fonts / "ZacOS9System-Regular.ttf")
cmap = font.getBestCmap()
glyf = font["glyf"]
for char, count in expected.items():
    glyph = glyf[cmap[ord(char)]]
    assert glyph.numberOfContours == count, (
        f"{char} has {glyph.numberOfContours} contours, expected {count}")
print("ok    glyph outlines are traced as ink contours")
