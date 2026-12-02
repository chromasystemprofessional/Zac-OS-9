#!/bin/sh
# zacos9-memory-reserve: vm.min_free_kbytes lowered to the kernel's own size
# for the memory (sqrt(KB x 16)), never raised.
set -eu
tool=$1
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
fails=0
check() { if [ "$1" = "$2" ]; then echo "ok    $3"; else echo "FAIL  $3: $1, not $2"; fails=$((fails + 1)); fi; }
printf 'MemTotal:        8135528 kB\n' > "$dir/meminfo"
export ZACOS9_MEMINFO=$dir/meminfo ZACOS9_MIN_FREE=$dir/min_free
echo 67584 > "$dir/min_free"
sh "$tool" >/dev/null
check "$(cat "$dir/min_free")" 11409 "8 GB, raised for huge pages: back to the kernel's own"
echo 8000 > "$dir/min_free"
sh "$tool" >/dev/null
check "$(cat "$dir/min_free")" 8000 "already below it: left alone"
printf 'MemTotal:     1073741824 kB\n' > "$dir/meminfo"
echo 900000 > "$dir/min_free"
sh "$tool" >/dev/null
check "$(cat "$dir/min_free")" 131072 "1 TB: the kernel's sqrt, under its 256 MB cap"
exit $fails
