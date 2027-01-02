# Packages, ISO and virtual machine

Everything here runs inside Debian 13 (on the Windows dev box, the `Debian`
WSL distro), from the project folder.

## Debian packages

```sh
scripts/build-debs.sh               # build/packages/zacos9*.deb
scripts/build-debs.sh --emulators   # and zacos9-emulators_*.deb, zacos9-executor_*.deb
```

- **zacos9-session** is the desktop:
  - `zacos9-wm`, the menu bar, the Finder, [The Collar](collar.md),
    the control panels and `zacos9-classic`;
  - the fonts, icons, patterns, cursors and sounds;
  - a **ZacOS 9** session in `/usr/share/wayland-sessions`;
  - `systemd-timesyncd`, so network time is installed and on by default and
    the Date & Time panel's **Set automatically** works out of the box.

  Login managers (GDM, SDDM, LightDM, greetd) list the session. From a text
  console, run `zacos9-session`. The session log is
  `~/.local/state/zacos9/session.log`.

- **zacos9-greeter** is the optional greetd login window, `zacos9-login` in a
  `zacos9-wm` of its own. It depends on the session and on greetd, seatd and
  tuigreet.

- **zacos9** is the full system integration: the installer, Setup Assistant,
  Startup Disk, Software, Software Update, the boot splash and the GRUB
  scripts. It depends on `zacos9-session` and `zacos9-greeter`.

- **zacos9-emulators** holds SheepShaver and Basilisk II, built from the pinned
  macemu commit in `emulation/build-emulators.sh`. They are installed in
  `/usr/libexec/zacos9`, where `zacos9-classic` looks for them. The ISO and
  the Linux release assets carry the package, so a Debian install can install
  it without building the emulators from source.
  - The emulators are GPL-2. Their source is written next to the package as
    `zacos9-emulators_*.source.tar.gz`, and must go wherever the package goes.
  - No ROMs or Mac OS system software are included.

- **zacos9-executor** is the additional native classic Mac app layer beside
  Old Dog: Executor 2000, built by `emulation/build-executor.sh` with the
  ZacOS Wayland patch and installed in `/usr/libexec/zacos9/executor` for
  `zacos9-executor`. It needs no ROM or Mac OS and is optional like
  `zacos9-emulators`; its source archive is written beside the package. The
  ISO, the Linux release assets and Software Update all carry it, so the
  Sniffer's double-click for 68K Mac applications finds Executor without a
  source checkout. Its package version starts with the ZacOS release version,
  followed by `+zac.git<date>.<commit>`, so each release upgrades it.

The packages are built from what `git add -A` would commit. That means the
tracked files plus any new ones, minus everything `.gitignore` excludes. Build
output and the Apple files in `macos/` and `uploads/` can never get into a
package.

The package builds run the unit tests serially: desktop integration tests
share gvfs, compositor and package-manager resources and must not contend
with one another. Compilation remains parallel. Without the HIG figures
(`tools/measure/figs`), the pixel tests are skipped.

### Release test gate

Run `scripts/build-debs.sh` without `DEB_BUILD_OPTIONS=nocheck` or a `nocheck`
build profile. Its normal `dh_auto_test --no-parallel` step must succeed before
the package is considered tested. A successful package build does not mean
that every optional integration test ran: review the skip reasons as well.

Verified on 2026-10-18: the normal Debian package build completed with **142
tests passed, zero failed and four skipped** (146 total). `finder-vfs` now
uses a temporary Shared Documents backing folder and tests both its presence
and absence; the result no longer depends on the build host's `/home/Shared`.

| Skipped test | Reason in the package build | Remaining verification |
|---|---|---|
| `menudraw` | HIG reference images are not included in the package source. | Run reference-image comparisons separately where the reference material is lawfully available; do not ship it. |
| `widgets` | Same missing reference images. | Same separate visual-fidelity check. |
| `decor` | Same missing reference images. | Same separate visual-fidelity check. |
| `screen-sharing-session` | The sanitized package-test environment does not provide the required running PipeWire/portal session. | Run separately with installed portals, a running PipeWire session and a usable render node; negotiation has passed as described below. |

The separate screen-sharing integration check now passes with
`xdg-desktop-portal` 1.20.3. Inherited desktop-specific portal preferences had
overridden the fixture's generic configuration, activating an unrelated
FileChooser backend and a second frontend without the test application's
desktop entry. The fixture now selects its own desktop and only the ScreenCast
backend, gives D-Bus-activated services the private environment, verifies the
owners of its portal services, and stops its document portal before removing
the temporary runtime directory. No production capture code was changed.

Run it through Meson, which provides a private D-Bus session:

```sh
meson test -C /path/to/meson-build --no-rebuild --print-errorlogs screen-sharing-session
```

Three consecutive runs passed registration, CreateSession, SelectSources,
Start (exactly one nonzero stream node), OpenPipeWireRemote (a socket FD), and
session cleanup. Only a private headless desktop is offered for capture, never
the real desktop. This verifies negotiation, not frame delivery in a real
screen-sharing application or hardware/driver acceptance.

### Continuous integration

`.github/workflows/debian.yml` runs on main and agent-branch pushes, pull
requests, and manual dispatch. It uses a Debian 13 container, installs the
build dependencies declared in `debian/control`, and runs normal
`dpkg-buildpackage -b -us -uc` as an unprivileged user. Tests remain serial
through `debian/rules`; neither `nocheck` option is allowed into the build.
The manifest includes the AFP development libraries and the fonts, Wayland,
screenshot, Xwayland and rsync tools needed by the tests. Xvfb supplies a display
for GTK chooser tests; the declared desktop schemas, locale data and Plymouth
interpreter keep their checks active even in a minimal Debian image.
The checked-out commit is archived into a builder-owned temporary tree, so
Debian's package outputs can be written beside the source without granting the
builder access to the runner's checkout parent directory.

An additional gate rejects Meson skips outside the four documented above plus
`afp-disconnect`: the unprivileged hosted container has no usable `/dev/fuse`,
so real FUSE disconnect/teardown verification still needs a suitable machine.
All skips are listed in the workflow summary. Build/Meson logs are retained even on
failure; successful jobs retain the tested amd64 packages and SHA-256 sums
for 14 days. These are CI artifacts, not published releases. The same job
builds `zacos9-emulators` and `zacos9-executor` from the pinned upstream
revisions; the packages and their source tarballs join the tested artifact,
the release assets and the signed repository. The conditional screen-sharing
check still needs a suitable session outside this container.

The first hosted run exposed missing prerequisites and a sound-test race:
checking that the mock player's log existed could read it before `printf`
wrote its contents. The fixture now waits for the expected playback arguments
and uses a private runtime directory. Seven focused prerequisite/sound/GTK/boot
tests pass locally under Xvfb. The hosted `package` result, not local success,
is the gate to require before merging or releasing. The signed package
repository that TTOS consumes is described in [repo.md](repo.md). The
Debian 14/wlroots survey is in [debian-14.md](debian-14.md).

### Installed-system acceptance (2026-10-18)

PR #3 was merged after both hosted package checks passed (141 tests passed,
zero failed, five documented skips); main requires the up-to-date `package`
check. A separate QEMU/KVM test used UEFI firmware and a new, disposable
24 GiB qcow2 disk, with no host disks passed through.

The starting medium was the existing development image, initially carrying
0.1.64. Its live guest was upgraded with the checksum-verified CI 0.2.1 package
before running `/usr/libexec/zacos9/zacos9-install /dev/vda "Acceptance HD"`.
This is **not** acceptance of a freshly built release ISO or its boot menu.
The host ISO rebuild requires administrator access unavailable to this session.

| Check | Result |
|---|---|
| Install to blank whole disk | All six steps completed; GPT, BIOS boot partition, ESP and ext4 root created; UEFI bootloader and fallback path installed. |
| Boot without live media or external kernel/initramfs | Passed; installed root is `/dev/vda3` (ext4). |
| First-run Setup Assistant | Account created through the six-page UI; temporary setup/live users removed and setup-pending marker cleared. |
| Login and desktop | New account authenticated on a text console and automatically reached Finder after setup. |
| Networking | DNS resolution and an HTTPS request to `https://deb.debian.org` returned HTTP 200. |
| Fonts and audio-service prerequisites | Fontconfig enumerated 137 faces; PipeWire and WirePlumber were active. This does not verify font drag/drop or audible playback. |
| Reboot | Changed boot ID confirmed; the installed desktop and account returned without setup repeating. |
| Graceful shutdown | Live guest completed poweroff before the installed-disk boot. |

Acceptance exposed a Finder crash when a short-lived command client disconnected
while its error dialog ran a nested event loop. Its socket and the callback
holding it could be deleted before the read loop resumed. The fix uses a
stack-local guarded socket and a socket-bound connection; a regression in
`finder-desktop` failed with SIGSEGV before the fix and passed five consecutive
runs afterward. The fixed development executable was also copied only into
the disposable guest, rebooted into normally, and survived five repetitions
of the real short-lived-client/error-dialog scenario.

Still required for release: a freshly built ISO's BIOS/UEFI boot menus and
installer path, partition-preserving installation, actual Fonts drag/drop,
audible output/input, and physical hardware coverage. Do not interpret these
VM results as a complete 1.0 acceptance pass.

### 1.0 acceptance (2026-10-18)

An ISO freshly built by `scripts/build-iso.sh` from the release branch
(package tests: 142 passed, 0 failed, 4 documented skips) was tested in
QEMU/KVM on new, disposable 24 GiB disks:

| Check | Result |
|---|---|
| ISO boot menu, BIOS (SeaBIOS) | Default entry reached the live desktop and Installer in 26 s (`tests/vm/boot.sh`). |
| ISO boot menu, UEFI (OVMF) | Same, 26 s (`tests/vm/boot.sh --uefi`). |
| Whole-disk install, BIOS | `zacos9-install /dev/vda`: six steps in 134 s; GRUB for i386-pc in the MBR. Booted from the disk alone into the Setup Assistant in 31 s. |
| Install beside other partitions, UEFI | GPT disk with an ESP holding another system's `EFI/Other/other.efi`, an ext4 "Other" partition holding an 8 MiB file, and an empty third partition. `zacos9-install /dev/vda3`: 134 s. Partitions 1 and 2 kept their entries in the table exactly (`sfdisk -d`) and both files their SHA-256; ZacOS added `EFI/ZacOS9` and a `ZacOS9` NVRAM entry first in the boot order. Booted from the disk alone into the Setup Assistant in 31 s. |
| Installed system | `zacos9` installed, `setup-pending` set, the `macipgw` drop-in present. |
| Fonts drag/drop, audible output and recording | Checked by hand on the developer's own computer (physical hardware) running 0.2.1. |

The live system was started for the install checks with the ISO's own kernel
and a serial console added (`console=ttyS0`), so the installer could be
driven as root; the boot menus themselves were tested separately above.

Notes:

- The installer writes the removable-media fallback loader,
  `EFI/BOOT/BOOTX64.EFI`, only when the ESP has none, so another system's
  is never replaced (this disk had none, so ZacOS's was added).
- GRUB for UEFI is Debian's signed one behind its signed shim
  (`grub-install --uefi-secure-boot`), so the installed system starts with
  Secure Boot on (under OVMF's Secure Boot firmware, unsigned GRUB is
  refused with "Access Denied" and the firmware falls to its shell, as in
  issue #22 on UTM). A whole-disk install also puts GRUB in the other boot
  partition, BIOS or UEFI, so the disk starts whichever way the firmware is
  set; before, a disk installed from a live session started with BIOS had
  an empty ESP, and one started with UEFI had no BIOS GRUB.
- Shutting the live system down waits at live-boot's "remove the
  installation medium" prompt, as on any Debian live medium.
- **Disks with another system on them** (issue #31: a Surface Go 2 with
  ChromeOS Flex's partitions). The live desktop used to mount every
  partition it found, so Disk Setup showed them "in use" and wouldn't
  delete them, and a whole-disk install failed at "Partitioning disk..."
  (wipefs found the disk busy; the kernel wouldn't read the new table).
  Now:
  - in the live session the computer's own disks aren't mounted unless
    Disk Setup's "Mount automatically" is turned on for one (USB drives and
    discs still are; `liveSession()`, `shell/files/mountpolicy.cpp`);
  - before changing a disk or partition, `zacos9-install` runs
    `zacos9-release-disk`: it refuses the running system's disk, hides the
    target from UDisks for the length of the install (a rule in
    `/run/udev/rules.d` setting `UDISKS_IGNORE`, removed at the end), turns
    off swap on it, unmounts it (naming the program if one keeps it busy),
    closes device-mapper volumes on it, and for a whole disk erases the old
    partitions' and table's signatures. The install then stops if the
    kernel can't read the new table, rather than formatting what may still
    be the old partitions. Test: `release-disk` (stand-in commands).
  Not yet run on real hardware or as root: the udev rule's effect is
  untested outside the stand-ins.

The guest's `macipgw.service` failed with exit status 64. It comes with
`atalkd` (a Recommends) and needs an IP network of its own, which Debian's
`/etc/netatalk/macipgw.conf` leaves commented out. ZacOS doesn't use a MacIP
gateway, so `system/sharing/macipgw.service.d/zacos9.conf` skips the service
(`ExecCondition`) until `network =` is set there; it then starts as before.

On a split release, the `zacos9`, `zacos9-session`, `zacos9-greeter`,
`zacos9-emulators` and `zacos9-executor` packages are release assets. On a
transition release, the release carries the monolith, the emulators and
Executor 2000, while the split packages are in the signed repository. For a
split release, install them with:

```sh
sudo apt install ./zacos9_*.deb ./zacos9-session_*.deb \
    ./zacos9-greeter_*.deb ./zacos9-emulators_*.deb ./zacos9-executor_*.deb
```

To publish a release that installed systems pick up through Software
Update, see `docs/updates.md` (`scripts/release.sh`).

- **balena-etcher** is balenaEtcher 2.1.7, repackaged from balena's own Linux
  build by `packaging/etcher/build-deb.sh`. It is preinstalled on the ISO and
  shows in Applications → Utilities.
  - The script downloads the official zip (or takes `ETCHER_ZIP=...`) and
    checks it against the SHA-256 that GitHub publishes for it.
  - It installs to `/usr/lib/balena-etcher`, the path Debian's AppArmor
    profile expects. The package has the upstream name, so balena's own
    `.deb` upgrades it cleanly.
  - The icon (`packaging/etcher/balena-etcher.png`) is balena's
    `assets/icon.png` at the v2.1.7 tag; the Linux zip has none.
  - The licence is Apache-2.0.
  - **Writing a disk needs an administrator's password.** Etcher asks
    through `pkexec`, which the session's polkit agent (`lxqt-policykit`)
    answers with a password dialog.
- **Disc Burner** (`shell/burner/`) uses Debian's `xorriso` for ISO/UDF images
  and `cdrdao` for CUE/BIN images; both are dependencies of
  `zacos9-session` and are in the ISO package list. USB images still go
  through `zacos9-disk-helper` and `pkexec`. Etcher remains the fallback for
  now; a later change can drop its 420 MB from the ISO once Disc Burner has
  been checked on real USB media ([Burning](burning.md)).

### Login and application credentials

ZacOS keeps automatic login enabled for the live desktop. Applications that
need credentials should use their own normal sign-in flow at launch rather
than requiring a separate text password prompt during desktop startup.

## The ISO

```sh
scripts/build-iso.sh                # build/iso/zacos9-VERSION-amd64.iso
```

This builds the packages, then a Debian 13 live image with live-build:

- **Work folder.** live-build runs in `/var/tmp/zacos9-iso`, because it needs a
  Linux file system for its chroot.
- **Requirements.** It needs sudo, a network connection and about 10 GB free.
- **Time.** The first build downloads everything and takes 20 to 40 minutes.
  Later builds reuse the package cache.

The configuration is in `iso/config/` and is copied over a fresh `lb config`.
The live system includes:

- **Login.** greetd (`iso/config/includes.chroot/etc/greetd`) runs
  `session/zacos9-greeter`: the Platinum login window (`zacos9-login`,
  `shell/greeter/`) in a `zacos9-wm` of its own. It talks to greetd over
  `$GREETD_SOCK`, and greetd checks the password with PAM. If the window
  can't be shown, the script falls back to tuigreet.
- **Session.** Xwayland, foot, PipeWire and NetworkManager (set up in the
  TCP/IP control panel), and UPower for The Collar's battery status.
- **Firmware.** Debian's `non-free-firmware`, so that real hardware works.

**Live.** The ISO starts straight into ZacOS 9 as the user `user`. There
is no password, and `sudo` works without one.

- How it works: `iso/config/includes.chroot/usr/lib/live/config/2000-zacos9-greetd`
  adds greetd's one-time `initial_session` at boot.
- Logging out (or Ctrl+Alt+Backspace) shows the login screen.
- Add `noautologin` to the boot line to start at the login screen.

**Starting up.** No text shows, as on a classic Mac, and the logo (where a
classic Mac showed its start-up icon) is up as soon as the computer can draw it:

1. **GRUB: Happy Zac on white,** from the moment GRUB starts. It waits 3
   seconds on the live medium (none once installed) without a menu.
   - Press **Esc** (or Shift) during that time for the boot menu, which has
     the installer.
   - GRUB can only draw a background image at the screen's top left, so the
     picture is the screen's own size with the logo placed in its middle
     (`boot/zacos9-bootlogo`). The live medium fixes GRUB at 800x600 and
     ships `iso/config/bootloaders/grub-pc/zacos9-boot.png` (and
     `isolinux/splash.png`, 640x480, for BIOS); `zacos9-install` makes one
     for the installed computer's own screen and sets GRUB to that mode
     (`boot/09_zacos9` shows it; past 4K it is left out). The package's
     postinst redraws that picture at its size on every upgrade
     (`zacos9-bootlogo --redraw`), so new boot art reaches GRUB too.
   - GRUB's own messages and errors are white on the white screen, so none
     show; the menu keeps readable colours. Regenerate the live pictures
     with `tools/boot/make-boot-art.py`.
2. **The boot splash: the same Happy Zac in the same place,** then the
   Mac OS 9-style startup panel (`boot/plymouth`, which keeps its disk
   password prompt; a progress bar under Happy Zac only on shutdown). The
   kernel's console palette is all white while booting (`iso/kernel-params`),
   so nothing written to it shows and no black flashes up.
   - `zacos9-console-colors.service` and `session/zacos9-greeter` restore
     normal colours, so the login screen and Ctrl+Alt+F2 consoles read.
   - Each monitor gets its own centered logo, startup panel and password
     prompt, even at different resolutions. Viewports are kept separate so
     one monitor's artwork cannot overlap another's. Theme updates activate
     Debian's `update-initramfs` trigger to refresh the installed boot image.
3. **zacos9-wm: Happy Zac on white** for half a second, then **the startup
   panel** - the dog, "Zac OS 9", "Starting up..." and the bar, in the Mac
   OS 9 screen's proportions (`lib/welcome.c`, see `docs/boot.md`) - over
   the desktop pattern, with the extensions' icons marching in along the
   bottom of the screen, then the desktop. Both screens come from
   `compositor/src/startup.c`. greetd runs on tty1, so going from the splash
   to the desktop is white to white.
   - With multiple monitors, each gets a complete logo and startup panel,
     centered within that output's logical resolution. This applies to
     extended and mirrored layouts, including different pixel scales.
     It does not change the saved desktop arrangement.
4. **Known gaps:** a second or so of plain white between GRUB and the
   splash (the kernel's text console clears the screen when it starts) and
   again before zacos9-wm draws, where the logo is gone for a moment.
   The earlier GRUB screen still depends on the firmware's display support;
   it cannot independently draw a background for each connected monitor.

**Multi-monitor startup tests.** `meson test -C build startup-displays
boot-splash-displays` checks unequal resolutions, mirrored/offset layouts,
HiDPI, hot-plug and startup completion. The Plymouth test uses its installed
script interpreter with isolated display/sprite mocks and skips when that
plugin is not installed. It does not change the active desktop or boot image.

**Install.** The boot menu also offers Debian's installer:

1. It copies the system to a disk and creates your user.
2. The installed system starts at the login screen, which runs ZacOS 9.

Write the ISO to a USB stick with any image writer (it is a hybrid image), or
boot it in a virtual machine.

## Trying it on a Mac (2008 to 2015 Intel MacBooks and iMacs)

The live system runs from the USB stick and changes nothing on the Mac's disk.

1. **Make the USB stick on Windows.** You need a USB stick of 4 GB or more,
   which will be erased. Use either of these:
   - [balenaEtcher](https://etcher.balena.io/);
   - [Rufus](https://rufus.ie/). When it asks, choose **Write in DD Image mode**.
2. **Start the Mac from the stick.**
   - Shut the Mac down and plug in the stick.
   - Press the power button and hold **Option (⌥)** until the startup disks
     appear. Choose **EFI Boot**.
   - The screen stays white, then the logo appears. Press Esc while it's
     white for the boot menu.
3. **Use the desktop.** The desktop appears by itself within a minute or two.
   - A Retina screen shows it at 2× automatically, giving a 1280×800 or
     1440×900 desktop. Monitors ▸ Normal switches to 1×.
4. **Connect to Wi-Fi.**
   - The Broadcom `wl` driver is included.
   - Open **Control Panels ▸ TCP/IP** from the logo menu, choose **Wi-Fi** in
     Connect via, then your network in the **Network** pop-up.
   - A Thunderbolt Ethernet adapter, or USB tethering from a phone, also works.

**Keys.** ⌘ is the Command key. The F-keys need fn, for example
Ctrl+Alt+fn+F2 for a text console. Ctrl+Alt+Backspace ends the session and
shows the login screen.

**Don't choose "Start installer"** unless you mean to install. It can erase
the Mac's disk, including macOS.

**If something goes wrong:**
- Note your exact model (About This Mac ▸ Model Identifier, for example
  `MacBookPro11,1`).
- The session log is `~/.local/state/zacos9/session.log`. Read it from
  Terminal with `cat`, or copy it to another USB stick.
- 15-inch models with NVIDIA graphics are the most likely to have display
  trouble.

## Virtual machine

```sh
scripts/vm.sh                # the newest ISO, live
scripts/vm.sh --install      # with a 20 GB disk, to try the installer
scripts/vm.sh --disk         # boot what you installed
scripts/vm.sh --uefi ...     # UEFI instead of BIOS
```

On Windows, double-click **`vm.cmd`**, or run `.\vm --install` from a terminal.

**How it runs.** QEMU runs inside WSL with KVM and shows its screen in a WSLg
window. Unlike `run.cmd`, this runs the whole system: booting, the login screen,
the DRM backend, consoles (Ctrl+Alt+F1 to F12) and sound.

**Files.** The disk and QEMU's monitor socket are in
`~/.local/share/zacos9-vm`. Delete `disk.qcow2` to start over.

**Hyper-V.** Not tested yet. It should work in a Generation 2 VM with Secure
Boot off, or set to "Microsoft UEFI Certificate Authority".

## Trying changes without building the ISO

```sh
scripts/dev-boot.sh              # build packages, update, boot in a window
scripts/dev-boot.sh --no-debs    # without rebuilding the packages
scripts/dev-boot.sh --record     # no window: a timeline of the screen
scripts/dev-boot.sh --retina     # a 2560 x 1600 screen
scripts/dev-boot.sh --clean      # start over from the ISO build's system
```

**What it does.** It starts from the system the last ISO build made (its
chroot in `/var/tmp/zacos9-iso`) and puts this tree on top, in an overlay:

- the packages, `iso/config` and its hook;
- packages added to the package lists, installed with apt.

Then it packs the result and boots it in QEMU with the kernel and initramfs
given directly. This takes a few minutes, against about 35 for an ISO.

**What it leaves out.** The boot menu (GRUB or ISOLINUX) needs a real ISO
build.

**Recording.** `--record` takes a screenshot every 0.2 seconds for the first
90 seconds into `/tmp/devboot`, and prints a timeline:

```
  1.0 -   6.6 s  white
  9.8 -  24.0 s  white
 24.2 -  25.6 s  logo
 25.8 -  26.2 s  startup      (the startup panel)
 26.4 -  89.9 s  desktop
```

The first frame of each run is saved as `run-NN-KIND.png`.

**VM-only screens.** Some of what you see in QEMU never appears on real
hardware:

- the virtual firmware's own text at the very start;
- QEMU's "Display output is not active" while its virtual graphics card
  starts.

**Logging in.** A login runs on the VM's serial port (`user` / `live`):

```sh
python3 tests/vm/serial.py ~/.local/share/zacos9-vm/serial.sock 'journalctl -b'
```

## Tests

```sh
sh tests/vm/boot.sh [--uefi]   # boots the ISO headless; passes on the desktop
```

The test reads QEMU's screen through its monitor (`screendump`). It passes once
the ZacOS 9 menu bar is drawn (`tests/vm/desktop-up.py`). The result is
`/tmp/vm-desktop.png`.
