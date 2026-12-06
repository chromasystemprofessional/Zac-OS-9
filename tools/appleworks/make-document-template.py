#!/usr/bin/env python3
"""Create the first mixed AppleWorks document.

The document is a Writer page with live embedded frames for the AppleWorks
document types.  The template is copied for each new AppleWorks document.

Database is a Calc list for now: LibreOffice Base cannot be embedded as an
OLE object (inserting its class ID crashes the office), so this first slice
uses a database-shaped spreadsheet and says so in the frame heading.

usage: make-document-template.py [--profile DIR]
"""
import argparse
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

CALC_CLSID = "47BBB4CB-CE4C-4E80-A591-42D9AE74950F"
DRAW_CLSID = "4BAB8970-8A3B-45B3-991C-CBEEAC6BD5E3"
IMPRESS_CLSID = "9176E48A-637A-4D1F-803B-99D9BFAC1047"
FRAME_WIDTH = 16000   # 1/100 mm
FRAME_HEIGHT = 3800


def free_port():
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    return port


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", default="~/.config/libreoffice-appleworks",
                        help="LibreOffice user profile")
    args = parser.parse_args()
    profile = Path(args.profile).expanduser()
    template = profile / "user" / "template" / "appleworks-document.odt"
    template.parent.mkdir(parents=True, exist_ok=True)

    try:
        import uno
        from com.sun.star.awt import Point, Size
        from com.sun.star.beans import PropertyValue
        from com.sun.star.drawing.FillStyle import SOLID as FILL_SOLID
        from com.sun.star.drawing.LineStyle import NONE as LINE_NONE
        from com.sun.star.text.TextContentAnchorType import AS_CHARACTER
    except ImportError:
        sys.exit("make-document-template: Python UNO is not installed "
                 "(install python3-uno).")

    port = free_port()
    accept = (f"socket,host=127.0.0.1,port={port};urp;"
              "StarOffice.ComponentContext")
    soffice = shutil.which("soffice") or "/usr/bin/soffice"
    process = subprocess.Popen(
        [soffice, f"-env:UserInstallation={profile.as_uri()}",
         "--headless", "--nologo", "--nodefault", "--norestore",
         "--nofirststartwizard", f"--accept={accept}"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        context = uno.getComponentContext()
        resolver = context.ServiceManager.createInstanceWithContext(
            "com.sun.star.bridge.UnoUrlResolver", context)
        url = (f"uno:socket,host=127.0.0.1,port={port};urp;"
               "StarOffice.ComponentContext")
        remote = None
        for _ in range(100):
            try:
                remote = resolver.resolve(url)
                break
            except Exception:  # noqa: BLE001 - the bridge is not up yet
                time.sleep(0.2)
        if remote is None:
            raise RuntimeError("LibreOffice did not answer on its UNO socket")
        desktop = remote.ServiceManager.createInstanceWithContext(
            "com.sun.star.frame.Desktop", remote)
        document = desktop.loadComponentFromURL(
            "private:factory/swriter", "_blank", 0,
            (PropertyValue("Hidden", 0, True, 0),))
        text = document.getText()

        def at_end():
            cursor = text.createTextCursor()
            cursor.gotoEnd(False)
            return cursor

        def fill_sheet(model, rows, widths):
            page_style = model.getStyleFamilies().getByName("PageStyles") \
                .getByName("Default")
            page_style.setPropertyValue("Width", FRAME_WIDTH)
            page_style.setPropertyValue("Height", FRAME_HEIGHT)
            for margin in ("LeftMargin", "RightMargin", "TopMargin",
                           "BottomMargin"):
                page_style.setPropertyValue(margin, 0)
            sheet = model.getSheets().getByIndex(0)
            for column, width in enumerate(widths):
                sheet.getColumns().getByIndex(column).setPropertyValue(
                    "Width", width)
            for row, values in enumerate(rows):
                for column, value in enumerate(values):
                    cell = sheet.getCellByPosition(column, row)
                    cell.setString(value)
                    cell.setPropertyValue("CharHeight", 7.5)

        def fit_page(model, width=FRAME_WIDTH, height=FRAME_HEIGHT):
            page = model.getDrawPages().getByIndex(0)
            page.setPropertyValue("Width", width)
            page.setPropertyValue("Height", height)
            try:
                styles = model.getStyleFamilies().getByName("PageStyles")
                try:
                    page_style = styles.getByName("Default")
                except Exception:  # noqa: BLE001 - Impress names it otherwise
                    page_style = styles.getByIndex(0)
                for margin in ("LeftMargin", "RightMargin", "TopMargin",
                               "BottomMargin"):
                    page_style.setPropertyValue(margin, 0)
            except Exception:  # noqa: BLE001 - Impress has no page style
                pass
            return page

        def add_text_shape(model, label, position=Point(1000, 1000),
                           size=Size(8000, 2000)):
            page = fit_page(model)
            shape = model.createInstance("com.sun.star.drawing.TextShape")
            shape.setPosition(position)
            shape.setSize(size)
            page.add(shape)
            shape.getText().setString(label)

        def paint_canvas(model):
            page = fit_page(model)
            for kind, position, size, color in (
                    ("com.sun.star.drawing.RectangleShape", Point(500, 500),
                     Size(9000, 2000), 0xCCE5FF),
                    ("com.sun.star.drawing.EllipseShape", Point(10200, 600),
                     Size(2400, 1800), 0xFFE699)):
                shape = model.createInstance(kind)
                shape.setPosition(position)
                shape.setSize(size)
                shape.setPropertyValue("FillStyle", FILL_SOLID)
                shape.setPropertyValue("FillColor", color)
                shape.setPropertyValue("LineStyle", LINE_NONE)
                page.add(shape)
                if kind.endswith("RectangleShape"):
                    shape.getText().setString(
                        "Painting frame\nDouble-click to edit")

        def add_frame(clsid, heading, kind, rows=(), widths=()):
            text.insertString(at_end(), heading + "\n", False)
            frame = document.createInstance("com.sun.star.text.TextEmbeddedObject")
            frame.setPropertyValue("CLSID", clsid)
            frame.setPropertyValue("AnchorType", AS_CHARACTER)
            frame.setPropertyValue("Width", FRAME_WIDTH)
            frame.setPropertyValue("Height", FRAME_HEIGHT)
            text.insertTextContent(at_end(), frame, False)
            model = frame.getEmbeddedObject()
            if model is not None:
                if clsid == CALC_CLSID:
                    fill_sheet(model, rows, widths)
                elif kind == "painting":
                    paint_canvas(model)
                else:
                    add_text_shape(model, f"{heading} frame\nDouble-click to edit")
                if clsid != CALC_CLSID:
                    frame.getExtendedControlOverEmbeddedObject() \
                        .setVisualAreaSize(1, Size(FRAME_WIDTH, FRAME_HEIGHT))
            text.insertString(at_end(), "\n", False)

        add_frame(CALC_CLSID, "Spreadsheet", "sheet",
                  (("Item", "Quantity", "Price"),
                   ("Double-click to edit", "", "")),
                  (4000, 2500, 2000))
        add_frame(CALC_CLSID, "Database (list)", "database",
                  (("Name", "City", "Phone"),
                   ("Ada Lovelace", "London", "555-0100"),
                   ("Grace Hopper", "New York", "555-0101")),
                  (3500, 3000, 2000))
        add_frame(DRAW_CLSID, "Drawing", "drawing")
        add_frame(DRAW_CLSID, "Painting", "painting")
        add_frame(IMPRESS_CLSID, "Presentation", "presentation")
        document.getDocumentProperties().Title = "AppleWorks Document"
        document.storeAsURL(
            template.as_uri(),
            (PropertyValue("FilterName", 0, "writer8", 0),
             PropertyValue("Overwrite", 0, True, 0)))
        document.close(True)
        desktop.terminate()
        print(f"make-document-template: wrote {template}")
    finally:
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.terminate()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
