#!/bin/sh
# Set up the native HyperCard 2.4 workspace in ZacCard, using the user's own
# HyperCard 2.4.1 installation.  No Apple artwork is shipped with ZacOS: the
# stacks and icons come from the user's install (or from the installer image
# and Old Dog's Mac OS 9 CD they already have in ~/Classic).
#
#   install-hypercard2.sh
#   HC2_SOURCE="$HOME/Classic/HyperCard 2.4.1" install-hypercard2.sh
#   ZACCARD_PACKAGE_DEB=/path/to/zacos9-extra-zaccard_*.deb install-hypercard2.sh
set -eu

PREFIX=${PREFIX:-$HOME/.local}
PROFILE=${HC2_PROFILE:-${XDG_DATA_HOME:-$HOME/.local/share}/zacos9/hypercard2}
ICONS=${XDG_DATA_HOME:-$HOME/.local/share}/icons
CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/zacos9/hypercard2
HERE=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
TOOLS=$(dirname "$HERE")
MAC_HFS=${MAC_HFS:-$TOOLS/mac-hfs.py}
APPSTORE_HELPER=${ZACOS9_APPSTORE_HELPER:-/usr/libexec/zacos9/zacos9-appstore-helper}
ARCH=$(dpkg --print-architecture)
HC2_SOURCE=${HC2_SOURCE:-}
HC2_PLAYER_IMAGE=${HC2_PLAYER_IMAGE:-}
HC2_PLAYER_SOURCE=${HC2_PLAYER_SOURCE:-}

say() { printf '%s\n' "$*"; }
die() { printf 'install-hypercard2: %s\n' "$*" >&2; exit 1; }

# ---- 1. The user's own HyperCard 2.4.1 -------------------------------------
find_source() {
    for candidate in \
        "$HC2_SOURCE" \
        "$HOME/Classic/HyperCard 2.4.1" \
        "$HOME/Classic/HyperCard 2.4" \
        "$HOME/Classic/HyperCard241" \
        "$HOME/Classic/HyperCard® 2.4.1"; do
        [ -n "$candidate" ] || continue
        if [ -f "$candidate/Home" ] && [ -f "$candidate/.rsrc/Home" ]; then
            HC2_SOURCE=$candidate
            return 0
        fi
    done
    return 1
}

extract_installer() {
    installer="$HOME/Classic/HyperCard241.img_.sit"
    [ -f "$installer" ] || return 1
    command -v unar >/dev/null 2>&1 || die "unar is needed to open HyperCard241.img_.sit"
    [ -f "$MAC_HFS" ] || die "mac-hfs.py is missing at $MAC_HFS"
    say "Reading HyperCard 2.4.1 from $installer"
    rm -rf "$CACHE/installer" "$CACHE/image"
    mkdir -p "$CACHE/image"
    unar -q -o "$CACHE/image" "$installer" >/dev/null 2>&1 ||
        die "could not unpack $installer"
    image=$(find "$CACHE/image" -maxdepth 1 -type f -name '*.img' | head -1)
    [ -n "$image" ] || die "the HyperCard installer image is missing"
    python3 "$MAC_HFS" --image "$image" --source "Software Installers/HyperCard Installer" \
        --destination "$CACHE/installer" >/dev/null 2>&1 ||
        die "could not read the HyperCard Installer from $image"
    python3 "$HERE/extract_hypercard2.py" --pieces "$CACHE/installer" \
        --destination "$HOME/Classic/HyperCard 2.4.1" ||
        die "could not extract HyperCard 2.4.1"
    HC2_SOURCE="$HOME/Classic/HyperCard 2.4.1"
}

if ! find_source; then
    extract_installer || die "no HyperCard 2.4 installation found; put HyperCard241.img_.sit in ~/Classic or pass HC2_SOURCE=/path/to/HyperCard 2.4.1"
fi
say "Using HyperCard 2.4.1 at $HC2_SOURCE"

# HyperCard Player's icons on the Mac OS 9 CD are the classic pair: a
# hand-on-card for the program and a blank card for stack files.  Use them
# when Old Dog's CD is available; otherwise fall back to the installer app.
extract_player_icons() {
    for candidate in \
        "$HC2_PLAYER_SOURCE" \
        "$HOME/Classic/macos_90_ppc.iso" \
        "$HOME/Classic/Mac OS 9.iso" \
        "$HOME/Classic/MacOS9.iso"; do
        [ -n "$candidate" ] || continue
        if [ -d "$candidate" ] && [ -f "$candidate/.rsrc/HyperCard Player" ]; then
            HC2_PLAYER_SOURCE=$candidate
            return 0
        fi
        if [ -f "$candidate" ]; then
            HC2_PLAYER_IMAGE=$candidate
            return 0
        fi
    done
    return 0
}

extract_player_icons
if [ -n "$HC2_PLAYER_IMAGE" ] && [ -z "$HC2_PLAYER_SOURCE" ] && [ -f "$HC2_PLAYER_IMAGE" ]; then
    command -v python3 >/dev/null 2>&1 && [ -f "$MAC_HFS" ] && {
        say "Reading HyperCard Player icons from $HC2_PLAYER_IMAGE"
        rm -rf "$CACHE/hypercard-player"
        python3 "$MAC_HFS" --image "$HC2_PLAYER_IMAGE" \
            --source "CD Extras/HyperCard Player" \
            --destination "$CACHE/hypercard-player" >/dev/null 2>&1 || true
        if [ -f "$CACHE/hypercard-player/.rsrc/HyperCard Player" ]; then
            HC2_PLAYER_SOURCE="$CACHE/hypercard-player"
        fi
    }
fi

# ---- 2. ZacCard, the native HyperCard workspace ---------------------------
zaccard_version() {
    # $1 is the binary; print its package version from the known locations,
    # or the version in a user-local package directory.
    case "$1" in
        /usr/bin/zacos9-zaccard) dpkg-query -W -f='${Version}' zacos9-extra-zaccard 2>/dev/null || true ;;
        *'/opt/zaccard-'*)
            printf '%s\n' "$1" | sed -n 's|.*/opt/zaccard-\([^/]*\)/usr/bin/.*|\1|p'
            ;;
    esac
}

newer() {
    [ -n "$1" ] && dpkg --compare-versions "$1" gt "$2"
}

choose_zaccard() {
    ZACCARD_BIN=
    ZACCARD_VERSION=
    if [ -x /usr/bin/zacos9-zaccard ]; then
        v=$(zaccard_version /usr/bin/zacos9-zaccard)
        if [ -n "$v" ] && ! newer 0.5.0 "$v"; then
            ZACCARD_BIN=/usr/bin/zacos9-zaccard
            ZACCARD_VERSION=$v
        fi
    fi
    for candidate in "$HOME"/.local/opt/zaccard-*/usr/bin/zacos9-zaccard; do
        [ -x "$candidate" ] || continue
        v=$(zaccard_version "$candidate")
        if [ -z "$ZACCARD_VERSION" ] || newer "$v" "$ZACCARD_VERSION"; then
            ZACCARD_BIN=$candidate
            ZACCARD_VERSION=$v
        fi
    done
    [ -n "$ZACCARD_BIN" ]
}

install_deb() {
    deb=$1
    [ "${HC2_NO_ADMIN:-0}" = 1 ] && return 1
    [ -f "$deb" ] || return 1
    if [ "$(id -u)" -eq 0 ]; then
        "$APPSTORE_HELPER" install-deb "$deb" >/dev/null 2>&1 && return 0
    fi
    if command -v pkexec >/dev/null 2>&1; then
        pkexec "$APPSTORE_HELPER" install-deb "$deb" >/dev/null 2>&1 && return 0
    fi
    return 1
}

download_release() {
    command -v curl >/dev/null 2>&1 || die "curl is needed to fetch the ZacCard package"
    command -v python3 >/dev/null 2>&1 || die "python3 is needed to read the release metadata"
    mkdir -p "$CACHE/release"
    say "Looking up the latest ZacCard release..."
    api=$(curl -fsSL "https://api.github.com/repos/chromasystemprofessional/ZacOS-Extras/releases?per_page=100") ||
        die "could not read the ZacCard release list"
    printf '%s' "$api" | python3 -c '
import json, sys
arch = sys.argv[1]
for release in json.load(sys.stdin):
    tag = release.get("tag_name", "")
    if release.get("draft") or release.get("prerelease") or not tag.startswith("zaccard-v"):
        continue
    version = tag[len("zaccard-v"):]
    wanted = "zacos9-extra-zaccard_%s_%s.deb" % (version, arch)
    for asset in release.get("assets", []):
        if asset.get("name") == wanted:
            print(version)
            print(asset["browser_download_url"])
            print(asset.get("digest", ""))
            raise SystemExit(0)
raise SystemExit(1)
' "$ARCH" > "$CACHE/release/info" || die "the latest ZacCard release has no $ARCH package"
    version=$(sed -n 1p "$CACHE/release/info")
    url=$(sed -n 2p "$CACHE/release/info")
    digest=$(sed -n 3p "$CACHE/release/info")
    deb="$CACHE/release/zacos9-extra-zaccard_${version}_${ARCH}.deb"
    if [ ! -f "$deb" ]; then
        say "Downloading ZacCard $version"
        curl -fsSL --retry 3 --connect-timeout 20 -o "$deb.part" "$url" ||
            die "could not download $deb"
        mv "$deb.part" "$deb"
    fi
    case "$digest" in
        sha256:*) printf '%s  %s\n' "${digest#sha256:}" "$deb" | sha256sum -c - >/dev/null 2>&1 ||
            die "the downloaded ZacCard package does not match its SHA-256" ;;
    esac
    ZACCARD_DEB=$deb
}

choose_zaccard || {
    if [ -n "${ZACCARD_PACKAGE_DEB:-}" ]; then
        ZACCARD_DEB=$ZACCARD_PACKAGE_DEB
        version=$(dpkg-deb -f "$ZACCARD_DEB" Version 2>/dev/null || true)
    else
        download_release
    fi
    [ -n "$ZACCARD_DEB" ] || die "no ZacCard package was found"
    if install_deb "$ZACCARD_DEB"; then
        choose_zaccard || die "ZacCard was installed but /usr/bin/zacos9-zaccard is missing"
        say "Using the installed ZacCard $ZACCARD_VERSION"
    else
        say "Installing ZacCard needs an administrator; unpacking it for this user instead"
        version=$(dpkg-deb -f "$ZACCARD_DEB" Version 2>/dev/null || true)
        [ -n "$version" ] || die "the ZacCard package has no version"
        dest="$HOME/.local/opt/zaccard-$version"
        rm -rf "$dest"
        mkdir -p "$dest"
        dpkg-deb -x "$ZACCARD_DEB" "$dest"
        ZACCARD_BIN="$dest/usr/bin/zacos9-zaccard"
        [ -x "$ZACCARD_BIN" ] || die "the ZacCard package has no zacos9-zaccard"
        ZACCARD_VERSION=$version
        say "Using ZacCard $version from $dest"
    fi
}

# ---- 3. The workspace profile and launcher --------------------------------
say "Copying HyperCard 2.4.1 stacks into $PROFILE"
if [ -n "$HC2_PLAYER_SOURCE" ]; then
    python3 "$HERE/hc2_assets.py" --source "$HC2_SOURCE" --profile "$PROFILE" \
        --icons "$ICONS" --player-source "$HC2_PLAYER_SOURCE"
else
    python3 "$HERE/hc2_assets.py" --source "$HC2_SOURCE" --profile "$PROFILE" \
        --icons "$ICONS"
fi
command -v gtk-update-icon-cache >/dev/null 2>&1 && \
    gtk-update-icon-cache -q "$ICONS" >/dev/null 2>&1 || true

mkdir -p "$PREFIX/bin" "$HOME/.local/share/applications"
cat > "$PREFIX/bin/hypercard2" <<LAUNCH
#!/bin/sh
stacks="$PROFILE/stacks"
[ -d "\$stacks" ] || stacks="\$HOME/.local/share/zacos9/hypercard2/stacks"
path="\$stacks"
for d in "\$stacks"/*/; do
    [ -d "\$d" ] && path="\$path:\${d%/}"
done
export ZACCARD_STACK_PATH="\$path"
zaccard="$ZACCARD_BIN"
[ -x "\$zaccard" ] || zaccard=/usr/bin/zacos9-zaccard
[ -x "\$zaccard" ] || zaccard=/usr/bin/zacos9-zaccard
if [ "\$#" -gt 0 ]; then
    exec "\$zaccard" "\$@"
fi
exec "\$zaccard" "\$stacks/Home"
LAUNCH
chmod 755 "$PREFIX/bin/hypercard2"

cat > "$HOME/.local/share/applications/hypercard2-workspace.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=HyperCard 2.4 Workspace
Comment=Create and edit HyperCard 2.4 stacks with ZacCard
Exec=$PREFIX/bin/hypercard2 %F
Icon=hypercard2
Terminal=false
Categories=Development;Education;
MimeType=application/x-hypercard-stack;
Keywords=HyperCard;stack;Home;
OnlyShowIn=ZacOS9;
StartupNotify=true
DESKTOP

# A hidden handler gives stack files the blank-card document icon without
# changing the visible workspace's hand-on-card program icon.  The Finder
# takes a document's icon from its default application.
cat > "$HOME/.local/share/applications/hypercard2-stack.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=HyperCard Stack
Comment=Open a HyperCard stack in the HyperCard 2.4 workspace
Exec=$PREFIX/bin/hypercard2 %F
Icon=hypercard2-stack
Terminal=false
Categories=Development;Education;
MimeType=application/x-hypercard-stack;
NoDisplay=true
OnlyShowIn=ZacOS9;
StartupNotify=true
DESKTOP

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$HOME/.local/share/applications" >/dev/null 2>&1 || true
fi

if command -v xdg-mime >/dev/null 2>&1; then
    xdg-mime default hypercard2-stack.desktop application/x-hypercard-stack \
        >/dev/null 2>&1 || true
fi

say "Done."
say "  source:   $HC2_SOURCE"
[ -n "$HC2_PLAYER_SOURCE" ] && say "  icons:    $HC2_PLAYER_SOURCE"
say "  profile:  $PROFILE"
say "  ZacCard:  $ZACCARD_BIN ($ZACCARD_VERSION)"
say "  launcher: $PREFIX/bin/hypercard2"
say "  entry:    $HOME/.local/share/applications/hypercard2-workspace.desktop"
