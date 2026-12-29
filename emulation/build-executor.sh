#!/bin/sh
# Build Executor 2000, the classic Mac compatibility layer, from the pinned
# upstream revision and the ZacOS Wayland patch. Executor re-implements the
# Mac Toolbox itself (68K through syn68k, PowerPC through PowerCore): it
# needs no Macintosh ROM and no Apple system software.
# In a source checkout the binary lands in build/emulators/bin. A copy
# downloaded on its own fetches the pinned source and patch and builds into
# ~/.local/libexec/zacos9, where zacos9-executor finds it.
#
#   sh emulation/build-executor.sh
set -eu

EXECUTOR_REPO=${EXECUTOR_REPO:-https://github.com/autc04/executor.git}
# The commit we test against (and package); override to try another.
EXECUTOR_COMMIT=${EXECUTOR_COMMIT:-ae3433cd316c015d56f206b24328a2ac30302ce6}
# A standalone copy has no emulation/patches; take the patch from main.
PATCH_URL=${ZACOS9_EXECUTOR_PATCH_URL:-https://raw.githubusercontent.com/chromasystemprofessional/Zac-OS-9/main/emulation/patches/executor-rootless-fullscreen.patch}

self=$(realpath "$0")
script_dir=$(dirname "$self")
jobs=$(nproc)

# The script installs its build tools through sudo by itself; running the
# whole build as root would leave root-owned files in the user's cache.
if [ "$(id -u)" = 0 ]; then
	echo "build-executor.sh: run it as your normal user, without sudo;" >&2
	echo "it asks for sudo itself to install the build tools." >&2
	exit 1
fi

# A checkout keeps its build beside the tree. A standalone copy writes to
# the user's libexec, one of the places zacos9-executor searches, so the
# desktop finds Executor without an environment variable.
if [ -f "$script_dir/../meson.build" ] && [ -d "$script_dir/../emulation/patches" ]; then
	root=$(cd "$script_dir/.." && pwd)
	src=$root/build/emulators/executor-src
	build=$root/build/emulators/executor-build
	out=$root/build/emulators/bin
	patch=$root/emulation/patches/executor-rootless-fullscreen.patch
	tree=yes
else
	base=${XDG_CACHE_HOME:-$HOME/.cache}/zacos9/executor
	src=$base/src
	build=$base/build
	out=$HOME/.local/libexec/zacos9
	patch=$base/executor-rootless-fullscreen.patch
	tree=
fi

sudo_() { if [ "$(id -u)" = 0 ]; then "$@"; else sudo "$@"; fi; }
sudo_ apt-get install -y --no-install-recommends \
	git ca-certificates cmake ninja-build g++ pkg-config \
	ruby bison perl \
	libboost-filesystem-dev libboost-program-options-dev \
	libboost-json-dev libboost-container-dev \
	waylandpp-dev libwayland-dev qt6-base-dev >/dev/null

if [ ! -d "$src/.git" ]; then
	mkdir -p "$(dirname "$src")"
	git init -q "$src"
	git -C "$src" remote add origin "$EXECUTOR_REPO"
fi
if [ "$(git -C "$src" rev-parse HEAD 2>/dev/null)" != "$EXECUTOR_COMMIT" ]; then
	git -C "$src" fetch -q --depth 1 origin "$EXECUTOR_COMMIT"
	git -C "$src" checkout -q --force FETCH_HEAD
fi
git -C "$src" submodule update --init --recursive
# Reset every file an earlier patch touched before applying it again.
git -C "$src" checkout -q -- .
git -C "$src" submodule foreach --recursive --quiet 'git checkout -q -- .'
if [ ! -f "$patch" ]; then
	if [ -n "$tree" ]; then
		echo "build-executor.sh: $patch is missing." >&2
		exit 1
	fi
	mkdir -p "$(dirname "$patch")"
	if ! curl -fsSL "$PATCH_URL" -o "$patch"; then
		rm -f "$patch"
		echo "build-executor.sh: could not fetch the ZacOS Wayland patch;" \
			"building unpatched (Executor 2000's ZacOS per-window frames and menu bar will be missing)." >&2
	fi
fi
if [ -f "$patch" ] && ! git -C "$src" apply "$patch"; then
	if [ -n "$tree" ]; then
		echo "build-executor.sh: could not apply $patch." >&2
		exit 1
	fi
	echo "build-executor.sh: the fetched ZacOS Wayland patch does not apply;" \
		"building unpatched." >&2
fi

mkdir -p "$build" "$out"
cmake -S "$src" -B "$build" -G Ninja \
	-DFRONT_ENDS=wayland -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$build" --target executor-wayland -j"$jobs" >/dev/null
install -m 755 "$build/executor" "$out/executor"

echo "built: $out/executor"
if [ -z "$tree" ]; then
	echo "zacos9-executor finds it in $out."
	echo "On a ZacOS 9 older than this script, start Executor 2000 with:"
	echo "  ZACOS9_EXECUTOR_BIN=$out zacos9-executor"
fi
