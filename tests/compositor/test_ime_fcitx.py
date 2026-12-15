#!/usr/bin/env python3
"""Smoke test with the real Fcitx 5 as the input method: it should
connect to the compositor's input-method global, activate for the
test program's field, and a letter typed on the virtual keyboard
should reach Fcitx and then the program (through Fcitx's own virtual
keyboard on older versions, or straight back from Fcitx when it does
not use the key), proving the grab loop works both ways.

Then Return closes the field while it is still down, as it closes a
dialog: Fcitx repeats held keys itself, so unless it hears the release
(or that the field went), it goes on typing Return into the program.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time

WM, APP, VKBD = sys.argv[1], sys.argv[2], sys.argv[3]

if not shutil.which("fcitx5") or not shutil.which("dbus-run-session"):
    print("skip: fcitx5 or dbus-run-session is not installed")
    sys.exit(77)


def wait_for(path, needle, timeout=25.0):
    end = time.time() + timeout
    while time.time() < end:
        try:
            with open(path, errors="replace") as f:
                if needle in f.read():
                    return True
        except FileNotFoundError:
            pass
        time.sleep(0.2)
    return False


def count_in(path, needle):
    try:
        with open(path, errors="replace") as f:
            return f.read().count(needle)
    except FileNotFoundError:
        return 0


def main():
    results = []

    def check(name, ok):
        results.append((name, ok))
        print(("ok  " if ok else "FAIL") + " - " + name)

    runtime = tempfile.mkdtemp(prefix="zacos-fcitx-")
    os.chmod(runtime, 0o700)
    env = dict(os.environ)
    env.update({
        "XDG_RUNTIME_DIR": runtime,
        "WLR_BACKENDS": "headless",
        "WLR_RENDERER": "pixman",
        "WLR_HEADLESS_OUTPUTS": "1",
        "LIBINPUT_NO_DEVICES": "1",
        "XDG_CONFIG_HOME": os.path.join(runtime, "config"),
        "HOME": runtime,
        "LANG": "C.UTF-8",
    })
    procs = []
    logs = {}
    try:
        for name, cmd in (("wm", [WM]), ("app", [APP, "--close-on-key=28"])):
            logs[name] = os.path.join(runtime, name + ".log")
            f = open(logs[name], "w")
            procs.append(subprocess.Popen(cmd, env=env, stdout=f, stderr=subprocess.STDOUT))
            if name == "wm":
                end = time.time() + 20
                sock = None
                while time.time() < end:
                    for p in os.listdir(runtime):
                        if p.startswith("wayland-") and not p.endswith(".lock"):
                            sock = p
                            break
                    if sock:
                        break
                    time.sleep(0.2)
                env["WAYLAND_DISPLAY"] = sock
            else:
                wait_for(logs["app"], "APP keyboard-enter", timeout=10)
            time.sleep(0.5)

        # Baseline: before fcitx, a typed key goes straight in.
        subprocess.run([VKBD, "30"], env=env, timeout=30,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        wait_for(logs["app"], "APP key keycode=30 state=1")

        logs["fcitx"] = os.path.join(runtime, "fcitx.log")
        f = open(logs["fcitx"], "w")
        procs.append(subprocess.Popen(
            ["dbus-run-session", "--", "fcitx5", "--verbose",
             "default=5,key_trace=5"], env=env,
            stdout=f, stderr=subprocess.STDOUT))
        check("fcitx starts (its wayland input method loads)",
              wait_for(logs["fcitx"], "Loaded addon waylandim", timeout=30))
        # Let it finish starting and take the grab before typing.
        wait_for(logs["fcitx"], "org.fcitx.Fcitx5", timeout=30)
        time.sleep(5)

        app_before = open(logs["app"], errors="replace").read()
        enters = app_before.count("APP keyboard-enter")
        fcitx_before = count_in(logs["fcitx"], "KeyEvent:")
        ok_key = grabbed = False
        # Through fcitx the key reaches the input method, which decides what
        # to do with it. Fcitx 5.1.12 returns a key it does not use straight
        # to the focused client, so the program can see it without a new
        # keyboard-enter (older versions switched the seat to fcitx's virtual
        # keyboard first). Accept either, provided fcitx itself logged the
        # key, which proves the compositor routed it through the grab.
        deadline = time.time() + 20
        while time.time() < deadline:
            subprocess.run([VKBD, "31"], env=env, timeout=30,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            ok_key = wait_for(logs["app"], "APP key keycode=31 state=1", timeout=2)
            app_after = open(logs["app"], errors="replace").read()
            fcitx_key = count_in(logs["fcitx"], "KeyEvent:") > fcitx_before
            if ok_key and (fcitx_key or app_after.count("APP keyboard-enter") > enters):
                grabbed = True
                break
            time.sleep(0.2)
        check("typed key comes back into the program through fcitx", ok_key and grabbed)

        # Return (28), held 200 ms; the program closes its field on the
        # press. Fcitx starts repeating after the delay (600 ms, less 100)
        # and 25 a second: two seconds on, a stuck key has come back dozens
        # of times.
        subprocess.run([VKBD, "28"], env=env, timeout=30,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        check("Return reaches the program and closes the field",
              wait_for(logs["app"], "APP field closed"))
        time.sleep(2.0)
        presses = count_in(logs["app"], "APP key keycode=28 state=1")
        print(f"Return presses the program saw: {presses}")
        check("Return is not repeated after the field closed", presses == 1)
        check("fcitx still running", procs[-1].poll() is None)
    finally:
        for name, path in logs.items():
            print(f"--- {name} log ---")
            try:
                print(open(path, errors="replace").read()[-3000:])
            except FileNotFoundError:
                print("(none)")
        for p in procs:
            p.terminate()
        for p in procs:
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                p.kill()
    failed = [n for n, ok in results if not ok]
    print(f"{len(results) - len(failed)}/{len(results)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
