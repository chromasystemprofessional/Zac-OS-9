#!/bin/sh
# The Executor 2000 package version must sort above earlier hash-suffixed
# packages: adding the desktop release version in front makes apt see an
# upgrade instead of refusing it as a downgrade.
#
#   test_executor_package_version.sh BUILD-DEB
set -u
script=$(realpath "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
root=$work/tree
bin=$work/bin
mkdir -p "$root/packaging/executor" "$root/emulation/patches" "$root/debian" "$bin"
cp "$script" "$root/packaging/executor/build-deb.sh"
cp "$(dirname "$script")/copyright" "$root/packaging/executor/copyright"
printf 'zacos9 (1.18.95) trixie; urgency=medium\n\n -- Test <test@example.com>  Thu, 01 Jan 2026 00:00:00 +0000\n' > "$root/debian/changelog"
printf 'stand-in patch\n' > "$root/emulation/patches/executor-rootless-fullscreen.patch"
cat > "$root/emulation/build-executor.sh" <<'EOF'
#!/bin/sh
here=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$here/build/emulators/bin" "$here/build/emulators/executor-src"
printf '#!/bin/sh\nexit 0\n' > "$here/build/emulators/bin/executor"
chmod +x "$here/build/emulators/bin/executor"
EOF
cat > "$bin/git" <<'EOF'
#!/bin/sh
case "$*" in
	*rev-parse*) echo 0123456789abcdef0123456789abcdef01234567 ;;
	*format=%cd*) echo 20261219 ;;
	*format=%cD*) echo 'Sat, 19 Dec 2026 12:00:00 -0500' ;;
	*) exit 1 ;;
esac
EOF
cat > "$bin/dpkg" <<'EOF'
#!/bin/sh
if [ "$1" = --print-architecture ]; then
	echo amd64
	exit 0
fi
exec /usr/bin/dpkg "$@"
EOF
cat > "$bin/dpkg-shlibdeps" <<'EOF'
#!/bin/sh
exit 0
EOF
cat > "$bin/dpkg-deb" <<'EOF'
#!/bin/sh
for last; do :; done
: > "$last"
EOF
cat > "$bin/strip" <<'EOF'
#!/bin/sh
exit 0
EOF
chmod +x "$bin"/*
PATH="$bin:/usr/bin:/bin" sh "$root/packaging/executor/build-deb.sh" >"$work/build.log" 2>&1
status=$?
[ "$status" = 0 ] || cat "$work/build.log" >&2
deb=$(find "$root/build/packages" -name 'zacos9-executor_*.deb' -print -quit 2>/dev/null)
source=$(find "$root/build/packages" -name 'zacos9-executor_*.source.tar.gz' -print -quit 2>/dev/null)
version=${deb##*/zacos9-executor_}
version=${version%_amd64.deb}
failures=0
check() {
	if eval "$1"; then
		echo "ok    $2"
	else
		echo "FAIL  $2"
		failures=$((failures + 1))
	fi
}
check '[ "$status" = 0 ]' "the Executor package builds"
check '[ "$version" = "1.18.95+zac.git20261219.0123456" ]' \
	"its version starts with the ZacOS release version and keeps the upstream commit"
check '[ -n "$source" ] && [ "${source##*/}" = "zacos9-executor_${version}.source.tar.gz" ]' \
	"the source archive carries the same version"
if [ -x /usr/bin/dpkg ]; then
	check '/usr/bin/dpkg --compare-versions "$version" gt "0~git20261219.ae3433c+zac.f6807835ba29"' \
		"it upgrades the 1.18.93 Executor package"
	check '/usr/bin/dpkg --compare-versions "$version" gt "0~git20261219.ae3433c+zac.33f5d270f5e7"' \
		"and the 1.18.94 Executor package"
fi
exit $((failures != 0))
