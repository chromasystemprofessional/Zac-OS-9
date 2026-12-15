# Appearance themes and sound sets

Appearance follows the classic tabbed control-panel model. **Themes** applies
named combinations of accent, highlight, desktop background, alert sound and
interface sound set. **Save Theme…** saves the current combination under a new
name; **New Theme…** and **Edit Theme…** open the Theme Editor described below.
**Silver Coat** is ZacOS's Platinum: it restores the original default
appearance, with Mac OS 9's Pewter desktop, and disables interface sounds.
**Silver Coat Dark** is the same desktop with a dark program-wide palette:
dark window chrome, menu bar, menus, panel faces, lists, text fields, controls
and desktop, with white text.

Presets are stored in **System Folder > Appearance > Theme Files**, normally
`~/.local/share/zacos9/appearance/Theme Files`. Each dropped theme keeps its
preset beside itself (`Theme Files/<name>/*.json`); presets from before live
in the root until the desktop files them over. A custom preset is a JSON file:

```json
{
  "version": 1,
  "name": "My Desktop",
  "settings": {
    "accent": "",
    "highlight": "FFCC66",
    "background": "pattern",
    "pattern": "",
    "sound-theme": "original",
    "font-family": ""
  }
}
```

Empty accent/pattern IDs mean the built-in defaults. `font-family` names the
program typeface, or is empty for the default; it must be installed when the
preset is applied. Background can be
`pattern` or `wallpaper`; wallpaper presets can supply `wallpaper` (a catalog
ID) and `wallpaper-mode` (`fit`, `fill`, `stretch`, `center`). Save Current
records the actual IDs, so user assets must remain available when a preset is
applied. Presets are settings combinations; user themes (below) add the window
and menu chrome palette. Full classic Mac appearance skin resources are
explicitly reported as unsupported; no executable resources are loaded or run.

## Mac OS 9 themes

ZacOS never ships Apple's artwork, but the **Theme Installer**
(`zacos9-themeinstaller`) builds a theme from your own Mac OS 9 install. It
reads the Appearance theme's resource fork and produces a **theme bundle** in
`~/.config/zacos9/themes/<name>`:

- `theme.conf` — the accent, highlight, desktop pattern and the window-chrome
  colours (`title-base`, `title-stripe-light`, `title-stripe-dark`,
  `frame-light`, `frame-dark`, `frame-border`, `frame-face`), each an RRGGBB
  hex value. The chrome colours come from the file's own gray colour table
  when it has a real one (Apple themes do); Kaleidoscope schemes store no
  flat chrome colours — their bars are composed artwork, which ZacOS does
  not skin — so theirs are approximated from the scheme's own desktop
  pattern tile (lightened for readability), distinct per theme. Pass
  `--title-base` and friends (or `--accent`/`--highlight`/`--pattern`) to set
  them by hand instead. Themes with lined-up window art (see below) also
  get `bar-middle`, `bar-middle-inactive` and `button-<name>[-pressed]`
  keys naming their `chrome/` tiles; the compositor tiles those over the
  flat colours. The extractor also decodes the theme's `scen` collection (a
  flattened Appearance Manager collection) and writes its font and behaviour
  settings: `system-font`, `small-system-font`, `views-font`,
  `views-font-size`, `double-click-collapse`, `smooth-fonts`,
  `smooth-font-min-size`, `desktop-picture`, `pattern-name`,
  `highlight-name`, `variant`, `scroll-bar-arrows` (single or
  double-lower-right) and `scroll-bar-thumb` (normal or proportional). The raw `scen` resources are kept under
  `theme/` for later decoding of scroll-bar geometry.
- `menu-icon.png` — 20×15, replaces the Zac menu icon: Mac OS 9's Apple
  menu icon when the user's System Resources or System file supplied one,
  else the theme file's own icon.
- `apple-menu.png` — 16×16, the menu-bar Apple icon (`ics` id -16386),
  decoded when the user's own Mac OS 9 System Folder is present
  (single-file mode reads it from System Resources or the System file
  above the theme file, else `~/Classic`); kept separate so a theme can
  use it explicitly. The menubar shows it centred in the logo slot while
  the theme is active, falling back to `menu-icon.png`.
- `file-icon.png` — 32x32, the theme file's own Finder icon (family 1024)
  where it has one; the Sniffer stamps it onto the dropped file.
- `index.theme` and `cursors/` — the pointers as Xcursor themes, each
  inheriting the rest from ZacOS9. The arrow family (`default`,
  `copy`, `alias`, `context-menu`) comes from the theme file's colour cursors
  (`crsr` 128-131). The busy, resize, move, pointing and grabbing hands,
  crosshair, progress and not-allowed pointers come from the System file
  (`--system`, or `~/Classic/System/System` in the Theme Installer), written
  at 1x, 2x and 3x into a set named after the bundle folder. The decoded
  `cursors/<name>-16.png` tiles plus `cursors/cursors.json` (hot spots
  included) also build a `cursors/Macintosh/` set — the same pointers with
  hand-placed art (like the ROM-only arrow) folded in — which the compositor
  prefers while the theme is active. The compositor reads the bundle at
  start-up, so changes apply the next time the desktop starts.
- `boot/happy-zac-1x..6x.png`, `boot/zacos-logo-1x..6x.png` and
  `boot/zacos-wordmark-1x..6x.png` — optional hand-placed overrides for the
  boot logo, the dog in the startup panel and its wordmark. Happy Zac is
  32 px square times N; the dog 72 px square times N; the wordmark 156 x 44
  times N. The extractor writes none: the theme file's own icon is its
  Finder icon, not startup art. When a Mac OS 9 theme is active without
  them, the built-in artwork stays. An override at another size is scaled
  to fit.
- `wallpapers/desktop-wallpaper.jpg|.png` — the desktop picture the theme names
  (`scen` `dpnm`), found under `Appearance/Desktop Pictures` in your Mac OS 9
  System Folder (a JPEG data fork is copied as-is, otherwise the `.rsrc`
  companion's PICT is decoded). The theme file's own PICTs are its credit
  splash (id 128) and the Appearance panel's preview thumbnails (the `scen`
  `epic` ids), never wallpapers, so they are skipped. Only screen-sized
  PICTs (128 px or more on each side) become wallpapers; smaller
  icon-sized pictures are left out. The installer accepts PNG, JPEG, GIF,
  TIFF and BMP pictures and converts them to PNG, because the desktop
  loads wallpapers as PNG.
- `patterns/desktop-pattern.png` — the desktop pattern, stored inside the
  `scen` collection (`patt` tag), plus the monochrome `PAT` tiles as
  `pattern-N.png`. The theme file's colour `ppat` resources are scroll-bar,
  window-border and button skins as well as Kaleidoscope tiles, so both
  `colour-pattern-N.png` files and numbered `pattern-N.png` tiles are kept;
  the installer only files the desktop pattern and the mono tiles as desktop
  art.
- `fonts/views.pfont` and `fonts/system.pfont` — the theme's fonts from your
  Mac OS 9 System file and Fonts folder: the views font at the theme's views
  size, and the system font at 12 points. A family's bitmap strike is used
  when it has one for that size (NFNT); otherwise its TrueType font is
  rasterised at that size (Charcoal, for example). Bitmap strikes keep their
  offset/width-table advances and side bearings (the table's offset plus the
  strike's kernMax, which is often negative), including the space width.
  Alongside them, `fonts/*.ttf` holds the decoded TrueType faces and
  `fonts/theme-*.pfont` the window-chrome bitmaps rasterized from them: the
  theme's system font at text sizes (`theme-system-12/15/18/21`, covering 1x
  and the fractional scales) and its views font at list sizes
  (`theme-views-11/14/17/19`). While the theme is active the menus, titles
  and lists use these instead of ZacOS's own bitmaps; faces or sizes the
  theme lacks fall back per glyph, so partial coverage stays readable.
  ZacOS loads them at 1x and keeps its own fonts at 1.25x, 1.5x and 1.75x.
  Families not on your Mac (Tecton, Osaka...) keep ZacOS's fonts. TrueType
  glyphs are rasterised without Mac hinting, one bit per pixel.
- `chrome/*.png` — the window-frame skins, from the theme's named frame
  patterns (`document window top/bottom/left/right`, `Modal Top/...`,
  `document window tab center`, each with an `inactive` variant where the
  theme ships one). The compositor tiles them over title bars and borders.
  The root menu bar's own fill is written separately as `menu-bar-image`
  from its layout; a dark fill also records a dark `menu-bar` face so the
  bar titles pick white ink. The pull-down menu face comes from `layo` 257's
  own frame brush — a tiled pattern saved as `menu-background.png` or a flat
  `menu-background` colour; the selected item uses the `menu-highlight`
  skin. A ppat named `menu background` is the menu-bar skin and is not
  tiled into pull-down menus, which produced horizontal bands. A frame's
  left rail is saved as
  `document-left` with `frame-left`, alongside the right and bottom rails.
  A rail's fully transparent outer margin (the window's shadow: iBook's
  left strip has one clear column, its right four) is trimmed, and the
  margin shrinks to the ink, so the rail's black outline meets the title
  bar's corner on the window edge instead of stepping inside it. The
  compositor applies the same trimming to rails and bar caps at draw time,
  so older bundles line up without a re-import.
  Scrollbars tile the `scroll-track-*`
  and three-part `scroll-thumb-*` skins (caps with the stretch between,
  stretch alone when short); a theme's own `scroll-arrow-*` art is used
  when its arrow boxes match, else the arrows stay procedural.
  Push buttons render the full `frme` frame its `layo` 500 layout names for
  each state, tiling each brush at its own pattern scale so gradients keep
  their pattern; themes without one fall back to named `pxm#` 9-slice tiles
  or the tiled `button` face inside their rounded border
  (`-inactive`/`-pressed` variants when the theme ships them). The
  determinate progress fill uses `progress-fill`. Kaleidoscope themes add
  their own set beside it, decoded from the frame layout: `bar-middle`
  (`bar-left`, `bar-right`, `-inactive` variants) tiles the title bar
  stretched edge to edge. Appearance layouts that split a titled bar into a
  left field, title placard and right field also write `bar-span` and
  `bar-title`; the compositor preserves that three-part composition. The
  title ink comes from the theme's `clr#` title colour when present.
  `button-close/zoom/grow` (plus `-pressed` variants) draw over the
  title-box slots, leaving hit-testing and geometry untouched. Movable-modal dialogs get their own set from the frame layout's
  dialog records (`layo` 134/135). Themes whose buttons ride with the title
  group instead get a two-row bar with a full-width blue band
  (`bar-span`/`bar-span-inactive`). A scheme that uses the older `wnd#`
  window recipes instead of `layo` gets an approximation: the document
  chrome `cicn`'s title band supplies a cap/fill/cap bar, and the recipe's
  rectangle list supplies the close, zoom and collapse art. Schemes whose
  widgets sit mid-bar keep flat chrome rather than guess a composition.
  Kaleidoscope scrollbars are read from the scheme's own track and thumb
  `cicn`s, including K2 schemes; the track's ends become arrow skins and
  the thumb's caps keep the scheme's own length.
  Each tile ships as a PNG (for the
  catalog sheets) and a flat `.argb` dump (u32le width and height, then
  straight RGBA) that the compositor reads directly. Close/zoom/collapse
  boxes, title text and hit-testing stay ZacOS's. Missing files fall back
  to the Platinum drawing. Every title-bar tile (left, middle, right;
  document and dialog, active and inactive) is written at the desktop's
  22 px title row, starting at its first inked row, so a 19 or 23 px
  source is padded or cropped instead of resampled at draw time. A cap
  whose `layo` item extends above the window (Drawing Board's pencil
  marks sit five and ten rows above the bar) has those rows cropped
  using the item's resolved top, so the bar starts on the title row and
  its widget rectangles line up. A middle that
  is a tiled pattern running past the bar into the body is cropped to
  the height of the frame layout's `pxm#` caps. A cap's fully transparent
  columns are trimmed on the side that meets the window edge, so padding
  in the resource does not leave the bar narrower than the frame. Title-bar
  pieces are selected by the layout's title-group bit and, when the theme
  names them, their left/right/middle names, not by record order: Gizmo
  puts its frame and grow-box records first, and Aqua's
  `DocWinTopTabRight` is the right cap, never the middle. A named corner
  outside the title group (`DocWinTopLeft`) is still the left cap. The fill
  is the widest full-height record, so a short top band cannot stand in for
  the bar. A short tiled pattern is repeated to the 22 px row instead of
  stretched, keeping its pinstripe pitch. RTL and tab variants are
  ignored; named left and right frame strips become the document edge
  skins, and a named bottom-corner group supplies the bottom edge. Hi-Tech's
  `Document Window Corners` picture is split into its two caps and the
  middle tile, so its corner is not repeated along the edge. The
  extractor writes the active rails; an inactive window reuses that art
  unless the bundle names its own `document-…-inactive` skin. The
  bottom-right grow box comes from `pxm#` 450 (`GrowBoxRight`) or, for
  small-window themes such as System 7, 458 (`SmallGrowBoxRight`), with
  its inactive layer when the resource has one.
  Appearance themes also carry control layouts (`layo` 500 push button,
  510 checkbox, 515 radio, 520 progress). Push buttons use the theme's
  `frme` frame when it has one, otherwise its named `pxm#` 9-slice
  ("Button TL/TR/BL/BR/Top/Bottom/Left/Right") plus the `plut` centre;
  checkbox/radio marks and the progress fill become `checkbox-*.png`,
  `radio-*.png` and `progress-fill.png`. Labels and the remaining widget
  metrics stay ZacOS's.
  Scrollbars use `layo` 400/405. The track can be a `fram` record (an
  `frme` whose base brush is a ppat; Aqua's pinstripe bands) or a `plut`
  fill, with its flat disabled variant. Thumb parts are matched by name
  (`HThumbLeft`/`HThumbRight`/`HThumbStretch`,
  `VThumbTop`/`VThumbBottom`/`VThumbStretch`) and fall back to pxm# 500-503
  plus a plut middle. The theme's `scroll-bar-arrows` and
  `scroll-bar-thumb` settings choose single vs lower-right arrows and
  normal vs proportional thumbs. `scroll-arrow-dec`/`scroll-arrow-inc`
  record the theme's arrow-box sizes so painting and hit-testing share
  them. Thumb art narrower than the 16 px bar is centred rather than
  stretched, and unequal end caps keep their own lengths. Smaller `layo`
  410/415 variants are not used by ZacOS's 16 px bars.
- `chrome/layouts.txt` and `chrome/layout/*.png` — the theme's own window
  layouts (`layo` 128/129 document active/inactive and 134/135 movable-modal
  active/inactive), decoded into a small manifest with the coordinate table,
  frame margins, title metrics and the selected draw items in z-order (flat
  colours, tiled `ppat` patterns, `pxm#` layers), plus the close, zoom,
  collapse and grow box rectangles. The compositor draws document and
  movable-modal frames and title bars from it: theme frame margins and
  overhangs, transparent gaps, tiled patterns and clipped/transparent art,
  and the title group's placard widening and rising by the title font height
  (Gizmo's 16 px title row with its 8 px comb overhang is one result). Boxes
  and drag regions are hit-tested from the same rectangles. Bundles without
  this file keep the chrome skins above.
- `sounds/` — alert sounds. `system-sound-N.wav` are the System file's own
  `snd` resources, decoded from sampled sounds only; synthesized and compressed
  sounds are skipped. Theme-file `snd`s that have no interface event identity
  sit beside them. The installer never picks a `system-` sound as the theme's
  default alert.
- `soundset/` — the theme's own interface sounds, as a Sound Sets folder:
  `theme.json` names the events and one WAV holds each sample. A
  Kaleidoscope scheme's WindowShade pair (`snd` -14336/-14335) becomes
  `window-collapse` and `window-expand`; a theme carrying `sdid`/`snd#`
  metadata keeps every event those name. The installer copies this folder
  into `Sound Sets/<name> Sounds` and leaves those sounds out of the alert
  list, so a theme's set appears once, in Sound Sets. Theme `snd`s without
  an event identity stay in `sounds/` as alert sounds.
- `icons/<kind>-32.png` and `icons/<kind>-16.png` — the desktop's icons,
  decoded at both sizes through one resolver: the theme's icon suite
  (`icns`) first, then the colour family (`icl8`/`ics8`), then 4-bit,
  each with its 1-bit mask; the Apple menu icon uses the same order. A
  theme file's own art wins where it supplies a family (Kaleidoscope
  schemes draw against the palette they display through), and the
  System Folder's **System Resources** file supplies the icon suites
  Mac OS 9 actually draws; the System and Finder files fill the kinds it
  lacks: folder, the System Folder, trash empty and full, document, hard
  disk, network disk, disk image and the caution sign. The desktop's
  hard disk is System Resources' `-3995` icon suite (the drive Mac OS 9
  draws), not the System file's flat generic disk; a theme's own
  hard-disk art still wins. An older copy without System Resources
  falls back to the Finder's `29010` desktop drive, then to the flat
  generic icon. When Apple Platinum is built and neither the System
  Folder nor Old Dog's startup disk supplies System Resources, it says
  so, keeps the Finder fallback, and offers to open Startup Disk so the
  complete System Folder can be chosen before rebuilding. The Sniffer
  and the alert box use them while the theme is active; every other icon
  keeps ZacOS's own art. Custom folders
  (System Folder, Applications, Home, Control Panels and the System
  Folder's emblem folders) keep
  their built-in center symbols, drawn over the theme's folder shape.
  8-bit and 4-bit Mac icons index the standard 256- and 16-colour system
  tables, which survive in no resource fork; the extractor generates the
  same tables as `shell/files/macicons.cpp` rather than reading the
  nearby `clut` resources, whose colours belong to the theme's chrome
  (reading an icon through one turns the Apple menu's stripes olive and
  the hard disk blank). The raw resources stay under `icons/`
  (`<type>_<id>.bin`) for reference.
- `cursors/<name>-16.png` and `cursors/cursors.json` — the pointer
  shapes decoded from the user's own System and Finder files (I-beam,
  crosshair, move, watch, two hands), 16x16 with hot spots recorded in
  the JSON (see the `cursors/` Xcursor sets above for how they are used).
  Hand-placed files (`arrow-16.png` plus a `cursors.json` entry) are picked
  up on the next import, which regenerates the theme without dropping them.
- `wallpapers/`, `patterns/` and `sounds/` — decoded desktop pictures, pattern
  tiles and alert sounds, copied into the Appearance folders when the theme is
  installed. Only screen-sized PICTs (128 px or more on each side) become
  wallpapers; smaller icon-sized pictures are left out.

The extractor (`tools/extract-macos9-theme.py`) decodes the classic icon,
PICT, pattern and sound resources (`macpict.py`, `macpat.py`, `macsnd.py`); `--list-cluts` prints the colour tables and
`--auto-colours` (or `--accent`/`--highlight`/`--pattern`) set the chrome
colours. Window metrics that the layout supplies (document
frame-left/right/bottom, title-bar control size and black rails,
scrollbar state) are applied from the theme; other geometry stays
ZacOS's. A frame rail may be a `pxm#` picture (iBook's 14 px bottom) or
a `plut`/`ppat` strip; both become the window edge skin.

To install: put your Mac OS 9 System Folder in `~/Classic` (Old Dog), pick the
look in Mac OS 9's Appearance control panel, then copy the theme file out of
Mac OS 9 (Appearance ▸ Theme Files to your home folder, which materialises its
resource fork) and drop it into System Folder > Appearance > Theme Files in the
Sniffer. The desktop files it into its own folder (Theme Files/<name>/ holds
the dropped file, its resource fork and the generated preset), builds the
theme from it and applies it. Dropping another copy of an installed theme does
nothing; a changed file imports again. (The import runs `zacos9-themeinstaller`
behind the scenes; its `--file` batch mode does the same from a terminal.)
There is no menu entry for a theme file: dropping it is the way in.

**Apple Platinum is not a theme file.** It is the appearance built into Mac
OS 9, and the `Apple Platinum` file in `Appearance/Theme Files` is a stub with
no artwork. The Theme Installer says so instead of importing it; ZacOS's
Silver Coat is its recreation, and its Pewter desktop is the Mac OS 9 default.
A third-party Appearance theme or Kaleidoscope scheme (Hi-Tech, Gizmo, DSG)
has artwork of its own and imports normally.

**Building Apple Platinum from your System Folder.** Appearance ▸ Themes ▸
**Apple Platinum…** (or `zacos9-themeinstaller --platinum`) builds a theme
named Apple Platinum from the System Folder: Silver Coat's built-in Platinum
chrome and the Pewter desktop, with the user's own Apple menu icon, desktop
icons, pointers, alert sounds and fonts. It reads the **resource** forks of
System Resources, System and Finder (`.rsrc/System Resources`,
`.rsrc/System`, `.rsrc/Finder`, not the data forks a Netatalk/Old Dog copy
also has), copying them out of Old Dog's disk image when the folder's forks
are missing. The Mac OS 9 system font (Charcoal)
becomes the program font, and the interface's `.pfont`s come from it too;
log out and back in to give the menu bar and open programs the new fonts.
Nothing from Apple ships: the theme is built on the user's own machine from
their own System Folder.

**Resource forks.** Old Dog is only needed for the parts that live in resource
forks: the theme's own artwork, and the System Folder's Apple menu and
standard desktop icons (System Resources), desktop pictures, sounds and
fonts. A theme file whose resource fork survived
(a `.rsrc` or AppleDouble `._` companion, or a theme dropped from the Mac disk
image) imports without Old Dog. A plain `cp -r` to an ext4 disk drops the
fork, leaving only the data fork; the installer then says the file has no Mac
OS 9 artwork, and the System Folder's extras are left out.

The Theme Installer finds the System Folder at `~/Classic/System Folder`
(where Old Dog keeps it), at `~/System Folder` (where a copy dragged onto
Old Dog's Unix volume lands) or at `$ZACOS9_CLASSIC_DIR/System Folder`. It
also accepts `~/Classic/System` and a `System` or `._System` file directly
in `~/Classic`, and reads a copy whose fork is kept as `System/rsrc` by Old
Dog's Unix volume. It reads the Apple menu icon, the busy pointers, the
alert sounds, the desktop pictures and the fonts from it; without one, the
theme still installs but keeps ZacOS's Apple, pointers, sounds and fonts,
and takes no desktop picture. When an older install keeps the bare System
file in `~/Classic/System`, the Fonts, Desktop Pictures and Sound Sets are
still taken from the full `~/Classic/System Folder`, so the theme gets its
views font and scaled window fonts rather than only the System file's
built-in strikes. If Pillow is not installed, the TrueType-derived
`theme-*.pfont` files are skipped (the bitmap `views.pfont`/`system.pfont`
and the installed `.ttf` faces still work) instead of failing the import.
It also copies every sound set from
`Appearance/Sound Sets` (or `Appearance add-ons/Sound Sets`) into Sound
Themes, taking the set's resource fork from a `.rsrc/NAME` companion,
`NAME/rsrc` or an AppleDouble `._` file so its sounds survive the copy.
When the theme names one of those sets (`scen` `sndt`), that set is selected
with the theme; otherwise the theme's own `soundset/` folder is offered in
Sound Sets without replacing the current set.

When there is none, the installer copies it out of Old Dog's startup disk.
It reads the disk image directly (`tools/mac-hfs.py`) and keeps every file's
resource fork as its `.rsrc` companion; the kernel's HFS driver exposes only
data forks, so a mounted copy would lose the System file's Apple menu icon
and its standard folder, disk, Trash and document icons. If the image is not
one the small reader handles, it falls back to mounting
the disk read-only (`zacos9-mac-disks`, which may ask for an administrator's
password) and copies the data forks it can. The desktop's automatic drop
import and `zacos9-themeinstaller --file` batch mode do this without a
question, so a theme dropped on any computer with Old Dog's disk gets the
same Apple menu icon, desktop pictures, sounds and fonts as one installed
from the window. `zacos9-themeinstaller --copy-system-folder` copies it
alone from a terminal. Old Dog must not be running from that disk while it
is copied. Finder metadata (type and creator) is not carried over: the copy
is for ZacOS to read, not to start up from.

A theme whose sound set, program font, desktop picture or alert sound
cannot be found still applies: that one choice is left out and the
Appearance panel says what was missing. A theme is never unselectable
because one of its optional pieces did not import.

A bundle records the extractor that built it, so when a ZacOS
update learns to decode more, the Appearance panel rebuilds the bundles
from the copies in Theme Files rather than leaving the old, partial ones.
A rebuild only replaces the installed bundle's art; it does not make that
theme current, so opening Appearance after an update cannot cycle the
desktop through every installed theme or change the user's selection.
The dropped file wears the theme's own Finder icon (its mini window art) where
one exists, and the folder it is filed into wears the same icon. A theme
without a Finder icon gives its folder the theme's folder art, then its Apple
menu icon, so it is never a plain folder; existing theme folders are repaired
when Appearance opens. The menu icon,
boot art and colours change at the next menu-bar rebuild and boot. Decoded TrueType faces install to `~/.local/share/fonts/zacos9/` (registered
with fontconfig); the preset's `font-family` (the theme's system font, else its
views font) becomes the programs' typeface, selectable any time under
Appearance > Fonts, which lists every family the session's fontconfig offers.
The desktop chrome (menus, titles, lists) uses
the `theme-*.pfont` bitmaps rasterized from those same faces.

## Theme Editor

**Silver Coat Dark** is built in: its chrome colours and
`program-palette=dark` live in `share/zacos9/themes/Silver Coat Dark`, so it
needs no preset file and cannot be deleted; **Edit Theme…** makes a linked copy
like any imported theme.

Appearance ▸ Themes has **New Theme…** and **Edit Theme…**. The Theme Editor
edits the whole look in one window: the window title and frame colours, the
menu bar and pull-down menu colours, accent and highlight, desktop pattern or
picture and its placement, sound set and alert sound, and the program font.
Its preview shows a menu bar, an open menu and a window in the chosen colours.
**Light Palette** and **Dark Palette** start the chrome from a complete set of
colours; **Dark Palette** also turns on the dark program palette, so panels,
lists, fields and controls follow. Every colour can then be changed with the
standard colour picker.
**Duplicate…** saves the current settings as a new theme and leaves the one
you opened as it is. **Artwork…** opens the per-slot decoration editor:
each title-bar tile, button, frame edge, pop-up tab and menu skin can be
**Inherited** from the imported theme, left **Platinum** (the flat palette),
or replaced with your own image. Undo and Redo work in both windows.
Imported artwork is only a starting point; nothing in the import is changed.

The Artwork window lists the themeable parts by group: title bar (active,
inactive, document and dialog, including the Aqua span), buttons (normal and
pressed), window and dialog frame edges, the pop-up tab, and the menu
background and selected-item skin. **Choose Image…** accepts PNG, JPEG, BMP,
GIF and TIFF; title-bar tiles must be at most 2048 × 256, buttons at most
64 × 64 (larger button art is scaled into the 13 px box), and frame or menu
skins at most 4096 pixels a side and about four megapixels. Choosing an Aqua
span picture switches the title cluster to the left, as those themes do. The
image is copied into the theme's own `chrome/` folder when the theme is saved,
so a duplicated theme carries its artwork. The main editor's preview shows
title-bar, button, menu-bar and menu artwork; the Artwork window previews each
frame edge and skin on its own. **All Imported** resets every part to the
import's artwork where it exists (Platinum elsewhere); **All Platinum** clears
the whole set. Title-bar tiles are stored as `.argb` (width, height, then
straight RGBA); frame and menu skins are PNGs.

Per-slot states are stored in `theme.conf`:

- no key — for frame and menu skins, the conventional bundle file (or the
  inherited bundle's); otherwise Platinum paint. A title-bar or button tile
  has no conventional file, so no key means Platinum.
- `key=off` — Platinum paint, even when the inherited bundle has a file
- `key=chrome/custom-<part>.argb|.png` — the theme's own copy

Title-bar and button tiles are the keyed `.argb` tiles (`bar-*`, `button-*`);
frame and menu skins use `document-*`, `modal-*`, `popup-tab`,
`menu-bar-image`, `menu-background-image` and `menu-highlight-image`.
Control faces and scroll-bar skins that an import supplies to the toolkit are
not part of this window; they keep following the imported bundle.

**Editing an imported theme never changes the import.** Saving makes a linked
copy: a user bundle that names the imported one with `inherits=` and takes its
icons, window-chrome artwork, pointers and fonts from it, while overriding the
colours and appearance settings. The import's own folder and preset stay
exactly as they were, so a later reimport or a ZacOS update cannot erase the
edit. Editing a linked copy again updates that copy in place. **Delete Theme…**
removes only themes the editor made; imported themes are kept.

A user theme is a bundle in `~/.config/zacos9/themes/<name>` and a preset in
`System Folder > Appearance > Theme Files` (a new theme's is
`Theme Files/<name>/theme.json`; a preset made with **Save Theme…** is
updated where it is). The bundle's `theme.conf` records `user-theme=1` and,
for a linked copy, `inherits=<imported theme>`. A new theme's chrome starts
from these keys (all `RRGGBB`):

```ini
name=My Dark Theme
user-theme=1
program-palette=dark
title-base=3A3A3A
title-stripe-light=555555
title-stripe-dark=242424
title-text=FFFFFF
title-text-inactive=C8C8C8
frame-face=2E2E2E
frame-face-inactive=3A3A3A
frame-light=555555
frame-dark=141414
frame-border=000000
frame-border-inactive=3A3A3A
menu-bar=333333
menu-bar-text=FFFFFF
menu-bar-text-dimmed=A8A8A8
menu-bar-text-selected=FFFFFF
menu-bar-light=4A4A4A
menu-bar-shadow=1A1A1A
menu-bar-border=000000
menu-background=2A2A2A
menu-text=FFFFFF
menu-text-dimmed=999999
menu-text-selected=FFFFFF
menu-border=000000
menu-light=444444
menu-shadow=151515
menu-separator=666666
menu-separator-light=3A3A3A
```

A dark theme changes the window frames, title bars, menu bar, pull-down menus
and desktop. Its `program-palette=dark` key also darkens program contents:
panel faces, list and text-field backgrounds, buttons, checkboxes, radio
buttons, tabs and scroll bars, and draws their text in white (black on a
light coloured block or selection, where white would not read). Icons,
previews and imported theme artwork keep their own colours. Without the key,
programs stay Platinum, as classic Mac OS appearance themes did. **Silver
Coat Dark** and the Theme Editor's **Dark Palette** set
`program-palette=dark`. Title text, menu-bar text and menu text
may be omitted: the compositor and menu bar then pick black or white from the
background they sit on, so an imported dark scheme stays readable without a
text colour of its own. Inactive frames follow the active frame colours unless
`frame-face-inactive` / `frame-border-inactive` name their own.

The editor validates every colour, name and chosen image, writes the bundle
and preset with atomic replacement, and won't overwrite a duplicate name or an
imported theme's preset. A save applies the theme at once; Cancel discards,
asking first when anything was changed. Like presets, user themes are settings
and artwork only: no executable resources are loaded or run.

**Save Theme…** still saves the current settings as a preset without changing
its chrome; editing that preset later turns it into a full user theme.

## Sound sets

**Sound Sets** chooses None, the original ZacOS sounds, or a custom set.
**Interface Volume** is separate from Alert Volume. **Preview** plays the set's window-open sound
(or its menu sound), not its button-click, so a set of clicks does not
preview as a click. Sounds play through the system's default output and its
mute state. The existing alert-sound choice and volume-adjustment feedback are
unchanged. ZacOS control buttons, checkboxes, menu commands, Sniffer windows and
Trash operations emit discrete events; third-party application controls are
not intercepted. Closely spaced events are rate-limited.
Only one interface event plays at a time, preventing long custom sounds from
overlapping. Explicit previews and alerts remain independent.
Window collapse and expansion have distinct events, including title-bar
double-click and the collapse button. Window movement starts a repeating
`window-drag` sample on the first actual movement, not merely a title-bar click.
Releasing the grab stops it and optionally plays `window-drag-end`; Escape,
window closure, fullscreen transitions and session shutdown cancel it without
an end sound. These compositor events also work for other applications' windows.

Place user-created or freely licensed sets in **System Folder > Appearance >
Sound Sets**, normally `~/.local/share/zacos9/appearance/Sound Sets`.
For a WAV set, create a subfolder containing `theme.json` and the referenced
files:

```json
{
  "version": 1,
  "name": "My Sound Set",
  "events": {
    "button-click": "click.wav",
    "checkbox-toggle": "toggle.wav",
    "menu-open": "open.wav",
    "menu-command": "choose.wav",
    "window-open": "window.wav",
    "window-close": "close.wav",
    "window-collapse": "collapse.wav",
    "window-expand": "expand.wav",
    "window-drag": "drag.wav",
    "window-drag-end": "drop.wav",
    "trash-move": "trash.wav",
    "trash-empty": "empty.wav",
    "startup": "startup.wav",
    "shutdown": "shutdown.wav"
  }
}
```

Files are PCM WAV audio; missing events stay silent. Relative paths must stay
inside the set; symbolic links and unsafe paths are rejected. Catalog discovery
checks for additions, replacements and removals every two seconds. Imported
audio is cached under the user's XDG cache directory; source files are unchanged.
The optional `startup` and `shutdown` events play when the desktop starts and
when the user logs out after applications close.
Missing selected sets become silent while retaining their selection ID.
Malformed or unsupported sets report an error in Appearance and the session log.

Classic resource-fork sound sets can also be placed in Sound Sets. Preserve
their resource forks, including companion `._` AppleDouble files produced by
StuffIt extraction. Supported PCM resources are decoded to cached WAVs;
unsupported encodings are reported, not played as noise. No Apple sounds or
third-party archive artwork is bundled.
The Theme Installer brings the sets from your Mac OS 9 System Folder's
`Appearance/Sound Sets` across this way, and a Kaleidoscope scheme's own
WindowShade sounds arrive as a `<scheme> Sounds` set. A set that an
Appearance theme names is selected with that theme. A scheme's set is
offered in **Sound Sets** without being selected, because its two
WindowShade events would otherwise silence the current set's menus,
windows and controls; choose it there when you want it.
Sniffer preserves an individual classic file's hidden AppleDouble companion
when it is moved or copied, including renamed duplicates.
You can also copy the extracted `Sounds` folder into Sound Sets: one level
of contained classic sets is scanned. Deeper nesting is reported rather than
recursively traversed. Resource-only StuffIt entries receive visible empty
data files so they can be selected normally in Sniffer.

Classic discrete events supported are button press (`btnp`), checkbox press
(`chkp`), menu open (`mnuo`), menu selection (`mnus`), window open (`wopn`),
window close (`wcls`), collapse (`wcol`), expansion (`wexp`) and Trash flush
(`ftrs`). Window movement (`wmov`) imports the record's drag slot as
`window-drag`, which repeats throughout the grab, and its release slot as
`window-drag-end`. Classic sets keep these in later `snd#` slots and often
share them with other drag records, so a shared sound label does not block
them. Both `snd#` versions are read: the 20-byte version 0 used by older
sets such as DrawingBoard, and the 44-byte version 1 used by later ones.
These identifiers follow the public Carbon HIToolbox Appearance Manager
interface. Playback repeats the
complete decoded sample; the idle-drag variant, embedded loop regions and
random sound sequences are not supported.

Each imported sound is padded with a short silence at both ends: the
player starts and stops on every event, and a drag sound loops, so a
boundary on the audio itself is heard as a click or scratch. Samples may be 8- or 16-bit PCM, μ-law, IMA 4:1 or `twos`, at 1–96 kHz. MACE
is not decoded and is reported. Leading null sound commands are skipped, and
an empty sound resource silences its event without an error. There is no
verified classic mapping for `trash-move`; WAV themes can supply it explicitly.
The importer accepts up to 256 custom sets with a 256 MiB decoded-audio budget;
individual samples are limited to 30 seconds and 8 MiB. Limit violations are
reported explicitly.

## Tests

Tests use original WAVs and synthetic classic resources. They cover resource
parsing and sound event mapping, safe file handling, catalog changes, preset
validation, selection persistence, muted interface volume, preview and playback
argument routing. They also cover user themes: creating one, linked copies of
imports, inherited artwork and cursors, dark palettes, the dark program
palette and readable title ink, deletion rules, the themed menu bar and menus,
per-slot artwork states, and writing chosen images as ARGB tiles and PNG
skins. Sound-set coverage includes
a System Folder set keeping its `.rsrc` fork, a Kaleidoscope scheme's
WindowShade pair becoming a selectable set, and a theme's own `sdid` sounds
being written as a Sound Sets folder. Chrome tests cover a
`wnd#` scheme's title band and widgets, the fixed 22 px bar height, the
`layo` frame/dialog/button layouts, the resolved top of title-bar
caps that carry decoration above the window, and the button, checkbox,
radio, progress and scrollbar faces. The user-supplied
compatibility archive is ignored by Git and excluded from package builds.
