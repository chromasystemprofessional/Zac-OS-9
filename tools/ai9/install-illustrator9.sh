#!/bin/sh
# Install the native Illustrator 9 workspace and bring the AI9 artwork over
# from the user's own copy in Old Dog.  The artwork stays in the user profile;
# nothing from Adobe is shipped with ZacOS.
set -eu

PREFIX=${PREFIX:-}
if [ -z "$PREFIX" ]; then
    if [ -x /usr/lib/zacos9/illustrator9/bin/inkscape ]; then
        PREFIX=/usr/lib/zacos9/illustrator9
    else
        PREFIX=$HOME/.local/opt/inkscape-ai9
    fi
fi
PROFILE=${INKSCAPE_PROFILE_DIR:-$HOME/.config/inkscape-ai9}
AI9_SOURCE=${AI9_SOURCE:-$HOME/Classic/Adobe Illustrator 9.0}
AI9_DISK=${AI9_DISK:-$HOME/Classic/Macintosh HD (PPC).dsk}
BUILD=${AI9_BUILD:-$HOME/Projects/inkscape-ai9/build}
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TOOLS=$(dirname "$HERE")
CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/zacos9/illustrator9

say() { printf '%s\n' "$*"; }
die() { printf 'install-illustrator9: %s\n' "$*" >&2; exit 1; }

# 1. The native application.  Inkscape-AI9 gives the exact AI9 chrome; without
# it, the system Inkscape uses the same profile and the compositor's AI9 window
# rules, so the workspace still opens.
if [ ! -x "$PREFIX/bin/inkscape" ]; then
    if [ -d "$BUILD" ]; then
        say "Installing Inkscape-AI9 into $PREFIX"
        cmake --install "$BUILD" --prefix "$PREFIX" >/dev/null
    elif command -v inkscape >/dev/null 2>&1; then
        if ! mkdir -p "$PREFIX/bin" 2>/dev/null; then
            die "cannot write the Inkscape launcher into $PREFIX; install Inkscape-AI9 there first"
        fi
        ln -sf "$(command -v inkscape)" "$PREFIX/bin/inkscape"
        say "Inkscape-AI9 is not installed; using the system Inkscape at $(command -v inkscape)"
    else
        die "no Inkscape-AI9 build at $BUILD and Inkscape is not installed; install Inkscape first"
    fi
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

# 3. Profile defaults.  Never overwrite a profile the user has already tuned.
[ -f "$PROFILE/preferences.xml" ] || cp "$HERE/preferences-template.xml" "$PROFILE/preferences.xml"
[ -f "$PROFILE/dialogs-state-ai9.ini" ] || cp "$HERE/dialogs-state-ai9.ini" "$PROFILE/dialogs-state-ai9.ini"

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
Comment=Inkscape workspace styled after Illustrator 9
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
