#!/bin/sh
# Build the ZacOS 9 live and install ISO into build/iso. Run
# inside Debian 13 (WSL Debian on the Windows dev box) as your normal user;
# it asks for sudo for the steps that need root. Needs a network connection
# and about 10 GB free. The first build takes 20-40 minutes; later ones reuse
# the downloaded packages.
#
#   scripts/build-iso.sh
#
# The ISO boots straight into ZacOS 9 as the user "user" (no
# password). Its boot menu also offers Debian's installer, which copies
# the system to a disk; the installed system starts at a login screen.
set -eu
self=$(realpath "$0")
cd "$(dirname "$self")/.."
root=$(pwd)

# The package tests assume a normal user's permissions; running the whole
# script through sudo makes them root and they fail one by one. Re-run as the
# user who invoked sudo: the sudo calls below keep their permission.
if [ "$(id -u)" = 0 ]; then
	if [ -n "${SUDO_USER:-}" ] && [ "$SUDO_USER" != root ]; then
		echo "build-iso.sh: running as $SUDO_USER; sudo is only for the ISO steps." >&2
		exec su -s /bin/sh "$SUDO_USER" -c 'cd "$1" && shift && exec sh "$@"' \
			sh "$root" "$self" "$@"
	fi
	echo "build-iso.sh: run it as your normal user, not as root." >&2
	exit 1
fi

sudo_() { if [ "$(id -u)" = 0 ]; then "$@"; else sudo "$@"; fi; }
if ! command -v lb >/dev/null; then
	sudo_ apt-get install -y --no-install-recommends live-build debootstrap \
		squashfs-tools xorriso
fi

# Our packages first: the ISO installs them from build/packages.
sh scripts/build-debs.sh --emulators --claris-emailer
# balenaEtcher, preinstalled (Applications > Utilities); downloaded and
# checked against balena's published SHA-256 the first time.
sh packaging/etcher/build-deb.sh

# live-build makes a chroot here, so it must be a Linux file system
# (not /mnt/c or /mnt/d).
work=${ZACOS9_ISO_WORK:-/var/tmp/zacos9-iso}
sudo_ mkdir -p "$work"
cd "$work"
sudo_ lb clean >/dev/null 2>&1 || true
sudo_ rm -rf config
sudo_ lb config \
	--distribution trixie \
	--archive-areas "main contrib non-free non-free-firmware" \
	--firmware-chroot true \
	--debian-installer live \
	--iso-application "ZacOS 9" \
	--iso-publisher "ZacOS 9" \
	--iso-volume "ZacOS 9" \
	--image-name zacos9 \
	--bootappend-live "$(cat "$root/iso/kernel-params")" \
	--memtest none

sudo_ cp -r "$root/iso/config/." config/
sudo_ mkdir -p config/packages.chroot
sudo_ cp "$root"/build/packages/zacos9_*.deb \
	"$root"/build/packages/zacos9-session_*.deb \
	"$root"/build/packages/zacos9-greeter_*.deb \
	"$root"/build/packages/zacos9-emulators_*.deb \
	"$root"/build/packages/zacos9-executor_*.deb \
	"$root"/build/packages/zacos9-claris-emailer_*.deb \
	"$root"/build/packages/balena-etcher_*.deb config/packages.chroot/
# The same packages on the medium itself (/zacos9/), for the installer's
# Update: it installs them into a ZacOS 9 already on a disk.
sudo_ mkdir -p config/includes.binary/zacos9
sudo_ cp "$root"/build/packages/zacos9_*.deb \
	"$root"/build/packages/zacos9-session_*.deb \
	"$root"/build/packages/zacos9-greeter_*.deb \
	"$root"/build/packages/zacos9-emulators_*.deb \
	"$root"/build/packages/zacos9-executor_*.deb \
	"$root"/build/packages/zacos9-claris-emailer_*.deb \
	"$root"/build/packages/balena-etcher_*.deb config/includes.binary/zacos9/
# Copies from a Windows drive come out as mode 777: set real modes.
sudo_ find config/includes.chroot config/includes.binary config/package-lists config/packages.chroot \
	config/bootloaders -type f \
	-exec chmod 644 {} +
sudo_ chmod 755 config/includes.chroot/usr/lib/live/config/2000-zacos9-greetd \
	config/hooks/normal/9000-zacos9.hook.chroot

sudo_ lb build
version=$(dpkg-parsechangelog -l "$root/debian/changelog" -S Version)
mkdir -p "$root/build/iso"
cp zacos9-amd64.hybrid.iso "$root/build/iso/zacos9-$version-amd64.iso"
ls -l "$root/build/iso"
