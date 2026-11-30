# Illustrator 9 workspace (native Inkscape-AI9)

This is the native Illustrator 9-style workspace: an Inkscape 1.4 workspace
with AI9's toolbox, palettes, menus, cursors, startup art and workspace
geometry.  It uses the optional Inkscape-AI9 build when it is installed and
otherwise the system Inkscape with the same profile and window rules.  It is
not the Classic Illustrator in Old Dog. Old Dog keeps running the real AI9
for classic-only features; this workspace is what users draw in on the Linux
side.

The fork is published at
[inkscape-ai9](https://github.com/chromasystemprofessional/inkscape-ai9),
with its source and a `zacos9-illustrator9` package. In ZacOS, **Apple menu >
New Tricks > Extras > Illustrator 9 Workspace** installs that package and
starts the setup; the Classic Applications prompt at login does the same.

## Install paths

The package installs the application, launcher and Applications entry; the
per-user install is also supported for a source build.

The supported user install is self-contained apart from Inkscape itself:

| What | Path |
| --- | --- |
| Inkscape application (Inkscape-AI9 when installed) | `~/.local/opt/inkscape-ai9` |
| Stable launcher | `~/.local/bin/illustrator9` |
| Profile, themes and dialog state | `~/.config/inkscape-ai9` |
| Extracted AI9 icon theme | `~/.config/inkscape-ai9/icons/AI9` |
| Desktop entry | `~/.local/share/applications/illustrator9-workspace.desktop` |
| Desktop icon | `~/.local/share/icons/illustrator9.png` |
| Cached copy of the user's AI9 app | `~/.cache/zacos9/illustrator9/app` |

The launcher is independent of the source checkout; it always runs the
installed application and resets the six palette groups from
`~/.config/inkscape-ai9/dialogs-state-ai9.ini`.

The `zacos9-illustrator9` package uses:

| What | Path |
| --- | --- |
| Application | `/usr/lib/zacos9/illustrator9` |
| Launcher | `/usr/bin/illustrator9` |
| Profile | `~/.config/inkscape-ai9` (per user) |
| Extractor and templates | `/usr/share/zacos9/tools/ai9` |

## Bringing the artwork over from Old Dog

No Adobe artwork is shipped with ZacOS. The installer reads the user's own
Illustrator 9 and writes the AI9 tool icons into the user's profile. Cursor
overrides already present in the profile are kept.

1. Install one of:

   - **New Tricks > Extras > Illustrator 9 Workspace**, the
     `zacos9-illustrator9` package, or
   - a source build into `~/.local/opt/inkscape-ai9` (or set `PREFIX` to
     another location).

   If neither the AI9 build nor the package is present, the installer links
   the system Inkscape 1.4 into the same place.  The AI9 profile, extracted
   icons and compositor window rules still apply; the optional build gives
   the exact AI9 chrome.

2. Run the installer:

   ```sh
   tools/ai9/install-illustrator9.sh
   ```

   or, from an installed system:

   ```sh
   /usr/share/zacos9/tools/ai9/install-illustrator9.sh
   ```

3. The installer finds Illustrator 9 in this order:

   - `~/Classic/Adobe Illustrator 9.0` (an extracted copy with `.rsrc`)
   - the Macintosh HD image in Old Dog, `~/Classic/Macintosh HD (PPC).dsk`,
     read with `tools/mac-hfs.py`
   - `AI9_SOURCE=/path/to/Adobe Illustrator 9.0` if given explicitly

   It extracts the AI9 resource fork, rebuilds `icons/AI9`, and preserves the
   user's existing profile, preferences and palette state.

4. Launch **Illustrator 9 Workspace** from Applications, or run:

   ```sh
   illustrator9
   ```

The AI9 fonts are Classic Type 1 and TrueType fonts.  Install them in the
user's Fonts folder; Font Case (a separate Mac font reader) can install and
convert them, and refresh fontconfig.  Inkscape and other running
applications must be restarted to see newly added fonts.


## Automatic offer at login

The generic `zacos9-classic-bridge` runs from an XDG autostart entry.  Its
Illustrator 9 adapter is the entry in `share/zacos9/classic-apps.json`; the
setup script is `tools/ai9/install-illustrator9.sh`.

When it finds Illustrator 9 in Old Dog and the native workspace is not set up,
it shows a **Classic Applications** window with:

> Adobe Illustrator 9
> Set up **Illustrator 9 Workspace**
> **Set Up**   **Later**   **Don't Ask**

**Set Up** runs the installer and asset extractor, then says the workspace is
in Applications. **Later** remembers the choice for 14 days. **Don't Ask**
stops the offer. If the workspace is already set up, the check exits silently;
if Old Dog has no Illustrator 9, it also exits silently.

See [Classic applications](classic-apps.md) for the catalog, registry and
adapter design.

## What still comes from Inkscape

The workspace uses Inkscape's engines for the layer tree, align and
transform maths, undo history and document resources. Those panels keep their
full functionality and wear AI9's tab names and chrome. The Appearance, Color
and Swatches panels have custom AI9 controls (fill/stroke, stroke width,
opacity, CMYK sliders and the compact swatch grid).

The compositor places the palette groups beside the document and keeps the
toolbox and palettes above the document when it gets focus. These rules live
in `compositor/src/view.c`.
