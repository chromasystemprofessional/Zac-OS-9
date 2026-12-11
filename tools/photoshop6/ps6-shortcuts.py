#!/usr/bin/env python3
"""Compare the Photoshop 6 toolbox shortcuts with the workspace keymap.

Photoshop 6's toolbox keys and tool families come from its own toolbox tool
tips; its Help pages describe the tools but do not print the keys as text.
GIMP has no Hand, History Brush, Notes, Slice or path-selection tool, so
those rows report the closest substitute or no equivalent.

The template is the workspace's fixed shortcut file.  A key the workspace
does not pin or clear falls back to GIMP's own default; that is how Shift+M
used to select Measure instead of the elliptical marquee.  The conflicting
GIMP 3.0 defaults are listed here so the report also works with a partial
template or a freshly copied profile.

usage:
  ps6-shortcuts.py [--template FILE] [--live FILE] [--json] [--check]
"""

import argparse
import json
import re
import sys
from pathlib import Path

# Photoshop 6 tool, printed shortcut, expected GIMP action, kind, note.
# "exact" is the same tool, "group" is another tool in the same GIMP group,
# "proxy" is the closest substitute for a missing Photoshop tool, and None
# means Photoshop has a tool that GIMP does not.
PS6 = [
    ("Move", "V", "tools-move", "exact", ""),
    ("Rectangular Marquee", "M", "tools-rect-select", "exact", ""),
    ("Elliptical Marquee", "Shift+M", "tools-ellipse-select", "exact",
     "second marquee tool; no single-row/column marquee"),
    ("Lasso", "L", "tools-free-select", "exact", ""),
    ("Polygonal/Magnetic Lasso", "Shift+L", None, "none",
     "the free-select tool has a polygonal mode; no magnetic lasso"),
    ("Magic Wand", "W", "tools-fuzzy-select", "exact", ""),
    ("Crop", "C", "tools-crop", "exact", ""),
    ("Slice", "K", "tools-iscissors", "proxy",
     "workspace substitute; GIMP has no slice tool"),
    ("Slice Select", "Shift+K", None, "none", "no slice selection"),
    ("Airbrush", "J", "tools-airbrush", "exact", ""),
    ("Paintbrush", "B", "tools-paintbrush", "exact", ""),
    ("Pencil", "Shift+B", "tools-pencil", "exact", "second paint tool"),
    ("Clone Stamp", "S", "tools-clone", "exact", ""),
    ("Pattern Stamp", "Shift+S", "tools-perspective-clone", "proxy",
     "no pattern stamp; Clone can use a pattern source"),
    ("History Brush", "Y", None, "none", "no history brush"),
    ("Art History Brush", "Shift+Y", None, "none", ""),
    ("Eraser", "E", "tools-eraser", "exact", ""),
    ("Background/Magic Eraser", "Shift+E", None, "none",
     "the eraser has modes, not separate tools"),
    ("Gradient", "G", "tools-gradient", "exact", ""),
    ("Paint Bucket", "Shift+G", "tools-bucket-fill", "exact", ""),
    ("Blur", "R", "tools-convolve", "exact", ""),
    ("Sharpen/Smudge", "Shift+R", "tools-smudge", "group",
     "Sharpen is a mode of Blur/Sharpen; Smudge is separate"),
    ("Dodge", "O", "tools-dodge-burn", "exact", ""),
    ("Burn/Sponge", "Shift+O", None, "none",
     "Burn is a mode of Dodge/Burn; no sponge"),
    ("Pen", "P", "tools-vector", "proxy", "GIMP path tool"),
    ("Freeform/Magnetic Pen", "Shift+P", None, "none",
     "no freeform or magnetic pen"),
    ("Type", "T", "tools-text", "exact", ""),
    ("Vertical Type", "Shift+T", None, "none",
     "GIMP has no separate vertical type tool"),
    ("Shape", "U", "tools-unified-transform", "proxy",
     "GIMP has no shape tool"),
    ("Line/Custom Shape", "Shift+U", None, "none", ""),
    ("Eyedropper", "I", "tools-color-picker", "exact", ""),
    ("Color Sampler/Measure", "Shift+I", "tools-measure", "exact",
     "no colour sampler; Shift+I goes to Measure"),
    ("Hand", "H", None, "none", "hold Space to pan"),
    ("Zoom", "Z", "tools-zoom", "exact", ""),
    ("Direct Selection", "A", None, "none",
     "no path component selection"),
    ("Path Component Selection", "Shift+A", None, "none",
     "no path component selection"),
    ("Notes", "N", None, "none", "no annotation tool"),
    ("Audio Annotation", "Shift+N", None, "none", "no annotation tool"),
    ("Quick Mask", "Q", "quick-mask-toggle", "exact", ""),
    ("Screen Mode", "F", "view-fullscreen", "proxy",
     "GIMP has one fullscreen toggle, not three screen modes or a reverse cycle"),
    ("Swap Colors", "X", "context-colors-swap", "exact", ""),
    ("Default Colors", "D", "context-colors-default", "exact", ""),
]

# The tool name GIMP shows in Tool Options, used by ps6-live-check.py.
TOOL_LABELS = {
    "tools-move": ("Move",),
    "tools-rect-select": ("Rectangle Select",),
    "tools-ellipse-select": ("Ellipse Select",),
    "tools-free-select": ("Free Select",),
    "tools-fuzzy-select": ("Fuzzy Select",),
    "tools-crop": ("Crop",),
    "tools-iscissors": ("Scissors Select",),
    "tools-airbrush": ("Airbrush",),
    "tools-paintbrush": ("Paintbrush",),
    "tools-pencil": ("Pencil",),
    "tools-clone": ("Clone",),
    "tools-perspective-clone": ("Perspective Clone",),
    "tools-eraser": ("Eraser",),
    "tools-gradient": ("Gradient",),
    "tools-bucket-fill": ("Bucket Fill",),
    "tools-convolve": ("Blur / Sharpen",),
    "tools-smudge": ("Smudge",),
    "tools-dodge-burn": ("Dodge / Burn",),
    "tools-vector": ("Paths",),
    "tools-text": ("Text",),
    "tools-unified-transform": ("Unified Transform",),
    "tools-color-picker": ("Colour Picker", "Color Picker"),
    "tools-measure": ("Measure",),
    "tools-zoom": ("Zoom",),
}

# GIMP 3.0's defaults for the tools that collide with a Photoshop key.
GIMP_DEFAULTS = {
    "tools-align": ("q",),
    "tools-by-color-select": ("<shift>o",),
    "tools-flip": ("<shift>f",),
    "tools-handle-transform": ("<shift>l",),
    "tools-heal": ("h",),
    "tools-measure": ("<shift>m",),
    "tools-mypaint-brush": ("y",),
    "tools-pencil": ("n",),
    "tools-perspective": ("<shift>p",),
    "tools-rotate": ("<shift>r",),
    "tools-shear": ("<shift>h",),
    "tools-transform-3d": ("<shift>w",),
}

DEFAULT_KEYS = {}
for _action, _keys in GIMP_DEFAULTS.items():
    for _key in _keys:
        DEFAULT_KEYS.setdefault(_key, []).append(_action)

ACTION_RE = re.compile(r'^\(action\s+"([^"]+)"(?:\s+"([^"]*)")?\)$')


def normalise_key(key):
    """A Photoshop key or GIMP accelerator -> GIMP's lower-case form."""
    key = key.strip().lower()
    return key.replace("shift+", "<shift>")


class Binding:
    def __init__(self, action, active, others=()):
        self.action = action
        self.active = active
        self.others = tuple(others)

    @property
    def ambiguous(self):
        return bool(self.others)


class Keymap:
    """Actions and their effective keys from one shortcutsrc file."""

    def __init__(self, path=None):
        self.path = Path(path).expanduser() if path else None
        self.actions = {}   # action -> {"keys": set(), "active": bool,
                            #            "unbound": bool}
        self.by_key = {}    # key -> [(action, active)]

    @classmethod
    def read(cls, path):
        keymap = cls(path)
        if not path or not keymap.path.is_file():
            return keymap
        records = {}        # action -> [(keys, active)]
        for line in keymap.path.read_text(errors="replace").splitlines():
            text = line.strip()
            if not text:
                continue
            active = not text.startswith("#")
            if not active:
                text = text[1:].strip()
            match = ACTION_RE.match(text)
            if not match:
                continue
            action, raw = match.group(1), match.group(2)
            keys = tuple(normalise_key(key) for key in
                         re.split(r"[\s,]+", raw or "") if key)
            records.setdefault(action, []).append((keys, active))

        for action, entries in records.items():
            active = [keys for keys, is_active in entries if is_active]
            chosen = active if active else [keys for keys, _ in entries]
            keys = set().union(*chosen) if chosen else set()
            keymap.actions[action] = {
                "keys": keys,
                "active": bool(active),
                "unbound": not keys,
            }
        keymap._index()
        return keymap

    def _index(self):
        self.by_key = {}
        for action, record in self.actions.items():
            for key in record["keys"]:
                self.by_key.setdefault(key, []).append(
                    (action, record["active"]))

    def resolve(self, key, explicit_only=False):
        """The binding that wins for a key, or None.

        An uncommented action wins over a commented GIMP default.  Any other
        action left on the same key is reported through ``others``."""
        candidates = self.by_key.get(normalise_key(key), ())
        if explicit_only:
            candidates = [item for item in candidates if item[1]]
        if not candidates:
            return None
        active = [item for item in candidates if item[1]]
        if active:
            return Binding(active[0][0], True,
                           (item[0] for item in active[1:]))
        return Binding(candidates[0][0], False,
                       (item[0] for item in candidates[1:]))

    def clears(self, action, key):
        """Does an active line for ``action`` stop binding ``key``?"""
        record = self.actions.get(action)
        if not record or not record["active"]:
            return False
        return normalise_key(key) not in record["keys"]


def effective_keymap(layer, comments_as_defaults=False):
    """GIMP defaults with ``layer``'s active lines applied on top."""
    records = {action: set(keys) for action, keys in GIMP_DEFAULTS.items()}
    active = set()
    for action, record in layer.actions.items():
        if record["active"]:
            records[action] = set(record["keys"])
            active.add(action)
        elif comments_as_defaults:
            records[action] = set(record["keys"])

    keymap = Keymap()
    keymap.actions = {
        action: {"keys": keys, "active": action in active,
                 "unbound": not keys}
        for action, keys in records.items()
    }
    keymap._index()
    return keymap


def template_status(row, template):
    _tool, key, action, _kind, _note = row
    binding = template.resolve(key, explicit_only=True)
    defaults = DEFAULT_KEYS.get(normalise_key(key), ())
    uncleared = [name for name in defaults
                 if name != action and not template.clears(name, key)]
    if action is None:
        if binding:
            return "conflict:" + binding.action
        if uncleared:
            return "default:" + ",".join(uncleared)
        return "cleared" if defaults else "-"
    if binding and binding.action == action:
        return ("pinned+" + ",".join(uncleared)) if uncleared else "pinned"
    if binding:
        return "conflict:" + binding.action
    if template.actions.get(action):
        return "wrong key"
    return "not pinned"


def live_status(row, keymap):
    _tool, key, action, kind, _note = row
    binding = keymap.resolve(key)
    if binding and binding.ambiguous:
        names = ",".join((binding.action,) + binding.others)
        return "ambiguous:" + names
    if action is None:
        return ("conflict:" + binding.action) if binding else "none"
    if binding and binding.action == action:
        return kind
    if binding:
        return "conflict:" + binding.action
    return "missing"


def build_report(template, live):
    rows = []
    for row in PS6:
        tool, key, action, kind, note = row
        rows.append({
            "tool": tool,
            "ps6_key": key,
            "gimp_action": action,
            "kind": kind,
            "template": template_status(row, template),
            "live": live_status(row, live),
            "note": note,
        })
    return rows


def failures(rows):
    out = []
    for row in rows:
        if row["gimp_action"] is None:
            if row["template"].startswith(("conflict", "default")):
                out.append(f"{row['tool']}: template {row['template']}")
        elif row["template"] != "pinned":
            out.append(f"{row['tool']}: template {row['template']}")
        expected = row["kind"] if row["gimp_action"] is not None else "none"
        if row["live"] != expected:
            out.append(f"{row['tool']}: live {row['live']}, "
                       f"expected {expected}")
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    root = Path(__file__).resolve().parent
    parser.add_argument("--template", default=str(root / "shortcutsrc-template"),
                        help="workspace shortcut template")
    parser.add_argument("--live",
                        default="~/.config/gimp-photoshop6/shortcutsrc",
                        help="GIMP's saved shortcut map")
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--check", action="store_true",
                        help="exit 1 on a missing or conflicting binding")
    args = parser.parse_args()

    template = Keymap.read(args.template)
    live_file = Keymap.read(args.live)
    if live_file.path.is_file():
        live = effective_keymap(live_file, comments_as_defaults=True)
        source = str(live_file.path)
    else:
        live = effective_keymap(template)
        source = "template + GIMP defaults"

    rows = build_report(template, live)
    if args.json:
        print(json.dumps(rows, indent=2))
    else:
        print(f"{'Photoshop 6 tool':26s} {'key':9s} "
              f"{'GIMP action':27s} {'template':14s} live")
        for row in rows:
            print(f"{row['tool'][:26]:26s} {row['ps6_key']:9s} "
                  f"{(row['gimp_action'] or '-'):27s} "
                  f"{row['template']:14s} {row['live']}")
        counts = {}
        for row in rows:
            counts[row["live"]] = counts.get(row["live"], 0) + 1
        print(f"\n{source}")
        print(", ".join(f"{count} {label}"
                        for label, count in sorted(counts.items())))
        notes = [row for row in rows
                 if row["note"] and row["live"] not in ("exact", "none")]
        if notes:
            print("\nNotes:")
            for row in notes:
                print(f"  {row['tool']}: {row['note']}")

    failed = failures(rows)
    if args.check and failed:
        for line in failed:
            print("ps6-shortcuts: " + line, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
