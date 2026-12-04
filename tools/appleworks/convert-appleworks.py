#!/usr/bin/env python3
"""Convert AppleWorks and ClarisWorks documents to OpenDocument.

LibreOffice's ClarisWorks import filter is used through UNO, so the target
format follows the imported document type: Writer for word processing, Calc
for spreadsheets, Impress for presentations and Draw for drawings.

usage: convert-appleworks.py [--output DIR] [--pdf] FILE...
"""
import argparse
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

SUFFIXES = {".cwk", ".cws", ".cwd", ".cwb"}

# The generic ClarisWorks filter imports word-processing documents.  The
# module-specific filters cover the other AppleWorks document types; the
# MWAW names are the newer import filters and act as fallbacks.
IMPORT_FILTERS = (
    "ClarisWorks",
    "ClarisWorks_Calc",
    "ClarisWorks_Impress",
    "ClarisWorks_Draw",
    "MWAW_Text_Document",
    "MWAW_Spreadsheet",
    "MWAW_Presentation",
    "MWAW_Drawing",
)

# Imported document service -> (label, ODF filter, ODF suffix, PDF filter)
TYPES = (
    ("com.sun.star.text.TextDocument", "text", "writer8", ".odt", "writer_pdf_Export"),
    ("com.sun.star.sheet.SpreadsheetDocument", "spreadsheet", "calc8", ".ods", "calc_pdf_Export"),
    ("com.sun.star.presentation.PresentationDocument", "presentation", "impress8", ".odp", "impress_pdf_Export"),
    ("com.sun.star.drawing.DrawingDocument", "drawing", "draw8", ".odg", "draw_pdf_Export"),
)


def free_port():
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    return port


def documents(paths):
    out = []
    for path in paths:
        path = Path(path).expanduser()
        if path.is_dir():
            out.extend(entry for entry in sorted(path.rglob("*"))
                       if entry.is_file() and entry.suffix.lower() in SUFFIXES)
        elif path.is_file() and path.suffix.lower() in SUFFIXES:
            out.append(path)
        else:
            print(f"skipped: {path}", file=sys.stderr)
    return out


def unique_path(directory, stem, suffix):
    target = directory / (stem + suffix)
    number = 2
    while target.exists():
        target = directory / f"{stem} ({number}){suffix}"
        number += 1
    return target


class Converter:
    def __init__(self):
        try:
            import uno
            from com.sun.star.beans import PropertyValue
        except ImportError as exc:
            raise SystemExit("convert-appleworks: Python UNO is not installed "
                             "(install python3-uno).") from exc
        self.uno = uno
        self.PropertyValue = PropertyValue
        self.soffice = shutil.which("soffice") or "/usr/bin/soffice"
        self.profile = Path(tempfile.mkdtemp(prefix="zacos9-appleworks-"))
        self.work = Path(tempfile.mkdtemp(prefix="zacos9-appleworks-src-"))
        self.copy_number = 0
        self.port = free_port()
        accept = (f"socket,host=127.0.0.1,port={self.port};urp;"
                  "StarOffice.ComponentContext")
        self.process = subprocess.Popen(
            [self.soffice, f"-env:UserInstallation={self.profile.as_uri()}",
             "--headless", "--nologo", "--nodefault", "--norestore",
             "--nofirststartwizard", f"--accept={accept}"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.desktop = self._connect()

    def _connect(self):
        context = self.uno.getComponentContext()
        resolver = context.ServiceManager.createInstanceWithContext(
            "com.sun.star.bridge.UnoUrlResolver", context)
        url = (f"uno:socket,host=127.0.0.1,port={self.port};urp;"
               "StarOffice.ComponentContext")
        for _ in range(100):
            try:
                remote = resolver.resolve(url)
                return remote.ServiceManager.createInstanceWithContext(
                    "com.sun.star.frame.Desktop", remote)
            except Exception:  # noqa: BLE001 - the bridge is not up yet
                time.sleep(0.2)
        raise RuntimeError("LibreOffice did not answer on its UNO socket")

    def load(self, path):
        # A short plain path is more reliable than a hidden profile folder
        # for the ClarisWorks filter; the source itself is never modified.
        self.copy_number += 1
        temporary = self.work / f"document-{self.copy_number}{path.suffix.lower()}"
        shutil.copyfile(path, temporary)
        for filter_name in IMPORT_FILTERS:
            properties = (
                self.PropertyValue("Hidden", 0, True, 0),
                self.PropertyValue("FilterName", 0, filter_name, 0),
            )
            document = self.desktop.loadComponentFromURL(
                self.uno.systemPathToFileUrl(str(temporary)), "_blank", 0, properties)
            if document is not None:
                return document
        raise RuntimeError("LibreOffice could not import the document")

    def store(self, document, target, filter_name):
        document.storeAsURL(
            self.uno.systemPathToFileUrl(str(target)),
            (self.PropertyValue("FilterName", 0, filter_name, 0),
             self.PropertyValue("Overwrite", 0, True, 0)))

    def store_pdf(self, document, target, filter_name):
        document.storeToURL(
            self.uno.systemPathToFileUrl(str(target)),
            (self.PropertyValue("FilterName", 0, filter_name, 0),
             self.PropertyValue("Overwrite", 0, True, 0)))

    def close(self):
        try:
            self.desktop.terminate()
        except Exception:  # noqa: BLE001
            pass
        try:
            self.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.process.terminate()
        shutil.rmtree(self.profile, ignore_errors=True)
        shutil.rmtree(self.work, ignore_errors=True)


def document_type(document):
    for service, label, odf_filter, suffix, pdf_filter in TYPES:
        if document.supportsService(service):
            return label, odf_filter, suffix, pdf_filter
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", default="",
                        help="folder for converted documents")
    parser.add_argument("--pdf", action="store_true",
                        help="also write a PDF beside each OpenDocument file")
    parser.add_argument("files", nargs="+", help="AppleWorks documents or folders")
    args = parser.parse_args()

    files = documents(args.files)
    if not files:
        print("convert-appleworks: no AppleWorks documents found", file=sys.stderr)
        return 2

    if args.output:
        output = Path(args.output).expanduser()
    else:
        documents_dir = Path.home() / "Documents"
        output = documents_dir / "AppleWorks Conversions" if documents_dir.is_dir() \
            else Path.cwd() / "AppleWorks Conversions"
    output.mkdir(parents=True, exist_ok=True)

    converter = Converter()
    failures = 0
    try:
        for source in files:
            try:
                document = converter.load(source)
                kind = document_type(document)
                if kind is None:
                    raise RuntimeError("unsupported document type")
                label, odf_filter, suffix, pdf_filter = kind
                target = unique_path(output, source.stem, suffix)
                converter.store(document, target, odf_filter)
                line = f"OK   {source} -> {target} ({label})"
                if args.pdf:
                    pdf = target.with_suffix(".pdf")
                    converter.store_pdf(document, pdf, pdf_filter)
                    line += f" + {pdf.name}"
                print(line)
                document.close(True)
            except Exception as exc:  # noqa: BLE001 - report and continue
                failures += 1
                print(f"FAIL {source}: {exc}", file=sys.stderr)
    finally:
        converter.close()
    print(f"convert-appleworks: {len(files) - failures} converted, "
          f"{failures} failed; output: {output}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
