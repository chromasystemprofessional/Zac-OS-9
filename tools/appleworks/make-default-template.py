#!/usr/bin/env python3
"""Create the AppleWorks Writer default template.

The template is US Letter, portrait, with one-inch margins and Helvetica 12
as the default paragraph font.  It is written to the workspace profile's
user/template folder as an ODF text template.

usage: make-default-template.py [--profile DIR]
"""
import argparse
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

LETTER_WIDTH = 21590   # 8.5 in in 1/100 mm
LETTER_HEIGHT = 27940  # 11 in in 1/100 mm
ONE_INCH = 2540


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
    template = profile / "user" / "template" / "appleworks-writer.ott"
    template.parent.mkdir(parents=True, exist_ok=True)

    try:
        import uno
        from com.sun.star.beans import PropertyValue
    except ImportError:
        sys.exit("make-default-template: Python UNO is not installed "
                 "(install python3-uno).")

    work = Path(tempfile.mkdtemp(prefix="zacos9-appleworks-template-"))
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
        styles = document.getStyleFamilies()
        page = styles.getByName("PageStyles").getByName("Standard")
        page.setPropertyValue("Width", LETTER_WIDTH)
        page.setPropertyValue("Height", LETTER_HEIGHT)
        page.setPropertyValue("IsLandscape", False)
        for name in ("LeftMargin", "RightMargin", "TopMargin", "BottomMargin"):
            page.setPropertyValue(name, ONE_INCH)
        paragraph = styles.getByName("ParagraphStyles").getByName("Standard")
        for name in ("CharFontName", "CharFontNameAsian", "CharFontNameComplex"):
            paragraph.setPropertyValue(name, "Helvetica")
        paragraph.setPropertyValue("CharHeight", 12.0)

        document.storeAsURL(
            template.as_uri(),
            (PropertyValue("FilterName", 0, "writer8_template", 0),
             PropertyValue("Overwrite", 0, True, 0)))
        document.close(True)
        desktop.terminate()
        print(f"make-default-template: wrote {template}")
    finally:
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.terminate()
        shutil.rmtree(work, ignore_errors=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
