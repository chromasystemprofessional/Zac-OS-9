# Photoshop 6 workspace (GIMP 3)

This is the native Photoshop 6-style workspace: a dedicated GIMP 3 profile
with Photoshop 6's splash, toolbox order and icons, a Mac OS 9 Platinum grey
theme, and Photoshop's palette groups down the right edge.  It is not the
Classic Photoshop 6 in Old Dog.  Old Dog keeps running the real Photoshop 6
for classic-only features; this workspace is what users edit in on the Linux
side.

## Final install path (per user)

| What | Path |
| --- | --- |
| Stable launcher | `~/.local/bin/photoshop6` |
| GIMP profile, theme and layout | `~/.config/gimp-photoshop6` |
| Fixed workspace templates | `~/.config/gimp-photoshop6/.zacos9` |
| Extracted Photoshop 6 icon theme | `~/.config/gimp-photoshop6/icons/Photoshop6` |
| Desktop entry | `~/.local/share/applications/photoshop6-workspace.desktop` |
| Desktop icon | `~/.local/share/icons/photoshop6.png` |
| Cached copy of the user's PS6 app | `~/.cache/zacos9/photoshop6/app` |

The launcher keeps one GIMP process for this profile and restores `sessionrc`
and `toolrc` from `.zacos9` when it starts a cold instance.  GIMP is the
system's normal GIMP 3; there is no separate GIMP fork.

A distribution package should use:

| What | Path |
| --- | --- |
| Launcher | `/usr/lib/zacos9/photoshop6/bin/photoshop6` |
| Profile | `~/.config/gimp-photoshop6` (per user) |
| Extractor and templates | `/usr/share/zacos9/tools/photoshop6` |

## Bringing the artwork over from Old Dog

No Adobe artwork is shipped with ZacOS.  The installer reads the user's own
Photoshop 6 application and writes its splash, toolbox icons and application
icon into the user's profile.

1. GIMP 3 is Debian's `gimp` 3.0 package. The installer installs it from
   Debian's archive when it is missing, through Software's helper
   (`zacos9-appstore-helper`); a `pkexec` prompt only appears when the
   administrator's polkit rule asks for one. You can also install GIMP from
   Software beforehand.
2. Run the installer:

   ```sh
   tools/photoshop6/install-photoshop6.sh
   ```

   or, from an installed system:

   ```sh
   /usr/share/zacos9/tools/photoshop6/install-photoshop6.sh
   ```

3. The installer finds Photoshop 6 in this order:

   - `PS6_SOURCE=/path/to/Photoshop 6.0` if given explicitly
   - `~/Classic/Photoshop 6.0` (an extracted copy with `.rsrc`)
   - another extracted copy in `~/Classic`
   - the Macintosh HD image in Old Dog, `~/Classic/Macintosh HD (PPC).dsk`,
     read with `tools/mac-hfs.py`

   It extracts the resource fork, rebuilds
   `~/.config/gimp-photoshop6/icons/Photoshop6`, rebuilds the GIMP theme from
   GIMP's own Default theme plus the Photoshop 6 colours, and writes the
   splash.  It never overwrites an existing `gimprc`, so user preferences
   survive a reinstall.

4. Launch **Photoshop 6 Workspace** from Applications, or run:

   ```sh
   photoshop6
   ```

The Photoshop 6 fonts are the same Classic fonts used by Illustrator 9 and
the rest of the Mac side.  Install them in the user's Fonts folder; Font Case
(a separate Mac font reader) can install and convert them.  GIMP must be
restarted to see newly added fonts.

## What the workspace reproduces

- Splash: `PICT 3502` artwork, the Adobe logo (`PICT 3501`), the
  **Adobe Photoshop 6.0** wordmark (`PICT 3503`), the user's registration
  name and the Classic credits/legal block, in Photoshop 6's 480 px layout.
- Toolbox: the Photoshop 6 tool order in two columns, using the user's
  `cicn 1000–1066` artwork, with the foreground/background colour block.
- Tool icons and cursors: the Photoshop 6 `cicn` set is also the GIMP icon
  theme, so the toolbox and icon-sized tool cursors match.
- Colours: `#dddddd` Platinum surfaces, black text, white fields, square
  bevelled buttons, small white active tabs and pale-yellow tooltips.
- Palettes: Tool Options at the top of the right dock, then
  Navigator/Pointer, colour/swatches/presets, Undo/History, and
  Layers/Channels/Paths.
- Photoshop 6's single-key tool shortcuts: M, V, L, W, C, K, J, B, S, E, G,
  R, O, P, T, I, U and Z.

### Differences that GIMP cannot remove

GIMP has no Slice, Pattern Stamp, Shape, Notes or Hand tools.  The visible
toolbox keeps 20 native GIMP tools in the Photoshop 6 slots:

| Photoshop 6 | Native GIMP tool |
| --- | --- |
| Slice | Scissors Select |
| Pattern Stamp | Perspective Clone |
| Shape | Unified Transform |
| Notes | not shown |
| Hand | not shown; hold Space to pan |

GIMP also has no Actions panel.  The History group shows Undo History and
the document list.  The colour panel is GIMP's colour editor, so its tab and
model labels differ from Photoshop's; the RGB scales and field are preserved.

GIMP 3's single-window mode only supports left and right docks.  Photoshop
6's full-width options bar therefore lives as the top Tool Options dock on
the right instead of a thin strip under the menu bar.

### File types

The Photoshop 6 Workspace desktop entry declares Photoshop/PSD, GIMP XCF,
PDF, SVG and common raster image types (PNG, JPEG, TIFF, GIF, BMP, WebP and
others), so **File Translator** and Open With can choose the workspace for
them.

## Automatic offer at login

The generic `zacos9-classic-bridge` runs from an XDG autostart entry.  Its
Photoshop 6 adapter is the entry in `share/zacos9/classic-apps.json`; the
setup script is `tools/photoshop6/install-photoshop6.sh`.

When it finds Photoshop 6 in Old Dog and the native workspace is not set up,
it shows a **Classic Applications** window with:

> Adobe Photoshop 6
> Set up **Photoshop 6 Workspace**
> **Set Up**   **Later**   **Don't Ask**

**Set Up** installs GIMP 3 when it is missing, runs the installer and asset
extractor, then says the workspace is in Applications.  **Later** remembers
the choice for 14 days.  **Don't Ask** stops the offer.  If the workspace is
already set up, the check exits silently; if Old Dog has no Photoshop 6, it
also exits silently.

See [Classic applications](classic-apps.md) for the catalog, registry and
adapter design.

### Tool shortcut audit

The installed workspace includes
`/usr/share/zacos9/tools/photoshop6/ps6-shortcuts.py` (from a source checkout,
`tools/photoshop6/ps6-shortcuts.py`). It compares Photoshop 6's toolbox keys
with `shortcutsrc-template` and the saved profile keymap; `--check` exits 1
when a key is missing or a GIMP default takes it over.

## What still comes from GIMP

The workspace uses GIMP's engines for layers, channels, paths, undo history,
selections, painting and file formats.  Those panels keep their full
functionality and wear Photoshop 6's tab names where GIMP's own names allow
it.  The only files below the profile are the extracted artwork, the theme,
and the fixed layout/shortcut templates.

## Resetting the workspace

The templates live in `~/.config/gimp-photoshop6/.zacos9`.  Edit those to
change the default layout or shortcuts, or copy a template over the active
file and restart.  Delete `~/.config/gimp-photoshop6` to start over; the next
installer run recreates it.
