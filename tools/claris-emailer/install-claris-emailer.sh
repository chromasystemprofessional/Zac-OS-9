#!/bin/sh
# Install the native Claris Emailer 2.0 workspace: Claws Mail with a profile
# built from the user's own Claris Emailer installation in Old Dog.  The
# artwork stays in the user profile; nothing from Claris is shipped with
# ZacOS.
set -eu

PREFIX=${PREFIX:-$HOME/.local}
PROFILE=${CE_PROFILE:-$HOME/.config/claris-emailer}
THEMES=${CE_THEMES:-$HOME/.local/share/themes}
ICON=${CE_ICON:-$HOME/.local/share/icons/claris-emailer.png}
CE_DISK=${CE_DISK:-$HOME/Classic/Macintosh HD (PPC).dsk}
HERE=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
TOOLS=$(dirname "$HERE")
CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/zacos9/claris-emailer
BASE_THEME=${CE_BASE_THEME:-/usr/share/themes/ZacOS9}
SOURCE=${CE_SOURCE:-${CLASSIC_APP_PATH:-$HOME/Classic/Claris Emailer Folder}}

say() { printf '%s\n' "$*"; }
die() { printf 'install-claris-emailer: %s\n' "$*" >&2; exit 1; }

# Optional: install a zacos9-claris-emailer .deb (from the package workflow
# or a local build) before looking for the fork.
APPSTORE_HELPER=${ZACOS9_APPSTORE_HELPER:-/usr/libexec/zacos9/zacos9-appstore-helper}
install_fork_deb() {
    deb=$1
    [ -f "$deb" ] || die "there is no package at $deb"
    say "Installing the Claris Emailer edition from $deb"
    if [ "$(id -u)" -eq 0 ]; then
        if [ -x "$APPSTORE_HELPER" ]; then
            "$APPSTORE_HELPER" install-deb "$deb"
        else
            apt-get install -y "$deb"
        fi
    else
        command -v pkexec >/dev/null 2>&1 ||
            die "pkexec is needed to install the Claris Emailer edition"
        if [ -x "$APPSTORE_HELPER" ]; then
            pkexec "$APPSTORE_HELPER" install-deb "$deb"
        else
            pkexec apt-get install -y "$deb"
        fi
    fi || die "installing the Claris Emailer edition was canceled or failed"
}

# The release workflow publishes the package under a stable name next to
# SHA256SUMS.  Use it when there is no local fork or .deb.
CE_FORK_URL=${CE_FORK_URL:-https://github.com/chromasystemprofessional/Zac-OS-9/releases/latest/download/zacos9-claris-emailer_amd64.deb}
FORK_DEB=

download_file() {
    url=$1
    dest=$2
    if command -v curl >/dev/null 2>&1; then
        curl -fL --retry 2 --connect-timeout 15 -o "$dest" "$url"
    elif command -v wget >/dev/null 2>&1; then
        wget -q -O "$dest" "$url"
    else
        return 1
    fi
}

download_fork_deb() {
    [ -n "$CE_FORK_URL" ] || return 1
    mkdir -p "$CACHE"
    deb=$CACHE/zacos9-claris-emailer_amd64.deb
    sums=$CACHE/SHA256SUMS
    check=$CACHE/.claris-emailer-check
    say "Downloading the Claris Emailer edition..."
    download_file "$CE_FORK_URL" "$deb" || return 1
    if ! download_file "${CE_FORK_URL%/*}/SHA256SUMS" "$sums"; then
        say "The package checksums could not be downloaded."
        rm -f "$deb" "$sums"
        return 1
    fi
    if ! (cd "$CACHE" &&
          grep ' zacos9-claris-emailer_amd64.deb$' "$sums" > "$check" &&
          sha256sum -c "$check" >/dev/null 2>&1); then
        say "The downloaded package failed its checksum."
        rm -f "$deb" "$sums" "$check"
        return 1
    fi
    rm -f "$check"
    FORK_DEB=$deb
}

fork_bin=
if [ -x "/usr/lib/zacos9/claris-emailer/bin/claws-mail" ]; then
    fork_bin="/usr/lib/zacos9/claris-emailer/bin/claws-mail"
fi
if [ -z "$fork_bin" ] && [ -n "${CE_FORK_DEB:-}" ]; then
    case "$CE_FORK_DEB" in
    /*) ;;
    *) CE_FORK_DEB=$(pwd)/$CE_FORK_DEB ;;
    esac
    install_fork_deb "$CE_FORK_DEB"
fi
if [ -z "$fork_bin" ] && [ -z "${CE_FORK_DEB:-}" ] && [ -z "${CE_CLAWS:-}" ]; then
    if download_fork_deb; then
        install_fork_deb "$FORK_DEB"
    else
        say "The Claris Emailer edition package could not be downloaded; using Claws Mail."
    fi
fi
for candidate in "$HOME/.local/opt/claris-emailer/bin/claws-mail" \
                 "/usr/lib/zacos9/claris-emailer/bin/claws-mail"; do
    if [ -x "$candidate" ]; then
        fork_bin=$candidate
        break
    fi
done
CLAWS=${CE_CLAWS:-${fork_bin:-$(command -v claws-mail || true)}}

[ -n "$CLAWS" ] && [ -x "$CLAWS" ] ||
    die "Claws Mail is not installed. Install 'Claws Mail' in Software, build tools/claris-emailer/fork, or pass CE_FORK_DEB=zacos9-claris-emailer_*.deb."
command -v python3 >/dev/null 2>&1 ||
    die "python3 is needed to read the Claris Emailer resources."

# 1. Find the user's own Claris Emailer 2.0.  The bridge gives us the folder
#    it found in ~/Classic or the name it found in the Macintosh HD image.
find_source() {
    for candidate in \
        "$SOURCE" \
        "$HOME/Classic/Claris Emailer Folder" \
        "$HOME/Classic/Claris Emailer 2.0" \
        "$HOME/Classic/Claris Emailer"; do
        if [ -d "$candidate/.rsrc" ] || [ -f "$candidate/.rsrc/Claris Emailer" ] ||
           [ -f "$candidate" ]; then
            SOURCE=$candidate
            return 0
        fi
    done
    return 1
}

if ! find_source; then
    [ -f "$CE_DISK" ] ||
        die "no Claris Emailer installation found; pass CE_SOURCE=/path/to/Claris Emailer Folder"
    say "Reading Claris Emailer from $CE_DISK"
    rm -rf "$CACHE"
    mkdir -p "$CACHE"
    found=
    for name in "${CLASSIC_APP_PATH:-}" "Claris Emailer Folder" "Claris Emailer 2.0" \
                "Claris Emailer"; do
        [ -n "$name" ] || continue
        rm -rf "$CACHE/app"
        if python3 "$TOOLS/mac-hfs.py" --image "$CE_DISK" --source "$name" \
                --destination "$CACHE/app" >/dev/null 2>&1 &&
           [ -d "$CACHE/app/.rsrc" ]; then
            SOURCE=$CACHE/app
            found=1
            break
        fi
    done
    [ -n "$found" ] || die "Claris Emailer was not found in $CE_DISK"
fi

# 2. Build the Claws Mail profile and the GTK theme from the user's artwork.
say "Extracting Claris Emailer artwork into $PROFILE"
python3 "$HERE/claris-emailer-assets.py" \
    --source "$SOURCE" --profile "$PROFILE" \
    --themes-dir "$THEMES" --base-theme "$BASE_THEME" --icon "$ICON" ||
    die "the Claris Emailer artwork could not be read"

# 3. Stable launcher.  A separate Claws profile keeps this workspace apart
#    from the person's normal Claws Mail, and exec -a gives the window and
#    the global menu bar the Claris Emailer name.
mkdir -p "$PREFIX/bin" "$HOME/.local/share/applications"
cat > "$PREFIX/bin/claris-emailer" <<LAUNCH
#!/bin/bash
profile="$PROFILE"
if [ -f "$THEMES/ClarisEmailer/gtk-3.0/gtk.css" ]; then
    export GTK_THEME=ClarisEmailer
fi
exec -a claris-emailer "$CLAWS" --alternate-config-dir "\$profile" "\$@"
LAUNCH
chmod 755 "$PREFIX/bin/claris-emailer"

cat > "$HOME/.local/share/applications/claris-emailer.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=Claris Emailer
Comment=Claws Mail in a Claris Emailer 2.0 workspace
Exec=$PREFIX/bin/claris-emailer %u
Icon=$ICON
Terminal=false
Categories=Network;Email;
MimeType=x-scheme-handler/mailto;application/mbox;
OnlyShowIn=ZacOS9;
StartupNotify=true
StartupWMClass=claris-emailer
DESKTOP

say "Claris Emailer is now in your Applications folder."
say "The first launch asks for your mail account; its artwork is in $PROFILE."
