# Hardware quirks

Fixes for particular computers that the system has to apply, not the
desktop. They live in `hardware/`, ship in the `zacos9` package, and do
nothing on computers that don't need them.

## Haswell HDMI audio: the link position

**Symptom.** Sound through HDMI or DisplayPort stutters badly, while the
same sound through the built-in speakers or headphone jack plays cleanly.
PipeWire logs `hdmi:0p: snd_pcm_avail after recover: Broken pipe`, and the
kernel logs `Unstable LPIB (… >= …); disabling LPIB delay counting`.

**Cause.** The HDMI/DisplayPort audio controller in Intel's Haswell graphics
(PCI `8086:0a0c`, `0c0c`, `0d0c`) reports its playback position from a
position buffer that runs ahead of the sound actually sent.

- Measured on an iMac14,1 playing silence to a TV: the pointer mostly
  advanced at 48 kHz but leapt 500–2,400 frames within a millisecond or two.
  It overtook what PipeWire had written about 14 times a second.
- Each time, PipeWire treats it as an underrun and restarts the stream; the
  restart is the stutter. Larger PipeWire buffers (`api.alsa.headroom`) and
  interrupt-driven scheduling (`api.alsa.disable-tsched`) both still underran.
- The analog controller on the same machine had no underruns under the same
  load.

Linux already reads the link position (LPIB) instead on Broadwell's HDMI
controller, "can't use position buffer reliably" (`AZX_DCAPS_POSFIX_LPIB` in
the kernel's HD Audio driver). Haswell's controller doesn't get that
treatment upstream.

**Fix.** `zacos9-hda.conf` (in `/usr/lib/modprobe.d`) has modprobe load
`snd_hda_intel` through `zacos9-hda-load`. The script adds
`position_fix=1` (LPIB) for each Haswell HDMI controller and leaves every
other controller at the driver's default. The driver's options are per
controller, numbered in PCI order among HD Audio controllers, so on an
iMac14,1 it's `position_fix=1` (the HDMI controller is first).

- A `position_fix` set by the user, in `/etc/modprobe.d` or on the kernel
  command line, wins.
- The driver is always loaded, whatever the script finds.
- Takes effect the next time the driver loads, which in practice means a
  restart.

**Check** after restarting:

```sh
cat /sys/module/snd_hda_intel/parameters/position_fix   # 1,-1,-1,…
```

## Haswell HDMI audio: freezes mid-stream

**Symptom.** HDMI sound stops in the middle of a video and doesn't come
back. Picking the built-in speakers brings sound back there at once, but
picking HDMI again stays silent; until now only a restart fixed it.

**What's happening.** The same Haswell HDMI controller stops moving its
playback position while the stream is still running. Seen on the iMac14,1
on 2026-10-07, under a once-a-second monitor of
`/proc/asound/card0/pcm3p/sub0/status`:

- The state stays `RUNNING` and PipeWire's sink stays `RUNNING`, but
  `hw_ptr` freezes (`avail_max: 0`); the TV is silent.
- The TV's audio information (ELD), the HDMI connector and the controller's
  power state all stay good, and HDA power saving was off. That rules out
  the TV, the cable and runtime suspend.
- It happened twice, 90 seconds apart, while Firefox was playing YouTube
  (48 kHz).
- Switching outputs doesn't help, because something else keeps the frozen
  device open: an interface sound's player process, for example, that never
  finishes.
- Closing and reopening the device does help (`pactl suspend-sink … 1`,
  then `0`). The position moves again and the TV plays, with no restart.
- No kernel message comes with a freeze, and the freezes come in bursts
  (often 40–80 seconds apart, then none for up to 40 minutes).
- Not the IOMMU: with the controller's IOMMU group switched to `identity`
  (untranslated), it ran 20 minutes clean and then froze again.

The cause isn't known yet; this is a recovery, not a fix.

**Recovery.** `zacos9-hdmi-watchdog.service`, a user service in
`/usr/lib/systemd/user` (enabled for every user), runs `zacos9-hdmi-watchdog`.

- Each second it reads the status of every playback PCM on a Haswell HDMI
  controller.
- If a running PCM's `hw_ptr` hasn't moved for 3 seconds (same trigger
  time, so the same stream), it suspends and resumes that controller's
  PipeWire sinks (`alsa_output.pci-0000_00_03.0.*`).
- That gives about 4 seconds of silence instead of silence until a restart.
- Each restart is noted in the journal, for example
  `HDMI audio on card0 stopped for 3s; restarting alsa_output.pci-0000_00_03.0.hdmi-stereo.`
- On computers without that controller it exits at once.

**Check** after restarting:

```sh
systemctl --user status zacos9-hdmi-watchdog
journalctl --user -u zacos9-hdmi-watchdog
```

## ACPI interrupt storms on Macs

**Symptom.** A kernel thread, `irq/9-acpi`, uses most of a CPU all the time,
next to a busy `kworker/…kacpi_notify`. It runs at real-time priority,
above PipeWire's audio thread.

**Cause.** The firmware of some Macs leaves an ACPI general-purpose event
(GPE) firing nonstop under Linux. On the iMac14,1 it's GPE 0x06, the
graphics SCI (`\_SB.PCI0.IGPU.GSCI`), about 24,000 times a second from
start-up. Other models storm on other GPEs.

**Fix.** `zacos9-gpe-guard.timer` runs `zacos9-gpe-guard` 15 seconds after
start-up and every 5 minutes after that, since a storm can start later, when
a display is plugged in.

- The guard samples every GPE for 2 seconds. It masks any GPE that fired
  more than 1,000 times a second, by writing `mask` to
  `/sys/firmware/acpi/interrupts/gpeXX`, the run-time form of the
  `acpi_mask_gpe=` kernel option.
- Each GPE it masks is noted in the journal, for example
  `GPE 0x06 fired 24420 times a second; masked it.`
- It acts on Apple hardware only. Elsewhere a busy GPE may belong to the
  embedded controller, which the kernel looks after itself.

**Check:**

```sh
journalctl -u zacos9-gpe-guard
grep -H . /sys/firmware/acpi/interrupts/gpe*    # "masked" on the storming one
```

## Nouveau's display worker on the GeForce 9400M

**Symptom.** While ZacOS runs, `kworker/u8:N-events_unbound` uses 35–40% of
a CPU. The same Mac in LXQt does not show it. `lspci` names an NVIDIA
MCP7A/MCP79 GeForce 9400M on nouveau, and while the worker is busy its
`/proc/<pid>/stack` shows `nv50_disp_atomic_commit_work` or
`nv50_dmac_wait`.

**Cause.** wlroots does atomic KMS commits. Nouveau queues each one on
`system_unbound_wq`; on some NVAC display channels the completion
notification never arrives, so `nv50_dmac_wait` spins and the unbound worker
burns a CPU. The kernel's `curs507a_prepare` cursor fix (Debian 6.12.69) is
a different path and does not stop it.

**Workaround.** `zacos9-session` and `zacos9-greeter` set
`WLR_DRM_NO_ATOMIC=1` for the 9400M IDs (`10de:0863`, `10de:0869`) when it
is not already set. Legacy DRM keeps the same screen, scale and software
cursor. A `WLR_DRM_NO_ATOMIC` already in the environment wins.

This does not always stop the worker: the kernel's legacy page flip still
goes through the atomic commit path. If the worker still spins and its stack
shows `base507c_ntfy_wait_begun` and `nv50_disp_atomic_commit_tail`, the
quirk is active but nouveau's NVAC notifier is still not completing; issue
#234 remains open for that case.

**Check:**

```sh
ps -eLo pid,comm,pcpu --sort=-pcpu | grep 'kworker/.*events_unbound'
```

The worker should stay at 0% while the desktop is idle. If it still spins,
`zacos9-gpu-report` records its stack and the session log.

## Tests

`meson test -C build hardware-quirks` runs all three scripts against a fake
`/sys` and `/proc` (`tests/hardware/test_quirks.py`).

## The Intel GPU on dual-GPU MacBook Pros

**Symptom.** A MacBookPro11,3 (and its dual-GPU kin) runs everything on the
NVIDIA GeForce GT 750M through nouveau: warm, short on battery, and slow,
since nouveau can't raise that chip's clocks. `lspci` shows no Intel
graphics at all.

**Cause.** Apple's firmware hides the Intel GPU unless macOS is starting,
and leaves the built-in screen on the NVIDIA one. Linux's own EFI stub asks
the firmware's "set OS" protocol too, but on this model too late: the
kernel log's `apple-properties: device path parse error -19` is the
firmware describing an Intel GPU (`0d26`) that isn't there.

**Fix.** `zacos9-intel-graphics` (in `/usr/libexec/zacos9/`):

- `setos.efi` (`hardware/intel-graphics/setos.c`, built with gnu-efi) has a
  firmware entry of its own, first in the boot order. It tells the firmware
  macOS is starting, then starts `\EFI\ZacOS9\shimx64.efi`; if it can't, the
  firmware goes on to ZacOS's own entry, next in the order.
- With both GPUs there, the kernel's gmux driver moves the screen between
  them (vga_switcheroo), but only while nothing has the NVIDIA GPU open. At
  start-up `zacos9-boot-handoff quit` ends the splash completely and runs
  `zacos9-intel-graphics switch`: it asks for `IGD` until the screen has
  moved, switches the NVIDIA GPU `OFF`, and writes the Intel GPU's card to
  `/run/zacos9/drm-devices`, which the login screen and the session pass to
  zacos9-wm as `WLR_DRM_DEVICES`.
- The external ports are wired to the NVIDIA GPU: an external display needs
  the usual (NVIDIA) start-up.

```sh
sudo /usr/libexec/zacos9/zacos9-intel-graphics enable --once   # the next start-up only
sudo /usr/libexec/zacos9/zacos9-intel-graphics enable          # from now on
sudo /usr/libexec/zacos9/zacos9-intel-graphics disable         # back to NVIDIA
/usr/libexec/zacos9/zacos9-intel-graphics status
journalctl -u plymouth-quit    # "the screen is on the Intel GPU (/dev/dri/card1)"
```

`--once` turns itself off during that start-up, so a start-up that went
wrong is followed by a normal one. Test: `intel-graphics`, `boot-handoff`.

## Two GPUs: which one renders

**Symptom.** With a second display on the motherboard's HDMI port, menus on
the big screen flicker while the pointer moves, and the session log has
`Failed to pick cursor plane format` once per motion.

**Cause.** The BIOS exposes the integrated GPU only when something is
plugged into that port, and then makes it the boot VGA device. wlroots
renders on the boot VGA device, whatever it is, and feeds every other card
by copying each frame across GPUs with a second renderer; that message comes
only from a card that is copied to (wlroots can't give it a hardware cursor),
so every pointer motion on it redraws the whole scanout and the menu
follows late.

**Fix.** By default zacos9-wm leaves the cards in the firmware's order, the
copy direction this hardware is known to take, and the log keeps one
`Failed to pick cursor plane format` line followed by `previous message
repeated N more times` rather than a line per motion
(`compositor/src/logfilter.c`).

`render-gpu=largest` in `~/.config/zacos9/desktop.conf` (or
`ZACOS9_RENDER_GPU=largest`) renders on the card with the largest connected
screen instead, so the copy goes to the smaller screens — of two the same
size, the card that is not the firmware's own, which is the one a display
was added to. `compositor/src/primarygpu.c` puts that card first in
`WLR_DRM_DEVICES`, and main.c turns off EGL format modifiers with it. Only
linear buffers can be imported by another card's renderer — the tiled and
block-linear layouts each driver prefers are its own — so with modifiers on
one direction of such a pair finds no format in common, and the screen
copied to gets no swapchain at all: that is the start-up hang below. With no
modifiers every buffer is linear, which both cards can import. A
`WLR_DRM_DEVICES` already set (the Mac's graphics switch, or a session's
own) is left alone, as is a nested session.

`render-gpu=discrete` renders on the add-in (non-boot-VGA) card instead, so
that card's own display is drawn natively and the copy goes to the
motherboard's. Use it when the discrete card's screen is the one that
glitches with `largest` (or with the firmware's order). `primary_gpu_devices_discrete()`
puts that card first in `WLR_DRM_DEVICES`.

A screen wlroots cannot commit frames to at all (a card that finds no
swapchain format for it, say) used to be retried on every frame: the log
grew by a hundred megabytes in a few seconds and the session looked hung.
`compositor/src/output.c` now turns such a screen off once, with one line
saying so, and the session goes on drawing on its other screens.

If a chosen order leaves *every* screen without a swapchain, there is no
other screen to go on with. `zacos9-wm` then re-execs itself once with the
firmware's card order: `ZACOS9_RENDER_FALLBACK=1` stops a second attempt,
`ZACOS9_RENDER_GPU=firmware` makes main.c ignore the old choice, and the
session's own `WAYLAND_DISPLAY`/`DISPLAY` are dropped so the next start
opens the DRM cards rather than its old socket or an X display. The log
says `no screen could be shown; restarting with the firmware's card
order`. A start that was already using the firmware's order, or a card
order set by something else (`WLR_DRM_DEVICES` in the environment), is
never changed this way.

Some Intel + NVIDIA pairs cannot import each other's DMA-BUF into GL even
after that: Intel renders its own screen but NVIDIA's output fails with
`EGLImage not supported` and `Failed to begin render pass with multi-GPU
destination buffer`. With two cards present, a screen that still fails its
first frame restarts zacos9-wm with `WLR_RENDERER=vulkan` (`ZACOS9_RENDER_VULKAN=1`
stops a loop). On this path `compositor/src/linearalloc.c` wraps the primary
allocator so it asks for linear buffers: GBM otherwise picks the Intel
card's tiled layout, which the NVIDIA Vulkan renderer cannot sample. Both
Vulkan renderers can sample the other card's linear DMA-BUF, so the Intel
card renders its screen and the NVIDIA card copies into its own tiled
scanout buffer.

If Vulkan also leaves a screen off, one last attempt uses pixman
(`ZACOS9_RENDER_PIXMAN=1`). wlroots 0.18 cannot create the second DRM
backend with pixman because it has no DMA-BUF texture formats, but the
primary card's screens stay on as a last resort. A single-GPU system never
takes any of these fallbacks.

**Check:**

```sh
zacos9-wm -d 2>&1 | grep WLR_DRM_DEVICES   # render-gpu=largest: card1:card0, the 4K screen first
```

The session log's `zacos9-wm: rendering on /dev/dri/card1` line says which
card renders, whichever setting is in use. If the fallback ran, it also has
`no screen could be shown; restarting with the firmware's card order`, and
the next `rendering on` line names the firmware's card. The Vulkan fallback
adds `multi-GPU frame copy failed; restarting with the Vulkan renderer` and
`zacos9-wm: using the Vulkan renderer`; the last-resort pixman attempt adds
`...restarting with the pixman software renderer` and `using the pixman
software renderer`.

Test: `primary-gpu` (card choice, firmware, Vulkan and pixman fallbacks),
`log-filter`.

## PC floppy drives: media changes

**Symptom.** A floppy disk is inserted or removed, but the desktop does not
notice; UDisks reports the drive as always having media.

**Cause.** UDisks deliberately sets `MediaChangeDetected` to false for PC
floppy drives and assumes media is present. It does this so an idle desktop
does not make the drive click and spin. GIO therefore has no mount or volume
event to pass to the Sniffer.

**Fix.** `/usr/lib/modules-load.d/zacos9-floppy.conf` loads the `floppy`
driver at boot, and `shell/files/floppypoll.cpp` polls each `/dev/fd*`
drive's change line with `FDPOLLDRVSTAT`. It reads sector 0 only when the
generation or change flag changes, so an idle drive is not exercised. A
present disk is mounted through the existing volume path; a removal unmounts
its filesystem. USB floppy drives and ATA/USB Zip/Jaz drives are ordinary
SCSI storage; the same poller sends them `TEST UNIT READY`, with a block-size
fallback when the kernel refuses that command.

**Check** with a real drive:

```sh
ls -l /dev/fd0
```

Insert a FAT-formatted floppy: its disk icon should appear. Put Away should
unmount it before removal.

## Reporting a graphics or CPU-worker problem

`zacos9-gpu-report` collects the details a display or `events_unbound`
investigation needs in one file: the kernel and ZacOS version, graphics
cards and their drivers and boot-VGA flags, every connector's status,
enabled/DPMS state and modes, the compositor's per-screen output list, the
session's rendering variables, the `zacos9-wm` process, the
`events_unbound` workers and their stacks, the ACPI GPE counters, and the
recent DRM and session log lines.

```sh
zacos9-gpu-report ~/gpu-report.txt
```

The report stays on the computer; read it before attaching it to an issue.
Worker stacks need root, so run the whole command with `sudo` if you can:

```sh
sudo zacos9-gpu-report /tmp/gpu-report.txt
```

Without root the report prints the exact `sudo cat /proc/PID/stack` commands
for the workers it found.

Test: `gpu-report`.
