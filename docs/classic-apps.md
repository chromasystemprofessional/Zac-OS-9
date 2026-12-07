# Classic applications and native equivalents

Old Dog runs the user's Mac OS 9 applications.  Some of them have native ZacOS
replacements; Classic Applications is the bridge that finds the installed
classic apps and offers the replacements without shipping any Adobe, Claris or
Apple artwork.

## The pieces

| Piece | Where |
| --- | --- |
| Classic application catalog | `~/.cache/zacos9/classic-apps.json` |
| Catalog scanner | `/usr/share/zacos9/tools/classic/classic-apps.py` |
| Adapter registry | `/usr/share/zacos9/classic-apps.json` |
| Bridge and prompt | `zacos9-classic-bridge` |
| Per-application state | `~/.config/zacos9/classic-bridge/<id>` |

## Catalog

`classic-apps.py --scan` reads:

- extracted application folders in `~/Classic` and `~/Classic/Applications`
- the top level of the Old Dog Macintosh HD image

It writes a small JSON catalog with each application's name, path, version
and whether it came from an extracted folder or the disk image.  The cache is
rebuilt at login; reading the full disk image while SheepShaver is writing it
is avoided.

## Adapter registry

`/usr/share/zacos9/classic-apps.json` maps a classic application to a native
one:

```json
{
  "id": "illustrator-9",
  "match": { "name": "Adobe Illustrator", "version": "9" },
  "native": {
    "name": "Illustrator 9 Workspace",
    "desktop": "illustrator9-workspace",
    "paths": ["~/.local/opt/inkscape-ai9/bin/inkscape",
              "/usr/lib/zacos9/illustrator9/bin/inkscape"],
    "package": "zacos9-illustrator9",
    "ready": "~/.config/inkscape-ai9/icons/AI9/index.theme"
  },
  "prompt": "Illustrator 9 is installed in Old Dog. Set up the native workspace?",
  "setup": "/usr/share/zacos9/tools/ai9/install-illustrator9.sh"
}
```

The setup script is an adapter.  It reads the user's own classic application
and writes fonts, icons, palettes or other assets to the profile.  Nothing
from the classic application is installed system-wide or redistributed.
The Photoshop 6 adapter works the same way and builds the GIMP workspace
described in [Photoshop 6 workspace](photoshop6.md).  The HyperCard 2.4
adapter extracts the user's own Home, Help, Tour and stack folders and sets
up the ZacCard workspace described in [HyperCard 2.4 workspace](hypercard2.md);
it also reads `HyperCard241.img_.sit` when the application has not been
installed yet.  The Claris Emailer
adapter is offered when the catalog finds a **2.0 or later** installation
(the `Claris Emailer Folder` with the `Claris Emailer` application); 1.x
folders are reported as 1.0 and are not offered.  Set Up uses the installed
`zacos9-claris-emailer` package (the ISO and Software Update carry it) or
downloads it from the release if it is missing, then builds a Claws Mail
profile from Emailer's icons, toolbar words and splash colours, described in
[Claris Emailer 2.0](claris-emailer.md).  The AppleWorks adapter is offered
for an installed AppleWorks 5 or 6 folder or an `AppleWorks_6.sit` /
`AppleWorks(5.0.4).sit` installer archive, and builds the LibreOffice
workspace described in [AppleWorks Workspace](appleworks.md).

`package` names the native replacement's Debian package.  The adapter
downloads and installs that package when the native application is missing;
**Set Up** then runs the adapter.  `ready` is the file the adapter creates
once the user's own artwork is in the profile; with it set, a just-installed
package keeps the setup offer until that file exists.

The bridge prefers an extracted installed copy over the install source, and a
more specific version (`9.0` over `9`).

## The bridge

`zacos9-classic-bridge` runs from an XDG autostart entry at login:

- it exits silently when the catalog has no application with a native adapter
- it exits silently when the native application is already installed and
  its `ready` file, if any, is there
- otherwise it shows one **Classic Applications** window listing every
  detected application and its native equivalent

Each row has:

- **Set Up** — run the adapter, which installs the native package if it is
  missing, and report the result
- **Later** — do not offer this application again for 14 days
- **Don’t Ask** — never offer it again

State is per user and per application.  The bridge never installs a package
without the user asking for it.

## Adding another application

1. Add a `classic-apps.json` registry entry.
2. Write a setup adapter that extracts the user's own assets into the
   profile, or that points at a packaged native replacement.
3. Keep the adapter small and reviewable; do not execute classic binaries.
4. Add a native desktop entry so the bridge can see it as installed.

## Watching Old Dog

The catalog is rebuilt at login today.  The long-term service will watch the
Macintosh HD image and `~/Classic`, debounce changes, wait for SheepShaver to
exit, and rescan the catalog.  The bridge then reviews any newly detected
application.  This avoids reading a dirty volume while the emulator is running
and avoids scanning a multi-gigabyte image at every login.
