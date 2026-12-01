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

## CI

`.github/workflows/claris-emailer.yml` builds the package on Debian 13 and
uploads it as an Actions artifact.  It is not part of the ZacOS ISO or the
release assets yet; once it is published, the Classic Applications prompt can
install it without a local build.
