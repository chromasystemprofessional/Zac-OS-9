#!/bin/sh
# Build the zacos9 package from the working tree and install it on this
# computer, for trying unreleased changes in the real session. Asks for the
# admin password once, at the install. Log out and back in afterwards: the
# compositor is the session, so its changes need a new one.
#
#   scripts/install-live.sh              # build, then install
#   scripts/install-live.sh --no-build   # install what build/packages has
#
# Releases reach other computers through Software Update instead.
set -eu
self=$(realpath "$0")
cd "$(dirname "$self")/.."

if [ "${1:-}" != --no-build ]; then
	scripts/build-debs.sh
fi

# The compositor and tools sit in zacos9-session, the login window in
# zacos9-greeter, and the rest in zacos9. All three carry the same version,
# so name each one: apt only reinstalls the package asked for, not its
# already-installed dependencies.
debs=
for pattern in zacos9-session_*.deb zacos9-greeter_*.deb zacos9_*.deb; do
	for deb in build/packages/$pattern; do
		[ -f "$deb" ] || continue
		case $(basename "$deb") in
		*-dbgsym_*) continue ;;
		esac
		debs="$debs ./$deb"
	done
done
if [ -z "$debs" ]; then
	echo "install-live: no zacos9 packages in build/packages; run without --no-build" >&2
	exit 1
fi
# apt, not dpkg: it also installs dependencies the packages have gained.
# --reinstall: the working tree usually has the installed version number.
# --allow-downgrades: apt treats a same-version local .deb as a downgrade
# when the installed package came from the archive.
# shellcheck disable=SC2086
sudo apt-get install -y --reinstall --allow-downgrades $debs

echo
echo "Installed the local zacos9 packages. Log out and back in to start the new session."
