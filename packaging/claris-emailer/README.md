# zacos9-claris-emailer package

A private-prefix `claws-mail` built from Debian's Claws Mail 4.3.1 plus the
Claris Emailer patches in `tools/claris-emailer/fork`.  It installs under
`/usr/lib/zacos9/claris-emailer`, so it does not replace Debian's
`/usr/bin/claws-mail`.

## Build

On Debian 13 with the Claws Mail build dependencies:

```sh
sudo apt build-dep claws-mail
packaging/claris-emailer/build-deb.sh
```

The script fetches the Claws source with `apt-get source` (or uses
`CLAWS_SRC=/path/to/claws-mail-4.3.1`), applies the fork's `series`, replaces
the upstream Debian packaging with the private-prefix one here, and runs
`dpkg-buildpackage`.  The `.deb` lands in `packaging/claris-emailer/dist`.

For a quick UI build without the optional features:

```sh
DPKG_FLAGS=-d \
CE_FORK_CONFIGURE_ARGS="--disable-libetpan --disable-gnutls --disable-ldap \
  --disable-enchant --disable-compface --disable-networkmanager --disable-dbus \
  --with-password-encryption=old" \
packaging/claris-emailer/build-deb.sh
```

## Install

Install the `.deb` with Software, `sudo apt install ./zacos9-claris-emailer_*.deb`,
or pass it to the workspace setup:

```sh
CE_FORK_DEB=packaging/claris-emailer/dist/zacos9-claris-emailer_*.deb \
  tools/claris-emailer/install-claris-emailer.sh
```

Then run the Claris Emailer setup once more so its launcher uses the fork.

## CI and release

`.github/workflows/claris-emailer.yml` builds the package on Debian 13 and
uploads it as an Actions artifact for pull requests.

The main release workflow (`.github/workflows/debian.yml`) builds the same
package from a `v*` tag and publishes two assets beside the desktop packages.
It is also part of the regular ISO package set and of Software Update's
package set (`zacos9` recommends it), so an installed system normally
already has it; the download below is the fallback for older systems.

- `zacos9-claris-emailer_<version>_amd64.deb`, versioned;
- `zacos9-claris-emailer_amd64.deb`, a stable alias for downloads.

`SHA256SUMS` covers both.  The Claris Emailer setup downloads the stable alias
from the latest release when there is no local fork or `.deb`, verifies it
against `SHA256SUMS`, and installs it through the Software helper or `pkexec`.
`CE_FORK_URL=...` selects another URL; `CE_FORK_URL=` disables the download.
The package is not part of the ZacOS ISO.
