#!/usr/bin/env python3
"""Convert a Type 1 PFB/PFA font to TrueType so Pango/GTK can use it."""
import sys, os, re
from fontTools.t1Lib import T1Font
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.filterPen import FilterPen
from fontTools.pens.transformPen import TransformPen
from fontTools.agl import toUnicode
from fontTools.misc.timeTools import timestampNow

class SeacPen(FilterPen):
    """Flatten Type 1 seac accents into the outline instead of components."""
    def __init__(self, outPen, charstrings):
        super().__init__(outPen)
        self.charstrings = charstrings
    def addComponent(self, glyphName, transformation):
        cs = self.charstrings.get(glyphName)
        if cs is not None:
            cs.draw(TransformPen(self, transformation))

WEIGHTS = {'thin':100,'ultralight':200,'extralight':200,'light':300,
           'regular':400,'medium':500,'semibold':600,'bold':700,
           'heavy':800,'black':900,'ultrablack':950,'extrabold':800}

def split_name(path, info):
    stem = os.path.splitext(os.path.basename(path))[0]
    if '-' in stem:
        family, style = stem.rsplit('-', 1)
    else:
        family, style = stem, ''
    family = family.replace('_', ' ')
    style = style.replace('_', ' ').strip()
    if not style:
        style = 'Regular'
    return family, style

def convert(src, dst):
    f = T1Font(src); f.parse()
    font = f.font
    info = font.get('FontInfo', {})
    family, style = split_name(src, info)
    charstrings = font['CharStrings']
    order = ['.notdef'] + [n for n in charstrings.keys() if n != '.notdef']
    glyphs = {}; metrics = {}; cmap = {}
    upem = 1000
    for name in order:
        cs = charstrings.get(name)
        ttpen = TTGlyphPen({})
        width = upem // 2
        if cs is not None:
            try: cs.decompile()
            except Exception: pass
            try:
                cu2qu = Cu2QuPen(ttpen, 1.0, reverse_direction=True)
                cs.draw(SeacPen(cu2qu, charstrings))
                width = int(round(getattr(cs, 'width', upem // 2)))
            except Exception as e:
                print(f'  {name}: {e}', file=sys.stderr)
        glyph = ttpen.glyph()
        glyphs[name] = glyph
        metrics[name] = (width, getattr(glyph, 'xMin', 0))
    enc = font.get('Encoding') or []
    for code, name in enumerate(enc):
        if name in charstrings:
            try: u = toUnicode(name)
            except Exception: u = ''
            if len(u) == 1: cmap[ord(u)] = name
    for name in order:
        if name in cmap.values(): continue
        try: u = toUnicode(name)
        except Exception: u = ''
        if len(u) == 1 and ord(u) not in cmap: cmap[ord(u)] = name
    bbox = font.get('FontBBox', (0, -200, 1000, 800))
    ascent = int(bbox[3]) if bbox[3] > 0 else 800
    descent = int(bbox[1]) if bbox[1] < 0 else -200
    weight_key = re.sub(r'[^a-z]', '', style.lower())
    weight = next((w for k, w in WEIGHTS.items() if k in weight_key), 400)
    italic = any(k in style.lower() for k in ('italic', 'oblique', 'slanted'))
    fb = FontBuilder(upem, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap(cmap)
    fb.setupGlyf(glyphs)
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=ascent, descent=descent, lineGap=0)
    ps = re.sub(r'[^A-Za-z0-9]', '', family) + '-' + re.sub(r'[^A-Za-z0-9]', '', style)
    fb.setupNameTable({
        'familyName': family, 'styleName': style, 'uniqueFontIdentifier': ps + ';1.000',
        'fullName': family if style.lower() == 'regular' else f'{family} {style}',
        'psName': ps, 'version': 'Version 1.000',
        'copyright': str(info.get('Notice') or ''), 'manufacturer': str(info.get('Manufacturer') or ''),
    })
    bold = weight >= 700 or 'bold' in style.lower()
    fs = (1 << 7)
    if bold: fs |= 1 << 5
    if italic: fs |= 1 << 0
    if not bold and not italic: fs |= 1 << 6
    fb.setupOS2(sTypoAscender=ascent, sTypoDescender=descent, sTypoLineGap=0,
                usWinAscent=max(ascent, 0), usWinDescent=max(-descent, 0),
                usWeightClass=weight, usWidthClass=5, fsType=0,
                fsSelection=fs, version=4)
    fb.font['OS/2'].recalcUnicodeRanges(fb.font)
    fb.setupPost(italicAngle=float(info.get('ItalicAngle', 0) or 0),
                 underlinePosition=int(info.get('UnderlinePosition', -100) or -100),
                 underlineThickness=int(info.get('UnderlineThickness', 50) or 50), isFixedPitch=0)
    mac = (1 << 0) if bold else 0
    if italic: mac |= 1 << 1
    fb.setupHead(unitsPerEm=upem, created=timestampNow(), modified=timestampNow(),
                 macStyle=mac)
    fb.save(dst)
    print(f'{os.path.basename(src)} -> {family} / {style}: {len(order)} glyphs, {len(cmap)} cmap')

def scan_and_convert(directory):
    from pathlib import Path
    root = Path(directory)
    outdir = root / "Type1-TTF"
    outdir.mkdir(exist_ok=True)
    count = 0
    for src in sorted(root.iterdir()):
        if src.suffix.lower() not in (".pfb", ".pfa") or not src.is_file():
            continue
        dst = outdir / (src.stem + ".ttf")
        if dst.exists() and dst.stat().st_mtime >= src.stat().st_mtime:
            continue
        try:
            convert(str(src), str(dst))
            count += 1
        except Exception as e:
            print(f"{src.name}: {e}", file=sys.stderr)
    print(f"converted {count} Type 1 font(s)")

if __name__ == '__main__':
    args = sys.argv[1:]
    if args and args[0] == "--scan":
        scan_and_convert(args[1] if len(args) > 1 else os.path.expanduser("~/.local/share/fonts"))
    elif len(args) >= 2:
        convert(args[0], args[1])
    else:
        print('usage: t1_to_ttf.py FONT.pfb OUT.ttf | --scan [FONTS_DIR]', file=sys.stderr)
        sys.exit(2)
