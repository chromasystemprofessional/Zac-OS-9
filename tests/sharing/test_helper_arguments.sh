#!/bin/sh
# zacos9-sharing-helper's argument checks run before the root check.
# Run as a normal user: valid arguments must stop at the root error, so
# nothing writes to /etc.
set -eu
helper=$1
if [ "$(id -u)" = 0 ]; then
	echo "skip: run this as a normal user"
	exit 77
fi
failures=0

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

expect "usage:" "no command"
expect "usage:" "an unknown command" wat
expect "usage:" "apply with an extra argument" apply extra
expect "usage:" "password with an extra argument" password extra
expect "usage:" "macpassword with an extra argument" macpassword extra
expect "usage:" "status with two users" status a b
expect "usage:" "disconnect without a process" disconnect
expect "usage:" "disconnect with two processes" disconnect 1 2
expect "Not a process number" "disconnect with a non-number" disconnect abc
expect "usage:" "share without a folder" share
expect "usage:" "share with two folders" share /tmp /var
expect "usage:" "unshare without a folder" unshare
expect "usage:" "unshare with two folders" unshare /tmp /var
expect "usage:" "privileges with four arguments" privileges /tmp me me
expect "usage:" "privileges with seven arguments" privileges /tmp me me 755 all extra
expect "Not a permission" "privileges with a bad mode" privileges /tmp me me 999
expect "must run as root" "a valid apply reaches the root check" apply
expect "must run as root" "a valid status reaches the root check" status
expect "must run as root" "a valid disconnect reaches the root check" disconnect 123
expect "must run as root" "a valid share reaches the root check" share /tmp
expect "must run as root" "a valid privileges reaches the root check" \
	privileges /tmp "$(id -un)" "$(id -gn)" 755

echo "$failures failure(s)"
[ "$failures" -eq 0 ]
