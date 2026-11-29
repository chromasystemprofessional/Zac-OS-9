#!/bin/sh
# Build the emulators' GPL source tarball reproducibly: sorted entries, the
# commit's timestamp on every entry, numeric owners, and a gzip header with
# no name or timestamp.
#
#   source-tarball.sh TREE EPOCH OUTPUT
#
# TREE is the staged macemu-<commit> directory. EPOCH is a Unix timestamp
# (the pinned commit's date).
set -eu
if [ "$#" -ne 3 ]; then
	echo "usage: source-tarball.sh TREE EPOCH OUTPUT" >&2
	exit 2
fi

tree=$1
epoch=$2
output=$3
if [ ! -d "$tree" ]; then
	echo "source-tarball.sh: $tree isn't a directory" >&2
	exit 1
fi
case $epoch in
	'' | *[!0-9]*)
		echo "source-tarball.sh: '$epoch' isn't a Unix timestamp" >&2
		exit 1
		;;
esac

tmp=$output.tmp.$$
trap 'rm -f "$tmp"' EXIT
tar --sort=name --mtime="@$epoch" --owner=0 --group=0 --numeric-owner \
	-C "$(dirname "$tree")" -cf "$tmp" "$(basename "$tree")"
gzip -9n -c "$tmp" >"$output"
rm -f "$tmp"
trap - EXIT
