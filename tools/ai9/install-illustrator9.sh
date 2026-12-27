#!/bin/sh
# Install the native Illustrator 9 workspace and bring the AI9 artwork over
# from the user's own copy in Old Dog.  The artwork stays in the user profile;
# nothing from Adobe is shipped with ZacOS.
#
# The native Inkscape-AI9 application comes from the project's release when it
# is not already installed or built.  Its SHA-256 is checked against the
# release metadata before the package is installed through Software's helper.
set -eu

PREFIX=${PREFIX:-}
PROFILE=${INKSCAPE_PROFILE_DIR:-$HOME/.config/inkscape-ai9}
AI9_SOURCE=${AI9_SOURCE:-$HOME/Classic/Adobe Illustrator 9.0}
AI9_DISK=${AI9_DISK:-$HOME/Classic/Macintosh HD (PPC).dsk}
BUILD=${AI9_BUILD:-$HOME/Projects/inkscape-ai9/build}
HERE=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
TOOLS=$(dirname "$HERE")
CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/zacos9/illustrator9
ARCH=$(dpkg --print-architecture 2>/dev/null || echo amd64)
RELEASE_API=${AI9_RELEASE_API:-https://api.github.com/repos/chromasystemprofessional/inkscape-ai9/releases/latest}
PACKAGE_DEB=${AI9_PACKAGE_DEB:-}
APPSTORE_HELPER=${ZACOS9_APPSTORE_HELPER:-/usr/libexec/zacos9/zacos9-appstore-helper}
DEB=

say() { printf '%s\n' "$*"; }
die() { printf 'install-illustrator9: %s\n' "$*" >&2; exit 1; }

absolute_path() {
    case "$1" in
    /*) printf '%s\n' "$1" ;;
    *) printf '%s\n' "$(pwd)/$1" ;;
    esac
}

install_deb() {
    deb=$(absolute_path "$1")
    [ -f "$deb" ] || die "there is no package at $deb"
    [ "$(id -u)" -eq 0 ] || command -v pkexec >/dev/null 2>&1 ||
        die "installing the Illustrator 9 package needs pkexec"
    if [ -x "$APPSTORE_HELPER" ]; then
        if [ "$(id -u)" -eq 0 ]; then
            "$APPSTORE_HELPER" install-deb "$deb" ||
                die "the Illustrator 9 package could not be installed"
        else
            pkexec "$APPSTORE_HELPER" install-deb "$deb" ||
                die "installing the Illustrator 9 package was canceled or failed"
        fi
    else
        if [ "$(id -u)" -eq 0 ]; then
            /usr/bin/apt-get install -y "$deb" ||
                die "the Illustrator 9 package could not be installed"
        else
            pkexec /usr/bin/apt-get install -y "$deb" ||
                die "installing the Illustrator 9 package was canceled or failed"
        fi
    fi
}

download_release() {
    command -v curl >/dev/null 2>&1 || die "curl is needed to fetch the Illustrator 9 package"
    command -v python3 >/dev/null 2>&1 || die "python3 is needed to read the release metadata"
    mkdir -p "$CACHE/release"

    say "Looking up the latest Inkscape-AI9 release..."
    api=$(curl -fsSL "$RELEASE_API") ||
        die "could not read the Inkscape-AI9 release list"
    info=$(printf '%s' "$api" | python3 -c '
import json
import sys

arch = sys.argv[1]
data = json.load(sys.stdin)
deb_name = ""
deb_url = ""
digest = ""
sums_url = ""
for asset in data.get("assets", []):
    name = asset.get("name", "")
    if name == "SHA256SUMS":
        sums_url = asset.get("browser_download_url", "")
    if (name.startswith("zacos9-illustrator9_") and
            name.endswith("_" + arch + ".deb")):
        deb_name = name
        deb_url = asset.get("browser_download_url", "")
        digest = asset.get("digest", "")
print(deb_name)
print(deb_url)
print(digest)
print(sums_url)
' "$ARCH") || die "could not read the Inkscape-AI9 release metadata"

    deb_name=$(printf '%s\n' "$info" | sed -n 1p)
    deb_url=$(printf '%s\n' "$info" | sed -n 2p)
    digest=$(printf '%s\n' "$info" | sed -n 3p)
    sums_url=$(printf '%s\n' "$info" | sed -n 4p)
    [ -n "$deb_name" ] && [ -n "$deb_url" ] ||
        die "the latest Inkscape-AI9 release has no $ARCH package"

    DEB=$CACHE/release/$deb_name
    expected=
    case "$digest" in
    sha256:*) expected=${digest#sha256:} ;;
    esac

    if [ -n "$expected" ] && [ -f "$DEB" ]; then
        actual=$(sha256sum "$DEB" | awk '{print $1}')
        [ "$actual" = "$expected" ] || rm -f "$DEB"
    fi
    if [ ! -f "$DEB" ]; then
        say "Downloading $deb_name..."
        tmp=$DEB.part
        if ! curl -fsSL --retry 3 --connect-timeout 20 -o "$tmp" "$deb_url"; then
            rm -f "$tmp"
            die "could not download $deb_name"
        fi
        mv "$tmp" "$DEB"
    fi

    if [ -n "$expected" ]; then
        actual=$(sha256sum "$DEB" | awk '{print $1}')
        [ "$actual" = "$expected" ] ||
            die "the downloaded Illustrator 9 package does not match its SHA-256"
    else
        [ -n "$sums_url" ] || die "the Illustrator 9 release has no checksum"
        sums=$CACHE/release/SHA256SUMS
        curl -fsSL -o "$sums" "$sums_url" ||
            die "could not download the Illustrator 9 checksums"
        line=$(grep -F "  $deb_name" "$sums" | head -n 1 || true)
        [ -n "$line" ] || die "the release's checksum list does not name $deb_name"
        (cd "$CACHE/release" && printf '%s\n' "$line" | sha256sum -c - >/dev/null) ||
            die "the downloaded Illustrator 9 package does not match its SHA-256"
    fi
}

install_release() {
    if [ -n "$PACKAGE_DEB" ]; then
        DEB=$(absolute_path "$PACKAGE_DEB")
        [ -f "$DEB" ] || die "there is no package at $DEB"
    else
        download_release
    fi
    say "Installing the Illustrator 9 workspace package"
    install_deb "$DEB"
    [ -x /usr/lib/zacos9/illustrator9/bin/inkscape ] ||
        die "the package installed, but /usr/lib/zacos9/illustrator9/bin/inkscape is missing"
    PREFIX=/usr/lib/zacos9/illustrator9
}

# 1. Find the native fork, or install its release package when it is absent.
if [ -n "$PREFIX" ] && [ -x "$PREFIX/bin/inkscape" ]; then
    say "Using Inkscape-AI9 at $PREFIX"
elif [ -x /usr/lib/zacos9/illustrator9/bin/inkscape ]; then
    PREFIX=/usr/lib/zacos9/illustrator9
    say "Using the packaged Inkscape-AI9 at $PREFIX"
elif [ -x "$HOME/.local/opt/inkscape-ai9/bin/inkscape" ]; then
    PREFIX=$HOME/.local/opt/inkscape-ai9
    say "Using Inkscape-AI9 at $PREFIX"
elif [ -d "$BUILD" ]; then
    PREFIX=${PREFIX:-$HOME/.local/opt/inkscape-ai9}
    say "Installing Inkscape-AI9 from $BUILD into $PREFIX"
    cmake --install "$BUILD" --prefix "$PREFIX" >/dev/null
    [ -x "$PREFIX/bin/inkscape" ] ||
        die "the Inkscape-AI9 build did not install a runnable inkscape"
else
    # The release package gives the exact AI9 chrome.  If it cannot be
    # installed (offline, no administrator, canceled prompt), the system
    # Inkscape still gives the user the same profile and window rules.
    if ( install_release ); then
        PREFIX=/usr/lib/zacos9/illustrator9
    elif command -v inkscape >/dev/null 2>&1; then
        PREFIX=$HOME/.local/opt/inkscape-ai9
        if ! mkdir -p "$PREFIX/bin" 2>/dev/null; then
            die "cannot write the Inkscape launcher into $PREFIX"
        fi
        ln -sf "$(command -v inkscape)" "$PREFIX/bin/inkscape"
        say "Inkscape-AI9 is not available; using the system Inkscape at $(command -v inkscape)"
    else
        die "no Inkscape-AI9 package and Inkscape is not installed"
    fi
fi

# Where Inkscape's shared data lives: the fork's prefix, or the system
# Inkscape when the package could not be installed and the fallback link was
# used.
if [ -d "$PREFIX/share/inkscape" ]; then
    INKSCAPE_SHARE="$PREFIX/share/inkscape"
elif [ -d /usr/share/inkscape ]; then
    INKSCAPE_SHARE=/usr/share/inkscape
else
    INKSCAPE_SHARE=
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

if [ -n "$INKSCAPE_SHARE" ] && [ -d "$INKSCAPE_SHARE/icons/Dash/cursors" ]; then
    DASH="$INKSCAPE_SHARE/icons/Dash/cursors"
else
    DASH=
fi
say "Extracting AI9 cursors into $PROFILE/icons/AI9/cursors"
python3 "$HERE/ai9-cursors.py" --source "$AI9_SOURCE" --profile "$PROFILE" \
    --dash "$DASH"

# The extracted AI9 set has no Shape Builder or Symbol Sprayer icon. Borrow
# Inkscape's symbolic tools for those two new toolbox buttons, keeping any
# icon the user already put there.
copy_tool_icon() {
    name=$1
    source=$2
    fallback=$3
    dest="$PROFILE/icons/AI9/scalable/actions/$name.svg"
    [ -f "$dest" ] && return
    if [ -n "$source" ] && [ -f "$source" ]; then
        cp "$source" "$dest"
    elif [ -f "$PROFILE/icons/AI9/scalable/actions/$fallback.svg" ]; then
        cp "$PROFILE/icons/AI9/scalable/actions/$fallback.svg" "$dest"
    fi
    if [ -f "$dest" ]; then
        mkdir -p "$PROFILE/icons/AI9/symbolic/actions"
        cp "$dest" "$PROFILE/icons/AI9/symbolic/actions/$name-symbolic.svg" 2>/dev/null || true
    fi
}
if [ -n "$INKSCAPE_SHARE" ]; then
    DASH_ICONS="$INKSCAPE_SHARE/icons/Dash"
else
    DASH_ICONS=
fi
copy_tool_icon ai9tool-shapebuilder \
    "${DASH_ICONS:+$DASH_ICONS/symbolic/actions/draw-booleans-symbolic.svg}" \
    ai9tool-rect
copy_tool_icon ai9tool-spray \
    "${DASH_ICONS:+$DASH_ICONS/symbolic/actions/tool-spray-symbolic.svg}" \
    ai9tool-brush
copy_tool_icon ai9tool-paintbucket \
    "${DASH_ICONS:+$DASH_ICONS/symbolic/actions/paint-solid-symbolic.svg}" \
    ai9tool-brush

# The AI9 keymap lives beside the fork's other keymaps, not in the profile:
# keys/default.xml is read as user overrides and replaces the defaults for
# every action it names. A copy of the old CS2 or AI9 map found there is
# moved aside (a real user override is kept).
KEYMAP=adobe-illustrator-ai9.xml
SHORTCUT=$KEYMAP
if [ -n "$INKSCAPE_SHARE" ] && [ -d "$INKSCAPE_SHARE/keys" ] &&
   [ -w "$INKSCAPE_SHARE/keys" ]; then
    cp "$HERE/$KEYMAP" "$INKSCAPE_SHARE/keys/$KEYMAP"
else
    # A packaged key directory belongs to root. Keep the keymap in the user's
    # profile instead, with the base bindings it includes.
    mkdir -p "$PROFILE/keys"
    cp "$HERE/$KEYMAP" "$PROFILE/keys/$KEYMAP"
    if [ -n "$INKSCAPE_SHARE" ] && [ -f "$INKSCAPE_SHARE/keys/inkscape.xml" ]; then
        cp "$INKSCAPE_SHARE/keys/inkscape.xml" "$PROFILE/keys/inkscape.xml"
    fi
    SHORTCUT="$PROFILE/keys/$KEYMAP"
fi
if [ -f "$PROFILE/keys/default.xml" ] &&
   grep -qE 'name="(Illustrator 9 workspace|Adobe Illustrator 9|Adobe Illustrator)"' \
        "$PROFILE/keys/default.xml"; then
    mv "$PROFILE/keys/default.xml" "$PROFILE/keys/default.xml.before-ai9-keymap"
    say "Moved the old copied keymap aside: $PROFILE/keys/default.xml.before-ai9-keymap"
fi

# 3. Profile defaults.  Never overwrite a profile the user has already tuned.
[ -f "$PROFILE/preferences.xml" ] || cp "$HERE/preferences-template.xml" "$PROFILE/preferences.xml"
[ -f "$PROFILE/dialogs-state-ai9.ini" ] || cp "$HERE/dialogs-state-ai9.ini" "$PROFILE/dialogs-state-ai9.ini"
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
    base = os.path.basename(current) if current else ""
    # Leave a keymap the user picked deliberately alone; replace the old CS2
    # default, an older AI9 name, or fill in a missing value.
    if (current in (None, "", "adobe-illustrator-cs2.xml", "adobe-illustrator-ai9.xml")
            or base in ("adobe-illustrator-cs2.xml", "adobe-illustrator-ai9.xml")):
        group.set("shortcutfile", keymap)
        tree.write(path, encoding="UTF-8", xml_declaration=True)
    break
PY

# 4. Stable launcher, independent of the source checkout.  Write the user's
#    launcher and Applications entry even when the package is installed: they
#    keep the current MIME types, file-dialog setting and palette reset.
mkdir -p "$HOME/.local/bin"
cat > "$HOME/.local/bin/illustrator9" <<'LAUNCH'
#!/bin/sh
export INKSCAPE_AI9=1
# Keep Inkscape's own GTK file chooser: it expects GTK_RESPONSE_OK.
export ZACOS9_GTK_PORTAL=0
export INKSCAPE_PROFILE_DIR="${INKSCAPE_PROFILE_DIR:-$HOME/.config/inkscape-ai9}"
state="$INKSCAPE_PROFILE_DIR/dialogs-state-ai9.ini"
target="$INKSCAPE_PROFILE_DIR/dialogs-state-ex.ini"
if [ -f "$state" ]; then
    rm -f "$target"
    cp "$state" "$target"
fi
exec "@PREFIX@/bin/inkscape" "$@"
LAUNCH
python3 - "$HOME/.local/bin/illustrator9" "$PREFIX" <<'PY'
import sys

path, prefix = sys.argv[1], sys.argv[2]
text = open(path, encoding="utf-8").read().replace("@PREFIX@", prefix)
open(path, "w", encoding="utf-8").write(text)
PY
chmod 755 "$HOME/.local/bin/illustrator9"

# 5. Desktop entry and icon.
mkdir -p "$HOME/.local/share/applications" "$HOME/.local/share/icons"
if [ ! -f "$HOME/.local/share/icons/illustrator9.png" ]; then
    cp "$HERE/illustrator9.png" "$HOME/.local/share/icons/illustrator9.png" 2>/dev/null || true
fi
python3 - "$HOME/.local/share/applications/illustrator9-workspace.desktop" \
    "$HOME/.local/bin/illustrator9" "$HOME/.local/share/icons/illustrator9.png" <<'PY'
import sys

def exec_quote(text):
    out = ['"']
    for ch in text:
        if ch in '"\\`$':
            out.append('\\' + ch)
        elif ch == '%':
            out.append('%%')
        else:
            out.append(ch)
    out.append('"')
    return ''.join(out)

path, launcher, icon = sys.argv[1:4]
entry = f"""[Desktop Entry]
Type=Application
Name=Illustrator 9 Workspace
Comment=Inkscape fork styled after Illustrator 9
Exec={exec_quote(launcher)} %F
Icon={icon}
Terminal=false
Categories=Graphics;
MimeType=application/illustrator;application/pdf;application/postscript;image/x-eps;image/svg+xml;image/svg+xml-compressed;image/x-wmf;image/x-emf;application/vnd.corel-draw;
OnlyShowIn=ZacOS9;
"""
open(path, "w", encoding="utf-8").write(entry)
PY

launcher=$HOME/.local/bin/illustrator9
entries=$HOME/.local/share/applications/illustrator9-workspace.desktop
command -v update-desktop-database >/dev/null 2>&1 &&
    update-desktop-database "$HOME/.local/share/applications" >/dev/null 2>&1 || true

say "Done."
say "  app:      $PREFIX"
say "  launcher: $launcher"
say "  profile:  $PROFILE"
say "  entries:  $entries"
