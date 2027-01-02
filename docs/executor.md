# Executor 2000: native classic Mac apps

**Executor 2000** is an additional compatibility layer beside Old Dog. Old Dog
keeps running full Mac OS in SheepShaver/Basilisk II; Executor 2000 instead
launches individual classic Mac programs directly on the ZacOS desktop, with
no Macintosh ROM and no Apple system software. It re-implements the Mac
Toolbox the way Wine re-implements Windows, with 68K code through `syn68k`
and PowerPC through `PowerCore`.

## Using it

- Put classic Mac applications and HFS disk images in `~/Classic` (or
  `$ZACOS9_EXECUTOR_DIR` / `$ZACOS9_CLASSIC_DIR`). Executor reads the `.finf` /
  `.rsrc` layout beside an application file and keeps its file map in
  `~/.executor`. An app in `~/Classic/Applications` runs on a Mac volume
  rooted at that folder (with a hidden `.executor` System Folder inside), so
  old apps find support files beside them without walking the whole Linux
  root; documents outside that folder use the host `/` volume `vol`. Starting
  Executor on its own opens its Browser on a Mac volume rooted at `~/Classic`
  named `Classic` (creating the folder if needed), so the host `/` filesystem
  is not exposed; disk images in `~/Classic` are still attached as Mac
  volumes.
- A Mac CD or disk image currently mounted in the Sniffer is attached to
  Executor as a Mac volume too, so classic programs on or using that disc
  (PowerCD, for example) can find its files and volume.
- **Double-click a 68K Classic application in the Sniffer**: a classic `.finf`
  `APPL` whose resource fork has `CODE` resource 0 opens natively in Executor
  2000. PowerPC-only apps (no 68K `CODE` 0, such as HyperCard 2.4.1) and apps
  Executor cannot read stay with Old Dog. If Executor isn't installed, the
  Finder falls back to Old Dog.
- **Double-click a classic document**: its `.finf` type/creator is read and
  the matching 68K application (same creator, with `CODE` 0) is found in its
  folder, `~/Classic` or `$ZACOS9_EXECUTOR_DIR`; Executor opens the app with
  the document as its first argument. Text documents open directly in
  SimpleText and other classic editors. Documents whose application is
  PowerPC-only are left alone.
- **Several 68K apps at once**: each app runs in its own Executor process;
  `--open APP --document FILE` (repeat `--document` for several files) passes
  the documents to the app in order. Executor exits when the app quits, and
  the Mac menu bar returns to the ZacOS menu bar. Choosing an application or
  document in Executor's Browser starts it in a separate Executor process too,
  so Browser and its Hot Band stay open while the program runs, with the Hot
  Band visible above the launched app; another program can still come in
  front of it.
- **ZacOS windows and frames**: every visible Mac window or dialog is its own
  Wayland toplevel with a ZacOS Platinum frame, so it stacks, moves, collapses
  and activates like any other window. Each Mac window draws into its own
  backing store, so overlapping windows and dialogs stay separate. A window
  opens where the Mac program put it, and dragging the frame moves the Mac
  window in turn; resizing its grow corner resizes the Mac window, including
  standard Mac scrollbars and grow boxes, and scroll arrows work in populated
  windows. Browser's Hot Band stays above Executor's own windows while another
  program can still come in front of it, and the Application menu names the
  running app Executor 2000. The close box clicks the Mac close box (so
  unsaved-document prompts work), or sends Quit for a window that has no Mac
  close box. Dialogs use the movable modal frame.
- **ZacOS menu bar**: the application's own menus (titles, items, submenus,
  keyboard equivalent letters, check marks and enabled state) are exported to
  the ZacOS menu bar while an Executor window is in front. Choosing an item
  runs it through the Mac Menu Manager, as if chosen from the Mac menu bar;
  the Zac logo menu, clock, keyboard menu and Application menu stay ZacOS's.
- **Keyboard**: Command maps to the Mac Command key, Option to Option,
  Control to Control, and the arrows, Home/End/Page keys and function keys
  keep their Mac meanings.
- **Clipboard sharing**: copying `TEXT` in a Mac app puts it on the ZacOS
  clipboard (MacRoman converted to UTF-8, CR line endings to LF) through
  `wl-copy`; pasting from ZacOS or another Mac app reads `wl-paste` back as
  MacRoman. Other formats (pictures, styled text) are not shared yet.
- **Open in Old Dog**: Control-click a 68K Classic application in the
  Sniffer and choose **Open in Old Dog** to run it in full Mac OS instead of
  Executor.
- **Session locales**: The launcher and Executor use the session language
  for file names where available and fall back to an installed UTF-8 locale
  when the session's locale isn't present on the host, so classic
  applications still open.
- **Sound**: Mac Sound Manager output, including QuickTime movie audio, is
  mixed by Executor's driver and played through PipeWire (`pw-cat`, raw u8
  mono at 22255 Hz) in real time.
- **Colour**: the Wayland front end runs the Mac screen at 32-bit colour by
  default, so PICT photos and QuickTime movies keep their full RGB colours.
- **QuickTime movies and pictures**: Executor reports QuickTime 1.6.1 and
  plays classic QuickTime Movie Toolbox content, including TIME Almanac's CNN
  video clips. Resource-fork `moov` movies and flattened data-fork movies can
  use Cinepak (`cvid`) or QuickTime Animation (`rle `) video and PCM audio,
  with a movie controller bar for play/pause and a seek position. Compressed
  QuickTime PICT pictures (`$8200`) using the Graphics (`smc `) decompressor
  render too, including TIME Almanac's photo essays, without the
  missing-decompressor placeholder when the image is drawn.
- **Printing**: `zacos9-executor` gives Executor a `Default Printer` entry
  that pipes PostScript to CUPS's `lp` command and makes it the default in
  Mac print dialogs (`~/.executor/printers.ini` / `printdef.ini`), so Print
  in a 68K app goes to the system's default CUPS printer.
- Start it from **Zac menu ▸ Executor 2000**, or run:

  ```sh
  zacos9-executor                 # open Executor's browser
  zacos9-executor --open APP      # run a classic Mac application file
  zacos9-executor --open APP --document FILE   # open a document in it
  zacos9-executor --disk IMAGE    # attach another HFS disk image
  zacos9-executor --check         # show what would run
  ```

- Executor runs in rootless mode: there is no full-screen surface. Each Mac
  window is drawn into its own ZacOS toplevel with its own backing store, and
  its menus are shown in the ZacOS menu bar. Apple Installer 4.0, including
  the 80 Days CD installer, starts and runs its installation scripts.
- A plain launch (Executor's Browser) keeps one session (`session.pid` in
  `$XDG_RUNTIME_DIR/zacos9-executor`). Each `--open` app runs in its own
  Executor process, sharing `~/.executor`, so several 68K applications can be
  open together. Upstream Executor still runs one application per process.

## Installing Mac Classic apps

Installed 68K applications live in `~/Classic/Applications` and appear as
launchers in **Applications ▸ Mac Classic Apps**, next to Utilities. The
launchers are generated automatically: drop a 68K classic application into
`~/Classic/Applications`, or use the installer:

- **Mac Classic App Installer** (Zac menu, or Control-click a 68K app and
  choose **Install Mac Classic App…**; 68K apps whose name includes
  “Install” or “Setup” open it directly when double-clicked) runs a 68K
  installer on a temporary **Macintosh HD** volume. That volume holds the
  installer and an empty **Applications** folder, so choose Applications as
  the installer's destination.
- When the installer quits, the 68K applications it put in Applications (or
  at the root of that volume) are moved to `~/Classic/Applications`, given a
  Mac Classic Apps launcher, and the temporary volume is removed. The
  launcher runs `zacos9-executor --open <application>`; its documents still
  open in it by creator.
- Dropping a classic Mac application onto Applications opens the same
  installer window. **Choose Installer…** in the window browses for one in
  `~/Classic`, and dragging a 68K installer from a mounted Mac disk image
  extracts it from the backing image first. The installer's Executor
  configuration enables the Alias Manager Gestalt for installers that check
  for it.
- Dropping a mounted Mac volume (or a raw HFS/HFS+ disk image) onto
  Applications installs its main 68K application directly into
  `~/Classic/Applications` and registers it in Mac Classic Apps, without the
  installer window; small support files beside the app come too, while other
  apps and large data folders stay on the disc. This is how a CD-based title
  such as TIME Almanac is installed by dragging its mounted icon to
  Applications.
- PowerPC-only installers (no 68K `CODE` 0) are not run by Executor; the
  window offers **Open in Old Dog** so Old Dog's Mac OS can run them.
- An application already in `~/Classic/Applications` appears in Mac Classic
  Apps on the next application refresh or login; removing it from that folder
  removes its launcher.
- Double-clicking a classic Mac application inside a mounted read-only Mac
  disk image extracts it from the backing HFS/HFS+ image with its resource
  fork and Finder info, and copies the support files in the same folder
  (`PS Fonts`, `PS Graphics` and `PS Borders` beside The Print Shop, for
  example). A 68K application is placed in `~/Classic/Applications` and opens
  in Executor 2000 (or Old Dog if Executor is not installed); an
  installer-named application opens in the Mac Classic App Installer; a
  PowerPC-only application opens in Old Dog.

### Installer limits

- Only 68K installers that run under Executor's Toolbox work. Installers that
  modify a full System Folder, require a reboot, or are Mac OS system
  installers need Old Dog.
- Files an installer writes outside its Applications folder (for example
  extensions or preferences at the root of the temporary volume) are not
  kept. Install applications into the Applications folder.
- PowerPC-only installers still run in Old Dog and their installed
  applications stay on Old Dog's Macintosh HD; they are not listed in Mac
  Classic Apps.
- Compressed archives (`.sit`, `.hqx`, `.sea`) and disk images are expanded
  or attached separately; the installer window starts from an already
  accessible classic application. HFS+ and compressed `.dmg` images are not
  supported.

## Build and package

- `emulation/build-executor.sh` fetches the pinned
  [Executor 2000](https://github.com/autc04/executor) revision and its
  submodules, applies
  [`emulation/patches/executor-rootless-fullscreen.patch`](../emulation/patches/README.md)
  and builds the Wayland front end (`build/emulators/bin/executor` in a
  checkout, `~/.local/libexec/zacos9/executor` for a standalone copy).
- The Finder's 68K check reads the `.rsrc` resource map for a `CODE` resource
  with ID 0 (`isClassicApplication68k` in `shell/files/items.cpp`); the
  `.finf` `APPL` type marks a file as classic.
- The patch replaces Executor's single full-screen rootless surface with one
  toplevel per Mac window (**Executor 2000**, `org.zacos9.executor`), using
  ZacOS's `platinum-shell-v1` for document and dialog frames, bridges the Mac
  menu bar to the ZacOS menu bar (`zacos9-menubar-<display>.sock`), adds
  clipboard, sound and keyboard mapping, and caps the `wl_compositor` /
  `xdg_wm_base` versions for Debian's `waylandpp-dev` 1.0.0.
- `packaging/executor/build-deb.sh` builds the optional `zacos9-executor`
  package for the ISO and writes its complete source beside it. It is
  separate from Old Dog's `zacos9-emulators` package.
- `shell/files/macclassic.cpp` owns the `~/Classic/Applications` scan and
  the generated `~/.local/share/applications/macclassic-*.desktop`
  launchers; `shell/macinstall/` is the Mac Classic App Installer window and
  `shell/files/vfs.cpp` adds the generated `Applications/mac-classic-apps`
  folder (registry version 24). `appdb.cpp` watches
  `~/Classic/Applications` so a newly copied app appears without a manual
  refresh.

## Limits

- Executor upstream runs one Mac application per process; ZacOS starts one
  process per `--open` app, so several 68K apps run together, but there is no
  single shared Mac session.
- PowerPC support is early; 68K Toolbox applications are the main target.
  HFS images mount; HFS+, APFS and compressed `.dmg` images do not.
- Clipboard sharing covers plain `TEXT` only, not pictures or styled text.
- Printing uses the default CUPS printer through `lp`; choosing another
  printer in a Mac print dialog is not mapped from CUPS yet.
- Sound plays through PipeWire (`pw-cat`); there is no separate volume
  control or device selection for Executor's sound yet.
- QuickTime support covers the Movie Toolbox and Movie Controller subset
  used by classic 68K titles: Cinepak and QuickTime Animation video, PCM
  audio, `moov` resources and flattened data-fork movies, and compressed PICT
  still images with the Graphics (`smc `) codec. Other QuickTime codecs,
  streaming, QuickTime VR and newer component-based media handlers are not
  implemented.
