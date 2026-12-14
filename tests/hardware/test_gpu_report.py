"""zacos9-gpu-report against a fake /proc, /sys and command set."""

from pathlib import Path
import os
import subprocess
import sys
import tempfile

script = sys.argv[1]


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def executable(path, text):
    write(path, text)
    path.chmod(0o755)


root = Path(tempfile.mkdtemp())
proc = root / "proc"
sysfs = root / "sys"
bin_dir = root / "bin"
home = root / "home"
write(home / ".local/state/zacos9/session.log", "FAKE session log line\n")

worker = proc / "123"
write(worker / "comm", "kworker/u8:13-events_unbound\n")
write(worker / "stack", "[<0>] nv50_dmac_wait+0x1a0/0x200\n[<0>] process_one_work+0x1d0/0x580\n")
write(sysfs / "class/drm/card0/device/uevent",
      "DRIVER=nouveau\nPCI_ID=10DE:0863\nPCI_SUBSYS_ID=106B:00B4\n")
write(sysfs / "class/drm/card0/device/boot_vga", "1\n")
write(sysfs / "class/drm/card0-HDMI-A-1/status", "connected\n")
write(sysfs / "class/drm/card0-HDMI-A-1/enabled", "enabled\n")
write(sysfs / "class/drm/card0-HDMI-A-1/dpms", "On\n")
write(sysfs / "class/drm/card0-HDMI-A-1/modes", "1920x1080\n1280x720\n")
write(sysfs / "class/drm/card1-DP-1/status", "disconnected\n")
write(sysfs / "firmware/acpi/interrupts/gpe06", "49000  EN STS enabled\n")
write(sysfs / "firmware/acpi/interrupts/gpe17", "3  EN STS enabled\n")
runtime = root / "run"
write(runtime / "zacos9-outputs-wayland-0",
      "output HDMI-A-1 1920x1080 scale 1 nested 0 x 0 y 0 main 1 rotate 0\n")

executable(bin_dir / "lspci", """#!/bin/sh
echo '00:02.0 VGA compatible controller [0300]: NVIDIA Corporation MCP7A GeForce 9400M [10de:0863] (rev b1)'
echo '\\tKernel driver in use: nouveau'
echo '\\tKernel modules: nouveau'
""")
executable(bin_dir / "journalctl", """#!/bin/sh
echo 'FAKE journal: nouveau 0000:00:02.0: DRM initialized'
""")
executable(bin_dir / "dpkg-query", """#!/bin/sh
echo 'zacos9 1.18.45'
""")

env = dict(os.environ, HOME=str(home), ZACOS9_PROC=str(proc),
           ZACOS9_SYSFS=str(sysfs), XDG_RUNTIME_DIR=str(runtime),
           PATH=str(bin_dir) + ":" + os.environ.get("PATH", ""))


def run(*args):
    return subprocess.run(["sh", script, *args], env=env,
                          capture_output=True, text=True)


result = run()
assert result.returncode == 0, result.stderr
out = result.stdout
assert "ZacOS 9 graphics and CPU report" in out
assert "kworker/u8:13-events_unbound" in out
assert "nv50_dmac_wait" in out
assert "GeForce 9400M" in out
assert "DRIVER=nouveau" in out
assert "boot_vga: 1" in out
assert "card0-HDMI-A-1: connected" in out
assert "modes:\n    1920x1080\n    1280x720" in out
assert "card1-DP-1: disconnected" in out
assert str(runtime / "zacos9-outputs-wayland-0") in out
assert "output HDMI-A-1 1920x1080 scale 1" in out
assert "gpe06 49000" in out
assert "gpe17 3" in out
assert "FAKE journal" in out
assert "FAKE session log line" in out
assert "File: " + str(home / ".local/state/zacos9/session.log") in out
print("ok    the report names the GPU, connectors, outputs, worker, GPE counts and session log")

result = run("--help")
assert result.returncode == 0 and "Usage: zacos9-gpu-report" in result.stdout
print("ok    --help prints the usage")

report = root / "report.txt"
result = run(str(report))
assert result.returncode == 0, result.stderr
assert result.stdout == "", result.stdout
assert "Writing report to" in result.stderr
assert "nv50_dmac_wait" in report.read_text()
print("ok    an output file gets the whole report")

(worker / "comm").write_text("kworker/0:1-events\n")
result = run()
assert result.returncode == 0, result.stderr
assert "No events_unbound kworker is running." in result.stdout
print("ok    no unbound worker is said plainly")
