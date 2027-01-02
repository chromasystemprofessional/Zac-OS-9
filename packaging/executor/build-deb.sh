#!/bin/sh
# Package Executor 2000 (emulation/build-executor.sh) as zacos9-executor,
# installed in /usr/libexec/zacos9 where zacos9-executor looks for it. This
# is the additional native Mac app layer beside Old Dog (zacos9-emulators).
# Also writes the complete source (including submodules) next to the package.
#
#   sh packaging/executor/build-deb.sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=$root/build/packages
src=$root/build/emulators/executor-src
mkdir -p "$out"
rm -f "$out"/zacos9-executor_*

sh "$root/emulation/build-executor.sh"

commit=$(git -C "$src" rev-parse HEAD)
date=$(git -C "$src" log -1 --format=%cd --date=format:%Y%m%d)
# Start the version with the ZacOS release version: the pinned upstream
# commit stays the same across releases, and a version derived from the patch
# hash alone could sort lower than an earlier release (for example f680...
# against 33f5...), making apt refuse the update as a downgrade.
release=$(sed -n 's/^zacos9 (\([^)]*\)).*/\1/p' "$root/debian/changelog" | head -n 1)
[ -n "$release" ] || {
	echo "packaging/executor/build-deb.sh: no zacos9 version in debian/changelog" >&2
	exit 1
}
version=$release+zac.git$date.$(echo "$commit" | cut -c1-7)
arch=$(dpkg --print-architecture)
name=zacos9-executor

work=$(mktemp -d /tmp/zacos9-exec.XXXXXX)
trap 'rm -rf "$work"' EXIT
pkg=$work/pkg
mkdir -p "$pkg/DEBIAN" "$pkg/usr/libexec/zacos9" "$pkg/usr/share/doc/$name"
install -m 755 -s "$root/build/emulators/bin/executor" "$pkg/usr/libexec/zacos9/"
sed -e "s/@COMMIT@/$commit/" -e "s/@VERSION@/$version/" "$here/copyright" \
	>"$pkg/usr/share/doc/$name/copyright"
cat <<EOF | gzip -9n >"$pkg/usr/share/doc/$name/changelog.gz"
$name ($version) trixie; urgency=medium

  * Executor 2000 from commit $commit, with the ZacOS 9 Wayland patch.

 -- adamjlawson-ctrl <adamjlawson@gmail.com>  $(git -C "$src" log -1 --format=%cD)
EOF

# Shared-library dependencies, the way debhelper would find them.
mkdir -p "$work/debian"
printf 'Source: %s\n\nPackage: %s\nArchitecture: any\n' "$name" "$name" >"$work/debian/control"
deps=$(cd "$work" && dpkg-shlibdeps -O "$pkg"/usr/libexec/zacos9/* 2>/dev/null |
	sed -n 's/^shlibs:Depends=//p')

cat >"$pkg/DEBIAN/control" <<EOF
Package: $name
Version: $version
Architecture: $arch
Maintainer: adamjlawson-ctrl <adamjlawson@gmail.com>
Installed-Size: $(du -ks "$pkg/usr" | cut -f1)
Depends: $deps
Enhances: zacos9
Section: otherosfs
Priority: optional
Homepage: https://github.com/autc04/executor
Description: native classic Mac applications with Executor 2000
 Executor 2000 re-implements the classic Mac Toolbox for 68K and PowerPC
 programs, with no Macintosh ROM or Apple system software, for the
 zacos9-executor launcher beside Old Dog.
 .
 Mac programs and HFS disk images live in ~/Classic.
EOF

dpkg-deb --root-owner-group --build "$pkg" "$out/${name}_${version}_$arch.deb"

# Complete corresponding source: the pinned tree with its submodules and the
# ZacOS Wayland patch applied, plus the patch itself.
srcstage=$work/source/executor-$commit
mkdir -p "$srcstage"
cp -a "$src"/. "$srcstage"/
rm -rf "$srcstage/.git"
find "$srcstage" -name .git -exec rm -rf {} +
install -m 644 "$root/emulation/patches/executor-rootless-fullscreen.patch" \
	"$srcstage/zacos9-rootless-fullscreen.patch"
tar -C "$work/source" -czf "$out/${name}_${version}.source.tar.gz" \
	"executor-$commit"
