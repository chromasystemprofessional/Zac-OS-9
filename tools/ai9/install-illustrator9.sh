#!/bin/sh
# Install the native Illustrator 9 workspace and bring the AI9 artwork over
# from the user's own copy in Old Dog.  The artwork stays in the user profile;
# nothing from Adobe is shipped with ZacOS.
set -eu

PREFIX=${PREFIX:-$HOME/.local/opt/inkscape-ai9}
PROFILE=${INKSCAPE_PROFILE_DIR:-$HOME/.config/inkscape-ai9}
AI9_SOURCE=${AI9_SOURCE:-$HOME/Classic/Adobe Illustrator 9.0}
AI9_DISK=${AI9_DISK:-$HOME/Classic/Macintosh HD (PPC).dsk}
BUILD=${AI9_BUILD:-$HOME/Projects/inkscape-ai9/build}
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TOOLS=$(dirname "$HERE")
CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/zacos9/illustrator9

say() { printf '%s\n' "$*"; }
die() { printf 'install-illustrator9: %s\n' "$*" >&2; exit 1; }

# 1. The native fork itself.
if [ ! -x "$PREFIX/bin/inkscape" ]; then
    [ -d "$BUILD" ] || die "no Inkscape-AI9 build at $BUILD; build it first (see CONTRIBUTING.md)"
    say "Installing Inkscape-AI9 into $PREFIX"
    cmake --install "$BUILD" --prefix "$PREFIX" >/dev/null
fi

# 2. The user's own Illustrator 9 app is the source of the artwork.
if ! ls "$AI9_SOURCE/.rsrc/"Adobe\ Illustrator* >/dev/null 2>&1; then
    if [ -f "$AI9_DISK" ]; then
        say "Reading Illustrator 9 from $AI9_DISK"
        rm -rf "$CACHE"
        mkdir -p "$CACHE"
        for name in "Adobe Illustrator® 9.0" "Adobe Illustrator 9.0"; do
            rm -rf "$CACHE/app"
            python3 "$TOOLS/mac-hfs.py" --image "$AI9_DISK" \
                --source "$name" --destination "$CACHE/app" >/dev/null 2>&1 || true
            if [ -d "$CACHE/app/.rsrc" ]; then
                AI9_SOURCE="$CACHE/app"
                break
            fi
        done
        [ -d "$AI9_SOURCE/.rsrc" ] || die "Illustrator 9 was not found in $AI9_DISK"
    else
        die "no Illustrator 9 installation found; pass AI9_SOURCE=/path/to/Adobe Illustrator 9.0"
    fi
fi

mkdir -p "$PROFILE"
say "Extracting AI9 icons into $PROFILE/icons/AI9"
python3 "$HERE/ai9-assets.py" --source "$AI9_SOURCE" --profile "$PROFILE"
python3 "$HERE/ai9-cursors.py" --source "$AI9_SOURCE" --profile "$PROFILE" \
    --dash "$PREFIX/share/inkscape/icons/Dash/cursors"

# The extracted AI9 set has no Shape Builder or Symbol Sprayer icon. Borrow
# Inkscape's symbolic tools for those two new toolbox buttons, keeping any
# icon the user already put there.
copy_tool_icon() {
    name=$1
    source=$2
    fallback=$3
    dest="$PROFILE/icons/AI9/scalable/actions/$name.svg"
    [ -f "$dest" ] && return
    if [ -f "$source" ]; then
        cp "$source" "$dest"
    elif [ -f "$PROFILE/icons/AI9/scalable/actions/$fallback.svg" ]; then
        cp "$PROFILE/icons/AI9/scalable/actions/$fallback.svg" "$dest"
    fi
    if [ -f "$dest" ]; then
        cp "$dest" "$PROFILE/icons/AI9/symbolic/actions/$name-symbolic.svg" 2>/dev/null || true
    fi
}
copy_tool_icon ai9tool-shapebuilder \
    "$PREFIX/share/inkscape/icons/Dash/symbolic/actions/draw-booleans-symbolic.svg" \
    ai9tool-rect
copy_tool_icon ai9tool-spray \
    "$PREFIX/share/inkscape/icons/Dash/symbolic/actions/tool-spray-symbolic.svg" \
    ai9tool-brush
copy_tool_icon ai9tool-paintbucket \
    "$PREFIX/share/inkscape/icons/Dash/symbolic/actions/paint-solid-symbolic.svg" \
    ai9tool-brush

# 3. Profile defaults.  Never overwrite a profile the user has already tuned.
[ -f "$PROFILE/preferences.xml" ] || cp "$HERE/preferences-template.xml" "$PROFILE/preferences.xml"
[ -f "$PROFILE/dialogs-state-ai9.ini" ] || cp "$HERE/dialogs-state-ai9.ini" "$PROFILE/dialogs-state-ai9.ini"

# The AI9 keymap lives beside the fork's other keymaps, not in the profile.
# keys/default.xml is read as user overrides and would replace the defaults
# for every action it names; a copy of the CS2 map found there is moved aside
# (a real user override is kept).
KEYMAP=adobe-illustrator-ai9.xml
SHORTCUT=$KEYMAP
if [ -d "$PREFIX/share/inkscape/keys" ] &&
   [ -w "$PREFIX/share/inkscape/keys" ]; then
    cp "$HERE/$KEYMAP" "$PREFIX/share/inkscape/keys/$KEYMAP"
else
    # A system install's key directory belongs to root. Keep the keymap in
    # the user's profile instead, with the base bindings it includes.
    mkdir -p "$PROFILE/keys"
    cp "$HERE/$KEYMAP" "$PROFILE/keys/$KEYMAP"
    if [ -f "$PREFIX/share/inkscape/keys/inkscape.xml" ]; then
        cp "$PREFIX/share/inkscape/keys/inkscape.xml" "$PROFILE/keys/inkscape.xml"
    fi
    SHORTCUT="$PROFILE/keys/$KEYMAP"
fi
if [ ! -f "$PREFIX/share/inkscape/keys/$KEYMAP" ] &&
   [ ! -f "$PROFILE/keys/$KEYMAP" ]; then
    say "warning: $KEYMAP was not installed"
fi
mkdir -p "$PROFILE"
if [ -f "$PROFILE/keys/default.xml" ] &&
   grep -q 'name="Illustrator 9 workspace"' "$PROFILE/keys/default.xml"; then
    mv "$PROFILE/keys/default.xml" "$PROFILE/keys/default.xml.before-ai9-keymap"
    say "Moved the old copied keymap aside: $PROFILE/keys/default.xml.before-ai9-keymap"
fi
python3 - "$PROFILE/preferences.xml" "$SHORTCUT" <<'PY'
import os
import sys
import xml.etree.ElementTree as ET

path, keymap = sys.argv[1], sys.argv[2]
tree = ET.parse(path)
root = tree.getroot()
for group in root.iter("group"):
    if group.get("id") != "kbshortcuts":
        continue
    current = group.get("shortcutfile")
    # Leave a keymap the user picked deliberately alone; only replace the
    # CS2 name the workspace used to ship, an older AI9 name, or fill in a
    # missing value.
    if (current in (None, "", "adobe-illustrator-cs2.xml",
                    "adobe-illustrator-ai9.xml")
            or (current and os.path.basename(current) == os.path.basename(keymap))):
        group.set("shortcutfile", keymap)
        tree.write(path, encoding="UTF-8", xml_declaration=True)
    break
PY

# 4. Stable launcher, independent of the source checkout.
mkdir -p "$HOME/.local/bin"
cat > "$HOME/.local/bin/illustrator9" <<'LAUNCH'
#!/bin/sh
export INKSCAPE_AI9=1
export INKSCAPE_PROFILE_DIR="${INKSCAPE_PROFILE_DIR:-$HOME/.config/inkscape-ai9}"
state="$INKSCAPE_PROFILE_DIR/dialogs-state-ai9.ini"
target="$INKSCAPE_PROFILE_DIR/dialogs-state-ex.ini"
if [ -f "$state" ]; then
    rm -f "$target"
    cp "$state" "$target"
fi
exec "@PREFIX@/bin/inkscape" "$@"
LAUNCH
sed -i "s|@PREFIX@|$PREFIX|g" "$HOME/.local/bin/illustrator9"
chmod 755 "$HOME/.local/bin/illustrator9"

# 5. Desktop entry and icon.
mkdir -p "$HOME/.local/share/applications" "$HOME/.local/share/icons"
if [ ! -f "$HOME/.local/share/icons/illustrator9.png" ]; then
    cp "$HERE/illustrator9.png" "$HOME/.local/share/icons/illustrator9.png" 2>/dev/null || true
fi
cat > "$HOME/.local/share/applications/illustrator9-workspace.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=Illustrator 9 Workspace
Comment=Inkscape fork styled after Illustrator 9
Exec=$HOME/.local/bin/illustrator9 %F
Icon=$HOME/.local/share/icons/illustrator9.png
Terminal=false
Categories=Graphics;
MimeType=application/illustrator;application/pdf;image/svg+xml;
OnlyShowIn=ZacOS9;
DESKTOP

command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$HOME/.local/share/applications" >/dev/null 2>&1 || true
say "Done."
say "  app:      $PREFIX"
say "  launcher: $HOME/.local/bin/illustrator9"
say "  profile:  $PROFILE"
say "  entries:  $HOME/.local/share/applications/illustrator9-workspace.desktop"
