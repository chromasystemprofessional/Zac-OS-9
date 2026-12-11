# Illustrator 9 workspace (native Inkscape-AI9)

This is the native Illustrator 9-style workspace: an Inkscape 1.4 fork with
AI9's toolbox, palettes, menus, cursors, startup art and workspace geometry.
It is not the Classic Illustrator in Old Dog. Old Dog keeps running the real
AI9 for classic-only features; this fork is what users draw in on the Linux
side.

## Final install path (per user)

The supported user install is self-contained:

| What | Path |
| --- | --- |
| Inkscape-AI9 application | `~/.local/opt/inkscape-ai9` |
| Stable launcher | `~/.local/bin/illustrator9` |
| Profile, themes and dialog state | `~/.config/inkscape-ai9` |
| Extracted AI9 icon theme | `~/.config/inkscape-ai9/icons/AI9` |
| Desktop entry | `~/.local/share/applications/illustrator9-workspace.desktop` |
| Desktop icon | `~/.local/share/icons/illustrator9.png` |
| Cached copy of the user's AI9 app | `~/.cache/zacos9/illustrator9/app` |

The launcher is independent of the source checkout; it always runs the
installed application and resets the six palette groups from
`~/.config/inkscape-ai9/dialogs-state-ai9.ini`.

A distribution package should use:

| What | Path |
| --- | --- |
| Application | `/usr/lib/zacos9/illustrator9` |
| Launcher | `/usr/bin/illustrator9` |
| Profile | `~/.config/inkscape-ai9` (per user) |
| Extractor and templates | `/usr/share/zacos9/tools/ai9` |

## Bringing the artwork over from Old Dog

No Adobe artwork is shipped with ZacOS. The installer reads the user's own
Illustrator 9 and writes the AI9 tool icons used by the fork into the user's
profile. Cursor overrides already present in the profile are kept.

1. Install the Inkscape-AI9 application into `~/.local/opt/inkscape-ai9`
   (or set `PREFIX` to a system location).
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

   It extracts the AI9 resource fork, rebuilds `icons/AI9`, repairs the tool
   cursors generated from the wrong AI9 resource (Pen, Pencil and Measure
   were taken from the Eyedropper), and preserves the user's existing
   profile, preferences and palette state.

4. Launch **Illustrator 9 Workspace** from Applications, or run:

   ```sh
   illustrator9
   ```

The AI9 fonts are handled by Font Case: it installs them into the user's Fonts
folder, converts Type 1 PFB/PFA fonts to TrueType, and refreshes fontconfig.
Inkscape and other running applications must be restarted to see newly added
fonts.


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

## Keyboard shortcuts

The workspace uses `adobe-illustrator-ai9.xml`, installed beside the fork's
other keymaps (`$PREFIX/share/inkscape/keys/`). The installer selects it in
the profile and copies a fresh version on every run.

AI9 reuses letters by context. Where Inkscape has no separate tool, the key
selects the closest one: `S`/`R`/`O`/`E` use the Selector's transform handles,
`C` uses the Eraser, `W` the LPE tool, `J` the Pages tool, `H` the Selector
(pan with the space bar), `Y`/`Q` the Selector, and `Shift+M`/`Shift+S` the
Booleans/Spray actions. The toolbox has Shape Builder, Symbol Sprayer and
Paint Bucket buttons; Shape Builder still requires two selected shapes, as
Inkscape's builder does.

`<primary>` is Ctrl on Linux and `<super>` is the Command key. Menu commands
carry both, so a Mac keyboard and a PC keyboard both work.

Never put a full keymap in the profile's `keys/default.xml`: Inkscape reads
that file as *user overrides*, so every action it lists loses its default
bindings. A copy of the CS2 map left there is moved aside by the installer.

### Fill and stroke

The toolbox swatches show the selection's fill and stroke. With nothing
selected they show the current style, which is what the next object will
use. The swap arrow swaps the selection's fill and stroke, or the current
style when the selection is empty; the default-colour pair updates the
current style too, so drawing after changing them uses the new colours.

### Cursors

`tools/ai9/ai9-cursors.py` builds the complete cursor set. AI9's own `CURS`
resources supply the selector arrow, the pen nib and the zoom lenses; the
Pencil uses Inkscape's pencil, the Paintbrush its brush and Measure its
ruler, because AI9's corresponding cursor resources are blank or are the
Pen's. Every other tool (rectangle, ellipse, text, gradient, mesh, pages,
tweaks, and so on) takes its Inkscape tool cursor, so a fresh profile has a
pointer for every tool. A user-edited cursor is kept, and the old file is
saved as `*.before-ai9-cursors` before a generated one is replaced.

### Checking tool parity

`tools/ai9/ai9-shortcuts.py` reads the user's own Illustrator 9 (the `STR#`
275 resource for tool names and `(key)` suffixes, plus the AI9 toolbox UI)
and compares it with the keymap the workspace actually loads:

```sh
python3 tools/ai9/ai9-shortcuts.py
python3 tools/ai9/ai9-shortcuts.py --check   # exit 1 on missing/wrong keys

# The live checks: a private X display and session bus. The first sends each
# key and reads the app's tool-switch action back; the second draws with the
# drawing, node, paint, mesh and pages tools and inspects the saved SVG.
python3 tests/ai9/test_tool_shortcuts.py
python3 tests/ai9/test_tool_behavior.py
```

It reports `ok` (same operation), `proxy` (Inkscape does it through another
tool), `shared key` (the AI9 context variant seen from the key that is
bound), `not in toolbox` (the key is bound but the AI9 palette has no button
for that action), and `no equivalent`. Nothing from Adobe is shipped; the
report is generated from the user's installation.

The key test proves a key selects a tool, not that the tool produces AI9's
result. `test_tool_behavior.py` draws with Rectangle, Ellipse, Pen, Type,
Selector, Gradient, Node, Eraser, Paint Bucket, Mesh and Pages, checks Zoom
and space-drag panning, and inspects the saved SVG. It also checks the AI9
modifier gestures: Shift constrains and Alt draws from the center, matching
AI9, while Space-drag panning matches too. The remap is active only with
`INKSCAPE_AI9=1`; a normal Inkscape session keeps Ctrl/Shift. Shape Builder
starts once two shapes are selected, as its builder requires.

The fork maps the AI9 modifiers in `ui/modifiers.cpp`: `trans-confine`
(Shift) and `trans-off-center` (Alt) are only redefined in workspace mode, so
Inkscape's Ctrl/Shift behavior is untouched outside it. In the workspace,
Ctrl is no longer the constrain key: Shift is. The Selector and shape tools
read those modifiers through the same layer, so the mapping applies
consistently.

The remaining tools need the same fixture treatment: a known SVG input, a
scripted gesture, and an assertion on the saved document (geometry within
tolerance, a fill, a node count). The `Help/shortcuts_mac*.htm` pages in the
user's AI9 are the acceptance criteria for the modifier combinations (Shift
constrain, Alt from center, Space reposition while drawing). Tools without an
Inkscape equivalent are listed by the report and should be tested as explicit
limitations, not as failures.

## What still comes from Inkscape

The native fork uses Inkscape's engines for the layer tree, align and
transform maths, undo history and document resources. Those panels keep their
full functionality and wear AI9's tab names and chrome. The Appearance, Color
and Swatches panels have custom AI9 controls (fill/stroke, stroke width,
opacity, CMYK sliders and the compact swatch grid).

The compositor places the palette groups beside the document and keeps the
toolbox and palettes above the document. Clicking the document, the toolbox
or any palette raises the whole workspace and marks it active as one program;
the clicked window keeps the keyboard. These rules live in
`compositor/src/view.c`.
