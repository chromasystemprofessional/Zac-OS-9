#!/bin/sh
# zacos9-appstore-helper's argument checks before the root check.
# Run as a normal user: install and remove must stop at the root error, so
# nothing installs. `installed` is read-only and runs for real.
set -eu
helper=$1
if [ "$(id -u)" = 0 ]; then
	echo "skip: run this as a normal user"
	exit 77
fi
failures=0
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
: >"$work/note.txt"
: >"$work/empty.deb"
ln -s "$work/empty.deb" "$work/link.deb"

expect() {
	pattern=$1
	what=$2
	shift 2
	status=0
	output=$(sh "$helper" "$@" </dev/null 2>&1) || status=$?
	if [ "$status" -eq 1 ] && printf '%s' "$output" | grep -qF -- "$pattern"; then
		echo "ok    $what"
	else
		echo "FAIL  $what: exit $status, $output"
		failures=$((failures + 1))
	fi
}

installed() {
	pkg=$1
	expected=$2
	what=$3
	status=0
	output=$(sh "$helper" installed "$pkg" </dev/null 2>&1) || status=$?
	want=$(printf '%s\t%s' "$pkg" "$expected")
	if [ "$status" -eq 0 ] && [ "$output" = "$want" ]; then
		echo "ok    $what"
	else
		echo "FAIL  $what: exit $status, $output"
		failures=$((failures + 1))
	fi
}

expect "usage:" "no command"
expect "usage:" "an unknown command" wat
expect "no package named" "install without a package" install
expect "no package named" "remove without a package" remove
expect "no package named" "installed without a package" installed
expect "isn't a package name" "install with an option" install -y
expect "isn't a package name" "install with a path" install ../evil
expect "isn't a package name" "remove with a semicolon" remove 'a;b'
expect "usage:" "install-deb without a file" install-deb
expect "isn't the full path" "install-deb with a text file" install-deb "$work/note.txt"
expect "There is no file" "install-deb with a symlink" install-deb "$work/link.deb"
expect "must run as root" "a valid install-deb reaches the root check" install-deb "$work/empty.deb"
expect "usage:" "refresh with an argument" refresh now
expect "usage:" "upgrade with an argument" upgrade now
expect "must run as root" "a valid install reaches the root check" install bash
expect "must run as root" "a valid remove reaches the root check" remove bash
installed bash yes "installed reports an installed package"
installed zacos9-no-such-package no "installed reports a missing package"

echo "$failures failure(s)"
[ "$failures" -eq 0 ]
