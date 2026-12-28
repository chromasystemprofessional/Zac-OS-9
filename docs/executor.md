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
  `.rsrc` layout beside an application file and keeps its own System Folder
  and file map in `~/.executor`. The host `/` is its Mac volume `vol`.
- **Double-click a 68K Classic application in the Sniffer**: a classic `.finf`
  `APPL` whose resource fork has `CODE` resource 0 opens natively in Executor
  2000. PowerPC-only apps (no 68K `CODE` 0, such as HyperCard 2.4.1) and apps
  Executor cannot read stay with Old Dog. If Executor isn't installed, the
  Finder falls back to Old Dog.
- **Double-click a classic document**: its `.finf` type/creator is read and
  the matching 68K application (same creator, with `CODE` 0) is found in its
  folder, `~/Classic` or `$ZACOS9_EXECUTOR_DIR`; Executor opens the app with
  the document as its first argument. Documents whose application is
  PowerPC-only are left alone.
- **Several 68K apps at once**: each app runs in its own Executor process;
  `--open APP --document FILE` (repeat `--document` for several files) passes
  the documents to the app in order. Executor exits when the app quits, and
  the Mac menu bar returns to the ZacOS menu bar.
- **ZacOS windows and frames**: every visible Mac window or dialog is its own
  Wayland toplevel with a ZacOS Platinum frame, so it stacks, moves, collapses
  and activates like any other window. Dragging the frame moves the window;
  resizing its grow corner resizes the Mac window; the close box clicks the
  Mac close box (so unsaved-document prompts work). Dialogs use the movable
  modal frame.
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
- **Sound**: Mac Sound Manager output is mixed by Executor's driver and
  played through PipeWire (`pw-cat`, raw u8 mono at 22255 Hz) in real time.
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
  window is drawn into its own ZacOS toplevel, and its menus are shown in the
  ZacOS menu bar.
- A plain launch (Executor's Browser) keeps one session (`session.pid` in
  `$XDG_RUNTIME_DIR/zacos9-executor`). Each `--open` app runs in its own
  Executor process, sharing `~/.executor`, so several 68K applications can be
  open together. Upstream Executor still runs one application per process.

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

## Limits

- Executor upstream runs one Mac application per process; ZacOS starts one
  process per `--open` app, so several 68K apps run together, but there is no
  single shared Mac session.
- Mac windows are cropped from Executor's one Mac framebuffer, so when two
  windows of the same application overlap and host stacking differs from Mac
  stacking, an exposed area can show stale pixels until the app repaints it.
- PowerPC support is early; 68K Toolbox applications are the main target.
  HFS images mount; HFS+, APFS and compressed `.dmg` images do not.
- Clipboard sharing covers plain `TEXT` only, not pictures or styled text.
- Printing uses the default CUPS printer through `lp`; choosing another
  printer in a Mac print dialog is not mapped from CUPS yet.
- Sound plays through PipeWire (`pw-cat`); there is no separate volume
  control or device selection for Executor's sound yet.
