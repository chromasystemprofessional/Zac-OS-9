"""zacos9-classic: the guest cannot read the rest of the home.

The launcher runs Basilisk II in bubblewrap by default; SheepShaver asks for
the sandbox explicitly here, because it needs CAP_SYS_RAWIO to map low memory
and a normal system's default launch leaves the sandbox off. This test puts
fake emulators in the sandbox: they fail if ~/.ssh or a desktop setting is
readable, and write to the Classic folder and their private HOME. Skips when
bubblewrap or user namespaces are unavailable (for example inside some CI
containers), because the sandbox then cannot be exercised.

usage: test_sandbox.py LAUNCHER
"""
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


def bubblewrap_works():
    if not shutil.which("bwrap"):
        return False
    try:
        result = subprocess.run(
            ["bwrap", "--unshare-all", "--ro-bind", "/", "/", "--", "/bin/true"],
            capture_output=True, timeout=10)
    except (OSError, subprocess.TimeoutExpired):
        return False
    return result.returncode == 0


if not bubblewrap_works():
    print("skip: bubblewrap or unprivileged user namespaces are unavailable")
    sys.exit(0)

with tempfile.TemporaryDirectory(dir=Path.home()) as d:
    root = Path(d)
    home = root / "home"
    classic = home / "Classic"
    emulators = root / "emulators"
    runtime = root / "run"
    for folder in (classic, emulators, runtime, home / ".ssh", home / ".config" / "zacos9"):
        folder.mkdir(parents=True, exist_ok=True)
    (home / ".ssh" / "id_rsa").write_text("a private key\n")
    (home / ".config" / "zacos9" / "desktop.conf").write_text("a setting=secret\n")
    (classic / "rom").write_bytes(bytes.fromhex("9630c68b") + bytes(4 * 1024 * 1024 - 4))

    sheep = emulators / "SheepShaver"
    sheep.write_text(
        "#!/bin/sh\n"
        '[ -r "$HOST_HOME/.ssh/id_rsa" ] && exit 42\n'
        '[ -e "$HOST_HOME/.config/zacos9/desktop.conf" ] && exit 43\n'
        '[ "$HOME" = "$HOST_HOME/.config/zacos9/classic-home" ] || exit 44\n'
        'printf ok > "$HOST_HOME/Classic/sandbox-wrote" || exit 45\n'
        'printf prefs > "$HOME/prefs-ok" || exit 46\n'
        "exit 0\n")
    sheep.chmod(0o755)

    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("XDG_", "ZACOS9_"))}
    env.update(
        HOME=str(home),
        HOST_HOME=str(home),
        ZACOS9_CLASSIC_DIR=str(classic),
        ZACOS9_EMULATORS=str(emulators),
        ZACOS9_CLASSIC_SANDBOX="yes",
        ZACOS9_CLASSIC_WINDOWS="0",
        XDG_RUNTIME_DIR=str(runtime),
    )
    result = subprocess.run([launcher], env=env, capture_output=True, text=True,
                            timeout=30)
    check(result.returncode == 0,
          "the sandboxed emulator starts" +
          (f" ({result.stderr.strip()})" if result.returncode else ""))
    check_result = subprocess.run([launcher, "--check"], env=env,
                                  capture_output=True, text=True, timeout=30)
    check(check_result.returncode == 0 and
          "sandbox: bwrap (network: no, gpu: no)" in check_result.stdout,
          "--check reports the sandbox and its defaults")
    check((classic / "sandbox-wrote").is_file(),
          "the Classic folder is writable inside the sandbox")
    check((home / ".config" / "zacos9" / "classic-home" / "prefs-ok").is_file(),
          "the emulator has a private, writable HOME")
    check((home / ".ssh" / "id_rsa").is_file(),
          "the test's key is still on the host")
    check("42" not in result.stderr and "43" not in result.stderr,
          "the guest could not read ~/.ssh or the desktop settings")

    # SheepShaver maps low memory before it reads the ROM. With a normal
    # vm.mmap_min_addr that needs CAP_SYS_RAWIO, which the sandbox drops, so
    # the default launch must leave the sandbox off or no window appears.
    try:
        min_addr = int(Path("/proc/sys/vm/mmap_min_addr").read_text().strip())
    except (OSError, ValueError):
        min_addr = 65536
    if min_addr:
        auto_home = root / "auto-home"
        sheep.write_text(
            "#!/bin/sh\n"
            f"printf '%s' \"$HOME\" > {shlex.quote(str(auto_home))}\n"
            "exit 0\n")
        env_auto = dict(env)
        env_auto["ZACOS9_CLASSIC_SANDBOX"] = "auto"
        check_result = subprocess.run([launcher, "--check"], env=env_auto,
                                      capture_output=True, text=True, timeout=30)
        check(check_result.returncode == 0 and
              "sandbox: no" in check_result.stdout and
              "sandbox note:" in check_result.stdout,
              "auto leaves the sandbox off for SheepShaver when it needs low memory")
        result = subprocess.run([launcher], env=env_auto, capture_output=True,
                                text=True, timeout=30)
        check(result.returncode == 0 and auto_home.is_file() and
              auto_home.read_text() == str(home),
              "an automatic launch runs SheepShaver without the sandbox")

        # Basilisk II does not map low memory this way, so --68k keeps the
        # sandbox as its default.
        basilisk = emulators / "BasiliskII"
        basilisk.write_text("#!/bin/sh\nexit 0\n")
        basilisk.chmod(0o755)
        (classic / "rom68").write_bytes(
            bytes.fromhex("f1acad13") + bytes(1024 * 1024 - 4))
        check_result = subprocess.run([launcher, "--68k", "--check"],
                                      env=env_auto, capture_output=True,
                                      text=True, timeout=30)
        check(check_result.returncode == 0 and
              "sandbox: bwrap" in check_result.stdout and
              "sandbox note:" not in check_result.stdout,
              "Basilisk II keeps the sandbox by default")
    else:
        print("skip: vm.mmap_min_addr is 0, so the sandbox can run SheepShaver")

sys.exit(1 if failures else 0)
