"""zacos9-classic: launch Executor 2000 with apps, disks and one session.

usage: test_open.py LAUNCHER
"""
import json
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

launcher = sys.argv[1]
failures = 0


def check(ok, what):
    global failures
    print(("ok    " if ok else "FAIL  ") + what)
    failures += not ok


def hfs(path, size=512 * 1024):
    data = bytearray(size)
    data[1024:1026] = b"BD"
    path.write_bytes(bytes(data))


with tempfile.TemporaryDirectory() as d:
    root = Path(d)
    home, classic, emulators, runtime = (
        root / "home", root / "home" / "Classic", root / "emulators", root / "run")
    records = root / "mac-records"
    sysfs = root / "sys-block"
    for folder in (classic, emulators, runtime, home / "Apps", records, sysfs):
        folder.mkdir(parents=True)
    disk = classic / "A.dsk"
    hfs(disk)
    extra = root / "Extra.dsk"
    hfs(extra)
    app = home / "Apps" / "Test App"
    app.write_text("an application")
    doc = home / "Apps" / "Notes"
    doc.write_text("notes")
    doc2 = home / "Apps" / "More Notes"
    doc2.write_text("more notes")
    outside = root / "outside.App"
    outside.write_text("an application")
    record = root / "executor-record"
    fake = emulators / "executor"
    fake.write_text(
        "#!/bin/sh\n"
        "{ printf 'args:'\n"
        "  for a in \"$@\"; do printf ' [%s]' \"$a\"; done\n"
        "  printf '\\nMacVolumes=%s\\n' \"${MacVolumes-}\"\n"
        "  printf 'Volume=%s\\n' \"${ZACOS9_EXECUTOR_VOLUME-}\"\n"
        "  printf 'VolumeName=%s\\n' \"${ZACOS9_EXECUTOR_VOLUME_NAME-}\"\n"
        "  printf 'SystemFolder=%s\\n' \"${SystemFolder-}\"\n"
        f"}} > {shlex.quote(str(record))}\n")
    fake.chmod(0o755)

    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("XDG_", "ZACOS9_"))}
    env.update(
        HOME=str(home),
        ZACOS9_EXECUTOR_DIR=str(classic),
        ZACOS9_EMULATORS=str(emulators),
        ZACOS9_MAC_MOUNT_RECORDS=str(records),
        ZACOS9_EXECUTOR_SYSFS_BLOCK=str(sysfs),
        XDG_RUNTIME_DIR=str(runtime),
    )

    def run(*args, env=env):
        result = subprocess.run([launcher, *args], env=env,
                                capture_output=True, text=True, timeout=30)
        return result.returncode, result.stdout.splitlines(), result.stderr

    def recorded():
        return record.read_text() if record.exists() else ""

    def volumes():
        for line in recorded().splitlines():
            if line.startswith("MacVolumes="):
                return line[11:].split(";") if line[11:] else []
        return []

    code, out, err = run("--check", "--open", str(app), "--document", str(doc))
    check(code == 0 and f"executor: {fake}" in out, "--check names Executor")
    check(f"disk: {disk}" in out, "--check lists the disk image in Classic")
    check(f"open: {app}" in out, "--check maps --open to the host file")
    check(f"document: {doc}" in out, "--check maps --document to the host file")
    check(not record.exists(), "--check runs no session")
    check(not (home / ".executor").exists(), "--check writes no Executor config")

    code, out, err = run("--open", str(app))
    check(code == 0 and recorded() ==
          f"args: [{app}]\nMacVolumes={disk}\nVolume=\nVolumeName=\nSystemFolder=\n",
          "opening an app runs Executor with that app and the Classic disks")
    check((home / ".executor" / "printers.ini").exists() and
          "Default Printer=lp" in (home / ".executor" / "printers.ini").read_text(),
          "Executor's print dialog gets the CUPS default printer")
    check("Printer=Default Printer" in
          (home / ".executor" / "printdef.ini").read_text(),
          "and it is the default printer")

    record.unlink()
    code, out, err = run("--open", str(app), "--document", str(doc))
    check(code == 0 and recorded().startswith(f"args: [{app}] [{doc}]\n"),
          "--document follows the app as Executor's next argument")

    record.unlink()
    code, out, err = run("--open", str(app), "--document", str(doc), "--document", str(doc2))
    check(code == 0 and recorded().startswith(f"args: [{app}] [{doc}] [{doc2}]\n"),
          "several documents keep their order")

    code, out, err = run("--document", str(doc))
    check(code == 2 and "needs --open" in err,
          "--document without --open is refused")

    code, out, err = run("--open", str(app), "--document", str(home / "Apps" / "Missing"))
    check(code == 2 and "document" in err and "not found" in err,
          "a missing document is refused")

    record.unlink()
    code, out, err = run("--disk", str(extra), "--open", str(app))
    check(code == 0 and recorded().startswith(f"args: [{app}]\n") and
          sorted(volumes()) == sorted([str(extra), str(disk)]),
          "--disk adds a Mac volume from anywhere")

    # A Mac CD/image mounted in Sniffer is attached to Executor too, so an
    # app on or using the disc sees its volume (PowerCD needs the disc).
    mounted_image = root / "Mounted Disc.iso"
    hfs(mounted_image)
    loopdir = sysfs / "loop7" / "loop"
    loopdir.mkdir(parents=True)
    (loopdir / "backing_file").write_text(str(mounted_image) + "\n")
    mount_record = records / "259-2.json"
    mount_record.write_text(json.dumps({
        "device": "/dev/loop7p3", "path": str(root / "mnt"), "name": "Mounted Disc"}))
    record.unlink()
    code, out, err = run("--open", str(app))
    check(code == 0 and sorted(volumes()) == sorted([str(mounted_image), str(disk)]),
          "a Mac image mounted in Sniffer is attached along with the Classic disks")
    record.unlink()
    code, out, err = run("--check", "--open", str(app))
    check(code == 0 and f"disk: {mounted_image}" in out,
          "--check lists a mounted Mac image")
    mount_record.unlink()

    record.unlink(missing_ok=True)
    code, out, err = run()
    check(code == 0 and recorded() ==
          f"args:\nMacVolumes={disk}\nVolume={classic.resolve()}\n"
          f"VolumeName=Classic\n"
          f"SystemFolder={classic.resolve()}/.executor/System Folder\n",
          "a plain launch mounts the Classic folder, not the host root, and attaches Classic disks")

    record.unlink()
    code, out, err = run("--open", str(outside))
    check(code == 0 and recorded().startswith(f"args: [{outside}]\n"),
          "an app outside the home folder opens directly")

    record.unlink()
    code, out, err = run("--open", str(home / "Apps" / "Missing"))
    check(code == 2 and "not found" in err and not record.exists(),
          "a missing app is refused")

    code, out, err = run("--open", str(home / "Apps"))
    check(code == 2 and "not a Classic application" in err,
          "a folder is not a Classic application")

    code, out, err = run("--disk", str(root / "Missing.dsk"))
    check(code == 2 and "was not found" in err,
          "a missing disk image is refused")

    # A plain Browser launch keeps one session, but each --open app runs in
    # its own Executor process, so another app can open while it is running.
    record.unlink(missing_ok=True)
    (runtime / "zacos9-executor").mkdir(parents=True, exist_ok=True)
    sleeper = subprocess.Popen(["sleep", "30"])
    try:
        (runtime / "zacos9-executor" / "session.pid").write_text(f"{sleeper.pid}\n")
        code, out, err = run()
        check(code == 0 and "already running" in err and not record.exists(),
              "a plain launch leaves a running session alone")
        code, out, err = run("--open", str(app))
        check(code == 0 and recorded().startswith(f"args: [{app}]\n"),
              "a second 68K app opens in its own Executor process")
        record.unlink(missing_ok=True)
        code, out, err = run("--check", "--open", str(app))
        check(code == 0 and "already running" not in err,
              "--check allows another 68K app beside a running session")
    finally:
        sleeper.terminate()
        sleeper.wait()

    # A checkout whose path has a space must still find Executor: the
    # variable is not word-split.
    record.unlink(missing_ok=True)
    spaced = root / "emu lators"
    spaced.mkdir()
    shutil.copy2(fake, spaced / "executor")
    code, out, err = run("--open", str(app), env={**env, "ZACOS9_EMULATORS": str(spaced)})
    check(code == 0 and recorded().startswith(f"args: [{app}]\n"),
          "an emulator folder whose path has a space is found")

    # A fresh Debian install has no Executor: say where it comes from.
    empty = root / "no-emulators"
    empty.mkdir()
    code, out, err = run(env={**env, "ZACOS9_EMULATORS": str(empty)})
    check(code == 2 and "ZacOS 9 ISO" in err and
          "emulation/build-executor.sh" in err,
          "a missing executor points at the ISO or a source build")

    # A standalone build-executor.sh writes here, and the installed
    # desktop finds it without ZACOS9_EMULATORS.
    record.unlink(missing_ok=True)
    local = home / ".local" / "libexec" / "zacos9"
    local.mkdir(parents=True)
    shutil.copy2(fake, local / "executor")
    env_local = {k: v for k, v in env.items() if k != "ZACOS9_EMULATORS"}
    code, out, err = run("--open", str(app), env=env_local)
    check(code == 0 and recorded().startswith(f"args: [{app}]\n"),
          "an executor in the user's libexec is found")

    # An installed classic app gets a small Mac volume rooted at its folder
    # (with a hidden System Folder inside), so old apps find support files
    # beside them without walking the whole Linux root.
    installed_dir = classic / "Applications"
    installed_dir.mkdir()
    installed = installed_dir / "Installed App"
    installed.write_text("an application")
    record.unlink(missing_ok=True)
    code, out, err = run("--open", str(installed))
    resolved_dir = str(installed_dir.resolve())
    check(code == 0 and f"Volume={resolved_dir}\n" in recorded() and
          f"SystemFolder={resolved_dir}/.executor/System Folder\n" in recorded(),
          "an app in Classic/Applications runs on a volume rooted at that folder")
    outside_doc = root / "Somewhere" / "Notes"
    outside_doc.parent.mkdir()
    outside_doc.write_text("notes")
    record.unlink(missing_ok=True)
    code, out, err = run("--open", str(installed), "--document", str(outside_doc))
    check(code == 0 and "Volume=\n" in recorded() and
          "VolumeName=\n" in recorded() and
          "SystemFolder=\n" in recorded(),
          "a document outside the app's folder keeps the host root volume")

    # A session locale that isn't installed on the host must not abort
    # Executor: the launcher picks an installed fallback first.
    locale_emulators = root / "locale-emulators"
    locale_emulators.mkdir()
    locale_fake = locale_emulators / "executor"
    locale_fake.write_text(
        "#!/bin/sh\nprintf '%s\\n' \"${LC_ALL-}\" > " + shlex.quote(str(record)) + "\n")
    locale_fake.chmod(0o755)
    record.unlink(missing_ok=True)
    bad_locale_env = {k: v for k, v in env.items()
                      if k not in ("LC_ALL", "LC_CTYPE", "LC_COLLATE", "LC_MESSAGES")}
    bad_locale_env.update(ZACOS9_EMULATORS=str(locale_emulators), LANG="zz_ZZ.UTF-8")
    code, out, err = run("--open", str(app), env=bad_locale_env)
    check(code == 0 and recorded().strip() in ("C.UTF-8", "C.utf8", "en_US.UTF-8", "C"),
          "an uninstalled session locale falls back to an installed one")

    # No Classic folder is fine: Executor opens its own Browser, mounting an
    # empty Classic folder instead of the host root.
    shutil.rmtree(classic)
    record.unlink(missing_ok=True)
    code, out, err = run("--open", str(app))
    check(code == 0 and recorded() ==
          f"args: [{app}]\nMacVolumes=\nVolume=\nVolumeName=\nSystemFolder=\n",
          "a missing Classic folder mounts no disks and needs no setup")
    record.unlink(missing_ok=True)
    code, out, err = run()
    check(code == 0 and classic.is_dir() and recorded() ==
          f"args:\nMacVolumes=\nVolume={classic.resolve()}\n"
          f"VolumeName=Classic\n"
          f"SystemFolder={classic.resolve()}/.executor/System Folder\n",
          "a plain launch creates and mounts the Classic folder, not the host root")

sys.exit(1 if failures else 0)
