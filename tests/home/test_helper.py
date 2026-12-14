"""zacos9-home-helper with stand-ins for findmnt, mount, umount and
loginctl: planning, refusals, a scheduled move, the start-up move into a
staging folder and a verified bind mount, the login guard, detach, a
failed mount putting the old home back so a later start-up can finish, and
an active home from an older release getting exec and suid back.

usage: test_helper.py HELPER
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

helper = sys.argv[1]
failures = 0
GB = 1024 * 1024 * 1024


def check(ok, what):
    global failures
    print(("ok    " if ok else "FAIL  ") + what)
    failures += not ok


with tempfile.TemporaryDirectory() as d:
    base = Path(d)
    root, bin_, state = base / "root", base / "bin", base / "state"
    data = root / "mnt/data"
    other = root / "mnt/other"
    home = root / "home/alice"
    for path in (root / "etc/zacos9", home / "Documents", data, other, bin_, state):
        path.mkdir(parents=True)
    (home / "Documents/letter.txt").write_text("hello\n")
    (home / "bin").mkdir()
    tool = home / "bin/run-me"
    tool.write_text("#!/bin/sh\nexit 0\n")
    tool.chmod(0o755)
    try:
        os.setxattr(tool, "user.zacos9.test", b"kept")
        xattr_supported = True
    except OSError:
        xattr_supported = False
    (home / ".cache").mkdir()
    (home / ".cache/big").write_text("cache\n")
    (home / ".Trash-1001").mkdir()
    (home / ".Trash-1001/old").write_text("old trash\n")
    (home / ".local/share/Trash/files").mkdir(parents=True)
    (home / ".local/share/Trash/files/old").write_text("trash\n")
    (root / "etc/fstab").write_text(
        "UUID=1234 / ext4 errors=remount-ro 0 1\n"
        "UUID=5678 /mnt/data ext4 defaults,nofail,noatime 0 2\n"
        "UUID=9999 /mnt/other ntfs defaults 0 0\n")
    (root / "etc/zacos9/guest-account").write_text("guest\n")

    log = base / "log"
    fakes = {
        "findmnt": r'''
echo "findmnt $*" >> "$LOG"
for last in "$@"; do path=$last; done
case "$path" in
"$DATA")
	case "$*" in
	*-o\ SOURCE,FSTYPE,OPTIONS*) echo "/dev/sdb1 ext4 rw,noatime" ;;
	*-o\ UUID*) echo "$UUID" ;;
	*) exit 1 ;;
	esac ;;
"$OTHER")
	case "$*" in
	*-o\ SOURCE,FSTYPE,OPTIONS*) echo "/dev/sdc1 ntfs rw" ;;
	*-o\ UUID*) echo "9999" ;;
	*) exit 1 ;;
	esac ;;
"$HOME_PATH")
	case "$*" in
	*-R*) exit 0 ;;
	esac
	[ -e "$STATE/bind" ] || exit 1
	case "$*" in
	*-o\ UUID*) echo "$UUID" ;;
	*-o\ OPTIONS*)
		if [ -e "$STATE/home-flags" ]; then
			echo "rw,exec,suid"
		else
			echo "rw,nosuid,noexec"
		fi ;;
	*) echo "$UUID" ;;
	esac ;;
*) exit 1 ;;
esac
''',
        "mount": r'''
echo "mount $*" >> "$LOG"
[ -e "$STATE/mountfail" ] && exit 1
for last in "$@"; do path=$last; done
[ "$path" = "$HOME_PATH" ] || exit 1
case "$*" in
*remount*) /usr/bin/touch "$STATE/home-flags" ;;
*) /usr/bin/touch "$STATE/bind" "$STATE/home-flags" ;;
esac
''',
        "umount": r'''
echo "umount $*" >> "$LOG"
[ -e "$STATE/umountfail" ] && exit 1
/usr/bin/rm -f "$STATE/bind" "$STATE/home-flags"
''',
        "loginctl": r'''
echo "loginctl $*" >> "$LOG"
if [ -e "$STATE/session" ]; then echo active; else echo inactive; fi
''',
        "systemctl": 'echo "systemctl $*" >> "$LOG"\n',
    }
    for name, body in fakes.items():
        script = bin_ / name
        script.write_text("#!/bin/sh\n" + body)
        script.chmod(0o755)

    env = {
        "PATH": f"{bin_}:/usr/bin:/bin",
        "LOG": str(log),
        "STATE": str(state),
        "DATA": str(data),
        "OTHER": str(other),
        "HOME_PATH": str(home),
        "UUID": "5678",
        "ZACOS9_HOME_TEST": "1",
        "ZACOS9_HOME_ROOT": str(root),
        "ZACOS9_HOME_TEST_USER": "alice",
        "ZACOS9_HOME_TEST_UID": "1234",
        "ZACOS9_HOME_TEST_GID": "1234",
        "ZACOS9_HOME_DISK_FREE": str(10 * GB),
    }

    def run(*args, extra=None):
        log.write_text("")
        e = dict(env)
        e.update(extra or {})
        r = subprocess.run([sys.executable, "-I", helper, *args], env=e,
                           capture_output=True, text=True, timeout=120)
        return r.returncode, r.stdout, r.stderr.strip(), log.read_text()

    def facts(*args):
        code, out, err, _ = run(*args)
        found = {}
        for line in out.splitlines():
            key, _, value = line.partition("\t")
            found[key] = value
        return code, found, err

    def status():
        code, out, _, _ = run("status")
        rows = {}
        for line in out.splitlines():
            fields = line.split("\t")
            rows[fields[0]] = fields[1:]
        return code, rows

    def fstab():
        return (root / "etc/fstab").read_text()

    # ---- planning -------------------------------------------------------
    code, found, err = facts("plan", "alice", "/mnt/data")
    check(code == 0 and found.get("home") == "/home/alice" and
          found.get("target") == "/mnt/data/Users/alice" and found.get("uuid") == "5678" and
          int(found.get("size", "0")) > 0 and int(found.get("free", "0")) == 10 * GB,
          f"a plan says where the home is and how much room it needs {err}")
    check("zacos9 home: alice" not in fstab(), "planning changes no fstab line")

    code, _, err, _ = run("plan", "guest", "/mnt/data")
    check(code == 1 and "Guest account" in err, "the Guest account is refused")
    code, _, err, _ = run("plan", "root", "/mnt/data")
    check(code == 1 and "root account" in err, "root's home is refused")
    code, _, err, _ = run("plan", "alice", "/mnt/other")
    check(code == 1 and "ntfs" in err and "Linux file system" in err,
          "an NTFS disk is refused, with what to use instead")
    code, _, err, _ = run("plan", "alice", "/")
    check(code == 1 and "system's own disk" in err, "the system disk is refused")
    code, _, err, _ = run("plan", "alice", "/mnt/data",
                          extra={"ZACOS9_HOME_DISK_FREE": "1"})
    check(code == 1 and "MB free" in err, "a disk without room is refused")
    code, _, err, _ = run("plan", "alice", "/not-mounted")
    check(code == 1 and "no folder" in err, "a folder that isn't there is refused")

    old_fstab = fstab()
    (root / "etc/fstab").write_text(old_fstab.replace(
        "UUID=5678 /mnt/data ext4 defaults,nofail,noatime 0 2\n", ""))
    code, _, err, _ = run("plan", "alice", "/mnt/data")
    check(code == 1 and "start-up" in err,
          "a disk that isn't in fstab is refused, so it can't be missing at login")
    (root / "etc/fstab").write_text(old_fstab)

    # ---- the Users panel's per-person state ---------------------------
    code, found, err = facts("info", "alice")
    check(code == 0 and found.get("state") == "local" and found.get("home") == "/home/alice" and
          found.get("mount") == "", f"info says a home is still local {err}")
    code, found, err = facts("info", "john.doe")
    check(code == 0 and found.get("state") == "unsupported",
          "info says a name this feature can't manage is unsupported, not broken")

    # ---- a scheduled move, then cancel ---------------------------------
    code, out, err, _ = run("move", "alice", "/mnt/data", "--skip-cache")
    config = root / "etc/zacos9/home/alice"
    request = root / "var/lib/zacos9/home-move/alice"
    check(code == 0 and out.strip() == "scheduled" and config.exists() and request.exists() and
          "state=pending" in config.read_text() and not (data / "Users/alice").exists(),
          f"move schedules the copy for start-up and changes nothing yet {err}")
    code, rows = status()
    check(code == 0 and rows["alice"][0] == "pending" and rows["alice"][5] == "no",
          "status says the move is pending and the home isn't mounted yet")
    code, found, err = facts("info", "alice")
    check(code == 0 and found.get("state") == "pending" and found.get("mount") == "/mnt/data" and
          found.get("target") == "/mnt/data/Users/alice",
          f"info gives the Users panel the pending move's disk {err}")
    code, out, _, _ = run("cancel", "alice")
    check(code == 0 and out.strip() == "cancelled" and not config.exists() and
          not request.exists(), "cancel forgets a scheduled move")

    # ---- start-up: copy, verify, bind, remove the old home --------------
    run("move", "alice", "/mnt/data", "--skip-cache")
    code, out, err, calls = run("apply")
    check(code == 0 and "moved\talice" in out and (data / "Users/alice/Documents/letter.txt")
          .is_file() and (data / "Users/alice/.zacos9-home").is_file(),
          f"apply copies the home to the data disk and marks it as this move's {err}")
    for skipped in (".cache", ".Trash-1001", ".local/share/Trash"):
        check(not (data / "Users/alice" / skipped).exists(),
              f"--skip-cache leaves {skipped} behind")
    check(not home.exists() or not (home / "Documents/letter.txt").exists(),
          "the old home is gone after the copy checked out")
    check(os.access(data / "Users/alice/bin/run-me", os.X_OK),
          "an executable in the home is still executable in the copy")
    if xattr_supported:
        check(os.getxattr(data / "Users/alice/bin/run-me", "user.zacos9.test") == b"kept",
              "extended attributes in the home are copied")
    check(fstab().count("# zacos9 home: alice") == 1 and
          fstab().count("/mnt/data/Users/alice /home/alice none bind,nofail,exec,suid,"
                        "x-systemd.requires-mounts-for=/mnt/data 0 0") == 1,
          "one marked fstab block makes the bind mount at start-up")
    check((state / "bind").exists() and "state=active" in config.read_text() and
          not request.exists(), "the bind is mounted and the move is finished")
    check(f"mount -o bind,exec,suid {data}/Users/alice {home}" in calls,
          "the helper binds the copy directly with exec and suid; "
          "the fstab line is for the next boot")

    code, rows = status()
    check(code == 0 and rows["alice"][0] == "active" and rows["alice"][5] == "yes",
          "status says the home is on the data disk and mounted")
    code, found, err = facts("info", "alice")
    check(code == 0 and found.get("state") == "active" and found.get("mounted") == "yes",
          f"info says the home is active and mounted {err}")
    code, _, err, _ = run("move", "alice", "/mnt/data", "--skip-cache")
    check(code == 1 and "already" in err, "a second move of the same home is refused")

    # ---- an active home from an older release is repaired at start-up --
    current_line = ("/mnt/data/Users/alice /home/alice none bind,nofail,exec,suid,"
                    "x-systemd.requires-mounts-for=/mnt/data 0 0")
    old_line = ("/mnt/data/Users/alice /home/alice none bind,nofail,"
                "x-systemd.requires-mounts-for=/mnt/data 0 0")
    (root / "etc/fstab").write_text(fstab().replace(current_line, old_line))
    (state / "home-flags").unlink()
    code, out, err, calls = run("apply")
    check(code == 0 and fstab().count(current_line) == 1 and old_line not in fstab() and
          f"mount -o remount,bind,exec,suid {home}" in calls and
          (state / "home-flags").exists(),
          f"apply gives an older active home exec and suid back before login {err}")

    # ---- the login guard -----------------------------------------------
    code, _, err, _ = run("check", "alice")
    check(code == 0, "the guard lets the person in while the disk is mounted")
    (state / "bind").unlink()
    code, _, err, _ = run("check", "alice")
    check(code == 1 and "isn't connected" in err,
          f"the guard refuses a missing home disk with the reason {err}")
    code, _, err, _ = run("check", extra={"PAM_USER": "alice"})
    check(code == 1 and "isn't connected" in err,
          "PAM_USER names the person when no argument is given")
    code, _, _, _ = run("check", "bob")
    check(code == 0, "a person with no moved home is never stopped")
    code, _, _, _ = run("check", "john.doe")
    check(code == 0, "a name this feature can't manage (a dot) is left to PAM")
    code, _, _, _ = run("check", "../etc")
    check(code == 0, "a path isn't a person and is ignored harmlessly")
    (state / "bind").touch()

    # ---- detach keeps the files ----------------------------------------
    (state / "session").touch()
    code, _, err, _ = run("detach", "alice")
    check(code == 1 and "logged in" in err, "detach refuses while the person is logged in")
    (state / "session").unlink()
    code, out, err, _ = run("detach", "alice")
    check(code == 0 and out.strip() == "detached" and not config.exists() and
          not (state / "bind").exists() and "zacos9 home:" not in fstab() and
          (data / "Users/alice/Documents/letter.txt").is_file(),
          f"detach stops the bind but leaves the data in place {err}")

    # ---- a failed mount puts the old home back, then a retry finishes --
    home.mkdir(exist_ok=True)
    (home / "Documents").mkdir(exist_ok=True)
    (home / "Documents/letter.txt").write_text("hello\n")
    (state / "mountfail").touch()
    run("move", "alice", "/mnt/data", "--skip-cache")
    code, out, err, _ = run("apply")
    check(code == 0 and "failed\talice" in err and
          "state=failed" in config.read_text() and
          (home / "Documents/letter.txt").is_file() and
          "zacos9 home:" not in fstab(),
          f"a mount failure restores the old home and removes the fstab line {err}")
    code, rows = status()
    check(code == 0 and rows["alice"][0] == "failed" and rows["alice"][5] == "no",
          "status reports the failed move")
    code, found, err = facts("info", "alice")
    check(code == 0 and found.get("state") == "failed" and "mount failed" in found.get("error", ""),
          f"info gives the Users panel the failure's reason {err}")
    (state / "mountfail").unlink()
    (home / "Documents/letter.txt").write_text("changed after the failed move\n")
    code, out, err, _ = run("move", "alice", "/mnt/data", "--skip-cache")
    check(code == 0, f"the completed copy from the failed move can be tried again {err}")
    run("apply")
    code, out, err, _ = run("apply")
    check(code == 0 and "state=active" in config.read_text() and (state / "bind").exists() and
          fstab().count("# zacos9 home: alice") == 1,
          "the retry updates the completed copy and finishes")
    check((data / "Users/alice/Documents/letter.txt").read_text().startswith("changed"),
          "a change made after the failed move is in the copy before it is used")

    # ---- deleting the account stops the bind and removes the copy ------
    code, out, err, _ = run("remove", "alice", "--delete-data")
    check(code == 0 and out.strip() == "removed" and
          not (data / "Users/alice").exists() and not config.exists() and
          "zacos9 home:" not in fstab(),
          f"remove --delete-data takes the home off the disk before the account goes {err}")

    # ---- a wrong command line ------------------------------------------
    code, _, err, _ = run("move", "alice")
    check(code == 1 and "usage" in err, "a wrong command line says how to use it")

sys.exit(1 if failures else 0)
