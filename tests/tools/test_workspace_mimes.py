#!/usr/bin/env python3
"""The classic-app workspace desktop entries declare the documents they open,
so File Translator and Open With can offer them."""

import re
import sys
from pathlib import Path

root = Path(sys.argv[1])

required = {
    "tools/appleworks/install-appleworks.sh": {
        "application/x-appleworks-document",
        "application/vnd.oasis.opendocument.text",
        "application/vnd.oasis.opendocument.spreadsheet",
        "application/vnd.oasis.opendocument.presentation",
        "application/vnd.oasis.opendocument.graphics",
        "application/vnd.oasis.opendocument.database",
        "application/msword",
        "application/vnd.ms-excel",
        "application/vnd.ms-powerpoint",
        "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        "application/vnd.openxmlformats-officedocument.presentationml.presentation",
        "application/rtf",
    },
    "tools/ai9/install-illustrator9.sh": {
        "application/illustrator",
        "application/pdf",
        "application/postscript",
        "image/x-eps",
        "image/svg+xml",
        "image/svg+xml-compressed",
        "image/x-wmf",
        "image/x-emf",
        "application/vnd.corel-draw",
    },
    "tools/photoshop6/install-photoshop6.sh": {
        "image/vnd.adobe.photoshop",
        "image/x-photoshop",
        "image/psd",
        "image/x-psd",
        "image/x-xcf",
        "image/x-compressed-xcf",
        "image/png",
        "image/jpeg",
        "image/tiff",
        "image/gif",
        "image/bmp",
        "image/webp",
        "application/pdf",
        "image/svg+xml",
    },
}

for path, wanted in required.items():
    text = (root / path).read_text(encoding="utf-8")
    match = re.search(r"^MimeType=(.+)$", text, re.MULTILINE)
    assert match, f"{path} has no MimeType= line"
    values = [value for value in match.group(1).split(";") if value]
    assert len(values) == len(set(values)), f"{path} repeats a MIME type"
    missing = sorted(wanted - set(values))
    assert not missing, f"{path} is missing {', '.join(missing)}"

print("ok    the workspace desktop entries declare their document types")
