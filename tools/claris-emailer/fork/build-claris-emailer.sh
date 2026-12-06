#!/bin/sh
# Build the Claris Emailer edition of Claws Mail from Debian's 4.3.1 source
# and the patches in this directory.  The result goes into a private prefix;
# tools/claris-emailer/install-claris-emailer.sh then uses it for the
# Claris Emailer workspace.  No Claris artwork is built or installed here.
set -eu

VERSION=${CLAWS_VERSION:-4.3.1}
DEBIAN_REVISION=${CLAWS_DEBIAN_REVISION:-1}
PREFIX=${CE_FORK_PREFIX:-$HOME/.local/opt/claris-emailer}
HERE=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/zacos9/claris-emailer/fork

say() { printf '%s\n' "$*"; }
die() { printf 'build-claris-emailer: %s\n' "$*" >&2; exit 1; }

command -v gcc >/dev/null 2>&1 || die "a C compiler is needed."
command -v pkg-config >/dev/null 2>&1 || die "pkg-config is needed."
pkg-config --exists gtk+-3.0 ||
    die "GTK 3 development files are needed; run: sudo apt build-dep claws-mail"
command -v patch >/dev/null 2>&1 || die "patch is needed."

SOURCE=${CLAWS_SRC:-}
if [ -z "$SOURCE" ]; then
    SOURCE=$CACHE/claws-mail-$VERSION
    if [ ! -d "$SOURCE" ]; then
        mkdir -p "$CACHE"
        say "Fetching Claws Mail $VERSION source with apt-get source..."
        (cd "$CACHE" && apt-get source "claws-mail=$VERSION-$DEBIAN_REVISION") ||
            die "could not get the Claws Mail source; pass CLAWS_SRC=/path/to/claws-mail-$VERSION"
    fi
fi
[ -d "$SOURCE" ] || die "no Claws Mail source at $SOURCE"

BUILD=$CACHE/build-$VERSION
rm -rf "$BUILD"
mkdir -p "$CACHE"
cp -a "$SOURCE" "$BUILD"
cd "$BUILD"

say "Applying the Claris Emailer patches"
while IFS= read -r patch_name || [ -n "$patch_name" ]; do
    case "$patch_name" in
    ''|\#*) continue ;;
    esac
    [ -f "$HERE/patches/$patch_name" ] || die "missing patch $patch_name"
    say "  $patch_name"
    patch -p1 --batch --forward < "$HERE/patches/$patch_name" ||
        die "$patch_name did not apply; the source may not be Claws Mail $VERSION"
done < "$HERE/series"

say "Configuring for $PREFIX"
./configure --prefix="$PREFIX" "$@"
say "Building"
make -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)"
make install
# .la files are libtool build records, not loadable plugins; Claws' plugin
# chooser would list them beside the .so files.
find "$PREFIX" -name '*.la' -delete

BIN=$PREFIX/bin/claws-mail
[ -x "$BIN" ] || die "the build did not install $BIN"
say "Installed $("$BIN" --version 2>/dev/null | head -n 1)"
say "Run tools/claris-emailer/install-claris-emailer.sh again so the workspace uses it."
