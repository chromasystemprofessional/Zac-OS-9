#!/usr/bin/env python3
"""Cloecoal, the contributed UI font (issue #367): both faces exist and are
installed with ZacOS 9's TrueType fonts, name the same family, and carry the
accented Latin letters Portuguese and the other Latin languages use.

usage: test_cloecoal.py ASSETS_FONTS_DIR
"""
import sys
from pathlib import Path

try:
    from fontTools.ttLib import TTFont
except ImportError:
    print("skip: python3-fonttools isn't installed")
    sys.exit(77)

fonts = Path(sys.argv[1])
accented = "ÁÀÂÃÉÊÍÓÔÕÚÇáàâãéêíóôõúçüñ"
failures = 0


def check(ok, what):
    global failures
    print(("ok    " if ok else "FAIL  ") + what)
    failures += not ok


for style in ("Regular", "Italic"):
    path = fonts / f"Cloecoal-{style}.ttf"
    check(path.is_file(), f"Cloecoal-{style}.ttf is in assets/fonts")
    if not path.is_file():
        continue
    font = TTFont(str(path))
    check(font["name"].getDebugName(1) == "Cloecoal" and
          font["name"].getDebugName(2) == style,
          f"Cloecoal-{style}.ttf names its family and style")
    cmap = font.getBestCmap()
    missing = [ch for ch in accented if ord(ch) not in cmap]
    check(not missing, f"Cloecoal {style} covers the accented Latin letters")
    italic = bool(font["OS/2"].fsSelection & 1)
    check(italic == (style == "Italic"), f"Cloecoal {style} sets its italic flag")

sys.exit(1 if failures else 0)
