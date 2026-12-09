"""Build the ZacOS 9 fonts as TrueType (assets/fonts/*.ttf) from the .pfont
sources, so that programs can set text in them too (the Fonts folder lists
them; share/fontconfig/zacos9-fonts.conf lets programs see them).

usage: build_ttf.py [--check | --collection PATH]

Each pixel becomes a square of the outline, 100 units on a side, in an em
of 100 units per pixel of the design size (12 px for System, 9 px for
Views), so that at that size, with hinting off, every edge lands on a
pixel boundary and the font renders exactly as the bitmap does; at other
sizes it scales as a pixel font would. Adjacent ink is traced as one
contour per piece (holes opposite), not one rectangle per pixel run, so
there are no seams where runs meet at a fractional scale. --collection
also writes the three faces into one TrueType collection for programs
that prefer a .ttc. The Views italic is the synthesised one the Finder
uses for alias names (build_fonts.italic_shift).

--check fails if the .ttf files are out of date (run from the test suite);
exits 77 (skipped) without fontTools.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from build_fonts import FONTS, ROOT, Font, italic_shift  # noqa: E402

PX = 100  # units per pixel
OUT_DIR = os.path.join(ROOT, "assets", "fonts")
# (font key, file, italic, design size in px)
FACES = [
    ("system", "ZacOS9System-Regular.ttf", False, 12),
    ("views", "ZacOS9Views-Regular.ttf", False, 9),
    ("views", "ZacOS9Views-Italic.ttf", True, 9),
]
VERSION = "1.000"
DATE = "Tue Oct 20 12:00:00 2026"


def glyph_name(cp):
    from fontTools.agl import UV2AGL
    return "space" if cp == 32 else UV2AGL.get(cp, f"uni{cp:04X}")


def runs(glyph, italic):
    """The glyph's ink as (x0, x1, y0, y1) in pixels, y up from the
    baseline: one rectangle per run of pixels in a row."""
    out = []
    for i, row in enumerate(glyph.rows):
        y = glyph.top + i
        dx = italic_shift(y) if italic else 0
        j = 0
        while j < len(row):
            if row[j] != "#":
                j += 1
                continue
            k = j
            while k < len(row) and row[k] == "#":
                k += 1
            out.append((j + dx, k + dx, -y, -y + 1))
            j = k
    return out


def rectangle(pen, x0, x1, y0, y1, hole=False):
    """A pixel-unit rectangle, clockwise (TrueType's outside), or
    counter-clockwise for a hole."""
    points = [(x0, y0), (x0, y1), (x1, y1), (x1, y0)]
    if hole:
        points.reverse()
    pen.moveTo((points[0][0] * PX, points[0][1] * PX))
    for x, y in points[1:]:
        pen.lineTo((x * PX, y * PX))
    pen.closePath()


def glyph_grid(glyph):
    """The glyph's ink as a boolean [row][column] matrix."""
    width = max([glyph.advance, 1] + [len(r) for r in glyph.rows])
    return [[ch == "#" for ch in row.ljust(width, ".")] for row in glyph.rows]


def ink_contours(grid):
    """The outline of the ink, as closed loops of grid vertices.

    Every edge between an ink and an empty cell is walked with the ink on
    its right. Adjacent rows and columns therefore join into one contour
    with no internal edges; separate pieces become separate loops, and
    holes come out with the opposite winding (for TrueType's non-zero
    rule). Per-run rectangles used to leave seams where they met at a
    fractional scale.
    """
    rows = len(grid)
    cols = len(grid[0]) if rows else 0

    def ink(r, c):
        return 0 <= r < rows and 0 <= c < cols and grid[r][c]

    edges = {}

    def add(start, end):
        edges.setdefault(start, []).append(end)

    for r in range(rows):
        for c in range(cols):
            if not grid[r][c]:
                continue
            if not ink(r - 1, c):
                add((r, c), (r, c + 1))
            if not ink(r, c + 1):
                add((r, c + 1), (r + 1, c + 1))
            if not ink(r + 1, c):
                add((r + 1, c + 1), (r + 1, c))
            if not ink(r, c - 1):
                add((r + 1, c), (r, c))

    def turn_rank(start, vertex, end):
        incoming = (vertex[0] - start[0], vertex[1] - start[1])
        outgoing = (end[0] - vertex[0], end[1] - vertex[1])
        right = (incoming[1], -incoming[0])
        left = (-right[0], -right[1])
        if outgoing == right:
            return 0
        if outgoing == incoming:
            return 1
        if outgoing == left:
            return 2
        return 3

    contours = []
    for start_vertex in list(edges):
        while edges.get(start_vertex):
            start = start_vertex
            cur = edges[start].pop()
            loop = [start, cur]
            prev = start
            while cur != start:
                options = edges.get(cur)
                if not options:
                    break
                nxt = min(options, key=lambda v: turn_rank(prev, cur, v))
                options.remove(nxt)
                loop.append(nxt)
                prev, cur = cur, nxt
            if loop and loop[-1] == start:
                loop.pop()
            if len(loop) >= 4:
                contours.append(loop)
    return contours


def simplify_contour(loop):
    """Drop vertices that sit in the middle of a straight edge."""
    points = list(loop)
    changed = True
    while changed and len(points) > 3:
        changed = False
        kept = []
        count = len(points)
        for i, cur in enumerate(points):
            prev = points[i - 1]
            nxt = points[(i + 1) % count]
            v1 = (cur[0] - prev[0], cur[1] - prev[1])
            v2 = (nxt[0] - cur[0], nxt[1] - cur[1])
            straight = v1[0] * v2[1] - v1[1] * v2[0] == 0
            forward = v1[0] * v2[0] + v1[1] * v2[1] > 0
            if straight and forward:
                changed = True
                continue
            kept.append(cur)
        points = kept
    return points


def emit_contour(pen, loop, vertex_to_xy):
    """Emit one traced loop as a closed TrueType contour."""
    points = [vertex_to_xy(vertex) for vertex in loop]
    if len(points) < 3:
        return
    pen.moveTo(points[0])
    for point in points[1:]:
        pen.lineTo(point)
    pen.closePath()


def build(font, italic, size):
    from fontTools.fontBuilder import FontBuilder
    from fontTools.misc.timeTools import timestampFromString
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    from fontTools.ttLib import newTable

    family = font.meta["name"]
    style = "Italic" if italic else "Regular"
    cap, xheight = font.meta["cap"], font.meta["xheight"]
    ascent = (font.meta["baseline"] + 1) * PX
    descent = -(font.meta["height"] - font.meta["baseline"] - 1) * PX
    upem = size * PX

    order = [".notdef"] + [glyph_name(cp) for cp in sorted(font.glyphs)]
    glyphs, metrics, cmap = {}, {}, {}
    pen = TTGlyphPen(None)
    rectangle(pen, 1, 6, 0, cap)
    rectangle(pen, 2, 5, 1, cap - 1, hole=True)
    glyphs[".notdef"] = pen.glyph()
    metrics[".notdef"] = (7 * PX, PX)
    for cp in sorted(font.glyphs):
        g = font.glyphs[cp]
        name = glyph_name(cp)
        pen = TTGlyphPen(None)
        ink = runs(g, italic)
        if italic:
            # The synthesised italic shifts each row by a whole pixel; keep
            # its crisp stair steps rather than slanting the contour edges
            # between rows.
            for x0, x1, y0, y1 in ink:
                rectangle(pen, x0, x1, y0, y1)
        else:
            # Trace the union of the ink cells instead of drawing every run
            # as its own rectangle: the old internal edges landed on
            # different pixels at fractional scales and made striped text.
            def vertex_to_xy(vertex, top=g.top):
                row, col = vertex
                return (col * PX, -(top + row) * PX + PX)
            for loop in ink_contours(glyph_grid(g)):
                loop = simplify_contour(loop)
                if len(loop) >= 3:
                    loop.reverse()  # TrueType's outer contours are clockwise
                    emit_contour(pen, loop, vertex_to_xy)
        glyphs[name] = pen.glyph()
        lsb = min(r[0] for r in ink) * PX if ink else 0
        metrics[name] = (g.advance * PX, lsb)
        cmap[cp] = name

    fb = FontBuilder(upem, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap(cmap)
    fb.setupGlyf(glyphs)
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=ascent, descent=descent, lineGap=0,
                             caretSlopeRise=2 if italic else 1, caretSlopeRun=1 if italic else 0)
    ps_name = family.replace(" ", "") + "-" + style
    fb.setupNameTable({
        "familyName": family,
        "styleName": style,
        "uniqueFontIdentifier": f"{ps_name};{VERSION}",
        "fullName": family if style == "Regular" else f"{family} {style}",
        "psName": ps_name,
        "version": f"Version {VERSION}",
        "copyright": "Copyright 2026 the ZacOS 9 project",
        "manufacturer": "ZacOS 9",
        "description": f"{family}: an original pixel font drawn for ZacOS 9, "
                       f"made for {size} px. Built from assets/fonts by tools/fonts/build_ttf.py.",
        "licenseDescription": "GNU General Public License version 3 or later",
        "licenseInfoURL": "https://www.gnu.org/licenses/gpl-3.0.html",
    })
    fb.setupOS2(
        sTypoAscender=ascent, sTypoDescender=descent, sTypoLineGap=0,
        usWinAscent=ascent, usWinDescent=-descent,
        sxHeight=xheight * PX, sCapHeight=cap * PX,
        version=4, usWeightClass=400, usWidthClass=5, fsType=0,
        # USE_TYPO_METRICS (bit 7), and REGULAR (6) or ITALIC (0).
        fsSelection=(1 << 7) | ((1 << 0) if italic else (1 << 6)),
        xAvgCharWidth=round(sum(m[0] for m in metrics.values()) / len(metrics)),
        achVendID="ZAC9",
    )
    fb.font["OS/2"].recalcUnicodeRanges(fb.font)
    fb.setupPost(italicAngle=-26.565 if italic else 0.0,
                 underlinePosition=-PX, underlineThickness=PX, isFixedPitch=0)
    # The baseline at y=0, and ppem forced to integers (a pixel font).
    stamp = timestampFromString(DATE)
    fb.setupHead(unitsPerEm=upem, created=stamp, modified=stamp, lowestRecPPEM=size,
                 flags=(1 << 0) | (1 << 3), macStyle=(1 << 1) if italic else 0)
    gasp = newTable("gasp")
    gasp.version = 1
    gasp.gaspRange = {0xFFFF: 0x000A}  # grayscale, symmetric smoothing; no grid fitting
    fb.font["gasp"] = gasp
    return fb.font


def describe(ttfont):
    """What matters of a font, to tell a stale file from a fresh one."""
    glyf, hmtx = ttfont["glyf"], ttfont["hmtx"]
    outlines = {}
    for name in ttfont.getGlyphOrder():
        coords, ends, flags = glyf[name].getCoordinates(glyf)
        outlines[name] = (list(map(tuple, coords)), list(ends), hmtx[name])
    names = {(r.nameID, r.platformID): r.toUnicode() for r in ttfont["name"].names}
    hhea, os2 = ttfont["hhea"], ttfont["OS/2"]
    return (outlines, ttfont.getBestCmap(), names, ttfont["head"].unitsPerEm,
            (hhea.ascent, hhea.descent, hhea.lineGap),
            (os2.sTypoAscender, os2.sTypoDescender, os2.usWinAscent, os2.usWinDescent, os2.fsSelection))


def main():
    try:
        import fontTools  # noqa: F401
        from fontTools.ttLib import TTFont
    except ImportError:
        print("skip: fontTools (python3-fonttools) isn't installed")
        sys.exit(77)
    args = sys.argv[1:]
    collection = None
    if args[:1] == ["--collection"]:
        if len(args) != 2:
            sys.exit("usage: build_ttf.py [--check | --collection PATH]")
        collection = args[1]
        args = []
    fonts = {key: Font(os.path.join(ROOT, "assets", "fonts", name)) for key, name in FONTS}
    built = []
    for key, file, italic, size in FACES:
        path = os.path.join(OUT_DIR, file)
        fresh = build(fonts[key], italic, size)
        if args == ["--check"]:
            if not os.path.exists(path) or describe(TTFont(path)) != describe(fresh):
                sys.exit(f"assets/fonts/{file} is out of date: run tools/fonts/build_ttf.py")
            continue
        fresh.save(path)
        built.append(fresh)
        print(f"{file}: {len(fresh.getGlyphOrder())} glyphs, {os.path.getsize(path)} bytes")
    if collection:
        from fontTools.ttLib import TTCollection
        os.makedirs(os.path.dirname(os.path.abspath(collection)), exist_ok=True)
        group = TTCollection()
        group.fonts = built
        group.save(collection)
        print(f"{collection}: {len(built)} faces")


if __name__ == "__main__":
    main()
