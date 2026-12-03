#!/bin/sh
# The root helpers make their temporary files with mktemp: a file of a fixed
# or guessable name in /tmp ("/tmp/name.$$"), written as root, follows a link
# another user put there and overwrites the link's target.
set -eu
fails=0
for f in "$@"; do
	bad=$(grep -n '/tmp/' "$f" | grep -v 'mktemp' || true)
	if [ -n "$bad" ]; then
		echo "FAIL  $f writes to a fixed path in /tmp:"
		echo "$bad"
		fails=$((fails + 1))
	else
		echo "ok    $f"
	fi
done
[ "$fails" = 0 ]
