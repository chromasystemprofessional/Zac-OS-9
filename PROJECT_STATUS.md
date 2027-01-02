# Project status

Updated: 2027-01-01. Latest release: **1.18.94**
([releases](https://github.com/chromasystemprofessional/Zac-OS-9/releases),
[ISO](https://sourceforge.net/projects/zac-os-9/files/)).

This page is what's true now and what's next. What changed and when is in
`git log`, `debian/changelog` and the release notes; how each part works is in
[`docs/`](docs/) and [ARCHITECTURE.md](ARCHITECTURE.md).

## Where things stand

- **The Mac OS 9 plan is built.** Every work package in
  [`docs/mac-os-9-gap-plan.md`](docs/mac-os-9-gap-plan.md) (milestones 1–9,
  83 packages) had landed by 2026-10-20.
- **Classic Mac emulation joins the release assets.** The `zacos9-emulators`
  package is built from the pinned macemu commit; the release workflow now
  publishes it beside the desktop packages, so a Debian install can install
  it instead of building the emulators from a source checkout
  ([emulation/README.md](emulation/README.md)). Basilisk II runs in a
  bubblewrap sandbox by default: the Classic folder is the Mac's Unix volume,
  the rest of the home is hidden, and the guest has no network or GPU unless
  asked for. SheepShaver runs without it on a normal system, because it needs
  `CAP_SYS_RAWIO` for the Mac's low memory, which the sandbox cannot keep.
- **Native Mac apps with Executor 2000**: an additional layer beside Old Dog.
  Double-clicking a 68K classic app (`.finf` `APPL` with `CODE` resource 0) in
  the Sniffer runs it directly in ZacOS with no Mac ROM or Mac OS; classic
  documents open in the 68K app with their creator, and each app runs in its
  own Executor process so several can be open together. Each Mac window is a
  ZacOS-framed toplevel with its own backing store, so overlapping windows and
  dialogs stay separate, and it opens where its Mac program put it (dragging
  the frame moves the Mac window and resizing keeps Mac scrollbars in place);
  its close box closes the Mac window or quits a program without a Mac close
  box; text documents open in SimpleText and scroll arrows work in populated
  windows; Browser's Hot Band stays above the apps it launches and other
  modal dialogs stack like ordinary windows, while another program can come in
  front, and the Application menu names it Executor 2000. Browser launches
  apps and documents in separate Executor processes and stays open. The app's
  menu bar appears in the ZacOS menu bar; clipboard, PipeWire sound, default
  CUPS printing and QuickTime movie playback with sound and colour compressed
  PICT photos (including TIME Almanac) work; Apple Installer 4.0 and the 80
  Days installer run. Its Browser opens on a volume rooted at `~/Classic`
  instead of the host root.
  PowerPC-only
  apps stay with Old Dog, and **Zac menu ▸ Executor 2000** / `zacos9-executor`
  remains available ([Executor 2000](docs/executor.md)); `zacos9-executor`
  carries its binary. Installed 68K apps live in `~/Classic/Applications` and
  appear in **Applications ▸ Mac Classic Apps**; the **Mac Classic App
  Installer** (Zac menu, Control-click or dropping a classic app on
  Applications) runs a 68K installer on a temporary Macintosh HD volume and
  installs the new application there, offering PowerPC-only installers to Old
  Dog.
- **HyperCard 2.4 has a native workspace.** Classic Applications finds the
  user's HyperCard 2.4.1 (or the `HyperCard241.img_.sit` installer image),
  extracts their own Home, Help, Tour and stack folders into the profile, and
  sets up ZacCard with them; Old Dog can still run the classic application
  ([HyperCard 2.4](docs/hypercard2.md)).
- **Releases carry their own inventory.** Every release publishes a
  CycloneDX SBOM beside the packages and `SHA256SUMS` signed with the archive
  key, so a download can be checked before it is installed
  ([Security hardening](docs/security.md)).
- **The Debian packages build reproducibly.** Two builds of the same tree in
  different directories produce identical `.deb` hashes, including the
  debug-symbol packages; the `zacos9-emulators` package and its GPL source
  tarball are reproducible too. CI checks both weekly and on release tags
  ([Security hardening](docs/security.md)).
- **BinHex archives expand in place**: double-clicking a `.hqx` file decodes
  the Mac file named in its header, validates its CRCs and RLE stream, and
  preserves its resource fork and Finder info in a hidden AppleDouble sidecar.
- **Removable media is built**: data and audio CDs/DVDs, blank discs, PC and
  USB floppy drives, Iomega Zip/Jaz, generic and Mac disk images,
  single-data-track CUE/BIN images, one eject path, and VLC AutoPlay
  ([Removable media](docs/removable-media.md)).
- **Disc Burner writes images to optical and USB media**: ISO/UDF images
  with `xorriso`, CUE/BIN with `cdrdao`, and raw ISO/IMG images to USB whole
  disks through the disk helper, with optional verification. A real DVD burn
  has been checked; USB, CD-R/RW and DVD±RW remain (see Next)
  ([Burning](docs/burning.md)).
- **Installing next to another system** (Windows, Haiku, another Linux) came
  in 1.0.21, with a partition map in Disk Setup and the installer
  ([Installer](docs/installer.md)). It was tested in virtual machines with
  BIOS and UEFI, next to Haiku and a Windows partition.
- **1.0.22** fixed the Sniffer crashing after the Fonts folder, and a
  tablet's pen landing in the wrong place in Krita.
- **1.1.0** is the restructuring below, with the fixes it turned up (File
  Sharing's password check, the last `waitForFinished()` calls).
- **1.4.0** adds console game support: the Sniffer recognises NES, Super NES,
  PlayStation, Nintendo 64, Sega and Game Boy cartridges and discs (their own
  icons and kind names), and the Game Player extra (in ZacOS Extras) runs them
  through RetroArch, mednafen and mupen64plus.
- **1.5 to 1.7 add Mac OS 9 theming.** The Theme Installer builds a theme from
  your own Mac OS 9 System Folder (Apple menu and standard desktop icons from
  System Resources, window chrome, desktop picture, alert sounds, fonts), a
  theme file dropped on the System Folder
  files itself into Appearance ▸ Theme Files, and the Appearance panel wears
  Mac OS 9's six tabs with a gallery of previews. A one-time What's New window
  explains the drop after an update.
- **1.7.2 to 1.7.5 make printing and themes reliable.** A failed document is
  named while the rest still print, queues give a job's reason, network
  printers appear before their first job, one printer over USB and Wi-Fi is one
  row, and a theme dropped on the desktop now copies the System Folder it needs
  so it gets its Apple menu icon.
- **Printing reaches sandboxed programs.** The session gives Flatpak apps the
  CUPS socket at login, so a program's own Print dialog lists the printer the
  desktop prints with instead of offering no printers at all.
- **1.7.6 repairs the System Folder copied from Old Dog's disk.** A
  kernel-mounted HFS volume exposes only data forks, so the copy had no
  resource fork and themes showed the theme file's document icon. The copy is
  now read from the image itself, every resource fork kept, and older copies
  are repaired in place; themes rebuild when Appearance opens.
- **1.10.0** makes removable media a first-class part of the desktop
  (CDs, DVDs, audio CDs, blank discs, floppy/Zip disks, USB storage and
  disk images, with AutoPlay in VLC) and makes the boot splash and login
  screen follow the main display's rotation.
- **1.11.0 is Bloodhound 1.0**: Sherlock's search dog is its own program,
  with a Files channel, a one-window search, results that open, reveal and
  drag out, and a worker that stops when asked
  ([Bloodhound](docs/bloodhound.md)).
- **1.12.0 is Bloodhound 1.2**: the search dog gets the whole Find engine
  (criteria rows, contents with snippets, Find Similar Items and saved
  searches), Internet Search Sites, and Web and user channels; it is called
  **Bloodhound (Search)** so its purpose is clear
  ([Bloodhound](docs/bloodhound.md)).
- **1.13.0 finishes Bloodhound 1.3**: live search, recent searches, the
  Index menu's status and controls, folder and search-site drops, a
  collapsible preview pane, and the app's strings in the translation files
  ([Bloodhound](docs/bloodhound.md)).
- **1.14.0 runs the standard application shortcuts**: ⌘Q quits the program
  in front, closing all its windows so it can ask about unsaved work, ⌘H
  hides it, and ⌘M collapses or expands its front window; the Sniffer keeps
  ⌘H and ⌘M for its File menu ([Roadmap](docs/ROADMAP.md)).
- **1.14.1 puts disks mounted from /etc/fstab on the desktop**, such as an
  internal data drive added after installation, which GIO never reports as
  a volume ([Files](docs/files.md)).
- **1.14.2 states the privacy promise**: no telemetry, analytics, online
  account, advertising ID, device fingerprint or first-party server; every
  network connection is listed in [PRIVACY.md](PRIVACY.md) and a test
  enforces it ([Privacy](PRIVACY.md)).
- **1.14.3 keeps desktop disks visible**: a disk whose remembered place
  overlapped another icon's is moved to a free place instead of being
  drawn under it ([Files](docs/files.md)).
- **After Dark modules can be imported** into the Screen Saver panel from a
  disk image the user supplies, and run in the saver through the vendored
  MIT 68k engine; no modules or fonts ship ([After Dark
  modules](docs/after-dark.md)).
- **1.18.9 is Bloodhound 1.4 and the Classic window viewer**: Sherlock 2's
  channel bar comes to Bloodhound, with local People and ZacOS Help
  channels; Classic opens Mac OS 9 applications from the Finder and can show
  their windows as ordinary ZacOS windows
  ([Bloodhound](docs/bloodhound.md), [Classic](docs/classic-seamless.md)).
  The later Bloodhound ideas — optional local channels, Smart Folders, a
  global hotkey and local semantic search — are not scheduled.
- **Netzac** is offered in Software's Extras: a Navigator 4.0-style web
  browser installed from its own GitHub releases as an ordinary application,
  with a **Browse the Web** alias on the Desktop, so it opens from there or
  from Applications rather than The Collar.
- **ZacCard** is offered in Software's Extras: a HyperCard 1.x/2.x stack
  editor built in ZacOS Extras (`zaccard-v0.4.1`), with stacks opened from
  the Sniffer by content type and new stacks from File > New Stack. It
  paints, adds buttons and fields, edits text and scripts, prints and saves.
  The Extras list now comes from `extras.json` in that repository, fetched
  when the page opens and cached for offline use. That list is authoritative,
  so extras can be added or removed with a package release and one row,
  rather than a ZacOS release. The Illustrator 9 workspace is no longer an
  Extras item; Classic Applications installs it itself.
- **Native Classic app workspaces** set up Illustrator 9 in Inkscape-AI9,
  Photoshop 6 in GIMP 3, Claris Emailer 2.0 in Claws Mail, and AppleWorks 5
  or 6 in LibreOffice from the user's own installation, through the generic
  Classic Applications catalog, registry and bridge
  ([Classic applications](docs/classic-apps.md),
  [Illustrator 9](docs/illustrator9.md), [Photoshop 6](docs/photoshop6.md),
  [Claris Emailer](docs/claris-emailer.md),
  [AppleWorks](docs/appleworks.md)).
  The Inkscape-AI9 fork is published with its source and package at
  [inkscape-ai9](https://github.com/chromasystemprofessional/inkscape-ai9);
  the Classic Applications prompt installs the workspace automatically.
  Claris Emailer also has a Claws Mail fork for its menu bar, Folder menu,
  Setup menu with a Signatures manager, Mail, File, Edit and Window menus,
  scheduled sending of queued mail, a Connection Status window, Emailer's
  11-button large icon-only toolbar, Mercury splash, About artwork and
  Address Book card view with group cards
  (`zacos9-claris-emailer`, built from `tools/claris-emailer/fork`); the
  release workflow publishes it with the tagged release assets, it is part
  of the regular ISO and Software Update package sets, and Classic
  Applications offers it at login when the 2.0 folder is detected.
- **The System Folder** works the way Mac OS 7 to 9's did, item by item:
  [`docs/system-folder.md`](docs/system-folder.md) has every item, what
  ZacOS has for it, and the order. All six items are done.
- **1.18.28 splits the package for other distributions.**
  `zacos9-session` is the desktop alone, `zacos9-greeter` the optional
  greetd login window, and `zacos9` the full system integration; the full
  package depends on both pieces. Software Update installs the whole package
  set together, and transition releases bridge computers whose updater
  predates 1.18.30.

## Being worked on

**Front Desk**: the shared-computer session shell is released as Front Desk
0.1.5 in ZacOS Extras (`zacos9-extra-frontdesk`; ZacOS 9 1.18.35 carries its
session, compositor, menu-bar and greeter hooks). It uses the real Unix
accounts as the people and the existing **Use only chosen programs** list as
its panel. The tabbed panel, Front Desk Setup (a control panel, so it opens
without Front Desk running), the Front Desk-skinned login window and the
per-account `desktop` modes in the accounts helper are in place. Each
account can keep the minimal Zac menu or have all of it (`zac-menu`), and
each screen can have its own panel and front program (`screens=each`). The
person's folder pages start at Home and are their own list, edited in
Special ▸ Folders…. Front Desk sessions keep The Collar, and the panel's
tabs, icons and pages click with ZacOS's original sounds. The save-location
enforcement through the file chooser portal is still to come
([Front Desk](docs/frontdesk.md)).

**AppleWorks Workspace**: a LibreOffice profile and Starting Points shell for
AppleWorks 5 or 6, using the user's own splash, button bars, icons and
templates. The installer reads an installed or extracted AppleWorks in Old
Dog, an `AppleWorks_6.sit` in `~/Classic`, or the Macintosh HD image; the
workspace opens Writer, Calc, Base, Draw and Impress from an AppleWorks-shaped
window. `.cwk` documents import through LibreOffice's libmwaw filter and the
converter writes matching ODF files or PDFs; all 36 AppleWorks 6 Starting
Points templates convert. The profile uses Single Toolbar mode, light Colibre
icons, a Letter/one-inch/Helvetica Writer default template and AppleWorks
menu bars, and New Document opens a Writer page with live Spreadsheet,
Database (list), Drawing, Painting and Presentation frames. **Tools >
Frames** inserts or deletes those frames. Database is still a Calc list
because Base cannot be embedded. `.cwk` round-trip saving remains open; a
text-only writer was prototyped, but Classic AppleWorks 6 rejects its output
([AppleWorks](docs/appleworks.md)).

**Home folder on another disk**: the Users panel's **Home Folder…** sheet
lists the Linux data disks mounted at start-up with their free space, and
moves a person's home while keeping `/home/NAME`, through a bind mount
written to fstab. It shows **Move scheduled**, **on ZacData** and **move
failed**, with **Cancel Move** and **Restart Now**. `zacos9-home-move.service`
copies and checks the home before the login window; a PAM profile and the
login window refuse a missing or read-only disk with a message instead of
starting an empty home. The helper, guard, sheet, detach and
account-deletion paths are in place; Setup Assistant/installer choice and
one-click move back remain ([Home on another disk](docs/home-disk.md)).

**Font Case**: the Application menu's **Font Case** reads the fonts on a
Mac OS 9 font disc such as Adobe Font Folio through its resource forks,
lists families and styles, previews a face, and installs the chosen faces
into the user's Fonts folder. A disc or image that looks like a font
collection offers to open it under the Media preference; Type 1 fonts
become PFB and TrueType/OpenType resources become TTF/OTF. See
[Font Case](docs/font-case.md).

**Fonts**: Cloecoal Regular and Italic, an original Charcoal/Chicago-inspired
UI typeface by Lucas Guimarães (G3Pix), are installed with the session and
offered in Appearance ▸ Fonts and the Fonts folder; see
[ZacOS 9 fonts](docs/reference/zacos9-fonts.md).

**Themes**: the Appearance panel's Themes tab has **New Theme…** and **Edit
Theme…**, and the built-in **Silver Coat Dark** alongside Silver Coat. The
Theme Editor writes a user bundle and preset with window, menu, accent and
highlight colours, desktop art, sounds and font; it includes light and dark
starting palettes and a live preview. A theme's `program-palette=dark` key
carries the dark palette into program contents: panel faces, lists, text
fields, controls and text, while icons and imported artwork keep their own
colours. **Artwork…** edits each
title-bar tile, button, frame edge, pop-up tab and menu skin as inherited,
Platinum or a user image, with undo and redo. Editing an imported Mac OS 9
theme makes a linked copy (`inherits=`) that reuses its artwork, so imports
are never rewritten. Imported themes, presets and user themes share the same
gallery ([Themes](docs/themes.md#theme-editor)). Imported Appearance themes'
document and movable-modal frames and title bars are drawn from the theme's
own `layo` layout (`chrome/layouts.txt`): exact frame margins and overhangs,
transparent gaps, title-variable placards, tiled patterns and the layout's
button/grow-box rectangles and hit-testing. The Theme Installer also
copies the System Folder's sound sets into Sound Sets, resource forks
included, and turns a Kaleidoscope scheme's own WindowShade sounds into a
selectable set, so both appear in the Sound Sets list. Scheme title bars
come from the frame layout (`layo`) or, for older schemes, from a `wnd#`
recipe's title band and widget rectangles. Named pieces win over record
order: a named right tab is a cap, a named left corner is the left cap, and
the fill is the widest full-height record. Imported bars are written at the
desktop's 22 px title row so their lines do not shift. An Appearance theme's
`layo`/`frme` recipes drive its push-button frame (a `frme` or a named
`pxm#` 9-slice), the title-bar controls' native size and black rails, the
document frame rails and grow box, and the enabled/disabled scrollbar
tracks (a `fram`/`frme` or `plut` fill) with named thumb caps and stretch;
labels and the remaining control metrics stay ZacOS's.

**Monitors**: each screen's resolution, pixel size and rotation are
applied live (`compositor/src/prefs.c`): rotation is
`display.NAME.rotation` (0, 90, 180 or 270 degrees), the layout uses the
rotated logical size, and `display-rotation` tests it. The main screen's
rotation is also recorded machine-wide, so the login screen and the boot
splash -- the kernel console and Plymouth -- follow it through
`boot/zacos9-rotate-boot` ([Starting up](docs/boot.md#rotated-screens)).

**Interface languages**: the gettext catalogs, the language setting and the
text-fit check are in place. Italian is the first catalog: the control panels'
names and titles, the Mouse panel, the menu bar's menus and Hint Bubbles, the
Collar's modules and the everyday applications' names and window titles; the
installer now asks for the installed system's language, translates its own
screens, and the login window and Setup Assistant follow it; the Finder's
alert buttons, core dialogs, Copying Files, View Options, Preferences, Find,
Get Info, the Extensions Manager and the shared disk-plan strings are in too;
every Finder alert and the Help viewer's UI are translated; the viewer
overlays translated help pages on the English tree, the whole Italian help
book and tutorial are in, and Bark Recorder and Neighbourhood are translated
([Languages](docs/i18n.md)). The remaining product-named apps and a native
review are next.

**Japanese**: `po/ja.po` is complete at 975 strings in the Japanese
edition of Mac OS 9's wording and reviewed by a native speaker; `Name[ja]`
is in 58 desktop entries and the help book is under `share/zacos9/help/ja/`.
`lib/text.c` falls back through Fontconfig to Noto Sans CJK, `wrapText()`
breaks Japanese without spaces, and input works through Fcitx 5 and Mozc:
the compositor relays input-method-v2 to text-input-v3, and a login item
starts Fcitx only in a Japanese session ([Languages](docs/i18n.md)).

**Arabic**: `po/ar.po` is complete at 818 strings, including the Finder,
menu bar, application names, installer and Setup Assistant; `Name[ar]` is in
67 desktop entries, and all 20 help pages are under
`share/zacos9/help/ar/`. HarfBuzz shapes Arabic, FriBidi orders it, and
Arabic lists and labels right-align. A native speaker's review and text-input
testing are next ([Languages](docs/i18n.md)).

**Russian**: `po/ru.po` is complete at 818 strings, including the Finder's
dialogs; all 20 help pages are under `share/zacos9/help/ru/`. Cyrillic uses
the existing DejaVu Sans fallback and needs no input method; a native
speaker's review is next ([Languages](docs/i18n.md)).

**Spanish**: `po/es.po` is complete at 818 strings, including the Finder,
menu bar, application names, installer and Setup Assistant. The Spanish
glyphs, including `¿` and `¡`, are in the bitmap faces; all 20 help pages
are under `share/zacos9/help/es/`. A native speaker's review is next
([Languages](docs/i18n.md)).

**Brazilian Portuguese**: `po/pt.po`, installed as `pt` for
`pt_BR.UTF-8`, is complete at 818 strings, including the Finder, menu bar,
application names, installer and Setup Assistant. All 20 help pages are
under `share/zacos9/help/pt/`; a native speaker's review is next
([Languages](docs/i18n.md)).

**French**: `po/fr_CA.po` and `po/fr_FR.po` are complete at 818 strings
each, installed as `fr_CA` and `fr_FR`; `Name[fr_CA]` and `Name[fr_FR]` are
in 67 desktop entries, and all 20 help pages are under
`share/zacos9/help/fr_CA/` and `share/zacos9/help/fr_FR/`. English (Canada)
and English (United Kingdom) are selectable English locales. The installer
and Text panel show country flags. Native speakers should review the French
terms and help books ([Languages](docs/i18n.md)).

**Making the project easier to work on**: ten of the eleven phases are done,
each its own pull request, and released as 1.1.0. Phase 7's four starter tasks
are drafted, to be posted as "good first issue"s:

| Phase | What | State |
|---|---|---|
| 0 | Baselines (installed files, warnings) and one C++ standard | Done |
| 1 | This page, CONTRIBUTING.md, ARCHITECTURE.md, templates | Done |
| 2 | Shared code out of the Sniffer's folder into libraries; a `meson.build` per program | Done: shared code in `shell/common/` (libzacos9-shell) and `shell/files/` (libzacos9-files), a `meson.build` per program |
| 3 | One way to run a program and wait for it | Done: `shell/common/process.h` (and `lib/locate` to find programs) |
| 4 | One reader for `key=value` settings files | Done: `shell/common/conf.h` |
| 5 | One file per control panel | Done: each registers itself (`shell/panels/panelregistry.h`) |
| 6 | A small library for the C Wayland programs | Done: shared-memory buffers (`lib/wlclient`) |
| 7 | Small duplicates as "good first issue"s | Drafted: four issues, to be posted |
| 8 | Tests in `tests/<part>/`, with a shared harness | Done: every test under `tests/`; `tests/harness/zacos9test.py` |
| 9 | The root helpers under `system/` | Done |
| 10 | No compiler warnings | Done: CI fails if a change adds one |

## Open issues

All of them are [on GitHub](https://github.com/chromasystemprofessional/Zac-OS-9/issues).

- [#298](https://github.com/chromasystemprofessional/Zac-OS-9/issues/298):
  Claris Emailer layout follow-ups: the HTML viewer and the plugin list.
- [#295](https://github.com/chromasystemprofessional/Zac-OS-9/issues/295):
  the Platinum theme report needs a reproduction.
- [#288](https://github.com/chromasystemprofessional/Zac-OS-9/issues/288):
  the last accepted ZacOS 9 JA feature, the Security panel.
- [#234](https://github.com/chromasystemprofessional/Zac-OS-9/issues/234):
  the GeForce 9400M `events_unbound` worker; `zacos9-gpu-report` is in
  place, waiting for the reporter's hardware.
- [#173](https://github.com/chromasystemprofessional/Zac-OS-9/issues/173):
  the remaining theme title-bar and widget drawing.
- [#171](https://github.com/chromasystemprofessional/Zac-OS-9/issues/171):
  the remaining theme frame corners; inactive rails and the small grow box
  are fixed.
- [#86](https://github.com/chromasystemprofessional/Zac-OS-9/issues/86):
  video instability with multiple monitors on multiple graphics cards;
  needs hardware to test the fallback.

## Known gaps

- **Keyboard menus**: menus are mouse-only (no way in from the keyboard, no
  arrow or Return walking), and the menu bar itself doesn't run its items'
  ⌘ shortcuts; the apps' own shortcuts and ⌘Q, ⌘H and ⌘M work
  ([Roadmap](docs/ROADMAP.md)).
- **SMB**: no share-list dialog yet, and nothing has been tested against a
  real SMB server ([Networking](docs/network.md)).
- **Network Browser**: no retry if `avahi-daemon` isn't running yet when it
  scans. Network volumes can't be dragged; ⌘Y or File ▸ Put Away ejects one.
- **Software**: no search and no installing several at once, on purpose
  ([Software](docs/appstore.md)).
- **Get Info** on a curated folder (System Folder, Applications) opens
  nothing: there's no file behind it to describe.
- **Removable media hardware checks**: PC/USB floppy and Zip media-change
  polling, loop-image teardown, real-disc AutoPlay, and USB writing have not
  been verified on hardware; DVD writing has. Audio and multi-track CUE/BIN
  images and Blu-ray are not supported
  ([Removable media](docs/removable-media.md), [Burning](docs/burning.md)).

## Next

1. **Check on real hardware** what was tested only headless or in a VM:
   Mirror Displays switched on and off, a Limited account logging in, a disc
   in a USB drive (AutoPlay), a floppy and a Zip disk (insertion and Put
   Away), a UDF DVD and a FAT floppy image, Disc Burner on a CD-R/RW and a
   DVD±RW and writing an ISO to a USB stick, Disk Setup's partition map and
   the installer's "next to what's on it" on a real disk, and a real Windows
   starting after its partition was made smaller.
2. **SMB**: a server to test against, then the share-list dialog.
3. **Classic seamless windows** ([Classic](docs/classic-seamless.md)): the
   color-port/GWorld prerequisite now passes exact-pixel direct-32-bit tests.
   The patched SheepShaver's emulator bridge lets `--open` and Classic Open
   Helper open further apps in a running session; SimpleText and SimpleSound
   have been opened in one session. A background window agent now discovers
   and captures SimpleText and Graphing Calculator windows in separate
   processes, including typed text. The basic host viewer shipped in 1.18.9:
   it shows them as ordinary toplevels and forwards clicks and keys through
   the emulator's ADB queue.
   Close in Classic reaches the guest close box and preserves the unsaved
   SimpleText prompt. An isolated compositor trial showed real ZacOS title
   bars with Calculator, SheepShaver and the exported SimpleText window.
   Show Classic Desktop now raises the emulator, and Resize in Classic sends a
   one-shot grow-box drag. Documents, live border resize, window placement and
   full lifecycle recovery are still to come, though a close request now hides
   the stale host entry immediately.
4. **From the [roadmap](docs/ROADMAP.md)**: a Platinum boot menu (on Esc),
   manual pages, trying it in Hyper-V.

## Test servers

For the AFP client tests ([Networking](docs/network.md)):

| Server | Address | Credentials |
|---|---|---|
| Netatalk (this machine) | `127.0.0.1:548` | `platest` / `Sesame-42`, volume `platest's home` |
| Mac OS 9 (Classic) | `127.0.0.1:5548` | `^Mac User` / `macpass`, volume `Macintosh HD` |

## Keeping this page

Change it when the state changes: something finished, started, put on hold or
found missing. A pull request adds no "what I did" row: that goes in its
description and commits.
