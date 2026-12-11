import json
import os
import subprocess
import sys
import tempfile

tool = sys.argv[1]


def main():
    root = tempfile.mkdtemp()
    classic = os.path.join(root, "Classic")
    os.makedirs(os.path.join(classic, "AppleWorks 5", ".rsrc"))
    open(os.path.join(classic, "AppleWorks_6.sit"), "wb").close()

    environment = os.environ.copy()
    environment["HOME"] = root
    result = subprocess.run([sys.executable, tool, "--scan", "--json"],
                            capture_output=True, text=True, env=environment,
                            timeout=30)
    assert result.returncode == 0, result.stderr
    apps = {app["name"]: app for app in json.loads(result.stdout)["apps"]}
    assert apps["AppleWorks 5"]["source"] == "host", apps
    assert apps["AppleWorks 6"]["source"] == "installer", apps
    print("ok    Classic catalog finds an extracted app and an installer archive")

    # A disk image is not needed for the host/installer paths; a missing one
    # must not stop the scan.
    assert "Macintosh HD (PPC).dsk" not in result.stderr


main()
