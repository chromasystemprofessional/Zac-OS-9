# HyperCard 2.4 workspace (ZacCard)

This is the native HyperCard 2.4-style workspace: **ZacCard** with the
user's own HyperCard 2.4.1 Home, Help, Tour and stack folders.  It is not the
Classic HyperCard in Old Dog.  Old Dog keeps running the real HyperCard for
classic-only features; the workspace is what users browse and edit with on
the Linux side.

ZacCard is a ZacOS Extra (`zacos9-extra-zaccard`), published from the
ZacOS-Extras repository.  The Classic Applications adapter downloads the
latest ZacCard release when it is missing and falls back to a per-user copy
when there is no administrator password.

## Install paths (per user)

| What | Path |
| --- | --- |
| Workspace profile | `~/.local/share/zacos9/hypercard2` |
| Copied stacks | `~/.local/share/zacos9/hypercard2/stacks` |
| Ready marker | `~/.local/share/zacos9/hypercard2/ready` |
| Launcher | `~/.local/bin/hypercard2` |
| Application entry | `~/.local/share/applications/hypercard2-workspace.desktop` |
| Icon | `~/.local/share/icons/hypercard2.png` |
| Installer cache | `~/.cache/zacos9/hypercard2` |

The launcher sets `ZACCARD_STACK_PATH` to the copied stack folders and opens
the copied `Home` stack.  ZacCard's `go home`, `go help` and stack buttons
then find Apple's Home and Help stacks and the other HyperCard stacks.

## The installed copy

No Apple artwork is shipped with ZacOS.  The adapter reads the user's own
HyperCard 2.4.1:

- `~/Classic/HyperCard 2.4.1` (an extracted copy with `.rsrc`)
- `~/Classic/HyperCard 2.4` or another extracted copy in `~/Classic`
- `~/Classic/HyperCard241.img_.sit` (the installer image the user already has)
- `HC2_SOURCE=/path/to/HyperCard 2.4.1` if given explicitly

For the installer image it unpacks the HFS volume, reads the Apple Installer
manifest and tomes, and writes the application, Home, Help, Tour and stacks
to `~/Classic/HyperCard 2.4.1` with data and resource forks in the
`.rsrc/<name>` layout.  That folder is the installed copy Classic
Applications sees; the workspace then copies its stacks into the profile.

The application icon is read from HyperCard's own `ICN#` resource and written
to `~/.local/share/icons/hypercard2.png`.  If it cannot be read, the ZacCard
icon is used.

## Automatic offer at login

The generic `zacos9-classic-bridge` runs from an XDG autostart entry.  Its
HyperCard adapter is the entry in `share/zacos9/classic-apps.json`; the setup
script is `tools/hypercard2/install-hypercard2.sh`.

When it finds HyperCard 2.4 in Old Dog (or its installer image) and the
workspace is not set up, it shows a **Classic Applications** window with:

> HyperCard 2.4
> Set up **HyperCard 2.4 Workspace**
> **Set Up**   **Later**   **Don't Ask**

**Set Up** extracts the user's own HyperCard 2.4.1 when needed, installs or
unpacks ZacCard, copies the stacks into the profile, and puts the workspace in
Applications.  **Later** remembers the choice for 14 days.  **Don't Ask**
stops the offer.

## What the workspace reproduces

- HyperCard 2.4.1's Home stack, its Welcome screen and all nine cards, with
  HyperCard's own icons.
- Home's own Home menu (Home Cards, Preferences, Search Paths).
- The Home, Help, Tour, HyperCard Stacks, More Stacks and AppleScript stack
  folders, so the Home buttons open the installed stacks by name.
- ZacCard's native editing: painting, buttons and fields, HyperTalk, printing,
  saving and the floating Tools palette.

## Differences from Classic HyperCard

- Classic-only XCMDs/XFCNs, color (`AddColor`), sounds (`snd `) and PICT
  resources are not run or drawn.
- Home's New Link items need HyperCard's `answer file`/`open`; Rename This
  Card and Reorder Cards need HyperCard's card-editing commands.  Those menu
  items report that they are not available.
- The Classic application itself still runs in Old Dog for those features.
  The workspace is a native copy of its stacks, not an emulator.

## Resetting the workspace

Delete `~/.local/share/zacos9/hypercard2` and run the installer again; the
next setup recreates the profile from the user's HyperCard 2.4.1.  To keep
edits, copy them out of the profile's `stacks` folder first.
