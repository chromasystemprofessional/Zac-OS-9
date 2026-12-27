# Illustrator 9 workspace (native Inkscape-AI9)

This is the native Illustrator 9-style workspace: an Inkscape 1.4 fork with
AI9's toolbox, palettes, menus, cursors, startup art and workspace geometry.
It is not the Classic Illustrator in Old Dog. Old Dog keeps running the real
AI9 for classic-only features; this fork is what users draw in on the Linux
side.

The fork is published at
[inkscape-ai9](https://github.com/chromasystemprofessional/inkscape-ai9),
with its source and a `zacos9-illustrator9` package. The Classic Applications
prompt installs that package and starts the setup automatically; the
Software ▸ Extras entry remains available for a manual install.  If the
package cannot be installed but Inkscape 1.4 is present, the installer uses
the system Inkscape as a fallback.

## Install paths

The package installs the application; the setup helper writes the per-user
launcher, Applications entry, keymap and cursors for both packaged and source
installs, so an older package entry is replaced by the current one.

The supported user install is self-contained:

| What | Path |
| --- | --- |
| Inkscape-AI9 application (or system Inkscape fallback) | `~/.local/opt/inkscape-ai9` |
| Stable launcher | `~/.local/bin/illustrator9` |
| Profile, themes and dialog state | `~/.config/inkscape-ai9` |
| Extracted AI9 icon theme | `~/.config/inkscape-ai9/icons/AI9` |
| Desktop entry | `~/.local/share/applications/illustrator9-workspace.desktop` |
| Desktop icon | `~/.local/share/icons/illustrator9.png` |
| Cached copy of the user's AI9 app | `~/.cache/zacos9/illustrator9/app` |
| Downloaded Inkscape-AI9 package | `~/.cache/zacos9/illustrator9/release` |

The launcher is independent of the source checkout; it always runs the
installed application and resets the six palette groups from
`~/.config/inkscape-ai9/dialogs-state-ai9.ini`. It sets
`ZACOS9_GTK_PORTAL=0` so Inkscape keeps its own GTK file chooser; the ZacOS
portal picker cannot drive Inkscape's dialog loop, which expects
`GTK_RESPONSE_OK`.

The `zacos9-illustrator9` package uses:

| What | Path |
| --- | --- |
| Application | `/usr/lib/zacos9/illustrator9` |
| Packaged launcher (shadowed by the user launcher above) | `/usr/bin/illustrator9` |
| Profile | `~/.config/inkscape-ai9` (per user) |
| Extractor, templates, cursor builder, keymap and shortcut checker | `/usr/share/zacos9/tools/ai9` |

## Bringing the artwork over from Old Dog

No Adobe artwork is shipped with ZacOS. The installer reads the user's own
Illustrator 9 and writes the AI9 tool icons used by the fork into the user's
profile. Cursor overrides already present in the profile are kept.

1. Run the installer (or let **Classic Applications** run it):

   ```sh
   tools/ai9/install-illustrator9.sh
   ```

   From an installed system, run
   `/usr/share/zacos9/tools/ai9/install-illustrator9.sh`. If the native
   application is missing, the installer downloads the latest
   `zacos9-illustrator9` package from the Inkscape-AI9 release, checks its
   SHA-256 against the release metadata, and installs it through the Software
   helper.  `pkexec` may ask for an administrator password.  A source build
   into `~/.local/opt/inkscape-ai9` (or `PREFIX` pointing at another
   location) is still used when present.  If the package cannot be installed
   and Inkscape 1.4 is installed, the installer links the system Inkscape into
   the same profile; the AI9 icons and window rules still apply, though the
   chrome is not the exact AI9 build.

   To install from a package you already downloaded, set
   `AI9_PACKAGE_DEB=/path/to/zacos9-illustrator9_*.deb`.

2. The installer finds Illustrator 9 in this order:

   - `AI9_SOURCE=/path/to/Adobe Illustrator 9.0` if given explicitly
   - `~/Classic/Adobe Illustrator 9.0` (an extracted copy with `.rsrc`)
   - the Macintosh HD image in Old Dog, `~/Classic/Macintosh HD (PPC).dsk`,
     read with `tools/mac-hfs.py`

   It extracts the AI9 resource fork, rebuilds `icons/AI9`, builds the AI9
   cursor set into `icons/AI9/cursors`, and preserves the user's existing
   profile, preferences and palette state. It copies
   `adobe-illustrator-ai9.xml` beside the fork's other keymaps, or into
   `~/.config/inkscape-ai9/keys` when the package's key directory is
   root-owned, and selects it in `preferences.xml` unless the user chose
   another keymap. It also refreshes the user launcher and Applications entry
   with the current MIME types and file-dialog setting.

3. Launch **Illustrator 9 Workspace** from Applications, or run:

   ```sh
   illustrator9
   ```

The AI9 fonts are Classic Type 1 and TrueType fonts.  Install them in the
user's Fonts folder; Font Case (a separate Mac font reader) can install and
convert them, and refresh fontconfig.  Inkscape and other running
applications must be restarted to see newly added fonts.


### File types

The Illustrator 9 Workspace desktop entry declares Illustrator, PDF,
PostScript, EPS, SVG/SVGZ, WMF/EMF and CorelDRAW document types, so
**File Translator** and Open With can choose the workspace for those files.

## Automatic offer at login

The generic `zacos9-classic-bridge` runs from an XDG autostart entry.  Its
Illustrator 9 adapter is the entry in `share/zacos9/classic-apps.json`; the
setup script is `tools/ai9/install-illustrator9.sh`.

When it finds Illustrator 9 in Old Dog and the native workspace is not set up,
it shows a **Classic Applications** window with:

> Adobe Illustrator 9
> Set up **Illustrator 9 Workspace**
> **Set Up**   **Later**   **Don't Ask**

**Set Up** installs the `zacos9-illustrator9` package when it is missing,
reads the AI9 artwork into the profile, and puts the workspace in
Applications. **Later** remembers the choice for 14 days. **Don't Ask** stops
the offer. If the workspace is already set up, the check exits silently; if
Old Dog has no Illustrator 9, it also exits silently.

See [Classic applications](classic-apps.md) for the catalog, registry and
adapter design.

## What still comes from Inkscape

The workspace uses Inkscape's engines for the layer tree, align and
transform maths, undo history and document resources. Those panels keep their
full functionality and wear AI9's tab names and chrome. The Appearance, Color
and Swatches panels have custom AI9 controls (fill/stroke, stroke width,
opacity, CMYK sliders and the compact swatch grid).

The compositor places the palette groups beside the document and keeps the
toolbox and palettes above the document when it gets focus. It reserves room
for every palette column and compresses their spacing on narrower screens;
these rules live in `compositor/src/view.c`.

The fork's welcome screen skips recent documents whose file no longer exists,
so a deleted temporary file cannot make Open appear to do nothing.
