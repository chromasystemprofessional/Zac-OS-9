"""The fonts programs see in a ZacOS session (share/fontconfig/zacos9-fonts.conf):
the few the desktop draws with, then the faces chosen in Font Manager, whose
first choice is the Fonts folder's families (fontMacFamilies() in
shell/files/fonts.cpp, SHIPPED in shell/fontsettings/fontchoice.cpp);
through it fontconfig lists only those and the user's own fonts, which
zacos9/fonts-own.conf accepts by file; Helvetica, Arial and serif find their
stand-ins. Runs fc-list and fc-match against this computer's fonts.

usage: test_fonts_for_programs.py CONF FONTS_CPP FONTCHOICE_CPP
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

conf, fonts_cpp, fontchoice_cpp = Path(sys.argv[1]).resolve(), Path(sys.argv[2]), Path(sys.argv[3])
failures = 0


def check(ok, what):
    global failures
    print(("ok    " if ok else "FAIL  ") + what)
    failures += not ok


source = fonts_cpp.read_text()
body = source[source.index("const QStringList &fontMacFamilies()"):]
body = body[:body.index("};")]
families = re.findall(r'"([^"]+)"', body)
choice = fontchoice_cpp.read_text()
shipped_body = choice[choice.index("const char *const SHIPPED[]"):]
shipped = re.findall(r'"([^"]+)"', shipped_body[:shipped_body.index("};")])
check(families and shipped == families, "Font Manager's first choice is the Fonts folder's families, the same list")
accepted = re.findall(r'<patelt name="family"><string>([^<]+)</string>', conf.read_text())
# Noto Color Emoji is a program fallback, not a Fonts-folder face: it is
# accepted so browsers and other programs can draw emoji.
accepted_extra = {"Noto Color Emoji"}
check(accepted and set(accepted) <= set(families) | accepted_extra,
      "the rule accepts the few the desktop needs and the emoji fallback")
check("Cloecoal" in families and "Cloecoal" in accepted,
      "Cloecoal is a Fonts-folder UI family accepted in a session")


def first_choice(home):
    """What zacos9-fontsettings --update writes the first time: the shipped
    families (by family here; it lists each face)."""
    chosen = home / ".config/zacos9/fonts-chosen.conf"
    chosen.parent.mkdir(parents=True, exist_ok=True)
    chosen.write_text('<?xml version="1.0"?>\n<fontconfig><selectfont><acceptfont>' +
                      "".join(f'<pattern><patelt name="family"><string>{f}</string></patelt></pattern>'
                              for f in families) + '</acceptfont></selectfont></fontconfig>\n')


def fc(home, *args):
    env = {k: v for k, v in os.environ.items() if not k.startswith("XDG_")}
    env.update(FONTCONFIG_FILE=str(conf), HOME=str(home), XDG_CACHE_HOME=str(home / ".cache"),
               XDG_CONFIG_HOME=str(home / ".config"), XDG_DATA_HOME=str(home / ".local/share"))
    return subprocess.run(args, env=env, capture_output=True, text=True, timeout=120).stdout


def listed(home):
    """Each font's family: the first of its names (DejaVu's Condensed faces
    are also called "DejaVu Sans Condensed")."""
    return {line.split(",")[0] for line in fc(home, "fc-list", ":", "family").splitlines() if line}


with tempfile.TemporaryDirectory() as d:
    home = Path(d)
    first_choice(home)
    seen = listed(home)
    check(bool(seen) and seen <= set(families) | accepted_extra,
          f"programs see only those families and emoji ({len(seen)} installed here)")

    # Japanese text needs a CJK face; when the package is installed, the
    # session's allow-list must not hide it again.
    system_env = {k: v for k, v in os.environ.items() if k != "FONTCONFIG_FILE"}
    system_ja = subprocess.run(["fc-list", ":lang=ja", "family"], env=system_env,
                               capture_output=True, text=True, timeout=120).stdout
    if "Noto Sans CJK JP" in system_ja:
        check("Noto Sans CJK JP" in seen, "the Japanese font is visible to programs")
    else:
        print("skip  fonts-noto-cjk is not installed: Japanese allow-list not checked")
    system_emoji = subprocess.run(["fc-list", ":family=Noto Color Emoji", "family"],
                                  env=system_env, capture_output=True, text=True,
                                  timeout=120).stdout
    if system_emoji.strip():
        check("Noto Color Emoji" in seen, "the emoji font is visible to programs")
        for generic in ("sans-serif", "monospace"):
            check("Noto Color Emoji" in fc(home, "fc-match", "-s", generic),
                  f"{generic} falls back to Noto Color Emoji")
    else:
        print("skip  fonts-noto-color-emoji is not installed: emoji fallback not checked")
    if "Nimbus Sans" in seen:
        check('"Nimbus Sans"' in fc(home, "fc-match", "Helvetica"), "Helvetica finds Nimbus Sans")
    if "Nimbus Roman" in seen:
        check('"Nimbus Roman"' in fc(home, "fc-match", "serif"), "serif finds Nimbus Roman (Times)")
    if "Liberation Sans" in seen:
        check('"Liberation Sans"' in fc(home, "fc-match", "Arial"), "Arial finds Liberation Sans")

    # A font of the user's own: a copy of one the rule hides.
    everything = subprocess.run(["fc-list", "--format", "%{file}|%{family}\n"], capture_output=True,
                                text=True, timeout=120).stdout.splitlines()
    other = None
    for line in everything:
        file, _, fam = line.partition("|")
        # Noto Color Emoji is accepted as a fallback, not as a Fonts-folder
        # family, so it is a poor stand-in for the user's own font.
        if (file.endswith((".ttf", ".otf")) and fam and
                not set(fam.split(",")) & (set(families) | accepted_extra)):
            other = (file, fam)
            break
    if other is None:
        print("skip  no other font installed to stand in for the user's own")
    else:
        own = home / ".local/share/fonts" / ("Mine" + Path(other[0]).suffix)
        own.parent.mkdir(parents=True)
        shutil.copy(other[0], own)
        name = other[1].split(",")[0]
        check(name not in listed(home), "the user's own font is hidden until the Sniffer accepts it")
        accepts = home / ".config/zacos9/fonts-own.conf"
        accepts.parent.mkdir(parents=True, exist_ok=True)
        accepts.write_text('<?xml version="1.0"?>\n<fontconfig><selectfont><acceptfont><pattern>'
                           f'<patelt name="file"><string>{own}</string></patelt></pattern></acceptfont>'
                           '</selectfont></fontconfig>\n')
        check(name in listed(home), "accepted by file in fonts-own.conf, programs see it")

sys.exit(1 if failures else 0)
