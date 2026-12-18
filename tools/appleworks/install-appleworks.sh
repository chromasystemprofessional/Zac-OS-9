#!/bin/sh
# Install the native AppleWorks workspace for LibreOffice and bring the
# Starting Points artwork over from the user's own AppleWorks installation
# in Old Dog.  The artwork stays in the user profile; nothing from Apple is
# shipped with ZacOS.
set -eu

PREFIX=${PREFIX:-$HOME/.local}
PROFILE=${APPLEWORKS_PROFILE:-$HOME/.config/libreoffice-appleworks}
AW_SOURCE=${AW_SOURCE:-${CLASSIC_APP_PATH:-}}
AW_DISK=${AW_DISK:-$HOME/Classic/Macintosh HD (PPC).dsk}
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TOOLS=$(dirname "$HERE")
CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/zacos9/appleworks
LIBEXEC=$PREFIX/libexec/zacos9

say() { printf '%s\n' "$*"; }
die() { printf 'install-appleworks: %s\n' "$*" >&2; exit 1; }

command -v soffice >/dev/null 2>&1 || die "LibreOffice is not installed."
python3 -c 'import gi; gi.require_version("Gdk", "3.0"); gi.require_version("GdkPixbuf", "2.0"); gi.require_version("Gtk", "3.0")' 2>/dev/null || \
    die "Python GTK 3 is not installed (install python3-gi)."
python3 -c 'import PIL' 2>/dev/null || die "Python Pillow is not installed (install python3-pil)."
python3 -c 'import uno' 2>/dev/null || \
    say "Note: python3-uno is not installed; document conversion and the Writer default template will be unavailable."

# 1. The user's own AppleWorks is the source of the artwork.  An extracted
#    folder is easiest; otherwise the Macintosh HD image is read directly.
source_usable() {
    [ -n "$1" ] || return 1
    if [ -d "$1/.rsrc" ]; then
        return 0
    fi
    if [ -f "$1" ]; then
        case "$1" in
        *.sit|*.SIT|*.img|*.toast|*.iso|*.dmg) return 1 ;;
        esac
        return 0
    fi
    return 1
}

extract_sit() {
    sit=$1
    command -v unar >/dev/null 2>&1 || {
        say "unar is not installed; skipping $sit"
        return 1
    }
    rm -rf "$CACHE/sit"
    mkdir -p "$CACHE/sit"
    unar -o "$CACHE/sit" -f "$sit" >/dev/null 2>&1 || {
        say "Could not unpack $sit"
        return 1
    }
    found=$(find "$CACHE/sit" -maxdepth 3 -type d -name 'AppleWorks*' -print -quit)
    if [ -n "$found" ] && [ -d "$found/.rsrc" ]; then
        AW_SOURCE=$found
        return 0
    fi
    for candidate in "$CACHE/sit"/AppleWorks* "$CACHE/sit"/*/AppleWorks*; do
        [ -f "$candidate" ] || continue
        if [ -f "$(dirname "$candidate")/.rsrc/$(basename "$candidate")" ]; then
            AW_SOURCE=$candidate
            return 0
        fi
    done
    return 1
}

find_source() {
    for candidate in \
        "$AW_SOURCE" \
        "$HOME/Classic/AppleWorks 6" \
        "$HOME/Classic/AppleWorks 5" \
        "$HOME/Classic/Applications/AppleWorks 6" \
        "$HOME/Classic/Applications/AppleWorks 5" \
        "$HOME/Classic"/AppleWorks*.sit; do
        [ -n "$candidate" ] || continue
        case "$candidate" in
        *.sit|*.SIT)
            if [ -f "$candidate" ] && extract_sit "$candidate"; then
                return 0
            fi
            ;;
        *)
            if source_usable "$candidate"; then
                AW_SOURCE=$candidate
                return 0
            fi
            ;;
        esac
    done
    return 1
}

if ! find_source; then
    [ -f "$AW_DISK" ] || \
        die "no AppleWorks installation found; pass AW_SOURCE=/path/to/AppleWorks 6"
    say "Reading AppleWorks from $AW_DISK"
    rm -rf "$CACHE"
    mkdir -p "$CACHE"
    for name in \
        "Applications/AppleWorks 6" \
        "AppleWorks 6" \
        "AppleWorks 5" \
        "Applications/AppleWorks 5"; do
        rm -rf "$CACHE/app"
        python3 "$TOOLS/mac-hfs.py" --image "$AW_DISK" \
            --source "$name" --destination "$CACHE/app" >/dev/null 2>&1 || true
        if [ -d "$CACHE/app/.rsrc" ]; then
            AW_SOURCE="$CACHE/app"
            break
        fi
    done
    [ -n "$AW_SOURCE" ] && [ -d "$AW_SOURCE/.rsrc" ] || \
        die "AppleWorks was not found in $AW_DISK"
fi

# 2. Profile defaults.  The interface choices are merged in, so the user's
#    other LibreOffice preferences survive a reinstall.
mkdir -p "$PROFILE/user" "$PROFILE/.zacos9/art" "$PROFILE/.zacos9/templates"
say "Extracting AppleWorks artwork into $PROFILE"
python3 "$HERE/aw-assets.py" --source "$AW_SOURCE" --profile "$PROFILE"

if python3 -c 'import uno' 2>/dev/null; then
    python3 "$HERE/make-default-template.py" --profile "$PROFILE" || \
        say "Could not create the default Writer template; continuing."
fi
python3 "$HERE/configure-profile.py" --profile "$PROFILE"
if python3 -c 'import uno' 2>/dev/null; then
    python3 "$HERE/make-document-template.py" --profile "$PROFILE" || \
        say "Could not create the mixed AppleWorks document template; continuing."
fi

# 3. The Starting Points shell.  It is a per-user helper on purpose: the
#    setup can run from a source checkout, and the document engines are the
#    system's LibreOffice.
mkdir -p "$LIBEXEC" "$PREFIX/bin" "$HOME/.local/share/applications" \
    "$HOME/.local/share/icons"
cp "$HERE/appleworks-starting-points.py" "$LIBEXEC/appleworks-starting-points.py"
cp "$HERE/convert-appleworks.py" "$LIBEXEC/convert-appleworks.py"
chmod 755 "$LIBEXEC/appleworks-starting-points.py" "$LIBEXEC/convert-appleworks.py"

cat > "$PREFIX/bin/appleworks" <<LAUNCH
#!/bin/sh
profile="\${APPLEWORKS_PROFILE:-$HOME/.config/libreoffice-appleworks}"
export APPLEWORKS_PROFILE="\$profile"
export APPLEWORKS_ART="\${APPLEWORKS_ART:-\$profile/.zacos9/art}"
export APPLEWORKS_TEMPLATES="\${APPLEWORKS_TEMPLATES:-\$profile/.zacos9/templates}"
export GTK_THEME="\${GTK_THEME:-ZacOS9}"
export SAL_USE_VCLPLUGIN="\${SAL_USE_VCLPLUGIN:-gtk3}"
if [ -x "$LIBEXEC/appleworks-starting-points.py" ]; then
    exec python3 "$LIBEXEC/appleworks-starting-points.py" "\$@"
fi
profile_uri=\$(python3 -c 'import pathlib, sys; print(pathlib.Path(sys.argv[1]).as_uri())' "\$profile")
exec soffice "-env:UserInstallation=\$profile_uri" "\$@"
LAUNCH
chmod 755 "$PREFIX/bin/appleworks"

if [ -f "$PROFILE/.zacos9/art/app.png" ]; then
    cp "$PROFILE/.zacos9/art/app.png" "$HOME/.local/share/icons/appleworks.png"
    mkdir -p "$HOME/.local/share/icons/hicolor/128x128/mimetypes"
    cp "$PROFILE/.zacos9/art/app.png" \
        "$HOME/.local/share/icons/hicolor/128x128/mimetypes/application-x-appleworks-document.png"
fi

cat > "$HOME/.local/share/applications/appleworks-workspace.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=AppleWorks Workspace
Comment=LibreOffice workspace styled after AppleWorks
Exec="$PREFIX/bin/appleworks" %F
Icon=$HOME/.local/share/icons/appleworks.png
Terminal=false
Categories=Office;WordProcessor;Spreadsheet;Presentation;Graphics;Database;
MimeType=application/x-appleworks-document;application/vnd.oasis.opendocument.text;application/vnd.oasis.opendocument.text-template;application/vnd.oasis.opendocument.text-master;application/vnd.oasis.opendocument.spreadsheet;application/vnd.oasis.opendocument.spreadsheet-template;application/vnd.oasis.opendocument.presentation;application/vnd.oasis.opendocument.presentation-template;application/vnd.oasis.opendocument.graphics;application/vnd.oasis.opendocument.graphics-template;application/vnd.oasis.opendocument.database;application/vnd.oasis.opendocument.base;application/vnd.oasis.opendocument.chart;application/vnd.oasis.opendocument.formula;application/msword;application/vnd.ms-excel;application/vnd.ms-powerpoint;application/vnd.openxmlformats-officedocument.wordprocessingml.document;application/vnd.openxmlformats-officedocument.spreadsheetml.sheet;application/vnd.openxmlformats-officedocument.presentationml.presentation;application/rtf;text/rtf;
Keywords=AppleWorks;ClarisWorks;word processing;spreadsheet;database;drawing;presentation;
OnlyShowIn=ZacOS9;
StartupNotify=true
DESKTOP

command -v update-desktop-database >/dev/null 2>&1 && \
    update-desktop-database "$HOME/.local/share/applications" >/dev/null 2>&1 || true
command -v gtk-update-icon-cache >/dev/null 2>&1 && \
    gtk-update-icon-cache -q "$HOME/.local/share/icons" >/dev/null 2>&1 || true

say "Done."
say "  launcher: $PREFIX/bin/appleworks"
say "  profile:  $PROFILE"
say "  entries:  $HOME/.local/share/applications/appleworks-workspace.desktop"
