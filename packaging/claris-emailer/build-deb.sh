#!/bin/sh
# Build the zacos9-claris-emailer .deb from Debian's Claws Mail 4.3.1 source
# and the Claris Emailer fork patches.  Run it on Debian 13 with the Claws
# build dependencies installed (apt-get build-dep claws-mail); the CI
# workflow in .github/workflows/claris-emailer.yml does the same.
set -eu

VERSION=${CLAWS_VERSION:-4.3.1}
DEBIAN_REVISION=${CLAWS_DEBIAN_REVISION:-}
HERE=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH='' cd -- "$HERE/../.." && pwd)
FORK=$ROOT/tools/claris-emailer/fork
CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/zacos9/claris-emailer/fork
OUT=${CE_FORK_DEB_OUT:-$HERE/dist}
DPKG_FLAGS=${DPKG_FLAGS:-}

say() { printf '%s\n' "$*"; }
die() { printf 'build-claris-emailer-deb: %s\n' "$*" >&2; exit 1; }

command -v dpkg-buildpackage >/dev/null 2>&1 || die "dpkg-dev is needed."
command -v dh >/dev/null 2>&1 || die "debhelper is needed."

SOURCE=${CLAWS_SRC:-}
if [ -z "$SOURCE" ]; then
    SOURCE=$CACHE/claws-mail-$VERSION
    if [ ! -d "$SOURCE" ]; then
        mkdir -p "$CACHE"
        if [ -n "$DEBIAN_REVISION" ]; then
            say "Fetching Claws Mail $VERSION-$DEBIAN_REVISION source..."
            (cd "$CACHE" && apt-get source "claws-mail=$VERSION-$DEBIAN_REVISION")
        else
            say "Fetching Claws Mail source..."
            (cd "$CACHE" && apt-get source claws-mail)
        fi || die "could not get the Claws Mail source; pass CLAWS_SRC=/path/to/claws-mail-$VERSION"
    fi
fi
[ -d "$SOURCE" ] || die "no Claws Mail source at $SOURCE"

BUILD=$CACHE/deb-$VERSION
rm -rf "$BUILD"
mkdir -p "$CACHE" "$OUT"
cp -a "$SOURCE" "$BUILD"
cd "$BUILD"

say "Applying the Claris Emailer patches"
while IFS= read -r patch_name || [ -n "$patch_name" ]; do
    case "$patch_name" in
    ''|\#*) continue ;;
    esac
    [ -f "$FORK/patches/$patch_name" ] || die "missing patch $patch_name"
    say "  $patch_name"
    patch -p1 --batch --forward < "$FORK/patches/$patch_name" ||
        die "$patch_name did not apply; the source may not be Claws Mail $VERSION"
done < "$FORK/series"

# The upstream source has its own Debian packaging; replace it with the
# private-prefix Claris Emailer package.
rm -rf "$BUILD/debian"
cp -a "$HERE/debian" "$BUILD/debian"
chmod 755 "$BUILD/debian/rules"

say "Building the package"
dpkg-buildpackage -b -uc -us $DPKG_FLAGS

DEB=$(ls -1 "$CACHE"/zacos9-claris-emailer_*.deb 2>/dev/null | tail -n 1 || true)
[ -n "$DEB" ] || die "dpkg-buildpackage did not produce a .deb"
cp -a "$DEB" "$OUT/"
say "Wrote $OUT/$(basename "$DEB")"
say "Install it with Software, or: sudo apt install ./$(basename "$DEB")"
