#!/usr/bin/env python3
"""Catalog applications installed in the user's Old Dog Mac OS 9 system.

The catalog is deliberately small: an application is a top-level folder in
~/Classic or a known application folder in the Macintosh HD image.  A native
adapter decides whether a catalog entry has a Linux equivalent.

usage: classic-apps.py --scan [--output FILE] [--json]
"""
import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MAC_HFS = ROOT / "tools" / "mac-hfs.py"
DISK = Path.home() / "Classic" / "Macintosh HD (PPC).dsk"
CACHE = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache")) / "zacos9" / "classic-apps.json"

NON_APPS = {
    "Applications", "Apple Extras", "Assistants", "Cleanup At Startup",
    "Desktop DB", "Desktop DF", "Desktop Folder", "Installer Logs",
    "Internet", "Late Breaking News", "Shutdown Check", "System Folder",
    "Temporary Items", "TheFindByContentFolder", "TheVolumeSettingsFolder",
    "Trash", "Utilities", "Web Pages",
}

# The HFS listing includes loose files as well as folders.  Keep install
# images, archives and logs out of the application catalog.
NON_APP_SUFFIXES = (".img", ".sit", ".bin", ".pdf", ".rtf", ".txt", ".log")

# A user may have the installer archive in Classic instead of an installed
# copy.  The AppleWorks adapter can unpack these, so the catalog offers the
# workspace for them too.
INSTALLERS = {
    "AppleWorks_6.sit": ("AppleWorks 6", "6"),
    "AppleWorks(5.0.4).sit": ("AppleWorks 5", "5"),
    "HyperCard241.img_.sit": ("HyperCard 2.4.1", "2.4.1"),
}


def installer_for(name):
    installed = INSTALLERS.get(name)
    if installed:
        return installed
    lower = name.casefold()
    if lower.endswith(".sit") and lower.startswith("appleworks"):
        version = "6" if "6" in lower else "5" if "5" in lower else ""
        return (f"AppleWorks {version}".strip(), version)
    return None


def is_app_name(name):
    if name in NON_APPS:
        return False
    lower = name.casefold()
    if lower.endswith(NON_APP_SUFFIXES) or lower.endswith(" install log"):
        return False
    return True

def version_of(name):
    match = re.search(r"(\d+(?:\.\d+)*)", name)
    return match.group(1) if match else ""

def app_version(name, path, source):
    """Version for the catalog, including applications whose folder name
    does not carry it.  Claris Emailer 1.x and 2.x both install a folder
    called "Claris Emailer Folder"; the 2.0 application inside it is named
    "Claris Emailer", while 1.x ships "Claris Emailer 1.0"."""
    version = version_of(name)
    if name.casefold() == "claris emailer folder":
        if source == "host":
            folder = Path(path)
            if (folder / "Claris Emailer").is_file():
                version = "2.0"
            elif (folder / "Claris Emailer 1.0").is_file():
                version = "1.0"
        else:
            # The standard 2.0 install folder is "Claris Emailer Folder";
            # 1.x installers used "Claris Emailer 1.0 Folder".
            version = "2.0"
    return version

def host_apps():
    out = []
    roots = [Path.home() / "Classic", Path.home() / "Classic" / "Applications"]
    seen = set()
    for root in roots:
        if not root.is_dir():
            continue
        for entry in sorted(root.iterdir()):
            if entry in seen:
                continue
            if entry.is_file():
                installed = installer_for(entry.name)
                if installed:
                    seen.add(entry)
                    out.append({"name": installed[0], "path": str(entry),
                                "version": installed[1],
                                "source": "installer"})
                continue
            if not entry.is_dir():
                continue
            if not (entry / ".rsrc").is_dir():
                continue
            seen.add(entry)
            name = entry.name.replace("\u00ae", "").strip()
            if not is_app_name(name):
                continue
            out.append({"name": name, "path": str(entry),
                        "version": app_version(name, str(entry), "host"),
                        "source": "host"})
    return out

def disk_apps():
    if not DISK.is_file() or not MAC_HFS.is_file():
        return []
    try:
        listing = subprocess.run(
            [sys.executable, str(MAC_HFS), "--image", str(DISK), "--list"],
            capture_output=True, text=True, timeout=30, check=True).stdout
    except (OSError, subprocess.SubprocessError):
        return []
    out = []
    for line in listing.splitlines():
        name = line.strip()
        if not name or not is_app_name(name):
            continue
        out.append({"name": name.replace("\u00ae", "").strip(), "path": name,
                    "version": app_version(name, name, "disk"),
                    "source": "disk"})
    return out

def scan():
    apps = {}
    for app in host_apps() + disk_apps():
        key = (app["name"].casefold(), app["path"])
        # A host copy is more useful than a disk path of the same app.
        if key not in apps or app["source"] == "host":
            apps[key] = app
    return {"scanned": __import__("datetime").datetime.now().astimezone().isoformat(timespec="seconds"),
            "apps": list(apps.values())}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scan", action="store_true")
    parser.add_argument("--output", default=str(CACHE))
    parser.add_argument("--json", action="store_true", help="write the catalog to stdout")
    args = parser.parse_args()
    if not args.scan:
        parser.error("--scan is required")
    catalog = scan()
    text = json.dumps(catalog, indent=2, ensure_ascii=False) + "\n"
    if args.json:
        sys.stdout.write(text)
    else:
        output = Path(args.output)
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(text, encoding="utf-8")
        print(f"classic-apps: {len(catalog['apps'])} application(s) in {output}")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
