<p align="center">
  <img src="assets/boot/zacos-logo.png" alt="ZacOS 9 logo: a dog in a rainbow circle" width="160">
</p>

<h1 align="center">ZacOS 9</h1>

<p align="center">
  <b>The classic Platinum desktop, reborn for modern PCs.</b><br>
  A complete desktop for Debian Linux in the style of Mac OS 8 and 9,<br>
  written from scratch, with your classic Mac software one click away.
</p>

<p align="center">
  <a href="https://sourceforge.net/projects/zac-os-9/files/latest/download"><img alt="Download the ISO" src="https://img.shields.io/badge/download-ISO-4a6fd8?style=for-the-badge"></a>
  <a href="https://github.com/chromasystemprofessional/Zac-OS-9/releases/latest"><img alt="Latest version" src="https://img.shields.io/github/v/release/chromasystemprofessional/Zac-OS-9?style=for-the-badge&label=version&color=6a6ac8"></a>
  <a href="#get-zacos-9"><img alt="Debian 13" src="https://img.shields.io/badge/Debian-13-a80030?style=for-the-badge"></a>
  <a href="#license"><img alt="License: GPL-3.0" src="https://img.shields.io/badge/license-GPL--3.0-555?style=for-the-badge"></a>
</p>

<p align="center">
  <img src="docs/screenshots/desktop.png" alt="The ZacOS 9 desktop: the Zacintosh HD window, a Read Me document in Scribble, the Calculator and the Appearance control panel over a blue desktop pattern">
</p>

## Why ZacOS 9?

Remember when a computer felt calm? One menu bar, windows that stayed where you
put them, a desktop you could make your own. ZacOS 9 brings that back, on a
system that runs today's web browsers, office suites and games.

It isn't a skin over another desktop. The window manager, the Sniffer (the
file browser), the menu bar and every control panel were written for ZacOS 9,
so everything looks and behaves the same way, down to the scroll arrows.

> **Thank you.** Felix Ding posted ZacOS 9 to Hacker News, Liam Proven wrote
> about it in The Register, Irontooth1 and many others filed the reports
> that shaped it, and Lucas Guimarães built Netzac, the browser in Software ▸
> Extras. [The full list is in THANKS.md.](THANKS.md)

## Mac OS 9 themes

Drop an original Mac OS 9 appearance theme or Kaleidoscope scheme onto the
System Folder. ZacOS files it into **System Folder ▸ Appearance ▸ Theme
Files**, reads the theme's own resource fork, and rebuilds the desktop from
it: window chrome and accent, icons and cursors, desktop patterns and
pictures, and alert sounds. No installer menu — just a drop.

Theme files come as `.sit`, `.hqx` or `.ksc`, or with no extension; all
import. The theme is built on your computer from your own Mac OS 9 System
Folder, or from the one on Old Dog's startup disk; ZacOS ships no Apple
artwork. See [Themes and sound sets](docs/themes.md) for what it reads.

## New in 1.18

- **1.18.97 fixes Executor 2000 on uninstalled session locales:** the launcher
  and Executor fall back to an installed UTF-8 locale when the session's
  locale isn't present on the host, so TIME Almanac and other classic apps
  open again. See [Executor 2000](docs/executor.md).
- **1.18.96 adds Ubuntu 26.10 support:** ZacOS 9 builds and runs on Ubuntu
  26.10 as well as Debian 13, with wlroots 0.18 or 0.20 and package
  dependencies that resolve on either distribution. See
  [Architecture](ARCHITECTURE.md).
- **1.18.95 fixes Software Update on 1.18.94:** the Executor 2000 package
  version now follows the ZacOS 9 release version, so it always upgrades an
  installed Executor 2000 build instead of being refused as a downgrade. See
  [Software Update](docs/updates.md).
- **1.18.94 fixes Executor 2000 text documents, scrolling and the Hot Band:**
  text documents open in SimpleText and other classic editors, clicking a
  scroll arrow in a populated window works, and Browser's Hot Band stays
  visible above an application launched from it while another program can
  still come in front; the Application menu names it Executor 2000. See
  [Executor 2000](docs/executor.md).
- **1.18.93 fixes Executor 2000 window placement and Browser launches:** Mac
  windows now open where their Mac program places them, including Browser's
  Hot Band below the menu bar; dragging the frame moves the Mac window,
  resizing keeps Mac scrollbars in place, and Executor's dialogs stack like
  ordinary windows. Browser launches applications and documents in separate
  Executor processes and stays open. See [Executor 2000](docs/executor.md).
- **1.18.92 fixes Executor 2000 windows and the 80 Days CD installer:** each
  Mac window now has its own backing store, so overlapping windows and
  dialogs no longer bleed into or overwrite each other; the host close box
  closes a Mac window or quits a program without a Mac close box; and Apple
  Installer 4.0 runs the 80 Days installer. See
  [Executor 2000](docs/executor.md).
- **1.18.91 fixes stuttering video audio in Executor 2000:** sound buffers are
  now scheduled on absolute deadlines so movie drawing cannot starve
  PipeWire. See [Executor 2000](docs/executor.md).
- **1.18.90 fixes colour and sound in Executor 2000:** QuickTime compressed
  PICT photos and Cinepak videos render in accurate 32-bit colour, and
  QuickTime movie audio plays through PipeWire. See
  [Executor 2000](docs/executor.md).
- **1.18.89 shows QuickTime photos in Executor 2000 and keeps the host root
  out of its Browser:** TIME Almanac's photo essays now render with the
  Graphics (`smc `) decompressor instead of a “QuickTime … decompressor is
  needed” warning. Starting Executor 2000 opens its Browser on a volume
  rooted at `~/Classic` named `Classic`, not the Debian root filesystem as
  `vol`. See [Executor 2000](docs/executor.md).
- **1.18.88 plays QuickTime movies in Executor 2000 and completes missing
  Executor installs:** classic 68K applications can play QuickTime movies
  with Cinepak or QuickTime Animation video and PCM audio, with a
  play/pause controller, including TIME Almanac 1994's CNN clips. Software
  Update also offers a missing `zacos9-executor` package when the installed
  ZacOS 9 release is already current, so existing 1.18.87 installs can add
  Executor 2000 without reinstalling the desktop. See
  [Executor 2000](docs/executor.md) and [Software Update](docs/updates.md).
- **1.18.87 installs classic Mac apps by dragging a mounted disk image onto
  Applications and adds Executor 2000 to releases:** dragging a mounted Mac
  volume or raw HFS/HFS+ image installs its main 68K app and support files
  into **Applications ▸ Mac Classic Apps** with a confirmation dialog; TIME
  Almanac, The Print Shop and PowerCD fixes make classic CD titles work, and
  `zacos9-executor` is now built and installed with releases and Software
  Update. See [Mac disks](docs/mac-disks.md) and
  [Executor 2000](docs/executor.md).
- **1.18.86 makes the Applications submenu match Applications:** it now
  lists the same programs as Sniffer's Applications folder, without
  automatic dependencies or the old 44-app cutoff, and **Utilities** and
  **Mac Classic Apps** open as nested folders. See
  [The user guide](docs/user-guide.md).
- **1.18.85 adds Applications to the Zac menu and opens classic apps from
  mounted Mac disks:** the new **Applications** submenu lists installed apps
  with **Utilities** and **Mac Classic Apps** submenus. Double-clicking a
  classic Mac application on a mounted read-only HFS/HFS+ image extracts its
  resource fork and Finder info from the backing image, places it in **Mac
  Classic Apps** and opens it, fixing resource-fork-only apps such as
  PageMaker 2.0a. See [The user guide](docs/user-guide.md) and
  [Mac disks](docs/mac-disks.md).
- **1.18.84 installs Mac Classic apps into Applications:** 68K apps in
  `~/Classic/Applications` appear as launchers in **Applications ▸ Mac
  Classic Apps**. The new **Mac Classic App Installer** (Zac menu,
  Control-click a 68K app, or drop one on Applications) runs a 68K installer
  on a temporary Macintosh HD volume and moves the installed app into
  `~/Classic/Applications` and Mac Classic Apps. PowerPC-only installers are
  offered to Old Dog. See [Executor 2000](docs/executor.md).
- **1.18.83 keeps a window on top:** choose **Application menu > Keep
  Window on Top** to pin the front window — a small video player, say —
  above ordinary windows while you work in other programs. A check mark
  shows while it is pinned, and dialogs, menus and the menu bar stay above
  it. See [Desktop basics](docs/user-guide.md#keeping-a-window-on-top).
- **1.18.82 runs 68K classic Mac applications natively with Executor 2000:**
  double-clicking a 68K Classic application in the Sniffer runs it directly
  on the ZacOS desktop with no Macintosh ROM or Mac OS, and classic documents
  open in the matching 68K application. Each Mac window gets a ZacOS frame,
  the application's menus appear in the ZacOS menu bar, and clipboard,
  PipeWire sound and default CUPS printing work. Control-click an application
  and choose **Open in Old Dog** to use full Mac OS instead; PowerPC-only
  applications stay with Old Dog. See [Executor 2000](docs/executor.md).
- **1.18.81 completes the Illustrator 9 and Photoshop 6 workspace setup:**
  the Illustrator 9 setup helper ships and installs the AI9 keymap, tool
  cursors, borrowed toolbox icons and refreshed launcher and Applications
  entry around either the release package or a source build. The Photoshop 6
  workspace installs GIMP 3 when missing, waits for its profile before
  considering it installed, finds Debian's `gimp-3.0` process, quotes its
  desktop entry and installs its shortcut audit. See
  [Illustrator 9](docs/illustrator9.md) and
  [Photoshop 6](docs/photoshop6.md).
- **1.18.80 mounts compressed Disk Copy 6 disk images and selects Sniffer ranges:**
  Finder recognises NDIF chunk maps in AppleDouble sidecars, resource-fork
  copies and HFS named forks, rebuilds stored, zero-filled and ADC-compressed
  chunks, and mounts the images read-only. Shift-click in the Sniffer selects
  the visible range in icons, lists, the desktop and Find results. The
  Illustrator 9 workspace reserves palette columns on narrow screens, uses
  Inkscape's own GTK file chooser, repairs cursor hotspots and keymap lookup,
  and its welcome screen skips missing recent files. See
  [Mac disks](docs/mac-disks.md), [The Sniffer](docs/user-guide.md) and
  [Illustrator 9](docs/illustrator9.md).
- **1.18.79 fixes SheepShaver's JIT on Linux x86_64 and its low-memory boot:**
  with the PowerPC JIT enabled, SheepShaver no longer crashes during Mac OS
  8.1 boot on modern Intel and AMD x86_64 processors (illegal instructions,
  FPU register corruption and segmentation faults). It keeps the Mac's low
  memory in its own data segment, so it boots with `vm.mmap_min_addr`
  restrictions and without `CAP_SYS_RAWIO`, and runs natively on Wayland. See
  [Classic Mac OS](emulation/README.md).
- **1.18.78 adds native Macintosh PICT pictures and names Mac disk images:**
  Picture Viewer, Sniffer previews and the Standard File preview read PICT v1
  and v2 files natively, including indexed and direct-colour bitmaps,
  PackBits, file headers and resource-fork PICTs. Mounted Mac disk images show
  their volume labels on the desktop and in Sniffer window titles, with HFS
  MacRoman names decoded properly. The HyperCard XCMD helper fixes People at
  Leisure and National Parks of America, and the AppleWorks, Illustrator 9 and
  Photoshop 6 workspaces register their document types. See
  [The Sniffer](docs/user-guide.md), [Mac disks](docs/mac-disks.md) and
  [HyperCard 2.4](docs/hypercard2.md).
- **1.18.77 runs HyperCard XCMDs and opens Mac self-extracting archives:**
  ZacCard stacks run real 68k XCMD/XFCN code in a sandboxed helper, including
  resource forks on mounted HFS discs, and the Sniffer expands `.sea` archives
  (StuffIt and DiskDoubler). The Network Browser also connects to AFP servers
  announced over IPv6 only by bracketed IPv6 address. See
  [HyperCard 2.4](docs/hypercard2.md), [The Sniffer](docs/user-guide.md) and
  [Networking](docs/network.md).
- **1.18.76 fixes saving from the Standard File Save dialog:** the button no
  longer turns into a disabled Open when the filename field loses focus or a
  folder is entered; Save stays available for the named file, Open appears
  only when a folder is selected, and Enter saves from the file list. See
  [Application integration](docs/app-integration.md).
- **1.18.75 draws imported Appearance themes from their own layouts and adds
  the Cloecoal UI font:** document and movable-modal frames and title bars
  follow the theme's `layo` layout, including Gizmo's wavy vine edge, 16 px
  title row with comb overhang and layout buttons and grow box. Cloecoal
  Regular and Italic by Lucas Guimarães (G3Pix) install in Appearance ▸ Fonts.
  Input methods release held keys where they were pressed, fixing stuck
  repeat in Fcitx sessions.
- **1.18.74 lights both screens on Intel + NVIDIA two-GPU systems:** when GL
  cannot copy between the cards, `zacos9-wm` tries the firmware card order
  and then wlroots' Vulkan renderer with linear primary buffers, which both
  drivers can share. Normal accelerated sessions keep the GL path. See
  [Hardware quirks](docs/hardware.md).
- **1.18.73 restores both screens on Intel + NVIDIA two-GPU systems:** when
  GL cannot copy between the cards, `zacos9-wm` tries the firmware's card
  order and then, if a screen still fails, the pixman software renderer over
  DRM dumb buffers. Normal GPU-accelerated sessions keep the GL path. See
  [Hardware quirks](docs/hardware.md).
- **1.18.72 recovers two-GPU sessions and sharpens display reports:** if a
  chosen render card cannot feed the other card's screens, `zacos9-wm` retries
  once in the firmware's card order instead of leaving the desktop with no
  outputs. `zacos9-gpu-report` now names both cards, every connector and the
  compositor's own layout. See [Hardware quirks](docs/hardware.md).
- **1.18.71 keeps Old Dog working after a home move and reveals shortened
  names:** a moved home's bind mount keeps the normal home's `exec` and `suid`
  permissions, so a standalone SheepShaver keeps its low-memory permission
  even when the data disk is mounted `noexec` or `nosuid`; existing moved
  homes are repaired before the login window. Resting the pointer on a
  shortened icon or list name shows the whole name. See
  [Home on another disk](docs/home-disk.md).
- **1.18.70 tidies Finder labels and theme drawing:** long icon names stay on
  one line, shortened in the middle with an ellipsis to fit their grid cell,
  while the rename box and Get Info keep the whole name. Imported theme
  pull-down menus take their face from the theme layout instead of a striped
  menu-bar pattern, and gradient push buttons render from the theme's own
  frame art. See [Themes and sound sets](docs/themes.md).
- **1.18.69 fixes editing themes with large font sets:** a saved theme whose
  imported bundle lists many fonts opens and saves in the Theme Editor again,
  and Software's Extras calls the browser **Netzac Navigator**. See
  [Themes and sound sets](docs/themes.md).
- **1.18.68 adds Font Case and Home on another disk:** Font Case reads the
  fonts on a Mac OS 9 font disc, previews them, and installs the faces you
  choose into your Fonts folder. The Users panel's **Home Folder…** moves a
  person's home to a data disk while keeping `/home/NAME`, with a start-up
  copy, a login guard, and detach. Desktop disk and file icons stay exactly
  where they are dropped, an open folder gets Mac OS 9's dotted marker, icon
  names stay on one line, and clicking a selected name then moving the mouse
  starts renaming. See [Font Case](docs/font-case.md),
  [Home on another disk](docs/home-disk.md) and
  [Themes and sound sets](docs/themes.md).
- **1.18.67 keeps small theme fonts readable:** bitmap font strikes from a
  theme's System Folder now honor the font's kernMax offset, so labels,
  list rows and dialogs no longer lose their left strokes. Re-import a
  theme built by an older extractor to repair its stored views font. See
  [Themes and sound sets](docs/themes.md).
- **1.18.66 adds Disc Burner:** write ISO/UDF images to a blank CD or DVD
  with `xorriso`, CUE/BIN images with `cdrdao`, or ISO/IMG images to a USB
  disk through the disk helper with optional verification. Choose an image
  in the Sniffer's File or Special menu, or open Applications > Utilities >
  Disc Burner. A real DVD burn has been checked. See
  [Burning](docs/burning.md).
- **1.18.48 adds the HyperCard 2.4 workspace:** Classic Applications finds
  HyperCard 2.4.1 in Old Dog or its installer image, extracts the user's own
  Home, Help, Tour and stack folders, and sets up ZacCard with them in
  Applications. No Apple software is included. See
  [HyperCard 2.4](docs/hypercard2.md).
- **1.18.47 keeps desktop icons in place and adds Security:** the Sniffer
  keeps every icon where it was put across restarts, and a file dragged from
  a folder lands where it is dropped on the desktop. The Security control
  panel turns on WhiteGate's firewall (with ad and tracker blocking) and
  ClamAV's virus check, each installed only when it is turned on.
- **1.18.46 release art and desktop work:** the boot screen is a chrome-and-
  rainbow Happy Zac coin, the Happy Zac outline is the new default desktop
  pattern (Pewter remains available), and the Zac menu uses a horizontal
  rainbow paw. The same release adds the Mac OS 9 Standard File dialog,
  Font Manager, menu-bar CPU and network gauges with a Japanese input-method
  menu, a native AppleWorks workspace, PostScript-to-PDF printing, and a
  broad Japanese localisation pass.
- **Claris Emailer 2.0** is a Claws Mail fork with Emailer's menu bar, Folder
  and Setup windows, Mercury splash, card-file Address Book with group cards,
  About artwork, a Signatures manager and scheduled queued-mail sending.  It
  ships with ZacOS and Software Update; Classic Applications offers the
  workspace when Emailer 2.0 is installed in Old Dog.
- **2009 iMac GeForce 9400M:** legacy DRM keeps nouveau's display worker
  from spinning and using a third of the CPU.
- **Applications and Old Dog fixes:** Applications > Utilities lists the
  system tools installed since the system, and Applications finds the
  components of metapackages and transitional packages. Old Dog starts
  again; SheepShaver runs without the sandbox on a normal system because it
  needs its low-memory permission, while Basilisk II keeps the sandbox.
- **Front Desk**, the shared-computer shell: real Unix accounts, a panel of
  chosen programs, per-account menus and Finder access, a Front Desk welcome
  at login, and The Collar. Each screen can have its own panel and front
  program. Install it from Software ▸ Extras.
- **Illustrator 9 and Photoshop 6 workspaces** run in the Inkscape-AI9 and
  GIMP Photoshop 6 workspaces. Classic Applications finds both in Old Dog,
  installs the Illustrator 9 package automatically (falling back to the
  system Inkscape if needed), and reads the AI9 artwork from your own Adobe
  installation. The Photoshop 6 workspace has its own splash, icons, grey
  theme and toolbox.
- **Outline text** is available with `ui-text=outline`: kana, kanji and Latin
  share an outline face at every scale, while the bitmap letters remain the
  default.
- **Bloodhound 1.4** brings Sherlock 2's channel bar, with People and ZacOS
  Help channels. **Classic** can open supported Mac OS 9 applications from
  the Sniffer and show their windows as ordinary ZacOS windows.
- **Silver Coat Dark** is a true dark mode for the window chrome, menu bar,
  panels, lists, text fields, controls and desktop; Qt programs started while
  it is active follow it.
- **Software's Extras are live.** The Extras page reads the ZacOS-Extras
  catalog, so extras can be added or removed without a ZacOS release.
  **ZacCard**, a HyperCard stack editor, is offered there; the Illustrator 9
  workspace is no longer listed because Classic Applications installs it.
- **Netzac**, a Navigator 4.0-style web browser by
  **[Lucas Guimarães](https://github.com/guimaraeslucas)** (G3Pix), is
  offered in Software's Extras and adds a **Browse the Web** alias to the
  Desktop.
- **The desktop is now packaged for other distributions.** `zacos9-session`
  installs the desktop alone, `zacos9-greeter` the greetd login window, and
  `zacos9` the full system integration. Software Update installs the whole
  set together, and transition releases keep older updaters working. The
  signed APT repository publishes the tested packages.

[Release notes](https://github.com/chromasystemprofessional/Zac-OS-9/releases)
list every change.

## What you get

<table>
  <tr>
    <td width="50%"><img src="docs/screenshots/zac-menu.png" alt="The Zac menu open, listing control panels, recent items and desk accessories"></td>
    <td width="50%"><img src="docs/screenshots/control-panels.png" alt="The System Folder and the Control Panels folder, with its 30 control panels: Appearance, Bluetooth, Date &amp; Time, Monitors, Mouse, Sound, Users and the rest"></td>
  </tr>
  <tr>
    <td><b>The Zac menu</b>: desk accessories (Calculator, Notepad, Stash, Dog Ears,
      Key Tags, Bark Recorder), recent programs and documents, and Force Quit.</td>
    <td><b>Real control panels</b>: Appearance, Sound, Monitors, Mouse, Date &amp; Time,
      Energy Saver, Users, File Sharing, Startup Disk and more, each in its own window.</td>
  </tr>
</table>

- **The Sniffer**: spatial windows that remember their size and place, a
  Zacintosh HD with a System Folder and Applications, labels, Get Info, Find,
  spring-loaded folders, and `.zip`, `.7z`, StuffIt `.sit`, self-extracting
  `.sea` and BinHex `.hqx` archives opened with a double-click.
- **Classic Mac software**: **Old Dog** starts classic Mac OS in the
  SheepShaver emulator. Bring your own ROM and Mac OS install disk; the
  emulators come on the ISO and in the `zacos9-emulators` release package.
  On a Debian install, install it from the ZacOS repository or build it from
  the source tree ([emulation/README.md](emulation/README.md)).
- **Native classic Mac apps**: double-click a 68K Classic application in the
  Sniffer and **Executor 2000** runs it directly on the ZacOS desktop with no
  Macintosh ROM or Mac OS install; its windows get ZacOS frames and its menus
  appear in the ZacOS menu bar. PowerPC-only apps stay with Old Dog. Executor
  2000 comes on the ISO and in the `zacos9-executor` release package, which
  Software Update installs ([Executor 2000](docs/executor.md)).
- **Games**: console cartridges and discs wear their own icons, and the Game
  Player extra runs NES, Super NES, Sega, Game Boy, Game Boy Advance,
  PlayStation and Nintendo 64 games in a Platinum-framed window.
- **Talks to old Macs**: browse and mount AppleShare (AFP) and Windows (SMB)
  servers in Neighbourhood, even AppleTalk-only Macs, and share your own folders
  back to them with File Sharing. A network disk can be saved to mount at
  startup and appears in System Folder ▸ Startup Items with its network-disk
  icon. Mac HFS and HFS+ disks and disk images open read-only.
- **Windows programs** install through Wine with the Windows Installer.
- **Printing** through CUPS: a Printer Picker and Print Queue in the Platinum
  look, USB and network printers, honest reasons when a job fails, and your
  programs' own Print dialogs — including programs in a Flatpak sandbox.
- **The Collar**: Mac OS 9's control strip, with modules for volume,
  resolution, power, media, brightness, Bluetooth, printers, the keychain and
  your phone.
- **Make it yours**: accent colours, desktop patterns (including classic Mac
  `ppat` resources), wallpaper, your own Mac OS 9 themes and sound sets.
- **For the whole family**: separate accounts, Limited accounts and a Guest
  account, Puppy Mode for a simpler Sniffer, a keychain, a screen saver, a
  password-protected screen lock and screen sharing between ZacOS 9 computers.

## Languages

ZacOS 9 speaks English, Italian, Russian, Spanish, Brazilian Portuguese,
French (Canada and France) and Arabic, with translated help books. Canadian
English and UK English are available as English locales. More languages need
translators and reviewers: see [`docs/i18n.md`](docs/i18n.md), and report a
wrong or missing translation with the **Language or translation problem**
issue template.

<table>
  <tr>
    <td width="55%"><img src="docs/screenshots/software.png" alt="The Software window: a search field, Include Flathub, categories from Featured to Extras, and Firefox, GIMP, LibreOffice and VLC"></td>
    <td width="45%"><img src="docs/screenshots/about.png" alt="About This Computer: the ZacOS 9 version, processor, graphics and memory"></td>
  </tr>
  <tr>
    <td><b>Thousands of programs</b>, from Debian's archive and Flathub, plus the
      ZacOS Extras: Steam, Game Player, Hue Lights, Turntable, Phone and
      Netzac by Lucas Guimarães. They wear the Platinum look too.</td>
    <td><b>About This Computer</b> says which version you run, and Software
      Update (Zac menu ▸ Fetch Updates) installs new ZacOS releases, Debian's
      security fixes and the extras together.</td>
  </tr>
</table>

<p align="center">
  <img src="assets/boot/happy-zac.png" alt="Happy Zac: a smiling dog on a beige computer's screen" width="140"><br>
  <i>And it starts up like a Mac should: Happy Zac, then the extensions marching along the bottom.</i>
</p>

## Privacy

ZacOS 9 does not track you. There is no telemetry, no analytics, no online
account and no first-party server; the project cannot count installations,
and doesn't try. The few connections ZacOS makes — Software Update, Software,
Web search, and the local network — are listed with exactly what they send in
[PRIVACY.md](PRIVACY.md).

## Get ZacOS 9

### Try it, then install it (recommended)

1. **Download the ISO** from
   [SourceForge](https://sourceforge.net/projects/zac-os-9/files/latest/download)
   (about 3 GB). A `.sha256` file beside it lets you check the download.
2. **Write it to a USB stick** of 4 GB or more with
   [balenaEtcher](https://etcher.balena.io/) (or `dd` on Linux). This erases the stick.
3. **Start your computer from the stick.** ZacOS 9 opens straight to its desktop,
   so you can try everything without changing your computer.
4. **Install** with the Installer that opens on the desktop: onto a whole disk,
   or onto one partition alongside Windows or another Linux, leaving the
   others alone. On first start, the Setup Assistant asks for your name,
   password and time zone.

You need a 64-bit PC (x86-64) that can start from USB, with BIOS or UEFI
firmware. Back up anything you care about before installing.

The same ISO can also update an older ZacOS 9 on a computer without a network
connection.

### Already running ZacOS 9?

Open **Zac menu ▸ Fetch Updates**. It brings the newest ZacOS 9 release, the
ZacOS Extras and Debian's security fixes; no new ISO is needed.

### Already running Debian 13?

Download the latest `zacos9_*_amd64.deb`, `zacos9-session_*_amd64.deb`,
`zacos9-greeter_*_amd64.deb`, `zacos9-emulators_*_amd64.deb` and
`zacos9-executor_*_amd64.deb` from the
[latest release](https://github.com/chromasystemprofessional/Zac-OS-9/releases/latest),
then install the files you downloaded:

```sh
sudo apt install ./zacos9_*_amd64.deb ./zacos9-session_*_amd64.deb \
    ./zacos9-greeter_*_amd64.deb ./zacos9-emulators_*_amd64.deb \
    ./zacos9-executor_*_amd64.deb
```

Log out and choose **ZacOS 9** at the login screen. Classic Mac emulation is
in `zacos9-emulators` (Old Dog) and `zacos9-executor` (Executor 2000); without
them everything else works, and Old Dog / Executor 2000 say the program isn't
installed ([emulation/README.md](emulation/README.md)).

## Learn more

- [Project website](https://chromasystemprofessional.com/zacos9/): screenshots, the theme demo and downloads
- [User guide](docs/user-guide.md): sound, fullscreen programs, the Sniffer, disks, desktop patterns and wallpaper
- [Removable media](docs/removable-media.md): CD/DVD, audio CDs, floppy/Zip disks, disk images and AutoPlay
- [Themes and sound sets](docs/themes.md): what the Theme Installer reads from your Mac OS 9 System Folder
- [Software and updates](docs/appstore.md) and [Software Update](docs/updates.md)
- [Networking with Macs and Windows](docs/network.md) and [Mac disks](docs/mac-disks.md)
- [Hardware notes](docs/hardware.md) for Macs and other PCs
- [Security policy](SECURITY.md): supported versions and private reporting
- [Privacy](PRIVACY.md): what ZacOS never sends, and every network connection it makes
- [Project status](PROJECT_STATUS.md): what works now and what's next
- ZacOS Help, in the Help menu, from inside the system

## Why ZacOS exists

I built ZacOS for myself. I loved how Mac OS 9 felt to use, and I wanted that
calm, simple desktop on a modern Linux system I use every day.

Once it worked well enough to live in, I decided not to keep it to myself. If it
makes someone else's computer a little more pleasant, that's the whole point.
It's free, the source is all here, and it contains no Apple code, fonts, icons or
sounds.

I'm not selling anything and there's no catch. Bug reports, ideas and
contributions are welcome, and if you'd rather build something different from
it, the GPL lets you.

## Thanks

ZacOS 9 is a one-person project with a lot of help from other people. Felix
Ding's Hacker News post brought it a wider audience; Liam Proven wrote about
it in The Register; Irontooth1, shiroankuroan, nanocodium, uityyy, Sad-Anon,
Sobserius, jploudre and Felix filed the issue reports that shaped many of the
fixes above. Thank you, too, to everyone who forked, downloaded and tested
it.

**Netzac**, the Navigator 4-style browser in Software ▸ Extras, is built by
**[Lucas Guimarães](https://github.com/guimaraeslucas)** (G3Pix) in
[his own repository](https://github.com/guimaraeslucas/netzac). ZacOS 9
packages his browser, and its About box carries his credit. Thank you,
Lucas.

[The full list, with issue numbers, is in THANKS.md.](THANKS.md) If your name
is there and you would rather it were not, open an issue and I will remove it.

## Building from source

ZacOS 9 is written in C and C++ (wlroots, Qt 6) and built with Meson on
Debian 13. [Contributing](CONTRIBUTING.md) takes you from a fresh clone to a
running desktop and a passing test; [How ZacOS 9 fits together](ARCHITECTURE.md)
is the map of the code.

Bug reports and ideas are welcome in
[Issues](https://github.com/chromasystemprofessional/Zac-OS-9/issues).

## License

GPL-3.0-or-later.

ZacOS 9 is an independent project, not affiliated with, endorsed by or
sponsored by Apple Inc. Apple, Mac, Mac OS and Macintosh are trademarks of
Apple Inc. No Apple code, ROMs, fonts, icons or sounds are included: every
asset is original or freely licensed. To run classic Mac software, you supply
your own ROM and system software.
