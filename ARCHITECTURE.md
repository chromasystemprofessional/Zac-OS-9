# How ZacOS 9 fits together

ZacOS 9 is a desktop for Debian 13: a Wayland compositor that draws the Mac OS
8 and 9 look, a set of programs that make up the desktop (the menu bar, the
Sniffer, the control panels…), and small root helpers that change the system
for them. This page is the map; each part has its own page in [`docs/`](docs/).

## The processes

```mermaid
flowchart TB
    session["zacos9-session<br/><i>session/</i>"] --> wm
    subgraph user["Your session"]
        wm["zacos9-wm<br/>the compositor<br/><i>compositor/</i>"]
        menubar["zacos9-menubar<br/>menu bar, Application menu<br/><i>shell/menubar/</i>"]
        finder["zacos9-finder<br/>the Sniffer and the desktop<br/><i>shell/finder/</i>"]
        collar["zacos9-collar<br/>the Collar (control strip)<br/><i>shell/collar/</i>"]
        lock["zacos9-lock, zacos9-screensaver,<br/>zacos9-keyboard (on-screen)"]
        apps["control panels, accessories, Software…<br/><i>shell/*</i>"]
        other["other programs<br/>Firefox, LibreOffice, Krita (Wayland or X11)"]
    end
    subgraph root["As root, through polkit"]
        helpers["helpers in /usr/libexec/zacos9<br/><i>accounts/ appstore/ disks/ home/ installer/<br/>memory/ modules/ setup/ sharing/ startupdisk/</i>"]
    end
    subgraph system["The system's own services"]
        services["UDisks2, NetworkManager, BlueZ,<br/>accountsservice, CUPS, logind, apt"]
    end
    wm -- starts --> menubar & finder & collar
    wm -- starts when needed --> lock
    menubar & finder & collar & apps & other -- Wayland --> wm
    apps -- pkexec --> helpers
    apps & finder & collar -- D-Bus --> services
```

**`zacos9-wm`** (`compositor/`, C, wlroots 0.18 or 0.20) is the centre. It shows every
window and draws its Platinum frame, handles the keyboard, mouse, tablets and
touch, arranges the screens, sleeps and locks them, and runs X11 programs
through XWayland. It starts the menu bar, the Sniffer and the Collar, and
starts the lock screen, screen saver and on-screen keyboard when they're
needed.

**The desktop's programs** (`shell/`, a folder and a `meson.build` each) are
separate processes. Most are C++ with Qt 6, but they draw themselves pixel by
pixel with ZacOS's own drawing library (`lib/`) rather than Qt's widgets,
which is how they look exactly like Mac OS 9. The menu bar, lock screen,
screen saver and on-screen keyboard are plain C. A program starts another
from beside itself when installed, from the build tree when it runs from one,
else from `$PATH` (`siblingProgram()` in `shell/common/programs.h`;
`lib/locate.h` for C).

**Root helpers** (`system/`: `accounts/`, `appstore/`, `disks/`, `installer/`,
`memory/`, `modules/`, `setup/`, `sharing/`, `startupdisk/`) are small scripts
installed in `/usr/libexec/zacos9`. A program runs one with `pkexec`, and its
polkit policy decides who may (usually an administrator, sometimes without a
password). Each checks its arguments itself: it trusts nothing from the
program that ran it. A program run from a build tree uses the source tree's
copy instead (`sourceTreePath()`).

**Everything else** is Debian: UDisks2 for disks, NetworkManager, BlueZ,
accountsservice, CUPS, logind, apt. ZacOS programs talk to them over D-Bus
rather than reimplementing them.

## How they talk

| Channel | What goes over it |
|---|---|
| **Wayland**, standard | Windows (`xdg-shell`), layers above and below them (`wlr-layer-shell`: the menu bar, the Collar, the desktop, the lock screen), the window list for the Application menu (`wlr-foreign-toplevel`), text fields (`text-input-v3`) and input methods (`input-method-v2`, relayed by `compositor/src/input_method.c`), fractional scales. |
| **Wayland**, ZacOS's own (`protocols/`) | `platinum-shell-v1`: a ZacOS program tells the compositor how to frame its window (a movable modal dialog, a utility window…). `zacos-snapshot-v1`: screenshots, for Capture and the tests. `gtk-shell`: GTK programs' menus in the menu bar. |
| **Files in `$XDG_RUNTIME_DIR`** | The compositor publishes its state for programs and tests to read: `zacos9-outputs-*` (the screens, their scales and places, tablets) and `zacos9-idle-*` (awake, screen saver, asleep, locked). The Sniffer listens on `zacos9-finder.*.sock` so a second copy hands its request to the first. The menu bar listens on `zacos9-menubar-<display>.sock` for Executor 2000's published Mac menus and returns chosen menu items. |
| **Settings** | `~/.config/zacos9/desktop.conf`, `key=value`: the control panels write it, and the compositor and programs read it (C through `lib/settings.c`). The compositor applies a change as soon as the file changes. |
| **D-Bus**, session | The Sniffer is `org.freedesktop.FileManager1`; `zacos9-file-portal` gives other programs ZacOS's Open and Save dialogs; the Collar is `org.zacos9.Collar`. |
| **D-Bus**, system | UDisks2, NetworkManager, BlueZ and the rest, as above. |
| **`pkexec`** | A program asking a root helper to change the system, with the polkit policies and rules in each helper's folder. |

## Where do I change…

| To change | Look in | Notes |
|---|---|---|
| Window frames, title bars, window behaviour | `compositor/src/` (`decor.c`, `frame.c`, `view.c`) | |
| Keyboard, mouse, tablets, touch | `compositor/src/input.c`, `tablet.c`, `touch.c` | [Touchscreens](docs/touch.md) |
| Text fields and input methods (Fcitx, Mozc) | `compositor/src/input_method.c`, `osk.c`; `shell/panels/panelkit.cpp` | [Languages](docs/i18n.md#japanese) |
| Screens: arrangement, scale, mirroring | `compositor/src/prefs.c`, `output.c` | The Monitors panel is in `shell/panels/` |
| Rotation outside the session (login screen, kernel console, boot splash) | `boot/zacos9-rotate-boot`, `system/accounts/zacos9-accounts-helper` | [Starting up](docs/boot.md#rotated-screens) |
| Sleep, screen saver, lock | `compositor/src/idle.c`, `lock.c`; `shell/screensaver/`, `shell/lock/`; `emulation/afterdark/` | [Energy Saver](docs/energy-saver.md), [After Dark](docs/after-dark.md) |
| X11 programs (XWayland) | `compositor/src/xwayland.c`, `xwayland_output.c` | |
| The menu bar and Apple-style menus | `shell/menubar/` (C) | |
| The Collar (the control strip) | `shell/collar/` | [The Collar](docs/collar.md) |
| The Sniffer, the desktop, Get Info | `shell/finder/` | [The Macintosh view](docs/vfs.md) |
| Front Desk, the shared-computer shell | `ZAC-OS-EXTRAS/frontdesk`, `session/zacos9-session`, `compositor/src/main.c`, `shell/menubar/launch.c`, `shell/greeter/main.cpp` | [Front Desk](docs/frontdesk.md) |
| Bloodhound, the search app | `shell/bloodhound/`; the Find engine in `shell/files/` (`findcriteria.cpp`, `findindex.cpp`) | [Bloodhound](docs/bloodhound.md) |
| The Open and Save dialogs other programs get (xdg-desktop-portal) | `shell/fileportal/` | |
| Files as the Sniffer shows them, which other programs share: items and their icons, volumes and when to mount them, the Macintosh view, aliases, the Applications database, file associations, thumbnails, desktop printers | `shell/files/` (`libzacos9-files`) | [The Macintosh view](docs/vfs.md) |
| Removable media: CDs/DVDs, audio CDs, floppy/Zip, disk images, mounts and AutoPlay; burning images to CD/DVD/USB | `shell/files/` (`localvolumes`, `mediakind`, `mediaeject`, `autoplay`, `cueimage`, `floppypoll`); `shell/finder/`; `shell/burner/`; `system/disks/` | [Removable media](docs/removable-media.md), [Burning](docs/burning.md) |
| What nearly every desktop program uses: window hints to `zacos9-wm` (`platinumshell`), the alert box, drawing Platinum images in Qt (`pixels.h`), Shut Down and Restart (`power`) | `shell/common/` (`libzacos9-shell`) | |
| A control panel | `shell/panels/`, a file each (`mouse.cpp`, `sound.cpp`…; `panelregistry.h` says how to add one) | e.g. [Bluetooth](docs/bluetooth.md), [Memory](docs/memory.md) |
| Appearance: themes, themes editor, desktop patterns, sound sets | `shell/panels/appearance.cpp`, `shell/panels/themeeditor.cpp` | [Themes and sound sets](docs/themes.md) |
| Software (installing programs), Software Update | `shell/store/`, `shell/update/`; `system/appstore/` | [Software](docs/appstore.md), [Updates](docs/updates.md) |
| The installer, Disk Setup | `shell/installer/`, `shell/disksetup/`; `system/installer/` | [Installer](docs/installer.md) |
| A person's home folder on another disk | `system/home/`; the Users panel's **Home Folder…** (`shell/panels/users.cpp`) | [Home on another disk](docs/home-disk.md) |
| File sharing, networking with Macs and Windows | `shell/network/`, `network/afp/`; `system/sharing/` | [Networking](docs/network.md) |
| Screen Sharing | `shell/screenshare/`, `shell/panels/screensharing.cpp` | [Screen Sharing](docs/screen-sharing.md) |
| Classic Mac programs (SheepShaver) | `shell/classic/`, `emulation/` | [Classic](docs/classic-seamless.md) |
| Native workspaces for Classic applications (Illustrator 9, Photoshop 6, Claris Emailer 2.0) | `share/zacos9/classic-apps.json`, `shell/classicbridge/`, `tools/ai9/`, `tools/photoshop6/`, `tools/claris-emailer/` | [Classic applications](docs/classic-apps.md) |
| Native Mac apps (Executor 2000) | `shell/executor/`, `emulation/` | [Executor](docs/executor.md) |
| How other programs look (GTK theme, Qt style) | `share/themes/ZacOS9/`, `shell/qtstyle/` | [Other programs](docs/app-integration.md) |
| Drawing, fonts, icons, patterns shared by everything | `lib/`; masters in `assets/` | Generated headers: `tools/` |
| Fonts on a Mac font disc (Font Case) | `shell/fontcase/`; `tools/mac-fonts.py` | [Font Case](docs/font-case.md) |
| Start-up: splash, GRUB, the hand-over to the desktop | `boot/` | [Boot](docs/boot.md) |
| Logging in, the session | `session/`, `shell/greeter/` | |
| Hardware quirks | `hardware/` | [Hardware](docs/hardware.md) |
| ZacOS Help | `share/zacos9/help/` | |
| The interface's language (message catalogs, translations) | `po/`, `lib/i18n.c`, `shell/common/tr.h` | [Languages](docs/i18n.md) |
| Packages, the ISO, CI | `debian/`, `packaging/`, `iso/`, `.github/` | [Packaging](docs/packaging.md) |

## The rest of the tree

| Folder | What |
|---|---|
| `tests/` | Every test, a folder per part (`tests/finder/`, `tests/compositor/`…), the Python tests' shared helpers (`tests/harness/`), a headless desktop to test in (`tests/disksetup/stage.py`), VM tests (`tests/vm/`) and the build's baselines (`tests/baseline/`). |
| `system/` | The root helpers, each with its polkit policy and rules. |
| `scripts/` | Build, run, package, ISO, VM and release scripts. |
| `tools/` | Developer tools: icon and font builders, a scripted pointer for tests (`vptr`), screenshot helpers. |
| `docs/` | A page per part, and the [roadmap](docs/ROADMAP.md). |
| `protocols/` | The Wayland protocol files above. |

Folders that are **never** part of ZacOS: `build/` (yours), `macos/`,
`uploads/` and `tools/measure/figs/` (Apple reference material, never
committed or shipped), and `emulation/SheepShaver/` (upstream code).
