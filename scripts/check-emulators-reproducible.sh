#!/bin/sh
# Build the emulator package twice from the same tree, in two directories,
# and compare the .deb and its GPL source tarball. The pinned macemu commit's
# timestamp is SOURCE_DATE_EPOCH and the source path is mapped out of the
# binaries, so the build directory must not change the artifacts.
#
#   scripts/check-emulators-reproducible.sh [--keep]
#
# Needs sudo for build-emulators.sh's build-tool install and network access
# for the pinned macemu clone. Takes two emulator builds; CI runs it weekly
# and on release tags.
set -eu
self=$(realpath "$0")
cd "$(dirname "$self")/.."

keep=false
case "${1:-}" in
--keep) keep=true ;;
"")
	;;
*)
	echo "usage: scripts/check-emulators-reproducible.sh [--keep]" >&2
	exit 2
	;;
esac

for tool in git tar gzip sha256sum dpkg-deb; do
	command -v "$tool" >/dev/null ||
		{ echo "check-emulators-reproducible.sh: $tool is missing" >&2; exit 1; }
done

base=${ZACOS9_BUILD_TMPDIR:-${XDG_CACHE_HOME:-$HOME/.cache}/zacos9}
case $base in
*" "*) echo "check-emulators-reproducible.sh: $base contains a space; set ZACOS9_BUILD_TMPDIR to a path without one." >&2; exit 1 ;;
esac
mkdir -p "$base"
work=$(mktemp -d "$base/zacos9-emulators-repro.XXXXXX")
finish() {
	status=$?
	if [ "$status" -eq 0 ] && ! $keep; then
		rm -rf "$work"
	else
		printf 'check-emulators-reproducible.sh: the builds are in %s\n' "$work" >&2
	fi
	exit "$status"
}
trap finish EXIT

# Build from what `git add -A` would commit: tracked and new files, without
# anything .gitignore excludes.
index=$work/index
GIT_INDEX_FILE=$index git read-tree HEAD
GIT_INDEX_FILE=$index git add -A
tree=$(GIT_INDEX_FILE=$index git write-tree)

build() {
	dir=$1
	log=$2
	mkdir -p "$dir"
	git archive "$tree" | tar -x -C "$dir"
	status=0
	(
		cd "$dir"
		sh packaging/emulators/build-deb.sh
	) >"$log" 2>&1 || status=$?
	if [ "$status" -ne 0 ]; then
		tail -40 "$log" >&2 || true
	fi
	return "$status"
}

echo "Building the emulators twice; this takes two emulator builds." >&2
build "$work/one" "$work/one.log"
build "$work/two" "$work/two.log"

deb_one=$(find "$work/one/build/packages" -maxdepth 1 -name 'zacos9-emulators_*.deb' -print)
deb_two=$(find "$work/two/build/packages" -maxdepth 1 -name 'zacos9-emulators_*.deb' -print)
src_one=$(find "$work/one/build/packages" -maxdepth 1 -name 'zacos9-emulators_*.source.tar.gz' -print)
src_two=$(find "$work/two/build/packages" -maxdepth 1 -name 'zacos9-emulators_*.source.tar.gz' -print)
[ -n "$deb_one" ] && [ -n "$src_one" ] ||
	{ echo "check-emulators-reproducible.sh: the first build made no artifacts" >&2; exit 1; }
[ -n "$deb_two" ] && [ -n "$src_two" ] ||
	{ echo "check-emulators-reproducible.sh: the second build made no artifacts" >&2; exit 1; }

status=0
cmp -s "$deb_one" "$deb_two" || { echo "differs: ${deb_one##*/}" >&2; status=1; }
cmp -s "$src_one" "$src_two" || { echo "differs: ${src_one##*/}" >&2; status=1; }
sha256sum "$deb_one" "$src_one" >&2

if [ "$status" -ne 0 ]; then
	echo "check-emulators-reproducible.sh: the two builds differ." >&2
	exit 1
fi
echo "check-emulators-reproducible.sh: the package and source tarball are identical."
