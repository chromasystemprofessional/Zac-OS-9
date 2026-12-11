# Font Case

Font Case is the reader for the fonts on a Mac font disc, such as
Adobe's Font Folio. It shows the disc's families and styles, previews them,
and installs the ones you want into your Fonts folder; it can also drag
them out to the desktop or straight onto **System Folder ▸ Fonts**.

The disc appears in the Application menu as **Font Case**
(`zacos9-fontcase`). On opening it chooses the first data disc in a
drive; **Fonts on:** lists every mounted volume, every optical drive, and
**Choose Disk Image…** for a `.dmg`, `.iso`, `.toast` or `.hfs` file.
Dropping a disc image or a mounted volume on the window opens it too.

When a disc or mounted image that looks like a font collection appears, the
desktop asks whether to open Font Case (Sniffer ▸ Preferences ▸ General ▸
Media controls the prompt, as it does audio and video AutoPlay).

## Reading the disc's resource forks

A Mac font suitcase keeps its fonts in the resource fork, and the kernel's
HFS driver exposes data forks only: a mounted Font Folio disc looks like a
folder of empty files. Font Case does not read the mount. It reads the
block device (or image) directly with `tools/mac-fonts.py` and gets both
forks.

- **Type 1** families are stored as `POST` resources: 2-byte segment tags
  (`0x0100` ASCII, `0x0200` binary, `0x0500` end) with no lengths. The
  reader joins the ASCII dictionary, binary `eexec` program and trailer
  into an ordinary PFB, which Fontconfig and FreeType read, and which
  installs as a `.pfb`. Families, styles and full names come from the
  font program's clear-text dictionary, confirmed with `fc-scan` when it
  is installed.
- **OpenType/TrueType** `sfnt` resources become `.ttf`/`.otf` files, with
  Apple's AAT layout tables removed by `tools/macfont.py` as the Theme
  Installer already does.
- **Bitmap-only** Mac suits (`FOND`/`NFNT`, which is how the Mac OS 9
  system fonts are stored) are counted and reported, but they have no
  outlines to install.
- A **plain folder** of `.ttf`/`.otf`/`.ttc`/`.pfb` files (a Windows
  folder on a hybrid disc, or a folder on this computer) is read with
  Fontconfig instead.

The catalog's B-tree is scanned leaf by leaf rather than followed from
its first leaf, so a scratch or a bad sector that breaks the leaf chain
does not hide the rest of the disc. A bad sector in the font data is
skipped, and the fonts that could not be read are named in the window.

## The cache

The first read copies the installable faces into
`~/.cache/zacos9/font-case/<key>/fonts/` and writes
`manifest.json` beside them. The key includes the image's path, size and
time, or the device and volume name, so opening the same disc again is
immediate; **Refresh** reads it again. Nothing is copied into the Fonts
folder until you ask for it.

## Previewing and installing

- The **Families** list selects a family; **Styles** its faces. The
  **Preview** draws the sample text (editable in **Sample:**) in the
  selected face at 18 px.
- **Install Style** copies one face; **Install Family** copies every
  style of the family. A face already installed byte for byte is left
  alone; a different font with the same file name is installed beside it
  as `-2`, never over it.
- Dragging from either list carries the cached files as ordinary file
  URLs. Dropping them on **System Folder ▸ Fonts** (or any folder)
  copies them; dropping them on the Fonts folder installs them.
- Installed files go to the user Fonts folder
  (`~/.local/share/fonts`, `userFontsPath()` in `shell/files/fonts.cpp`),
  then `fc-cache` runs in the background and the open Fonts window
  reloads.

## Limits

- Type 1 fonts are visible to programs that use Fontconfig and FreeType.
  A program that accepts only TrueType/OpenType will not list them.
- Bitmap-only Mac suits are shown as a count, not as installable faces;
  they remain usable in Classic through Old Dog.
- A Mac Type 1 font has no AFM file here; FreeType takes the metrics from
  the font program itself. Programs that insist on a separate AFM (some
  PostScript printers' spoolers) are not covered.
- Font Case only reads. Put Away, Unmount Disk and the drive's own
  eject button handle the disc.

## Code and tests

| Part | Where |
|---|---|
| The window, previews, install and drag | `shell/fontcase/` |
| Reading an HFS/HFS+ disc, POST → PFB, sfnt | `tools/mac-fonts.py` (uses `tools/mac-hfs.py` and `tools/macfont.py`) |
| Fonts folder, Fontconfig, install rules | `shell/files/fonts.cpp` |
| Disk volumes and their device paths | `shell/files/localvolumes.cpp` |

Tests: `mac-fonts` (`tests/tools/test_mac_fonts.py`, with the synthetic
HFS image in `tests/tools/hfs_fixture.py`) and `font-case-model`
(`tests/fontcase/test_catalog.cpp`).
