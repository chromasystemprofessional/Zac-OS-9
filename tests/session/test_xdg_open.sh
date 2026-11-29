#!/bin/sh
# session/xdg-open: in a ZacOS session a URL or file opens through GIO,
# which returns once the program has started, instead of xdg-open's
# generic mode, which waits for the browser to quit (gh auth login stayed
# stuck until Firefox was closed). Options and failures go to xdg-open.
set -eu

script=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/bin"

# gio: records what it was asked; fails when GIO_FAILS is set.
cat >"$tmp/bin/gio" <<EOF
#!/bin/sh
echo "gio \$*" >>"$tmp/calls"
[ -z "\${GIO_FAILS:-}" ]
EOF
chmod +x "$tmp/bin/gio"
# The real xdg-open, standing in.
cat >"$tmp/real-xdg-open" <<EOF
#!/bin/sh
echo "xdg-open \$*" >>"$tmp/calls"
exit 4
EOF
chmod +x "$tmp/real-xdg-open"

export PATH="$tmp/bin:$PATH" ZACOS9_REAL_XDG_OPEN="$tmp/real-xdg-open"
fail=0
check() {
	if [ "$1" = "$2" ]; then
		echo "ok: $3"
	else
		echo "FAIL: $3 (wanted '$2', got '$1')"
		fail=1
	fi
}
run() {
	rm -f "$tmp/calls"
	set +e
	"$script" "$@"
	status=$?
	set -e
	calls=$(cat "$tmp/calls" 2>/dev/null | tr '\n' '|')
}

run https://github.com/login/device
check "$calls" "gio open https://github.com/login/device|" "a URL opens through GIO"
check "$status" "0" "and succeeds once it has started"

run "/tmp/a file.txt"
check "$calls" "gio open /tmp/a file.txt|" "a file name with a space is one argument"

run --version
check "$calls" "xdg-open --version|" "options are xdg-open's"

run a b
check "$calls" "xdg-open a b|" "more than one argument is xdg-open's"

GIO_FAILS=1 run https://example.com
check "$calls" "gio open https://example.com|xdg-open https://example.com|" "when GIO can't, xdg-open tries and says why"
check "$status" "4" "with xdg-open's exit status"

# Without gio at all.
rm "$tmp/bin/gio"
PATH="$tmp/bin:/usr/bin:/bin"
if command -v gio >/dev/null 2>&1; then
	echo "skip: gio installed system-wide, not testing its absence"
else
	run https://example.com
	check "$calls" "xdg-open https://example.com|" "without GIO, xdg-open"
fi

exit "$fail"
