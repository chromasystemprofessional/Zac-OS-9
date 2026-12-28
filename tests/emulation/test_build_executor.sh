#!/bin/sh
# build-executor.sh: a checkout builds into build/emulators/bin; a copy
# downloaded on its own fetches the patch and builds into the user's
# libexec, where zacos9-executor looks. Stand-in apt-get, git, cmake and curl:
# nothing is downloaded or compiled.
#
#   test_build_executor.sh BUILD-EXECUTOR
set -u
script=$(realpath "$1")

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bin=$work/bin
home=$work/home
mkdir -p "$bin" "$home"
failures=0

check() {
	if eval "$1"; then
		echo "ok    $2"
	else
		echo "FAIL  $2"
		failures=$((failures + 1))
	fi
}

cat >"$bin/sudo" <<'EOF'
#!/bin/sh
exec "$@"
EOF
cat >"$bin/apt-get" <<'EOF'
#!/bin/sh
exit 0
EOF
cat >"$bin/curl" <<'EOF'
#!/bin/sh
while [ $# -gt 0 ]; do
	case $1 in
	-o) shift; out=$1 ;;
	esac
	shift
done
printf 'stand-in patch\n' >"$out"
EOF
cat >"$bin/git" <<'EOF'
#!/bin/sh
repo=
mode=
while [ $# -gt 0 ]; do
	case $1 in
	-C) repo=$2; shift 2; continue ;;
	-q|--quiet|--recursive) shift; continue ;;
	--depth) shift 2; continue ;;
	init|remote|rev-parse|fetch|checkout|submodule|apply) mode=$1; shift; break ;;
	esac
	shift
done
case $mode in
	init) eval "repo=\${$#}"; mkdir -p "$repo/.git" ;;
	rev-parse) exit 1 ;;
	apply) [ -f "$1" ] || { echo "missing patch: $1" >&2; exit 1; } ;;
esac
exit 0
EOF
cat >"$bin/cmake" <<'EOF'
#!/bin/sh
build=
building=no
while [ $# -gt 0 ]; do
	case $1 in
	-B) build=$2; shift 2 ;;
	--build) building=yes; build=$2; shift 2 ;;
	*) shift ;;
	esac
done
if [ "$building" = yes ]; then
	mkdir -p "$build"
	printf '#!/bin/sh\nexit 0\n' >"$build/executor"
	chmod +x "$build/executor"
fi
exit 0
EOF
chmod +x "$bin"/*

run() {
	HOME=$1 PATH="$bin:/usr/bin:/bin" sh "$2"
}

# A downloaded copy: no tree around it, so it fetches the patch and writes
# where the desktop's launcher searches.
mkdir -p "$work/standalone"
cp "$script" "$work/standalone/build-executor.sh"
run "$home" "$work/standalone/build-executor.sh" >"$work/standalone.log" 2>&1
status=$?
built=$home/.local/libexec/zacos9
check '[ "$status" = 0 ] && [ -x "$built/executor" ]' \
	"a standalone copy builds into the user's libexec"
check '[ -f "$home/.cache/zacos9/executor/executor-rootless-fullscreen.patch" ]' \
	"and fetches the ZacOS Wayland patch"

# A source checkout: builds beside the tree and uses the patch in it.
mkdir -p "$work/tree/emulation/patches"
cp "$script" "$work/tree/emulation/build-executor.sh"
printf 'stand-in patch\n' >"$work/tree/emulation/patches/executor-rootless-fullscreen.patch"
: >"$work/tree/meson.build"
mkdir -p "$work/checkout-home"
run "$work/checkout-home" "$work/tree/emulation/build-executor.sh" >"$work/tree.log" 2>&1
status=$?
check '[ "$status" = 0 ] && [ -x "$work/tree/build/emulators/bin/executor" ]' \
	"a checkout builds into build/emulators/bin"
check '[ ! -e "$work/checkout-home/.local/libexec/zacos9" ]' \
	"and does not touch the user's libexec"

# sudo sh ./build-executor.sh, the report's command: refuse it before
# leaving root-owned files behind.
cat >"$bin/id" <<'EOF'
#!/bin/sh
[ "$1" = -u ] && { echo 0; exit 0; }
exec /usr/bin/id "$@"
EOF
chmod +x "$bin/id"
HOME=$home PATH="$bin:/usr/bin:/bin" sh "$work/standalone/build-executor.sh" \
	>"$work/root.log" 2>&1
status=$?
check '[ "$status" = 1 ] && grep -q "without sudo" "$work/root.log"' \
	"running it with sudo is refused with a plain reason"

exit $((failures != 0))
