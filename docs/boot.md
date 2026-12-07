# Starting up

What the screen shows from power-on to the desktop, and which part draws it.

1. **GRUB** (`boot/09_zacos9`, `boot/zacos9-bootlogo`): white, Happy Zac.
2. **Boot splash** (Plymouth theme `boot/plymouth/`): Happy Zac on white for
   half a second, then the **Mac OS 9-style startup panel** over the desktop
   pattern: the dog, **Zac OS 9**, "Starting up..." and a progress bar.
   Extensions join the row along the bottom of the screen as their kernel
   modules load.
3. **Desktop** (`compositor/src/startup.c`): the same panel, its bar carried
   on until the menu bar and Finder are up.

The compositor's panel uses the desktop background chosen in Appearance — a
built-in or custom pattern, or a wallpaper — so the boot and the desktop
match. The splash can't read the user's settings and always shows the
default until the handover.

On shutdown the splash shows Happy Zac and a progress bar instead.

## The pictures

The boot art lives in `assets/boot/`: `happy-zac.png` (the boot logo) and
`zacos-logo.png` (the dog in the startup panel), as 512 px masters, and
`zacos-wordmark.png` (the "Zac OS 9" lettering, drawn by the tool). There
are copies at each scale: `happy-zac-Nx.png` (32 px square times N),
`zacos-logo-Nx.png` (72 px square) and `zacos-wordmark-Nx.png`
(156 x 44 times N).
`tools/boot/make-boot-art.py` makes the wordmark master, those copies and
the live medium's GRUB/isolinux pictures; run it after changing a master.
They install to `/usr/share/zacos9/boot` and Plymouth's theme folder.

The startup panel copies the Mac OS 9 "Starting up..." screen, measured
from a screenshot of it: a 272x241 light grey panel (the original's
856:759) at (120, 20) on a 512x342 stage, a 1 px black line round it, and a
228x166 white box at (22, 17) from the panel's corner, also in a 1 px line.
The dog is 72 px square, centred at the top of the white box 22 px down;
"Zac OS 9" is 156x44 at y 104 (Zac black, OS 9 blue). Below the white box,
"Starting up..." has its baseline on row 202 of the panel and the 104x9
progress bar sits at (84, 212). `lib/welcome.h` is the only place these
measurements live in the drawing code; the pictures at the top of
`boot/plymouth/zacos9.script` repeat them for Plymouth.

On a real display everything is scaled by the largest whole number that
fits a 512x342 stage into it (1 to 6; `pl_welcome_scale`), with that stage
centred: 1920x1080 is 3x, so an 816x723 panel, a 216 px dog, a 468x132
wordmark and a 312x27 bar, and Happy Zac is 96 px in the middle. GRUB, the
splash and the compositor all use this rule, so nothing moves between
them. The extension icons are 32 px at scale 1 and grow with the stage, so
they keep their place beside the panel, and the splash and the compositor
place them with the same `pl_parade_slot` rule.

## Rotated screens

The Monitors panel applies a screen's rotation live in the session. The
login screen and the boot splash run before an account exists, so they use
the machine-wide record the panel writes to `/etc/zacos9/desktop.conf`
through `zacos9-accounts-helper` (`rotation=` for the main screen,
`display.NAME.rotation=` for each screen). Changing the rotation asks for an
administrator's password; cancelling it leaves only the session turned.

The helper then runs `zacos9-rotate-boot`, which rewrites
`GRUB_CMDLINE_LINUX` in `/etc/default/grub` and runs `update-grub`:

| Rotation | `fbcon=rotate` | `panel_orientation` |
|---|---|---|
| Normal | removed | removed |
| 90° clockwise | `1` | `left_side_up` |
| 180° | `2` | `upside_down` |
| 270° clockwise | `3` | `right_side_up` |

It adds one `video=<connector>:panel_orientation=<value>` token per
connected DRM connector, and a single `fbcon=rotate:N` for the kernel
console. The tokens it manages are removed before the new ones are added,
so re-running it changes nothing when the rotation is already in place;
setting the rotation back to Normal removes them. The postinst calls it
best-effort on configure, and it can be re-run by hand:

```sh
sudo /usr/libexec/zacos9/zacos9-rotate-boot && sudo reboot
```

`fbcon=rotate` is certain; Plymouth follows `panel_orientation` on KMS
drivers, but a particular panel may need `left_side_up` and `right_side_up`
swapped. The GRUB menu itself cannot be rotated with stock GRUB — a
self-built GRUB would break the Secure Boot signing chain — so it stays as
it is for the few seconds it is shown.

## The extension parade

`lib/extensions.c` lists the extensions Extensions Manager shows, each with
the kernel modules it stands for. `boot/zacos9-parade` (`zacos9-parade.service`)
starts before udev loads the drivers and watches `/proc/modules` for two
minutes. Each time a module of a new extension loads, it:

- adds the extension's key to `/run/zacos9/parade`, in load order, and
- sends `plymouth update --status=zacos9-ext:INDEX` (the index into
  `lib/extensions.c`). The splash crops that icon out of its scale's
  `parade-Nx.png`.

Modules that were already loaded in the initramfs (graphics, disks) appear
first, together. After the handover, the compositor re-reads
`/run/zacos9/parade` as it grows. Started without that record (no splash,
or after a log out), it shows what `/proc/modules` lists, marching in
while the startup panel is up.

### Changing an extension's icon

`tools/extension-icons/extension_icons.py` (a developer tool: never built or
installed; needs python3-tk and Pillow) lists every extension, its icon and
its place in this boot's parade, and changes the icon: to another built-in
icon, to an imported picture (fitted to 32 and 16 px, reduced to the icon
palette), or to pixel art drawn in its editor. **Apply to Source** edits
`lib/extensions.c`, stores a new picture as `ext-custom-KEY` in
`assets/icons/platinum-icons.picon`, and runs `tools/icons/build_icons.py`,
which gives it the enum `PL_ICON_EXT_CUSTOM_KEY` (in the generated
`lib/icons_custom.h`). Custom icons nothing uses are dropped. Rebuild and
the splash, the desktop parade and Extensions Manager all show it.
`--list`, `--set KEY KIND`, `--import KEY PNG` and `--revert KEY` do the
same from the command line.

## Splash art from the compositor's code

`boot/make-splash.c` runs at build time. It draws the splash's pictures with
the same `lib/welcome.c` code the compositor uses: `startup-Nx.png` (the
panel, dog, wordmark, status line and empty bar at each scale),
`startup-fill-Nx.png` (the bar's dark fill), `pattern.png` and
`parade-Nx.png` (the extension icons at each scale). The script places them
where `pl_startup_box_origin` and `pl_parade_slot` would. Changing the panel's layout in `lib/welcome.h` means changing the
constants at the top of `zacos9.script` too. `boot-splash-startup` checks
the positions in Plymouth's own interpreter.

The splash always uses the default pattern and accent colour; it can't
read the user's settings. Where those differ, the desktop's colours take
over at the handover.

## Handing over without a blank screen

Plymouth normally quits before the login starts. The kernel console then
repaints the screen (all white) until the compositor draws. Instead:

- `plymouth-quit.service` runs `zacos9-boot-handoff quit` (drop-in in
  `boot/plymouth-quit.service.d/`). It runs `plymouth deactivate`: the
  splash stops drawing and lets go of the display but leaves its frame up.
  It also writes the boot time to `/run/zacos9/handoff` and starts
  `zacos9-boot-handoff.service`.
- `plymouth-quit-wait.service` returns at once once handed over (`wait`),
  so greetd and the autologin start.
- The compositor sees a handoff less than 60 s old. It skips the logo,
  draws the startup panel straight away, uses the boot's parade record, and
  carries the bar on from the 90% where the splash left it.
- The watcher (`watch`) ends the splash for good:
  - with `plymouth quit --retain-splash` half a second after another
    process opens `/dev/dri/card*`;
  - with a plain `plymouth quit` if the text login (tuigreet) appears;
  - with a plain `plymouth quit` after 30 s whatever happens, so a login
    is never left hidden.

If `deactivate` or starting the watcher fails, `quit` falls back to a plain
`plymouth quit`. Tests: `boot-parade`, `boot-handoff`, `boot-splash-*`,
`startup-displays`.

Debugging on a running system: `systemctl status zacos9-parade
zacos9-boot-handoff plymouth-quit`, `cat /run/zacos9/parade /run/zacos9/handoff`.
Booting with `splash` removed from the kernel command line skips all of it.

## The login window's seat

The login window (`zacos9-greeter`) runs a `zacos9-wm` as `_greetd`, not as
the person logging in. It has no logind session of its own, so libseat gets
the display from `seatd`; the package recommends `seatd`, the ISO lists it,
and the postinst puts `_greetd` in the `video` and `render` groups that
`seatd -g video` serves. Without those, Log Out ends the session but the
login window's compositor cannot open the display, leaving a blank screen
with a cursor.

Log Out runs Shutdown Items and then asks this session's `zacos9-wm` to
quit through `$XDG_RUNTIME_DIR/zacos9-wm-$WAYLAND_DISPLAY.pid`. The display
manager starts the next greeter when its session process exits; that works
with GDM, LightDM and SDDM. `loginctl terminate-session` is only the
fallback when no compositor pid file is there: it kills every process in
the session, SDDM's helper included, and SDDM then has nothing left to
report the logout and show its greeter.
