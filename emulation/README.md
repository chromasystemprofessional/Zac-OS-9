# Classic Mac OS

ZacOS 9 runs classic Mac OS in an emulator window:

- SheepShaver (PowerPC) runs Mac OS 7.5.2 to 9.0.4. This is the default.
- Basilisk II (68k) runs System 7 to Mac OS 8.1.

Apple's files are not part of ZacOS 9. You supply them yourself.

For the proposed independent-window integration, see the
[seamless Classic windows plan](../docs/classic-seamless.md). It targets true
per-window rendering with a permanent full-desktop fallback. The guest half now
lives in [Classic Window Agent](classic-windows/README.md): it discovers
SimpleText and Graphing Calculator windows and keeps independent color frames;
`zacos9-classic-windows` shows them as ordinary toplevels, forwards clicks and
keys, and sends close requests through the guest close box; a new Classic
session starts it automatically. Show Classic Desktop raises the emulator.
Resize and documents are not implemented yet.
An original guest test application and host pixel verifier are available in
the [rendering feasibility spike](seamless/README.md); this does not enable
seamless mode.

`afterdark/` is separate: it vendors the MIT Rust engine that runs imported
After Dark modules in the screen saver ([After Dark](../docs/after-dark.md)).
It is not a Mac OS emulator, and it needs no ROM or system disk.

## Setting up

1. Build the emulators once, as your normal user:

   ```sh
   sh emulation/build-emulators.sh
   ```

   In a source checkout the binaries go into `build/emulators/bin`. A copy of
   the script downloaded on its own fetches the pinned macemu source and the
   Classic bridge patch, and installs into `~/.local/libexec/zacos9`, where
   `zacos9-classic` finds them without an environment variable. The script
   applies the patch in [`patches/`](patches/README.md) to SheepShaver;
   Basilisk II is unpatched.

   The ZacOS 9 ISO and the tagged releases carry the packaged emulators
   (`zacos9-emulators`). This step is for development or a system that cannot
   use the release package.
2. Put your files in a folder named `Classic` in your home folder, up to two
   folders deep. Set `ZACOS9_CLASSIC_DIR` to use a different folder.
   - **ROMs.** The launcher identifies each ROM by its checksum, so file names
     don't matter. The best one available is used:
     - **PowerPC:** an Old World ROM from a Power Mac 7200, 7500, 8500 or
       9500 (`9630C68B` works well), or a 7300 to 9600. A "Mac OS ROM"
       file from a Mac OS 9 CD also works.
     - **68k:** a Quadra 650 or 800 ROM (`F1ACAD13`), or another 68040
       Quadra or Centris ROM.
   - **Disks.** These count as disks:
     - HFS and HFS+ images, and Apple-partitioned disk or CD images
       (`.dsk`, `.img`, `.hfv`, `.toast`, `.iso`, `.cdr`);
     - `.dsk` and `.hfv` files, even blank ones.

     CD images are attached read-only. Compressed `.dmg` images don't work.
     Convert them first, for example with `dmg2img`.
3. Choose **Classic** in the logo menu, or double-click a disk image in the
   Finder. If something is missing, an alert says what.

## Installing Mac OS 9 from a CD image

Put the install CD image (for example `Mac OS 9.toast`) in `~/Classic`.
If there is no hard-disk image there, the first start creates a blank one,
`Macintosh HD (PPC).dsk` (or `(68k)`; 2 GB, sparse). Disks whose names say
"68k" or "ppc" are only attached to that emulator, and the same image in
two folders is attached once. The Mac boots from the CD and offers to
initialize the blank disk. Run the installer onto it. Afterwards, remove the
CD image from the folder, or leave it there: hard disks are attached first,
so the Mac starts up from the installed system and only falls back to a CD.

## Inside the Mac

- The emulator window gets a Platinum frame from zacos9-wm.
- The `Classic` folder appears on the Mac's desktop as the "Unix" volume.
  Copy files across through it. The Classic folder is the only part of your
  home the Mac can see or write; with the sandbox on, the rest is hidden
  from the emulator too.
- RAM is 256 MB for SheepShaver and 64 MB for Basilisk II. Old Dog opens
  **full screen at the desktop's resolution**, read from the compositor's
  output list. Run `zacos9-classic --windowed` (or put `screen=window` in
  `~/.config/zacos9/classic.conf`) for the 800×600 window instead;
  `--fullscreen` forces full screen when the desktop's size can't be read.
  `zacos9-classic --check` prints the screen mode it would use.

Run `zacos9-classic --check` to see which emulator, ROM and disks would be
used. Add `--68k` for Basilisk II.

## Sandbox

`zacos9-classic` runs Basilisk II in a bubblewrap sandbox by default. The
sandbox gives the Mac the `Classic` folder as its "Unix" volume and hides
the rest of your home, including `~/.ssh`, `~/.gnupg` and the desktop's
settings. The emulator gets a private `HOME` for its preferences, and the
guest has no network or GPU unless you ask:

```sh
zacos9-classic --network       # the emulator's NAT and port 5548
zacos9-classic --gpu           # /dev/dri for hardware rendering
zacos9-classic --unsandboxed   # no bubblewrap; network on, host readable
```

The same settings can go in `~/.config/zacos9/classic.conf`:

```text
sandbox=auto        # auto (default), yes or no
network=no          # no (default in the sandbox), yes or auto
gpu=no              # no (default), yes
```

SheepShaver normally runs without the sandbox: it maps the Mac's low-memory
globals at address 0 before it reads the ROM, which needs `CAP_SYS_RAWIO`,
and a bubblewrap sandbox cannot keep that capability. The launch then stops
with `Cannot map Low Memory Globals: Operation not permitted` and no window
appears. `auto` therefore leaves the sandbox off for SheepShaver unless
`vm.mmap_min_addr` is 0, and `--check` says why. On such a system
`--sandbox` keeps it; `--unsandboxed` asks for no sandbox explicitly.

`auto` uses the sandbox when bubblewrap and unprivileged user namespaces are
available, and warns before running without it. The package installs
`bubblewrap`; a source checkout needs it too. `classic-sandbox` in the test
suite checks that a guest cannot read `~/.ssh`, and that Basilisk II keeps
the sandbox while SheepShaver does not lose low memory.

Direct launching (`--open`) only accepts applications in the Classic
folder, because that is the Mac's Unix volume. Put the application there,
or open it inside the Mac.

## Known gaps

- **Linux low-memory protection:** SheepShaver can fail before the window
  appears with `Cannot map Low Memory Globals: Operation not permitted`.
  It maps the Mac's low-memory globals at address 0 before it reads the ROM,
  so this affects every ROM, not only an Old World one. The `zacos9` and
  `zacos9-emulators` packages therefore give only the packaged SheepShaver
  this permission when they're installed or upgraded. A dpkg file trigger in
  `zacos9` grants it again whenever an emulator upgrade replaces the binary.
  A standalone `build-emulators.sh` gives it to the copy in
  `~/.local/libexec/zacos9`. To apply or check it by hand:

  ```sh
  sudo setcap cap_sys_rawio=ep /usr/libexec/zacos9/SheepShaver
  sudo setcap cap_sys_rawio=ep ~/.local/libexec/zacos9/SheepShaver
  /usr/sbin/getcap /usr/libexec/zacos9/SheepShaver
  ```

  This is a sensitive capability: use only trusted emulator binaries, ROMs
  and disk images. Do not run the whole emulator as root or globally disable
  `vm.mmap_min_addr`. To withdraw it, run
  `sudo setcap -r /usr/libexec/zacos9/SheepShaver`; the next upgrade of
  either package grants it again.
  Some emulator startup errors return exit status zero; `--check` verifies
  file discovery, not successful emulation.
- **SheepShaver and the sandbox:** the bubblewrap sandbox drops extra
  capabilities, so SheepShaver's low-memory permission does not survive it.
  SheepShaver runs without the sandbox on a normal system; `--sandbox` only
  works when `vm.mmap_min_addr` is 0. Basilisk II keeps the sandbox.
- SDL's Wayland backend never shows a window under zacos9-wm, so the
  emulators run through Xwayland.
- Classic applications copied out through the "Unix" volume show in the
  Finder with the Classic icon (their type, 'APPL', is in the `.finf/`
  file SheepShaver keeps beside them). Double-clicking one starts Classic.
  With [Classic Open Helper](classic-open/README.md) installed in the Mac's
  Startup Items, the application started that way also opens inside the Mac,
  and a running session accepts further applications one at a time. The
  helper needs the patched SheepShaver built here; an unpatched emulator does
  not have the bridge. Applications inside guest disk images and documents
  are not handled yet.

## Executor 2000: launching Mac apps natively

Separately from Old Dog's full Mac OS, **Executor 2000** runs classic Mac
programs directly in ZacOS with their windows over the desktop and no
Macintosh ROM or Apple system software. It is built by
`emulation/build-executor.sh` (which fetches the pinned Executor revision,
applies [`patches/executor-rootless-fullscreen.patch`](patches/README.md) and
installs `executor` in `build/emulators/bin` or `~/.local/libexec/zacos9`) and
started by `zacos9-executor`:

```sh
sh emulation/build-executor.sh
zacos9-executor                 # open Executor's browser
zacos9-executor --open APP      # run a classic Mac application file
zacos9-executor --open APP --document FILE   # open a document in it
zacos9-executor --disk IMAGE    # attach another HFS disk image
zacos9-executor --check         # show what would run
```

Mac applications and HFS images are found in `~/Classic` (or
`$ZACOS9_EXECUTOR_DIR` / `$ZACOS9_CLASSIC_DIR`); Executor keeps its file map
in `~/.executor` and runs an app from `~/Classic/Applications` on a Mac volume
rooted at that folder (with a hidden `.executor` System Folder inside);
documents outside it keep the host `/` as `vol`. A plain launch opens
Executor's Browser on a volume rooted at `~/Classic` named `Classic` (creating
the folder if needed), not the host `/`. **Zac menu ▸ Executor 2000** starts it too. Double-clicking a
68K classic application in the Sniffer opens it natively in Executor (`CODE`
resource 0 in its `.rsrc` fork); double-clicking a classic document finds the
68K app with the same creator and opens the document in it; each app runs in
its own Executor process, so several can be open at once. Each Mac window is a
ZacOS-framed toplevel, the app's menus appear in the ZacOS menu bar, sound
plays through PipeWire and Print goes to the default CUPS printer. PowerPC-only
apps (and documents for them) stay with Old Dog. It coexists with Old Dog: the
Old Dog launcher, ROMs, startup disks and Windows remain as they were. The
`zacos9-executor` package carries the binary for the ISO and tagged releases,
and Software Update installs it with the desktop packages.
