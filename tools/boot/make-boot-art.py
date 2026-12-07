#!/usr/bin/env python3
"""Regenerates the boot screen art from the masters in assets/boot (the dog
pictures are 512x512 with transparent around the art; the wordmark is made
here). Needs Pillow and a serif face; run from anywhere:

    python3 tools/boot/make-boot-art.py

Writes (and the results are committed, so a build needs no Pillow):
  assets/boot/happy-zac-Nx.png         Happy Zac, the start-up picture on white
  assets/boot/zacos-logo-Nx.png        the dog in the startup panel
  assets/boot/zacos-wordmark-Nx.png    "Zac OS 9", black and blue
      at the sizes lib/welcome.h asks for at scale N (N = 1..6)
  iso/config/bootloaders/grub-pc/zacos9-boot.png      GRUB on the live medium (800x600)
  iso/config/bootloaders/isolinux/splash.png          BIOS boot menu (640x480)
"""
import os
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
MAX_SCALE = 6
# base size at scale 1, from lib/welcome.h
ART = (
    ("happy-zac", 32, 32),
    ("zacos-logo", 72, 72),
    ("zacos-wordmark", 156, 44),
)
WORDMARK_MASTER = (1248, 352)  # 8x of 156x44, sharp at scale 6
WORDMARK_BLUE = (0x44, 0x55, 0xCC)


def p(*parts):
    return os.path.join(ROOT, *parts)


def serif(size):
    """A free Times-like face, never one of Apple's own."""
    for path in ("/usr/share/fonts/truetype/liberation/LiberationSerif-Regular.ttf",
                 "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf"):
        if os.path.exists(path):
            return ImageFont.truetype(path, size)
    sys.exit("make-boot-art: no free serif face (install fonts-liberation)")


def make_wordmark():
    """Draws "Zac" black and "OS" blue, squeezed to the panel's wordmark."""
    tw, th = WORDMARK_MASTER
    art_h = th - 32  # 2 px above and below at scale 1
    em = 500
    font = serif(em)
    cap = font.getbbox("Z")[3] - font.getbbox("Z")[1]
    em = max(1, round(em * art_h / cap))
    font = serif(em)
    gap = em // 4
    zac = font.getlength("Zac")
    wide = int(zac + gap + font.getlength("OS 9")) + 2 * em
    im = Image.new("RGBA", (wide, em * 2), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    baseline = em
    d.text((em // 2, baseline), "Zac", font=font, fill=(0, 0, 0, 255), anchor="ls")
    d.text((em // 2 + zac + gap, baseline), "OS 9", font=font, fill=WORDMARK_BLUE + (255,),
           anchor="ls")
    im = im.crop(im.getchannel("A").getbbox())
    # The original wordmark is narrower than Times: squeeze it to the panel's
    # 128 x 44, then leave a pixel of breathing room above and below.
    im = im.resize((tw, art_h), Image.LANCZOS)
    out = Image.new("RGBA", WORDMARK_MASTER, (0, 0, 0, 0))
    out.alpha_composite(im, (0, (th - art_h) // 2))
    out.save(p("assets", "boot", "zacos-wordmark.png"), optimize=True)
    print("wrote assets/boot/zacos-wordmark.png")


make_wordmark()
for name, width, height in ART:
    master = Image.open(p("assets", "boot", name + ".png")).convert("RGBA")
    for n in range(1, MAX_SCALE + 1):
        out = p("assets", "boot", f"{name}-{n}x.png")
        master.resize((width * n, height * n), Image.LANCZOS).save(out, optimize=True)
        print("wrote", os.path.relpath(out, ROOT))

tool = p("boot", "zacos9-bootlogo")
env = dict(os.environ, ZACOS9_BOOT_ART=p("assets", "boot"))
for w, h, out in ((800, 600, p("iso", "config", "bootloaders", "grub-pc", "zacos9-boot.png")),
                  (640, 480, p("iso", "config", "bootloaders", "isolinux", "splash.png"))):
    subprocess.run([sys.executable, tool, str(w), str(h), out], check=True, env=env)
    print("wrote", os.path.relpath(out, ROOT))
