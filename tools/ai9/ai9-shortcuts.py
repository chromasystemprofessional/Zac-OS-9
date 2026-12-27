#!/usr/bin/env python3
"""Compare the AI9 workspace keymap with the shortcut map in the user's own
Illustrator 9.

Illustrator 9 stores its toolbox shortcuts as "(key)" suffixes in the STR#
resource 275 of its resource fork. Nothing from Adobe is shipped: the report
reads the user's installed copy (usually ~/Classic/Adobe Illustrator 9.0) and
the workspace's Inkscape keymap.

usage:
  ai9-shortcuts.py [--ai9 DIR] [--keymap FILE] [--profile DIR]
                   [--keys-dir DIR] [--json] [--check]
"""

import argparse
import json
import os
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from macfont import resources  # noqa: E402

# The AI9 tool palette. STR# 275 does not list every tool (the shape,
# brush and paint tools are covered by other strings), so the known ones are
# added here. The key is the one printed in AI9's tool tip.
EXTRA_TOOLS = (
    ("Rectangle Tool", "M"),
    ("Ellipse Tool", "L"),
    ("Paintbrush Tool", "B"),
    ("Pencil Tool", "N"),
    ("Eyedropper Tool", "I"),
    ("Paint Bucket Tool", "K"),
    ("Gradient Tool", "G"),
    ("Mesh Tool", "U"),
    ("Free Transform Tool", "E"),
    ("Magic Wand Tool", "Y"),
    ("Lasso Tool", "Q"),
    ("Blend Tool", "W"),
    ("Shape Builder Tool", "Shift+M"),
    ("Symbol Sprayer Tool", "Shift+S"),
    ("Eraser Tool", "Shift+E"),
)

# AI9 name -> (Inkscape action, kind). "exact" means the same operation;
# "proxy" means Inkscape does it through another tool; None means there is
# no Inkscape equivalent.
TOOL_TARGETS = {
    "Selection Tool": ("win.tool-switch('Select')", "exact"),
    "Direct Selection Tool": ("win.tool-switch('Node')", "exact"),
    "Group Selection Tool": ("win.tool-switch('Select')", "proxy"),
    "Pen Tool": ("win.tool-switch('Pen')", "exact"),
    "Convert Anchor Point Tool": (None, "mode"),
    "Type Tool": ("win.tool-switch('Text')", "exact"),
    "Area Type Tool": ("win.tool-switch('Text')", "proxy"),
    "Path Type Tool": ("win.tool-switch('Text')", "proxy"),
    "Vertical Area Type Tool": ("win.tool-switch('Text')", "proxy"),
    "Vertical Path Type Tool": ("win.tool-switch('Text')", "proxy"),
    "Vertical Type Tool": ("win.tool-switch('Text')", "proxy"),
    "Rectangle Tool": ("win.tool-switch('Rect')", "exact"),
    "Rounded Rectangle Tool": ("win.tool-switch('Rect')", "proxy"),
    "Rectangle Center Tool": ("win.tool-switch('Rect')", "proxy"),
    "Rounded Rectangle Center Tool": ("win.tool-switch('Rect')", "proxy"),
    "Ellipse Tool": ("win.tool-switch('Arc')", "exact"),
    "Ellipse Center Tool": ("win.tool-switch('Arc')", "proxy"),
    "Paintbrush Tool": ("win.tool-switch('Calligraphic')", "proxy"),
    "Pencil Tool": ("win.tool-switch('Pencil')", "exact"),
    "Eyedropper Tool": ("win.tool-switch('Dropper')", "exact"),
    "Paint Bucket Tool": ("win.tool-switch('PaintBucket')", "exact"),
    "Gradient Tool": ("win.tool-switch('Gradient')", "exact"),
    "Gradient Vector Tool": ("win.tool-switch('Gradient')", "proxy"),
    "Mesh Tool": ("win.tool-switch('Mesh')", "exact"),
    "Mesh Editing Tool": ("win.tool-switch('Mesh')", "proxy"),
    "Scale Tool": ("win.tool-switch('Select')", "proxy"),
    "Rotate Tool": ("win.tool-switch('Select')", "proxy"),
    "Reflect Tool": ("win.tool-switch('Select')", "proxy"),
    "Shear Tool": ("win.tool-switch('Select')", "proxy"),
    "Free Transform Tool": ("win.tool-switch('Select')", "proxy"),
    "Scissors Tool": ("win.tool-switch('Eraser')", "proxy"),
    "Hand Tool": ("win.tool-switch('Select')", "proxy"),
    "Measure Tool": (None, "none"),
    "Page Tool": ("win.tool-switch('Pages')", "proxy"),
    "Zoom Tool": ("win.tool-switch('Zoom')", "exact"),
    "Blend Tool": ("win.tool-switch('LPETool')", "proxy"),
    "Auto Trace Tool": (None, "none"),
    "Magic Wand Tool": ("win.tool-switch('Select')", "proxy"),
    "Lasso Tool": ("win.tool-switch('Select')", "proxy"),
    "Symbol Sprayer Tool": ("win.tool-switch('Spray')", "proxy"),
    "Eraser Tool": ("win.tool-switch('Eraser')", "exact"),
    "Shape Builder Tool": ("win.tool-switch('Booleans')", "proxy"),
    "Add Anchor Point Tool": (None, "mode"),
    "Delete Anchor Point Tool": (None, "mode"),
    "Column Graph Tool": ("win.tool-switch('Pages')", "proxy"),
    "Stacked Column Graph Tool": ("win.tool-switch('Pages')", "proxy"),
    "Line Graph Tool": ("win.tool-switch('Pages')", "proxy"),
    "Pie Graph Tool": ("win.tool-switch('Pages')", "proxy"),
    "Area Graph Tool": ("win.tool-switch('Pages')", "proxy"),
    "Scatter Graph Tool": ("win.tool-switch('Pages')", "proxy"),
    "Bar Graph Tool": ("win.tool-switch('Pages')", "proxy"),
    "Stacked Bar Graph Tool": ("win.tool-switch('Pages')", "proxy"),
    "Radar Graph Tool": ("win.tool-switch('Pages')", "proxy"),
}

# Keys that AI9 uses only while another tool is active. They are not global
# toolbox shortcuts, so the keymap should not bind them.
CONTEXT_KEYS = {"+", "-"}


def find_resource_fork(source):
    source = Path(source).expanduser()
    candidates = [
        source / ".rsrc" / "Adobe Illustrator\u00ae 9.0",
        source / ".rsrc" / "Adobe Illustrator 9.0",
        source / "Adobe Illustrator\u00ae 9.0",
        source / "Adobe Illustrator 9.0",
    ]
    if source.is_file():
        return source
    for path in candidates:
        if path.is_file():
            return path
    return None


def read_str_list(body):
    """The strings in a STR# resource, in order."""
    if len(body) < 2:
        return []
    count = int.from_bytes(body[:2], "big")
    out, pos = [], 2
    for _ in range(count):
        if pos >= len(body):
            break
        size = body[pos]
        out.append(body[pos + 1:pos + 1 + size].decode("mac_roman", "replace"))
        pos += 1 + size
    return out


def ai9_tools(fork_path):
    """[(tool name, key, source)] from the user's own AI9."""
    res = resources(Path(fork_path).read_bytes())
    try:
        body = res["STR#"][275][1]
    except KeyError:
        raise SystemExit(f"ai9-shortcuts: {fork_path} has no STR# 275")
    found = {}
    for text in read_str_list(body):
        match = re.match(r"^(.*?)\s+\(([^)]+)\)$", text)
        if match:
            found[(match.group(1), match.group(2))] = "STR# 275"
    for name, key in EXTRA_TOOLS:
        found.setdefault((name, key), "tool palette")
    return [(name, key, source) for (name, key), source in found.items()]


def key_token(key):
    """AI9's printed key -> the token used in an Inkscape keys attribute."""
    key = key.strip()
    if key in ("+", "-"):
        return key
    if key.startswith("Shift+"):
        return "<shift>" + key[len("Shift+"):].lower()
    return key.lower()


def load_keymap(path, seen=None):
    """Direct <bind> entries in an Inkscape keymap, following xi:include.

    Returns (action, accel) in document order, including the files pulled in
    by xi:include. Missing includes are ignored (the application does the
    same, apart from a warning)."""
    path = Path(path).expanduser()
    seen = set() if seen is None else seen
    key = path.resolve()
    if key in seen:
        return []
    seen.add(key)
    if not path.is_file():
        return []
    root = ET.parse(path).getroot()
    binds = []
    for child in root:
        tag = child.tag.rsplit("}", 1)[-1]
        if tag == "include":
            href = child.get("href")
            if href:
                binds.extend(load_keymap(path.parent / href, seen))
        elif tag == "bind":
            gaction, keys = child.get("gaction"), child.get("keys")
            if gaction and keys:
                for accel in keys.split(","):
                    accel = accel.strip()
                    if accel:
                        binds.append((gaction, accel))
    return binds


def apply_binds(binds, user, action_keys, mapping):
    """Apply shortcut entries the way Inkscape's Shortcuts::add_shortcut does.

    A system bind adds to the action's list; a user bind replaces the action's
    list first. Every key is removed from whoever held it before."""
    if user:
        for action in {action for action, _ in binds}:
            for accel in action_keys.pop(action, set()):
                if mapping.get(accel) == action:
                    del mapping[accel]
    for action, accel in binds:
        old = mapping.get(accel)
        if old is not None:
            action_keys.get(old, set()).discard(accel)
        action_keys.setdefault(action, set()).add(accel)
        mapping[accel] = action


def keymap_from_profile(profile, keys_dir):
    """The keymap the workspace actually loads, with user overrides applied."""
    profile = Path(profile).expanduser()
    prefs = profile / "preferences.xml"
    shortcut = None
    if prefs.is_file():
        for group in ET.parse(prefs).getroot().iter("group"):
            if group.get("id") == "kbshortcuts":
                shortcut = group.get("shortcutfile")
                break
    if not shortcut:
        return None, None, "no shortcutfile in preferences.xml"
    path = Path(shortcut)
    if not path.is_absolute():
        path = Path(keys_dir).expanduser() / shortcut
        if not path.is_file():
            profile_path = profile / "keys" / shortcut
            if profile_path.is_file():
                path = profile_path
    action_keys, mapping = {}, {}
    if path.is_file():
        apply_binds(load_keymap(path), False, action_keys, mapping)
        note = str(path)
    else:
        note = f"missing keymap: {path}"
    user_file = profile / "keys" / "default.xml"
    if user_file.is_file():
        apply_binds(load_keymap(user_file), True, action_keys, mapping)
        note += f"; user override {user_file}"
    return mapping, action_keys, note


def action_label(action):
    match = re.search(r"tool-switch\('([^']+)'\)", action)
    return match.group(1) if match else action


def first_existing(candidates):
    for candidate in candidates:
        path = Path(candidate).expanduser()
        if path.exists():
            return str(path)
    return str(Path(candidates[0]).expanduser())


def default_keys_dir():
    return first_existing((
        "~/.local/opt/inkscape-ai9/share/inkscape/keys",
        "/usr/lib/zacos9/illustrator9/share/inkscape/keys",
        "/usr/share/inkscape/keys",
    ))


def default_toolbar():
    return first_existing((
        "~/.local/opt/inkscape-ai9/share/inkscape/ui/toolbar-tool.ui",
        "/usr/lib/zacos9/illustrator9/share/inkscape/ui/toolbar-tool.ui",
        "/usr/share/inkscape/ui/toolbar-tool.ui",
    ))


def toolbox_targets(path):
    """Tool targets present in the AI9 floating toolbox, or None if unknown."""
    path = Path(path).expanduser()
    if not path.is_file():
        return None
    root = ET.parse(path).getroot()
    targets = set()
    for obj in root.iter("object"):
        action = target = None
        for prop in obj.findall("property"):
            if prop.get("name") == "action-name":
                action = prop.text
            elif prop.get("name") == "action-target":
                target = prop.text
        if action == "win.tool-switch" and target:
            targets.add(target.strip().strip("'"))
    return targets


def report(tools, mapping, toolbox=None):
    """One row per AI9 tool, but a shared key is judged as a group.

    AI9 prints the same letter for context variants (A, H, O, P, T, W, J).
    The workspace can only bind one Inkscape action to that letter, so the
    group passes when the bound action is one of the tools' targets; the
    other members are reported as sharing the key rather than as failures."""
    by_key = {}
    for name, key, source in tools:
        target, kind = TOOL_TARGETS.get(name, (None, "unknown"))
        by_key.setdefault(key_token(key), []).append((name, key, target, kind, source))

    rows, exact, proxy, missing, absent, none = [], 0, 0, 0, 0, 0
    for token, members in by_key.items():
        actual = mapping.get(token)
        targets = {target for _, _, target, kind, _ in members
                   if target and kind not in ("none", "mode")}
        if token in CONTEXT_KEYS:
            rows.extend((name, key, target, "context", source)
                        for name, key, target, _, source in members)
            continue
        for name, key, target, kind, source in members:
            if kind in ("none", "mode"):
                none += 1
                status = "no equivalent" if kind == "none" else "tool mode"
            elif actual is None:
                missing += 1
                status = "MISSING"
            elif actual == target:
                if kind == "proxy":
                    proxy += 1
                    status = "proxy"
                else:
                    exact += 1
                    status = "ok"
            elif actual in targets:
                status = f"shared key ({action_label(actual)})"
            else:
                missing += 1
                status = f"WRONG -> {actual}"
            if (toolbox is not None and target and target.startswith("win.tool-switch('")
                    and action_label(target) not in toolbox and status in ("ok", "proxy")):
                absent += 1
                status = "not in toolbox"
            rows.append((name, key, target, status, source))
    return rows, exact, proxy, missing, absent, none


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ai9", default="~/Classic/Adobe Illustrator 9.0",
                        help="the installed Illustrator 9 folder")
    parser.add_argument("--keymap", help="an Inkscape keymap to check directly")
    parser.add_argument("--profile", default="~/.config/inkscape-ai9",
                        help="the workspace profile (preferences.xml and keys/)")
    parser.add_argument("--keys-dir", default=default_keys_dir(),
                        help="where relative shortcutfile names are resolved")
    parser.add_argument("--toolbar", default=default_toolbar(),
                        help="the AI9 toolbox UI, to check which tools have buttons")
    parser.add_argument("--json", action="store_true", help="machine-readable output")
    parser.add_argument("--check", action="store_true",
                        help="exit 1 when an expected tool shortcut is missing or wrong")
    args = parser.parse_args(argv)

    fork = find_resource_fork(args.ai9)
    if not fork:
        raise SystemExit(f"ai9-shortcuts: no Illustrator 9 resource fork under {args.ai9}")
    tools = ai9_tools(fork)

    if args.keymap:
        action_keys, mapping = {}, {}
        apply_binds(load_keymap(args.keymap), False, action_keys, mapping)
        note = args.keymap
    else:
        mapping, action_keys, note = keymap_from_profile(args.profile, args.keys_dir)
        if mapping is None:
            raise SystemExit(f"ai9-shortcuts: {note}")
        mapping = mapping or {}

    toolbox = toolbox_targets(args.toolbar)
    rows, exact, proxy, missing, absent, none = report(tools, mapping, toolbox)
    if args.json:
        print(json.dumps({
            "keymap": note,
            "rows": [
                {"tool": name, "key": key, "target": target,
                 "status": status, "source": source}
                for name, key, target, status, source in rows
            ],
            "exact": exact, "proxy": proxy, "missing": missing,
            "no_toolbox_button": absent, "none": none,
        }, indent=2))
    else:
        print(f"keymap: {note}")
        print(f"{'AI9 tool':32s} {'key':7s} {'Inkscape action':34s} status")
        for name, key, target, status, source in rows:
            print(f"{name[:32]:32s} {key:7s} {(target or '-'):34s} {status}")
        print(f"\n{exact} exact, {proxy} proxy, {missing} missing/wrong, "
              f"{absent} not in the AI9 toolbox, "
              f"{none} without an Inkscape equivalent")
        if absent:
            print("note: a key bound to a tool without a toolbox button may "
                  "still work; tests/ai9/test_tool_shortcuts.py checks it live.")
        if "default.xml" in note:
            print("note: keys/default.xml is a user override; it replaces the "
                  "bindings of every action it lists.")
    if args.check and (missing or exact + proxy == 0):
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
