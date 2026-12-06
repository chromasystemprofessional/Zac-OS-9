#!/bin/sh
# zacos9-av-helper accepts only its three verbs, and only as root: nothing
# else reaches apt or systemctl. (What it does as root is checked by hand:
# it installs ClamAV and runs freshclam.)
set -eu
helper=$1
fail=0
expect() {
	set +e
	out=$("$helper" "$@" 2>&1)
	status=$?
	set -e
}
check() {
	if [ "$1" = "$2" ]; then
		echo "ok: $3"
	else
		echo "FAIL: $3 (wanted '$2', got '$1')"
		fail=1
	fi
}
expect
check "$status" 1 "no verb: refused"
expect install gimp
check "$status" 1 "another verb: refused"
expect enable extra
check "$status" 1 "a verb with more: refused"
case "$out" in *usage*) r=usage ;; *) r="$out" ;; esac
check "$r" usage "and says how it is used"
if [ "$(id -u)" != 0 ]; then
	expect enable
	check "$status" 1 "not as root: refused"
	case "$out" in *root*) r=root ;; *) r="$out" ;; esac
	check "$r" root "and says it needs root"
fi
exit "$fail"
