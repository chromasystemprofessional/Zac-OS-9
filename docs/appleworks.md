# AppleWorks Workspace (LibreOffice)

This is the native AppleWorks-style workspace: a LibreOffice profile and a
Starting Points window that uses the user's own AppleWorks splash, document
icons and templates.  It is not the Classic AppleWorks in Old Dog.  Old Dog
keeps the real AppleWorks for classic-only features; this workspace is what
users work in on the Linux side.

## Final install path (per user)

| What | Path |
| --- | --- |
| Stable launcher | `~/.local/bin/appleworks` |
| Starting Points shell | `~/.local/libexec/zacos9/appleworks-starting-points.py` |
| LibreOffice profile | `~/.config/libreoffice-appleworks` |
| Extracted artwork | `~/.config/libreoffice-appleworks/.zacos9/art` |
| Starting Points templates | `~/.config/libreoffice-appleworks/.zacos9/templates` |
| Writer default template | `~/.config/libreoffice-appleworks/user/template/appleworks-writer.ott` |
| Mixed document template | `~/.config/libreoffice-appleworks/user/template/appleworks-document.odt` |
| Desktop entry | `~/.local/share/applications/appleworks-workspace.desktop` |
| Desktop icon | `~/.local/share/icons/appleworks.png` |

A distribution package should use:

| What | Path |
| --- | --- |
| Launcher | `/usr/lib/zacos9/appleworks/bin/appleworks` |
| Profile | `~/.config/libreoffice-appleworks` (per user) |
| Extractor and shell | `/usr/share/zacos9/tools/appleworks` |

## What it needs

- LibreOffice (`soffice`).
- Python 3 with GTK 3 (`python3-gi`) and Pillow (`python3-pil`).
- `unar` only when the source is an installer archive such as
  `AppleWorks_6.sit`.

The user's **installed** AppleWorks is not required.  The workspace reads the
application's resource fork; an extracted application folder in `~/Classic`
is enough.  The installer also accepts the installer archive, so a user who
only has `AppleWorks_6.sit` in `~/Classic` can still set it up without
installing AppleWorks in Old Dog.

AppleWorks 6 itself still needs CarbonLib 1.6.1 to launch in Old Dog on
Mac OS 9.0.4.  The workspace does not depend on that fix; it only needs the
application's artwork and templates.

## The first native subset

This is deliberately a defined subset, not a claim of AppleWorks parity.

In scope now:

- the AppleWorks Starting Points window and the user's own splash and icons;
- new Writer, Calc, Base, Draw and Impress documents from that window;
- Single Toolbar mode and the light Colibre icons in Writer, Calc, Impress
  and Draw;
- a Writer default template with Letter paper, one-inch margins and
  Helvetica 12;
- a mixed AppleWorks document with live Spreadsheet, Database (list),
  Drawing, Painting and Presentation frames;
- inserting and deleting those frames from **Tools > Frames**;
- opening AppleWorks/ClarisWorks `.cwk` documents through LibreOffice's
  import filter;
- the user's Starting Points templates;
- a `.cwk` desktop association and the Classic Applications setup offer.

Not yet:

- true Base-backed database frames (the current Database frame is a Calc
  list);
- AppleWorks' painting tools, database layouts and macros;
- full `.cwk` round-trip saving, including character styles, tables,
  pictures and frames;
- AppleWorks' exact menus, toolbars, dialogs and shortcuts.

A text-only `.cwk` writer was prototyped, but Classic AppleWorks 6 rejects
its output as damaged even when only the text bytes change.  LibreOffice
re-imports the same file, so the ClarisWorks importer is not a sufficient
acceptance test.  The command is not installed; full `.cwk` round-trip
saving remains open.  The unified document shell and the importer continue
separately.

## Bringing the artwork over from Old Dog

No Apple artwork is shipped with ZacOS.  The installer looks for AppleWorks in
this order:

1. `AW_SOURCE=/path/to/AppleWorks 6` (an extracted application folder, its
   resource fork, or an installer archive).
2. `~/Classic/AppleWorks 6`, `~/Classic/AppleWorks 5`, and the same names
   below `~/Classic/Applications`.
3. `~/Classic/AppleWorks_6.sit` or `~/Classic/AppleWorks(5.0.4).sit`, unpacked
   with `unar`.
4. The Macintosh HD image in Old Dog,
   `~/Classic/Macintosh HD (PPC).dsk`, read with `tools/mac-hfs.py`.

Run the installer:

```sh
tools/appleworks/install-appleworks.sh
```

or, from an installed system:

```sh
/usr/share/zacos9/tools/appleworks/install-appleworks.sh
```

It extracts:

- the Starting Points splash (`PICT 129`/`131`),
- the horizontal and vertical AppleWorks button bars (`PICT 191`/`192`),
- the word-processing, spreadsheet, painting and database artwork,
- the application and document icons,
- the Starting Points `.cwk` templates, when the source has them.

It never overwrites a LibreOffice profile the user has already tuned.

## The Starting Points window

The window is deliberately small and AppleWorks-shaped:

- the user's own AppleWorks splash,
- six document buttons: Word Processing, Spreadsheet, Database, Drawing,
  Painting and Presentation,
- **Open…** for AppleWorks/ClarisWorks and office documents,
- **Templates…** for the copied Starting Points templates,
- **Start Center** for LibreOffice's own recent-document list.

Each button starts LibreOffice with the workspace profile:

| AppleWorks | LibreOffice |
| --- | --- |
| Word Processing | Writer |
| Spreadsheet | Calc |
| Database | Base |
| Drawing | Draw |
| Painting | Draw (bitmap painting is approximated) |
| Presentation | Impress |

## The AppleWorks interface in LibreOffice

`configure-profile.py` merges the interface choices into the workspace
profile's `registrymodifications.xcu`; it does not replace the user's other
LibreOffice settings.

- Writer, Calc, Impress and Draw use **Single Toolbar** mode, closest to
  AppleWorks' one button bar.
- The **Colibre** light icon set replaces the automatic dark icon choice.
- New Writer documents use an AppleWorks default template: US Letter,
  one-inch margins and Helvetica 12.
- Writer, Calc, Impress and Draw menu bars are trimmed to the AppleWorks
  shape: File, Edit, Format, Arrange, Tools, Window and Help, with Slide
  Show kept for Impress.  The LibreOffice **Tools** menu stands in for
  AppleWorks' **Options**.
- LibreOffice's first-run wizard and tip of the day are suppressed for the
  workspace profile.
- The desktop file dialog is used where LibreOffice supports it.

Re-running the installer reapplies these choices.  Menu order, AppleWorks'
own button artwork in the toolbar, and per-module page/font defaults are
still to come.

## The first mixed document

**New Document** in the Starting Points window copies
`user/template/appleworks-document.odt` to the user's
`AppleWorks Documents` folder as `Untitled`, `Untitled 2` and so on, then
opens it.

The page is a Writer document with five live embedded frames:

| Frame | Engine |
| --- | --- |
| Spreadsheet | LibreOffice Calc |
| Database (list) | LibreOffice Calc, as a placeholder |
| Drawing | LibreOffice Draw |
| Painting | LibreOffice Draw, as a painting canvas |
| Presentation | LibreOffice Impress |

Double-click a frame to edit it in place; the surrounding page remains a
Writer document.  This is the first step toward AppleWorks' frame model: one
file containing several live document types.  It is still a Writer document
with embedded objects, not a full frame container.

LibreOffice Base registers an embedding class ID, but inserting it crashes
the office, so the Database frame is a database-shaped Calc list for now and
says so in its heading.  The Painting frame is a Draw page sized to the frame,
not AppleWorks' bitmap painting engine.

**Tools > Frames** inserts another Spreadsheet, Database, Drawing, Painting
or Presentation frame at the cursor.  Select a frame and choose
**Tools > Frames > Delete Frame** to remove it; the heading above the frame
is ordinary text and is not removed.  The commands are Basic macros in the
workspace profile's `AppleWorks` library; the menu is added to the trimmed
Writer menu bar by `configure-profile.py`.  `.cwk` round-trip saving and
AppleWorks' frame handles and borders are still to come.

## File compatibility

LibreOffice imports AppleWorks/ClarisWorks `.cwk` documents through its
libmwaw-based filter.  A Starting Points template converted cleanly with
`soffice --headless --convert-to odt`.  Tables, text frames, drawings and
pictures import; unusually complex layouts may still need the Classic
application to export first.

The workspace registers `application/x-appleworks-document`, so a `.cwk`
document can be opened from the Finder with **AppleWorks Workspace**.  Its
desktop entry also declares OpenDocument, Microsoft Office (legacy and
OOXML) and RTF types, so **File Translator** and Open With can choose
AppleWorks Workspace for office documents too.

## Converting documents to OpenDocument

`convert-appleworks.py` uses LibreOffice's ClarisWorks import filters through
UNO.  It detects the imported document type and writes the matching ODF file:
Writer for word processing, Calc for spreadsheets, Impress for presentations
and Draw for drawings.  The original `.cwk` file is never modified.

```sh
tools/appleworks/convert-appleworks.py --output ~/Documents/AppleWorks \
  --pdf "My Report.cwk" "Budget.cwk"
```

The script accepts files or folders and reports each result.  It needs
`python3-uno`, which Debian installs with LibreOffice.  The 36 templates in an
AppleWorks 6 Starting Points folder were used as the first corpus: all 36
convert (26 word-processing, 4 spreadsheet and 6 presentation documents).

## Automatic offer at login

The generic `zacos9-classic-bridge` runs from an XDG autostart entry.  Its
AppleWorks adapter is the entry in `share/zacos9/classic-apps.json`; the setup
script is `tools/appleworks/install-appleworks.sh`.  The catalog treats an
`AppleWorks_6.sit` or `AppleWorks(5.0.4).sit` in `~/Classic` as an install
source as well as an installed or extracted application.

When it finds AppleWorks and the workspace is not set up, it shows a
**Classic Applications** window with:

> AppleWorks
> Set up **AppleWorks Workspace**
> **Set Up**   **Later**   **Don't Ask**

**Set Up** runs the installer and says the workspace is in Applications.
**Later** remembers the choice for 14 days.  **Don't Ask** stops the offer.

See [Classic applications](classic-apps.md) for the catalog, registry and
adapter design.

## What still comes from LibreOffice

The workspace uses LibreOffice's engines for word processing, spreadsheets,
databases, drawing, presentations, file formats, printing and PDF export.
AppleWorks macros, its exact painting tools, and the Classic database forms
have no one-to-one replacement yet.

## Resetting the workspace

Delete `~/.config/libreoffice-appleworks` to start over; the next installer
run recreates the profile, artwork, default Writer template and mixed
document template.  The Starting
Points templates are ordinary `.cwk` files in
`~/.config/libreoffice-appleworks/.zacos9/templates`; replace them with the
user's own Starting Points set if desired.
