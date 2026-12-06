#!/usr/bin/env python3
"""AppleWorks Starting Points: the small shell around the LibreOffice workspace.

It shows the user's own AppleWorks splash and document-type artwork, then
opens the matching LibreOffice module.  The document engines are LibreOffice;
this program only provides AppleWorks' starting-point window and profile.
"""
import os
import shutil
import subprocess
import sys
import threading
from pathlib import Path

import gi

gi.require_version("Gdk", "3.0")
gi.require_version("GdkPixbuf", "2.0")
gi.require_version("Gtk", "3.0")
from gi.repository import Gdk, GdkPixbuf, GLib, Gtk  # noqa: E402

APP = "AppleWorks"
PROFILE = Path(os.environ.get("APPLEWORKS_PROFILE",
                              Path.home() / ".config" / "libreoffice-appleworks")).expanduser()
ART = Path(os.environ.get("APPLEWORKS_ART", PROFILE / ".zacos9" / "art")).expanduser()
TEMPLATES = Path(os.environ.get("APPLEWORKS_TEMPLATES",
                                PROFILE / ".zacos9" / "templates")).expanduser()
SOFFICE = os.environ.get("APPLEWORKS_SOFFICE") or shutil.which("soffice") or "/usr/bin/soffice"
CONVERTER = Path(__file__).with_name("convert-appleworks.py")
if not CONVERTER.is_file():
    CONVERTER = Path("/usr/share/zacos9/tools/appleworks/convert-appleworks.py")
NEW_DOCUMENT = PROFILE / "user" / "template" / "appleworks-document.odt"

MODULES = (
    ("Word Processing", "writer", "Letters, reports and newsletters"),
    ("Spreadsheet", "calc", "Numbers, formulas and charts"),
    ("Database", "base", "Lists, records and reports"),
    ("Drawing", "draw", "Illustrations, diagrams and layouts"),
    ("Painting", "draw", "Bitmap-style artwork (opens Draw)"),
    ("Presentation", "impress", "Slide shows and overheads"),
)


def version():
    try:
        return (ART / "version").read_text(encoding="utf-8").strip()
    except OSError:
        return ""


def title():
    number = version()
    return f"{APP} {number}" if number else APP


def environment():
    env = os.environ.copy()
    env.setdefault("GTK_THEME", "ZacOS9")
    env.setdefault("SAL_USE_VCLPLUGIN", "gtk3")
    return env


def soffice_command(*arguments):
    return [SOFFICE, f"-env:UserInstallation={PROFILE.as_uri()}", *arguments]


def launch(*arguments):
    try:
        subprocess.Popen(soffice_command(*arguments), env=environment(),
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         start_new_session=True)
    except OSError as exc:
        show_error(f"LibreOffice could not be started.\n\n{exc}")
        return False
    return True


def launch_file(path):
    path = str(Path(path).expanduser())
    if not Path(path).is_file():
        show_error(f"The document was not found:\n\n{path}")
        return False
    return launch(path)


def show_error(message):
    dialog = Gtk.MessageDialog(
        message_type=Gtk.MessageType.ERROR,
        buttons=Gtk.ButtonsType.CLOSE,
        text=message,
    )
    dialog.set_title(APP)
    dialog.run()
    dialog.destroy()


def art_image(name, size=None):
    path = ART / name
    if not path.is_file():
        return None
    if size:
        try:
            pixbuf = GdkPixbuf.Pixbuf.new_from_file_at_scale(
                str(path), size, size, True)
        except Exception:  # noqa: BLE001
            return None
        return Gtk.Image.new_from_pixbuf(pixbuf)
    return Gtk.Image.new_from_file(str(path))


def apply_css():
    css = b"""
    window { background-color: #dddddd; color: #000000; }
    label { color: #000000; }
    label.title { font-family: "Geneva", "DejaVu Sans"; font-size: 20px; font-weight: bold; }
    label.subtitle { font-family: "Geneva", "DejaVu Sans"; font-size: 11px; }
    label.small { font-family: "Geneva", "DejaVu Sans"; font-size: 9px; }
    button {
        background-image: none;
        background-color: #dddddd;
        border: 1px solid #808080;
        border-radius: 0;
        padding: 4px;
    }
    button:hover { background-color: #e8e8e8; }
    button:active { background-color: #c0c0c0; }
    """
    provider = Gtk.CssProvider()
    provider.load_from_data(css)
    Gtk.StyleContext.add_provider_for_screen(
        Gdk.Screen.get_default(), provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)


def module_button(label, description, module):
    button = Gtk.Button()
    button.set_relief(Gtk.ReliefStyle.NONE)
    box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=1)
    icon_names = {
        "Word Processing": "word-processing",
        "Spreadsheet": "spreadsheet",
        "Database": "database",
        "Drawing": "drawing",
        "Painting": "painting",
    }
    image = None
    if label in icon_names:
        image = art_image(f"module-{icon_names[label]}.png", size=32)
    if image is None:
        image = art_image("app.png", size=32)
    if image is not None:
        box.pack_start(image, False, False, 0)
    name = Gtk.Label(label=label)
    name.set_xalign(0.5)
    box.pack_start(name, False, False, 0)
    note = Gtk.Label(label=description)
    note.set_xalign(0.5)
    note.get_style_context().add_class("small")
    box.pack_start(note, False, False, 0)
    button.add(box)
    button.connect("clicked", lambda _button: launch(f"--{module}") and Gtk.main_quit())
    return button


def template_names():
    if not TEMPLATES.is_dir():
        return []
    return sorted(entry for entry in TEMPLATES.iterdir()
                  if entry.is_file() and not entry.name.startswith("."))


def choose_template(parent):
    names = template_names()
    if not names:
        show_error("No AppleWorks Starting Points templates were copied into\n"
                   f"{TEMPLATES}.\n\n"
                   "Install the workspace again with an AppleWorks folder that "
                   "contains Starting Points.")
        return
    dialog = Gtk.Dialog(title=f"{APP} Templates", transient_for=parent)
    dialog.set_default_size(420, 380)
    dialog.add_button("Cancel", Gtk.ResponseType.CLOSE)
    scroller = Gtk.ScrolledWindow()
    scroller.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
    scroller.set_vexpand(True)
    scroller.set_hexpand(True)
    box = Gtk.ListBox()
    box.set_selection_mode(Gtk.SelectionMode.NONE)
    box.set_vexpand(True)
    box.set_valign(Gtk.Align.FILL)
    for entry in names:
        row = Gtk.ListBoxRow()
        button = Gtk.Button()
        button.add(Gtk.Label(label=entry.stem, xalign=0.0))
        button.set_relief(Gtk.ReliefStyle.NONE)
        button.set_halign(Gtk.Align.FILL)
        button.set_margin_top(2)
        button.set_margin_bottom(2)
        button.set_margin_start(4)
        button.set_margin_end(4)
        button.connect("clicked", lambda _button, path=entry: (launch_file(path),
                                                               dialog.destroy(),
                                                               Gtk.main_quit()))
        row.add(button)
        box.add(row)
    scroller.add(box)
    dialog.get_content_area().pack_start(scroller, True, True, 0)
    dialog.get_content_area().set_vexpand(True)
    dialog.show_all()
    dialog.run()
    dialog.destroy()


def choose_file(parent):
    dialog = Gtk.FileChooserDialog(
        title=f"Open an AppleWorks document", parent=parent,
        action=Gtk.FileChooserAction.OPEN)
    dialog.add_buttons("Cancel", Gtk.ResponseType.CANCEL, "Open", Gtk.ResponseType.OK)
    appleworks = Gtk.FileFilter()
    appleworks.set_name("AppleWorks and ClarisWorks documents")
    for pattern in ("*.cwk", "*.cws", "*.cwd", "*.cwb"):
        appleworks.add_pattern(pattern)
    dialog.add_filter(appleworks)
    office = Gtk.FileFilter()
    office.set_name("Office documents")
    for pattern in ("*.odt", "*.ods", "*.odp", "*.odg", "*.doc", "*.xls", "*.ppt"):
        office.add_pattern(pattern)
    dialog.add_filter(office)
    everything = Gtk.FileFilter()
    everything.set_name("All files")
    everything.add_pattern("*")
    dialog.add_filter(everything)
    if dialog.run() == Gtk.ResponseType.OK:
        path = dialog.get_filename()
        dialog.destroy()
        if launch_file(path):
            Gtk.main_quit()
    else:
        dialog.destroy()


def default_output():
    documents = Path.home() / "Documents"
    return documents / "AppleWorks Conversions" if documents.is_dir() \
        else Path.home() / "AppleWorks Conversions"


def default_documents():
    documents = Path.home() / "Documents"
    return documents / "AppleWorks Documents" if documents.is_dir() \
        else Path.home() / "AppleWorks Documents"


def new_document(parent):
    if not NEW_DOCUMENT.is_file():
        show_error("The mixed AppleWorks document template was not created.\n\n"
                   "Run the workspace installer again.")
        return
    directory = default_documents()
    try:
        directory.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        show_error(f"The AppleWorks Documents folder could not be created.\n\n{exc}")
        return
    number = 1
    while True:
        name = "Untitled" if number == 1 else f"Untitled {number}"
        target = directory / f"{name}.odt"
        if not target.exists():
            break
        number += 1
    try:
        shutil.copyfile(NEW_DOCUMENT, target)
    except OSError as exc:
        show_error(f"The new document could not be created.\n\n{exc}")
        return
    if launch_file(target):
        Gtk.main_quit()


def convert_documents(parent):
    chooser = Gtk.FileChooserDialog(
        title="Convert AppleWorks documents", parent=parent,
        action=Gtk.FileChooserAction.OPEN)
    chooser.set_select_multiple(True)
    chooser.add_buttons("Cancel", Gtk.ResponseType.CANCEL,
                        "Convert", Gtk.ResponseType.OK)
    appleworks = Gtk.FileFilter()
    appleworks.set_name("AppleWorks and ClarisWorks documents")
    for pattern in ("*.cwk", "*.cws", "*.cwd", "*.cwb"):
        appleworks.add_pattern(pattern)
    chooser.add_filter(appleworks)
    if chooser.run() != Gtk.ResponseType.OK:
        chooser.destroy()
        return
    files = chooser.get_filenames()
    chooser.destroy()
    if not files:
        return

    folder = Gtk.FileChooserDialog(
        title="Convert to Folder", parent=parent,
        action=Gtk.FileChooserAction.SELECT_FOLDER)
    folder.add_buttons("Cancel", Gtk.ResponseType.CANCEL,
                       "Choose", Gtk.ResponseType.OK)
    try:
        default_output().mkdir(parents=True, exist_ok=True)
        folder.set_current_folder(str(default_output()))
    except OSError:
        pass
    if folder.run() != Gtk.ResponseType.OK:
        folder.destroy()
        return
    output = folder.get_filename()
    folder.destroy()
    if not output:
        return
    if not CONVERTER.is_file():
        show_error(f"The AppleWorks converter was not found:\n\n{CONVERTER}")
        return

    progress = Gtk.Dialog(title="AppleWorks Conversion", parent=parent)
    progress.set_modal(True)
    progress.set_default_size(380, 100)
    box = progress.get_content_area()
    label = Gtk.Label(label="Converting AppleWorks documents…")
    spinner = Gtk.Spinner()
    spinner.start()
    box.pack_start(label, False, False, 0)
    box.pack_start(spinner, False, False, 0)
    progress.show_all()

    result = {}

    def finish():
        progress.destroy()
        process = result.get("process")
        if process is None:
            show_error(result.get("error", "The converter could not be started."))
            return False
        report = ((process.stdout or "") + (process.stderr or "")).strip()
        lines = report.splitlines()
        details = "\n".join(lines[-10:]) if lines else "No report was written."
        success = process.returncode == 0
        dialog = Gtk.MessageDialog(
            parent=parent,
            message_type=Gtk.MessageType.INFO if success else Gtk.MessageType.WARNING,
            buttons=Gtk.ButtonsType.CLOSE,
            text="AppleWorks documents converted." if success
            else "Some AppleWorks documents could not be converted.")
        dialog.format_secondary_text(details)
        dialog.run()
        dialog.destroy()
        return False

    def worker():
        try:
            result["process"] = subprocess.run(
                [sys.executable, str(CONVERTER), "--output", output, *files],
                capture_output=True, text=True)
        except OSError as exc:
            result["error"] = str(exc)
        GLib.idle_add(finish)

    threading.Thread(target=worker, daemon=True).start()


def starting_points():
    window = Gtk.Window(title=title())
    window.set_default_size(760, 560)
    window.set_border_width(10)
    window.set_position(Gtk.WindowPosition.CENTER)
    icon = ART / "app.png"
    if icon.is_file():
        window.set_icon_from_file(str(icon))

    outer = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=12)
    window.add(outer)

    left = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
    left.set_size_request(380, -1)
    splash = art_image("splash.png")
    if splash is not None:
        try:
            pixbuf = GdkPixbuf.Pixbuf.new_from_file_at_scale(
                str(ART / "splash.png"), 360, 316, True)
            splash = Gtk.Image.new_from_pixbuf(pixbuf)
        except Exception:  # noqa: BLE001
            pass
        left.pack_start(splash, False, False, 0)
    else:
        logo = Gtk.Label(label=APP)
        logo.get_style_context().add_class("title")
        left.pack_start(logo, True, True, 0)
    sub = Gtk.Label(label="Starting Points")
    sub.get_style_context().add_class("title")
    sub.set_xalign(0.0)
    left.pack_start(sub, False, False, 0)
    note = Gtk.Label(label="The document engines are LibreOffice.\n"
                           "AppleWorks .cwk documents open through its import filter.")
    note.set_xalign(0.0)
    note.get_style_context().add_class("small")
    left.pack_start(note, False, False, 0)
    outer.pack_start(left, False, False, 0)

    right = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
    grid = Gtk.Grid(row_spacing=5, column_spacing=5, column_homogeneous=True,
                    row_homogeneous=True)
    for index, (label, module, description) in enumerate(MODULES):
        grid.attach(module_button(label, description, module), index % 2,
                    index // 2, 1, 1)
    right.pack_start(grid, True, True, 0)

    actions = Gtk.Grid(row_spacing=5, column_spacing=5, column_homogeneous=True,
                       row_homogeneous=True)
    new_button = Gtk.Button(label="New Document")
    new_button.connect("clicked", lambda _button: new_document(window))
    open_button = Gtk.Button(label="Open…")
    open_button.connect("clicked", lambda _button: choose_file(window))
    convert_button = Gtk.Button(label="Convert…")
    convert_button.connect("clicked", lambda _button: convert_documents(window))
    templates = Gtk.Button(label="Templates…")
    templates.connect("clicked", lambda _button: choose_template(window))
    start_center = Gtk.Button(label="Start Center")
    start_center.connect("clicked",
                         lambda _button: launch("--startcenter") and Gtk.main_quit())
    actions.attach(new_button, 0, 0, 1, 1)
    actions.attach(open_button, 1, 0, 1, 1)
    actions.attach(convert_button, 0, 1, 1, 1)
    actions.attach(templates, 1, 1, 1, 1)
    actions.attach(start_center, 0, 2, 2, 1)
    right.pack_start(actions, False, False, 0)
    outer.pack_start(right, True, True, 0)

    window.connect("destroy", Gtk.main_quit)
    window.show_all()


def main():
    arguments = sys.argv[1:]
    if arguments:
        first = arguments[0]
        if first in ("--writer", "--calc", "--base", "--draw", "--impress", "--startcenter"):
            return 0 if launch(first) else 1
        if first == "--open" and len(arguments) > 1:
            return 0 if launch_file(arguments[1]) else 1
        if first == "--templates":
            if TEMPLATES.is_dir():
                subprocess.Popen(["xdg-open", str(TEMPLATES)], start_new_session=True)
                return 0
            show_error(f"The template folder was not found:\n\n{TEMPLATES}")
            return 1
        if not first.startswith("-"):
            return 0 if launch_file(first) else 1
        show_error(f"Unknown option: {first}")
        return 2
    apply_css()
    starting_points()
    Gtk.main()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
