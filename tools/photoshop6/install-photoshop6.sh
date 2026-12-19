#!/bin/sh
# Install the native Photoshop 6 workspace for GIMP and bring the artwork
# over from the user's own Photoshop 6 installation in Old Dog.  The artwork
# stays in the user profile; nothing from Adobe is shipped with ZacOS.
set -eu

PREFIX=${PREFIX:-$HOME/.local}
PROFILE=${GIMP3_DIRECTORY:-$HOME/.config/gimp-photoshop6}
PS6_SOURCE=${PS6_SOURCE:-${CLASSIC_APP_PATH:-$HOME/Classic/Photoshop 6.0}}
PS6_DISK=${PS6_DISK:-$HOME/Classic/Macintosh HD (PPC).dsk}
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TOOLS=$(dirname "$HERE")
CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/zacos9/photoshop6
GIMP_DATA=${GIMP3_DATADIR:-/usr/share/gimp/3.0}

say() { printf '%s\n' "$*"; }
die() { printf 'install-photoshop6: %s\n' "$*" >&2; exit 1; }

command -v gimp >/dev/null 2>&1 || die "GIMP 3 is not installed."
[ -d "$GIMP_DATA/themes/Default" ] || die "no GIMP 3 data at $GIMP_DATA"

# 1. The user's own Photoshop 6 application is the source of the artwork.
find_source() {
    for candidate in \
        "$PS6_SOURCE" \
        "$HOME/Classic/Photoshop 6.0" \
        "$HOME/Classic/Adobe Photoshop 6.0" \
        "$HOME/Classic/Adobe® Photoshop® 6.0"; do
        if [ -d "$candidate/.rsrc" ] || [ -f "$candidate" ]; then
            PS6_SOURCE=$candidate
            return 0
        fi
    done
    return 1
}

if ! find_source; then
    [ -f "$PS6_DISK" ] || die "no Photoshop 6 installation found; pass PS6_SOURCE=/path/to/Photoshop 6.0"
    say "Reading Photoshop 6 from $PS6_DISK"
    rm -rf "$CACHE"
    mkdir -p "$CACHE"
    for name in "Adobe® Photoshop® 6.0" "Adobe Photoshop 6.0"; do
        rm -rf "$CACHE/app"
        python3 "$TOOLS/mac-hfs.py" --image "$PS6_DISK" \
            --source "$name" --destination "$CACHE/app" >/dev/null 2>&1 || true
        if [ -d "$CACHE/app/.rsrc" ]; then
            PS6_SOURCE="$CACHE/app"
            break
        fi
    done
    [ -d "$PS6_SOURCE/.rsrc" ] || die "Photoshop 6 was not found in $PS6_DISK"
fi

# 2. Profile defaults.  Never overwrite a profile the user has already tuned.
mkdir -p "$PROFILE" "$PROFILE/.zacos9"
say "Extracting Photoshop 6 artwork into $PROFILE"
python3 "$HERE/ps6-assets.py" --source "$PS6_SOURCE" --profile "$PROFILE" \
    --system-icons "$GIMP_DATA/icons"

[ -f "$PROFILE/gimprc" ] || cp "$HERE/gimprc-template" "$PROFILE/gimprc"
for name in sessionrc toolrc shortcutsrc; do
    cp "$HERE/${name}-template" "$PROFILE/.zacos9/$name"
    [ -f "$PROFILE/$name" ] || cp "$HERE/${name}-template" "$PROFILE/$name"
done

# 3. The Photoshop 6 GIMP theme.  Rebuild it from GIMP's Default theme so the
#    user gets the full widget set, then patch the System import to a local
#    copy and replace the light variant with the Photoshop 6 colours.
THEME=$PROFILE/themes/Photoshop6
rm -rf "$THEME"
mkdir -p "$THEME"
cp -a "$GIMP_DATA/themes/Default/." "$THEME/"
cp "$GIMP_DATA/themes/System/gimp.css" "$THEME/system.css"
sed -i 's#@import url("../System/gimp.css");#@import url("system.css");#' "$THEME/common.css"
cp "$HERE/themes/Photoshop6/gimp-light.css" "$THEME/gimp-light.css"
say "Installed the Photoshop6 GIMP theme"

# 4. Stable launcher.  It keeps one GIMP process for this profile and restores
#    the fixed Photoshop 6 dock layout on a cold start.  A system prefix (for
#    example the Illustrator 9 package's /usr/lib/zacos9/illustrator9) is not
#    writable by the user, so fall back to ~/.local instead of failing.
if ! mkdir -p "$PREFIX/bin" 2>/dev/null || [ ! -w "$PREFIX/bin" ]; then
    say "Cannot write to $PREFIX/bin; installing the launcher in $HOME/.local/bin"
    PREFIX=$HOME/.local
    mkdir -p "$PREFIX/bin"
fi
mkdir -p "$HOME/.local/share/applications" "$HOME/.local/share/icons"
cat > "$PREFIX/bin/photoshop6" <<'LAUNCH'
#!/bin/sh
profile="${GIMP3_DIRECTORY:-$HOME/.config/gimp-photoshop6}"
export GIMP3_DIRECTORY="$profile"

running=
for pid in $(pgrep -x gimp 2>/dev/null || true); do
    if [ -r "/proc/$pid/environ" ] && \
       tr '\0' '\n' < "/proc/$pid/environ" | grep -Fqx "GIMP3_DIRECTORY=$profile"; then
        running=1
        break
    fi
done

if [ -z "$running" ]; then
    for name in sessionrc toolrc shortcutsrc; do
        if [ -f "$profile/.zacos9/$name" ]; then
            cp "$profile/.zacos9/$name" "$profile/$name"
        fi
    done
    exec gimp --new-instance "$@"
fi
exec gimp "$@"
LAUNCH
chmod 755 "$PREFIX/bin/photoshop6"

cp "$PROFILE/photoshop6.png" "$HOME/.local/share/icons/photoshop6.png"

cat > "$HOME/.local/share/applications/photoshop6-workspace.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=Photoshop 6 Workspace
Comment=GIMP 3 workspace styled after Photoshop 6
Exec=$PREFIX/bin/photoshop6 %F
Icon=$HOME/.local/share/icons/photoshop6.png
Terminal=false
Categories=Graphics;2DGraphics;RasterGraphics;
MimeType=image/vnd.adobe.photoshop;image/x-photoshop;image/psd;image/x-psd;image/x-xcf;image/x-compressed-xcf;image/png;image/jpeg;image/gif;image/tiff;image/bmp;image/webp;image/x-tga;image/x-icon;image/x-portable-pixmap;image/x-portable-bitmap;image/x-portable-anymap;image/x-portable-graymap;application/pdf;image/svg+xml;
OnlyShowIn=ZacOS9;
StartupNotify=true
DESKTOP

command -v update-desktop-database >/dev/null 2>&1 && \
    update-desktop-database "$HOME/.local/share/applications" >/dev/null 2>&1 || true

say "Done."
say "  launcher: $PREFIX/bin/photoshop6"
say "  profile:  $PROFILE"
say "  entries:  $HOME/.local/share/applications/photoshop6-workspace.desktop"
