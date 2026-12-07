import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(sys.argv[1])
scanner = root / "tools" / "classic" / "classic-apps.py"

with tempfile.TemporaryDirectory(prefix="zacos9-classic-apps-") as temporary:
    home = Path(temporary)
    classic = home / "Classic"
    classic.mkdir()
    (classic / "Applications").mkdir()

    def application(name, app_file):
        folder = classic / name
        (folder / ".rsrc").mkdir(parents=True)
        if app_file:
            (folder / app_file).write_text("x")

    # 2.0 ships the application as "Claris Emailer"; 1.x as
    # "Claris Emailer 1.0", and the folder name alone does not tell them
    # apart.  The scanner must report the version from the inner file.
    application("Claris Emailer Folder", "Claris Emailer")
    application("Claris Emailer 1.0 Folder", "Claris Emailer 1.0")
    application("Adobe Illustrator 9", "Adobe Illustrator 9")
    application("AppleWorks 5", None)
    (classic / "AppleWorks_6.sit").write_text("installer")
    (classic / "HyperCard241.img_.sit").write_text("installer")

    env = os.environ | {
        "HOME": str(home),
        "XDG_CACHE_HOME": str(home / "cache"),
    }
    result = subprocess.run(
        [sys.executable, str(scanner), "--scan", "--json"],
        env=env, capture_output=True, text=True, check=True)
    catalog = json.loads(result.stdout)
    by_name = {app["name"]: app for app in catalog["apps"]}

    assert by_name["Claris Emailer Folder"]["version"] == "2.0", by_name
    assert by_name["Claris Emailer 1.0 Folder"]["version"] == "1.0", by_name
    assert by_name["Adobe Illustrator 9"]["version"] == "9", by_name
    assert by_name["AppleWorks 5"]["source"] == "host", by_name
    assert by_name["AppleWorks 6"]["source"] == "installer", by_name
    assert by_name["AppleWorks 6"]["version"] == "6", by_name
    assert by_name["HyperCard 2.4.1"]["source"] == "installer", by_name
    assert by_name["HyperCard 2.4.1"]["version"] == "2.4.1", by_name

print("ok    classic application catalog")
