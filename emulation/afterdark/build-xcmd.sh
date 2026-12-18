#!/bin/sh
# Build the headless HyperCard XCMD/XFCN helper for ZacCard.
#
#   build-xcmd.sh OUTPUT TARGET_DIR [CARGO]
#
# Uses the same vendored, offline Rust workspace as the After Dark helper.
set -eu

src=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: build-xcmd.sh OUTPUT TARGET_DIR [CARGO]}
target=${2:?usage: build-xcmd.sh OUTPUT TARGET_DIR [CARGO]}
cargo=${3:-${CARGO:-cargo}}

case "$cargo" in
*/.cargo/bin/cargo)
	RUSTUP_HOME=${RUSTUP_HOME:-${cargo%/.cargo/bin/cargo}/.rustup}
	export RUSTUP_HOME
	;;
esac

"$cargo" build --release --locked --offline \
	--manifest-path "$src/Cargo.toml" \
	--target-dir "$target" \
	-p ad-xcmd
cp "$target/release/zacos9-zaccard-xcmd" "$out"
