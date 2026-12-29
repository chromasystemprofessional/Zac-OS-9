# Software Update

**Software Update** (Apple menu > **Fetch Updates**; `zacos9-update`, `shell/update/`) keeps
an installed ZacOS 9 current. It covers three things in one window:

- **New ZacOS 9 releases.** These are GitHub releases of
  `chromasystemprofessional/Zac-OS-9` with the `zacos9_VERSION_ARCH.deb`
  attached, plus the session, greeter and Claris Emailer packages when the
  release has them.
- **Debian's own updates.** These are security fixes, Firefox and anything
  else apt knows about, including third-party apt sources such as VS Code's.
- **New versions of ZacOS Extras.** Extras you installed from Software's
  Extras page (Steam, Game Player, Hue Lights and the rest) are GitHub
  releases of `chromasystemprofessional/ZacOS-Extras`, tagged
  `EXTRA-vVERSION`. An extra may name its own repository and tag prefix in
  the catalog (Netzac does), and Software Update asks that repository too.

## What it does

1. **Check.**
   - It asks GitHub's API for the latest release
     (`/repos/OWNER/REPO/releases/latest`). It reads the tag (`v0.2.0` means
     version `0.2.0`) and takes the packages for this machine's
     architecture: `zacos9`, `zacos9-session`, `zacos9-greeter`,
     `zacos9-executor` and `zacos9-claris-emailer` when the release has
     them. The installed
     `zacos9` is compared with it using `dpkg --compare-versions`. When
     the newest release is already the installed version but its
     `zacos9-executor` package is missing (for example because an older
     Software Update did not know about Executor 2000), that package is
     offered for installation from the same release.
   - If the API answers with an error instead of the release, the check
     goes on through `github.com`: the repository's release feed
     (`/releases.atom`) gives the newest tag and notes, and the release's
     own page (`/releases/expanded_assets/TAG`) gives its packages and
     `SHA256SUMS`. GitHub's API allows 60 requests an hour for a whole
     address, shared by everyone behind it, and some networks refuse
     `api.github.com`; the release feed and page have neither problem.
     When both fail, the window says what each one answered.
   - A repository with no releases yet (GitHub answers 404) counts as up to
     date.
   - It asks each installed extra's release repository once, and compares
     its `dpkg` version with the newest release the catalog still offers.
     An extra removed from the catalog is not updated. An extra's package
     name is fixed by its tag (`PACKAGE_VERSION_ARCH.deb`), so when the API
     refuses, its release feed on `github.com` is enough to find and
     install it.
   - Meanwhile it runs `zacos9-appstore-helper refresh` (`apt-get update`, as
     root) and then `apt-get -s --with-new-pkgs upgrade` as the user. The
     second is a simulation whose `Inst` lines are the Debian updates.
2. **Show.** The window says "Updates are available" and lists the ZacOS
   version, the extras and their versions, and the Debian package count, or
   says the software is up to date.
3. **Update.**
   - It downloads the release's packages into `~/.cache/zacos9/updates` and
     checks each:
     - the SHA-256 against the asset's `digest`, when GitHub gives one;
     - that the `zacos9` package's `Package` is `zacos9` and its `Version`
       is the release's.
   - It installs them together with the helper's `install-deb`, so the
     `zacos9` metapackage, `zacos9-session`, `zacos9-greeter`, Executor 2000
     and the Claris Emailer edition arrive in one apt transaction. This does
     not wait for the signed repository to catch up with a new release. A
     missing Executor 2000 from the installed release is installed by itself,
     without reinstalling the desktop. Each updated extra's `.deb` is
     downloaded the same way (checksum and package/version checked) and
     installed with `install-deb`; the extra's program is then stopped and
     started again so it uses the new version, and its catalog Desktop alias
     is put back if it is missing.
   - Then it installs Debian's updates with `upgrade`. That command is
     `apt-get upgrade --with-new-pkgs` with `--force-confdef --force-confold`:
     it never removes packages and keeps configuration files the user changed.
   - The progress bar follows apt's `APT::Status-Fd` lines.
4. **Finish.** After a ZacOS update it offers **Restart**, because the running
   desktop keeps the old programs until then.

The helper runs through `pkexec`. Polkit's `50-zacos9-appstore.rules` lets
administrators at the computer run apt (refresh and upgrade) without a
password, the same as the Software window. Installing a downloaded `.deb`
— ZacOS or an extra — asks for one, because its setup scripts run as root.
Other users can still check; apt-get update and the install fail for them
with a message.

**What's New.** When the newest release is newer than what's installed,
the update window also offers **What's New…**, which shows the release's
notes (the release text GitHub returns, already fetched for the check)
in a scrolling window.

**After restarting.** A system autostart entry runs
`zacos9-update --whatsnew` at every login. It compares the installed
`zacos9` version with `~/.config/zacos9/whatsnew-seen` and, when the
installed version is newer *and* the package ships notes for it
(`/usr/share/zacos9/whatsnew/<version>.txt`), shows them once — with
buttons that open Theme Files and the Appearance panel — then records
the version as seen. Turning the "What's New in ZacOS 9" entry off in
Startup Items turns the popup off.

Settings for tests and forks:

- `ZACOS9_UPDATE_REPO` sets the repository (`owner/name`).
- `ZACOS9_UPDATE_URL` sets the whole release URL. A `file://` URL works for
  trying the window without the network.
- `ZACOS9_EXTRAS_URL` sets the official extras releases URL; a `file://`
  URL works for trying extras updates without the network. It does not
  replace a third-party extra's own repository URL.
- `ZACOS9_WHATSNEW_DIR` sets where `--whatsnew` looks for `<version>.txt`
  notes, for tests.

## Debian backports

A system installed from the ZacOS 9 ISO carries Debian's `trixie-backports`
source (`/etc/apt/sources.list.d/trixie-backports.list`). Its release marks
itself `NotAutomatic`, so neither this window's Debian check nor
`apt upgrade` moves a package to it; a package is taken from backports only
when it is asked for by name:

```sh
sudo apt install -t trixie-backports libqt6webenginewidgets6
```

The backported WebEngine 6.10 is built against trixie's own Qt 6.8 base
(`qt6-base-private-abi (= 6.8.2)`), so it does not upgrade the Qt the
desktop runs on: a program that needs the newer engine gets it without
changing the rest of the system. `trixie-backports` also holds newer
kernels and other packages; installing one of those is a deliberate
choice, as it would be on Debian.

## WhiteGate (`--whitegate`)

The Security control panel (`shell/panels/security.cpp`) runs
`zacos9-update --whitegate` when the firewall is turned on and WhiteGate
isn't installed. In that mode the window installs WhiteGate and nothing else:

1. It reads `SHA256SUMS` from one WhiteGate release, written in
   `shell/update/whitegate.h` (`RELEASE_URL`, `VERSION`), never "latest".
2. The package for this architecture (`whitegate_VERSION_ARCH.deb`) must be
   listed there with the checksum pinned in `shell/update/whitegate.cpp`;
   otherwise nothing is offered.
3. After Install, the package is downloaded, its SHA-256 compared again,
   and `dpkg-deb -f` must say `Package: whitegate` and the same version.
4. `zacos9-appstore-helper install-deb` installs it (polkit asks for an
   administrator's password, as for any downloaded .deb), then
   `whitegate --agent` starts so its questions appear without a new login.

Moving to a newer WhiteGate means changing the version, URL and checksums
in those two files; `whitegate-release` and the privacy test check that the
URL names the same version.

## Updating from the installer

The installer on a ZacOS 9 ISO can also update a computer that already has
ZacOS 9, for example one without a network connection, or an older system
that predates Software Update.

- **Choosing the disk.** When the installer lists disks, it runs
  `zacos9-install --detect`. That mounts every ext4 partition read-only
  (`ro,noload`, so not even the journal is replayed) and reads `zacos9`'s
  version from dpkg.
- **The buttons.** A disk with ZacOS 9 shows its version in the list.
  Selecting it offers **Update** as the default button (**Reinstall** at the
  same version), with **Erase & Install** beside it. Update isn't offered
  when the disk has a newer version than the installer.
- **What Update does.** `zacos9-install --update PARTITION`:
  1. Mounts the system, plus its `/boot/efi` from its own fstab.
  2. Lends it this session's name servers.
  3. Runs `apt-get update`.
  4. Installs the `.deb` files from the medium's `zacos9/` folder with apt
     (`--force-confold`), which also brings in new dependencies.
  5. Installs Debian's pending updates (`upgrade --with-new-pkgs`).
  6. Runs `update-grub`.

  Accounts, home folders, settings, the disk's name, the fstab and the boot
  loader are left alone.
- **Offline.** It still works without a network connection, unless the new
  version needs packages the old system lacks. In that case it says to
  connect and try again.
- **The packages on the medium.** `scripts/build-iso.sh` copies the
  packages, including `zacos9-claris-emailer`, into the ISO's `zacos9/`
  folder (`config/includes.binary`).
- **Trying the window out.** `ZACOS9_INSTALL_HELPER=/path/to/script` runs
  that script directly, in place of `pkexec zacos9-install`.

## Making a release

```sh
gh auth login                     # once
scripts/release.sh [--transition|--split] 0.2.0 "What's new, in a sentence or two."
```

The second argument becomes the release's notes on GitHub, which Software
Update shows under **What's New…**. Keep it in sync with the matching
`shell/update/whatsnew/<version>.txt` file in the package (that file is
what users see after restarting); both should say what changed and, for a
feature like theme drops, how to do it.

The script only runs on a clean `main` branch that matches `origin/main`.
It does the following:

1. Adds a `debian/changelog` entry; the package version comes from there.
   It also moves the split packages' `Breaks`/`Replaces: zacos9 (<< …)` to
   this version, so a repository install can take the files back from the
   previous monolith.
2. Commits both files and tags the commit: `0.2.0` for a transition release
   (the default), or `v0.2.0` for a split release.
3. Builds the split packages, the Classic emulators and Executor 2000 with
   `scripts/build-debs.sh --emulators`.
4. For a transition release, builds the monolith from those packages with
   `scripts/build-transition-package.py`, writes `SHA256SUMS`, and attaches
   the monolith, `SHA256SUMS`, the `zacos9-emulators` and `zacos9-executor`
   packages and their source tarballs to the GitHub release. The split
   packages are left in `build/packages` for the signed repository. For a
   split release, attaches the split package set, the emulators and Executor
   2000.
5. Pushes the commit and the tag, and runs `gh release create`.

Transition is the default because a computer that skipped an earlier
transition release still has an updater older than 1.18.30; the old updater
always fetches the latest release. Pass `--split` only once those updaters
are no longer supported.

Every installed system then sees the release the next time Software Update
checks. Software Update downloads the release's packages itself, so it can
install a new release before the signed repository has republished it.

The version must be newer than the last changelog entry. Use `~` for
pre-releases (`0.2.0~rc1` sorts before `0.2.0`).

## Transition releases

The 1.18.28 split made `zacos9` a metapackage that needs `zacos9-session`
and `zacos9-greeter`. The updater on 1.18.27 and 1.18.29 downloads only the
metapackage, so those computers cannot install a newer release without the
signed repository; the fixed updater is in 1.18.30.

1.18.31 onward are transition releases: the GitHub release's update asset is
a single monolith built from that release's split packages, with their files
and maintainer scripts and no dependency on `zacos9-session` or
`zacos9-greeter`. It carries the fixed updater, so an old updater can install
it with no repository. The emulator package and its source and the Executor
2000 package and its source are also attached for direct download; Software
Update installs Executor 2000 with the desktop packages and ignores the
emulator files. The monolith breaks and replaces the split session and greeter
up to and including its own version, so a computer that already installed that
version from the signed repository converts to the monolith instead of failing
on files both packages own.

A computer that skips one transition release never installs it, and the old
updater always fetches the latest release. Until pre-1.18.30 updaters are no
longer supported, every GitHub release needs the same monolith. That is why
`scripts/release.sh` defaults to a transition release; `--split` is the
opt-out for when those updaters are gone.

The script builds the monolith from the split packages of the same version:

```sh
scripts/build-transition-package.py --version 1.18.35 \
    --base-version 1.18.35 --debs build/packages --output build/transition
```

It publishes the monolith, `SHA256SUMS`, the `zacos9-emulators` package and
its source tarball, and the `zacos9-executor` package and its source tarball
in that GitHub release. The monolith breaks and replaces the split session
and greeter up to and including its own version. Do not attach
`zacos9-session` or `zacos9-greeter` there: the fixed updater downloads the
whole set, which would conflict with the monolith. The updater selects only
`zacos9_`, `zacos9-session_`, `zacos9-greeter_`, `zacos9-executor_` and
`zacos9-claris-emailer_` assets, so it installs Executor 2000 and ignores the
emulator files. Publish the split packages to the signed repository instead.

The release tag is the version without the leading `v` (`1.18.35`), so the
normal `v*` tag workflow does not build split packages over the transition.
The source tree stays split.

When a release returns to the split GitHub layout, its split packages must
carry `Breaks`/`Replaces: zacos9 (<< that version)` to take the files back
from the last monolith. The 1.18.35 split packages use `<< 1.18.35`, so a
repository install can replace the 1.18.34 monolith.

## Tests

`meson test -C build update-check` (`shell/update/tests/`) tests the parts
that work without the network or root:

- picking the right asset out of a release reply;
- matching assets to Debian package names, and offering Executor 2000 from
  the installed release when it is missing;
- refusing tags that aren't Debian versions, and assets not served over https;
- reading apt's simulation;
- version order.

`whitegate-release` tests WhiteGate's pinned release: the package for each
architecture, its checksum, and reading `SHA256SUMS`.

Installing has only been tried by hand.

## Not done

- **No automatic checks.** It only checks when it is opened from the Apple
  menu.
- **No per-package choice.** Everything found is installed together.
- **No `full-upgrade`.** An update that needs a package removed is held back,
  as `apt-get upgrade` does.
