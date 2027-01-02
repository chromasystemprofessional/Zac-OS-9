# Emulator patches

These are ZacOS 9's changes to the emulator sources built by
`emulation/build-emulators.sh`. They are applied to a generated checkout under
`build/emulators/macemu`; do not edit that checkout instead.

## SheepShaver Classic bridge

`sheepshaver-classic-bridge.patch` adds `OP_CLASSIC_BRIDGE` (selector 53,
instruction `0x18000038`) to SheepShaver. The guest's Classic Open Helper calls
it to poll for application-open requests and to acknowledge them. The emulator
reads `requests/request.<n>.req` and writes `acks/ack-<n>` below the directory
named by `ZACOS9_CLASSIC_QUEUE` (falling back to `$HOME/zacos9-classic` if it is
not set).

The same patch polls `input/event.<n>.evt` below the queue directory during
the video tick. It injects one mouse or keyboard event per tick through the
emulator's ADB layer, so the guest sees distinct mouse-down/up and key-down/up
samples. Host coordinates are absolute guest screen pixels; the guest window
agent supplies the content origin. Event files are small versioned text:

```text
version=1
id=<n>
type=mouse | key
action=move | down | up
x=<guest screen x>     # mouse
y=<guest screen y>     # mouse
button=<0..2>          # mouse, default 0
code=<ADB key code>    # key
```

One event is consumed per 60 Hz video tick. The host must write atomically and
must not depend on an acknowledgement for each event.

The bridge only touches those queue paths. It does not open the requested
Mac path on the host and does not expose a network service. The guest still
resolves and launches the application itself through the Mac's File Manager and
Process Manager. An unpatched SheepShaver treats selector 53 as a fatal error,
so install the patched build before the guest helper.

The patch applies to macemu commit
`892eeb74ab9d70dfb034138a0b39057b14f275bc` (the pinned
`kanjitalk755/macemu` revision; SheepShaver descends from the
[cebix/macemu](https://github.com/cebix/macemu) project). It changes only:

- `SheepShaver/src/emul_op.cpp`
- `SheepShaver/src/include/emul_op.h`
- `SheepShaver/src/Unix/video_x.cpp` (X11 backend event loop)
- `BasiliskII/src/SDL/video_sdl.cpp`, `video_sdl2.cpp` and `video_sdl3.cpp`
  (SDLK backends shared with SheepShaver; the call is guarded by
  `SHEEPSHAVER`, so Basilisk II builds unchanged)

Both files remain under the upstream GPL-2.0-or-later licence. The complete
patched source is distributed with the emulator package; see
`packaging/emulators/copyright`. Basilisk II is not patched.

No Apple ROMs, system software, fonts or other Apple files are part of the
patch. The guest helper is original code in `emulation/classic-open`.

## SheepShaver Linux x86_64 JIT fixes

`sheepshaver-linux-x86_64-jit.patch` fixes Kheperix JIT crashes (`Illegal instruction`
cascade, FPU `NaN` corruption, `SIGSEGV`) and enables unprivileged low-memory
boot (`mmap_min_addr > 0` without `cap_sys_rawio`) on Linux x86_64 with modern
GCC:

- Includes `dyngen-exec.h` in `ppc-dyngen.hpp` before `#ifndef REG_T3` so
  `codegen.reg_F3` stays at `0x1008a8` instead of shifting `+8` bytes.
- Aligns `AREG1`–`AREG4` to `r12`–`r15` in `amd64/dyngen-target-exec.h` when
  `USE_DYNGEN_PRECOMPILED` is defined.
- Adds serializing `cpuid` + `"memory"` clobber in `flush_icache_range` /
  `dg_set_jmp_target`, fixes signed `rel32` checks in `basic-dyngen.hpp`, and
  adds atomic `spcflags` accessors, `pause`/release spinlocks, and cache
  invalidation barriers (plus runtime offset assertions in `enable_jit`).
- Enables `USE_BSS_LOWMEM` (`gZeroPage`/`gKernelData` in BSS with patched
  precompiled ops and `-no-pie -Wl,-T,ldscripts/linux-x86_64.ld`).

It applies cleanly on top of `sheepshaver-classic-bridge.patch` at the same
pinned `macemu` commit (`892eeb74ab9d70dfb034138a0b39057b14f275bc`).

## Executor 2000 Wayland patch

`executor-rootless-fullscreen.patch` is applied by
`emulation/build-executor.sh` to the pinned Executor 2000 checkout under
`build/emulators/executor-src`. It changes:

- `multiversal/defs/Components.yaml`, `OSEvent.yaml`, `ProcessMgr.yaml`,
  `QuickTime.yaml`
- `src/alias.cpp`
- `src/base/emustubs.cpp`, `patches.cpp`
- `src/config/front-ends/wayland/wayland.cpp`, `wayland.h`
- `src/file/file.h`, `fileMisc.cpp`
- `src/file/localvolume/localvolume.cpp`, `localvolume.h`
- `src/gestalt.cpp`
- `src/hfs/hfsXbar.cpp`
- `src/include/rsys/segment.h`
- `src/launch.cpp`, `main.cpp`
- `src/menu/menu.cpp`, `menu.h`
- `src/mman/memsize.h`, `mman_private.h`, `mmansubr.cpp`
- `src/osevent/osevent.cpp`, `osevent.h`
- `src/prefs/options.cpp`
- `src/process.cpp`
- `src/quickdraw/cquick.h`, `qGDevice.cpp`, `qPicstuff.cpp`, `qStdBits.cpp`,
  `qStdRgn.cpp`
- `src/quicktime.cpp`
- `src/sound/sound.cpp`, `sounddriver.cpp`, `soundfake.cpp`, `soundfake.h`
- `src/toolevent.cpp`
- `src/vdriver/vdriver.cpp`, `vdriver.h`
- `src/wind/wind.h`, `windDisplay.cpp`, `windInit.cpp`, `windMisc.cpp`,
  `windRootless.cpp`, `windSize.cpp`

The changes are:

- **32-bit colour by default.** The Wayland front end asks for 32-bit
  direct-colour output instead of 8-bit indexed output, so PICT photos and
  Cinepak movie frames are not quantized through a fixed 256-colour system
  palette (`--bpp 8` is still available).
- **Per-window ZacOS toplevels and backing stores.** When the Wayland front
  end opens in rootless mode (`zacos9-executor` passes no screen size), it
  does not map a full-screen surface. `ROMlib_rootless_update` publishes the
  visible Mac windows (`HostWindow`: window id, title, content and structure
  rectangles, dialog/document flags and its backing buffer); the Wayland
  driver creates one `xdg_toplevel` per window, blits from that window's own
  buffer, and names it **Executor 2000** (`org.zacos9.executor`). Each
  visible Mac window redirects its QuickDraw port to a backing store in the
  mapped video-memory arena (`windRootless.cpp`), so overlapping windows and
  modal dialogs draw into separate pixel buffers and no longer bleed into or
  overwrite one another. `C_CalcVis` leaves each backing store unclipped by
  other Mac windows; moving and resizing rebase the port and copy or
  reallocate its buffer. Backing rows use the screen's byte stride, matching
  each window port's screen-sized bounds, so QuickDraw overlap copies stay
  inside the window buffer when scrolling. Windows without a Mac close box
  (`goAway` clear) still have a host close box, which sends the program's Quit
  command; a window with a Mac close box gets a synthetic click there so
  unsaved-document prompts work. The title is the Mac window title. Document
  windows use
  `platinum-shell-v1` `set_window_style(document)`; dialogs use
  `movable_modal` (with fixed size). The compositor's move/resize/close
  requests become Mac operations: `SizeWindow` for a frame resize (keeping
  standard Mac scrollbars and grow boxes on the window edges), a click on
  the Mac close box for the close box, `MoveWindow` when the host frame is
  dragged, and window selection when a surface activates (`windRootless.cpp`,
  applied at the next event call). Window positions cross both ways through
  `platinum-shell-v1` `set_window_position` and `window_position`. Pointer
  motion/buttons/wheel on each surface are translated into that window's Mac
  screen coordinates; keyboard events use the same callback.
- **Apple Installer 4.0 compatibility.** ScriptUtil is always exposed since
  its dispatcher is implemented; `PBHGetVolParms` reports local HFS
  capabilities (`bHasExtFSVol | bHasBtreeMgr | bHasFileIDs`) and leaves the
  `bNo*` absence flags clear; launch documents are sent as `typeAlias` Apple
  events, queued before the program starts, and checked before update events
  in `WaitNextEvent`; and the private `OSDispatch` process-list selectors
  Installer uses are handled for Executor's single-process sessions. The
  alias head keeps the containing directory ID so resolving a launch document
  gives the editor a valid FSSpec. This lets Apple Installer 4.0 start and
  run the 80 Days installer, and SimpleText open text documents.
- **Keyboard mapping.** Wayland evdev codes are mapped to Mac virtual key
  codes so ZacOS's Super key is Mac Command, Alt is Option and Control is
  Control; arrows, Home/End, Page Up/Down, Forward Delete, Help/Insert and
  the function keys are mapped explicitly instead of the upstream table's
  stale entries.
- **Mac menus in the ZacOS menu bar.** `menu.cpp` exports the current Mac
  menu list over `$XDG_RUNTIME_DIR/zacos9-menubar-<WAYLAND_DISPLAY>.sock`
  whenever the menu structure, items, enable flags, check marks or text
  change. A signature check at the start of each event fetch publishes at a
  consistent point, so apps such as SimpleText that disable and enable items
  in sequence while adjusting menus never send intermediate states to the
  menu bar. Messages are tab-separated lines
  (`B`/`M`/`I`/`T`/`E`) carrying UTF-8 titles and labels, item numbers,
  submenu links, enabled/checked/separator flags and key letters. The menu
  bar process (`shell/menubar/executorlink.c`) rebuilds the front app's
  menus from this snapshot and sends `S <menuID> <item>` back when the user
  picks an item. Executor posts a Mac mouse-down in the menu bar and
  `C_MenuSelect` returns the pending selection, so the application runs its
  normal menu command. The Apple menu is left to ZacOS's logo menu.
- **Clipboard.** Bridges the Mac scrap to the Wayland clipboard: `TEXT`
  scrap is converted between MacRoman and UTF-8 (CR/LF line endings) and
  copied through `wl-copy` / read through `wl-paste` in
  `putScrap`/`getScrap`.
- **Sound.** Replaces the silent SoundFake driver with HostSound and enables
  sound by default: it keeps SoundFake's real-time buffer timing and writes
  the mixed u8 mono 22255 Hz buffers to `pw-cat --playback --raw --format u8
  --rate 22255 --channels 1 -` (non-blocking; PipeWire resamples/plays them),
  including QuickTime movie PCM tracks. Mixer buffers start at 0x80 silence,
  and an immediate buffer command is installed before mixing starts so the
  first callback plays its samples. Buffer callbacks are scheduled against
  absolute deadlines, so a late callback caught behind movie drawing does not
  shift the audio stream and starve PipeWire.
- **Seat handling.** Binds the Wayland seat after its capabilities are known
  and only creates a pointer or keyboard when the seat has one, and caps
  `wl_compositor` (5), `xdg_wm_base` (4) and `wl_seat` (8) to the versions
  Debian's `waylandpp-dev` 1.0.0 understands.  Version 9 pointers ask the
  compositor for `axis_relative_direction` (event 10), which 1.0.0 does not
  know and which aborts the connection.
- **24-bit heap-walk compatibility.** Reorders `block_header_t` so the first
  long word begins with the classic 24-bit Mac tag byte and the low 24 bits of
  the block's physical size, and the second long word keeps the relative
  handle or zone pointer.  Old applications that walk a zone directly using
  `Lo3Bytes` (The Print Shop) can then traverse Executor's blocks instead of
  reading zero sizes and spinning forever.  The default application zone is
  16 MB so every block size still fits in those 24 bits.
- **Browser keeps running while launching apps.** In a rootless Browser
  session, `src/launch.cpp` starts Browser's chosen application and documents
  in a detached Executor process instead of replacing Browser, so its Hot
  Band and windows stay open and it can launch again when the child quits.
  `src/file/fileMisc.cpp` patches the shipped `%Browser` launcher's `_Launch`
  return path so it does not show its error alert, and Browser's default
  directory and pending-document count are restored after the spawn. Other
  programs and document launches from the Finder keep using their own
  process, or fall back to the original launch when the target is inside an
  HFS image.
- **Host locale fallback.** At startup `src/main.cpp` checks the session
  locale with `setlocale(LC_ALL, "")`; if the host lacks that locale, it sets
  `LC_ALL` to an installed UTF-8 locale (`C.UTF-8`, `C.utf8`, `en_US.UTF-8`
  or `C`) before Boost.Filesystem constructs `std::locale("")`. Launching a
  Mac application otherwise terminated with
  `locale::facet::_S_create_c_locale name not valid` on a session whose
  `LANG` was not installed on the host.
- **Local volume root.** `ZACOS9_EXECUTOR_VOLUME` makes the host local
  volume mount that directory instead of `/` (`localvolume.cpp`), and
  `ZACOS9_EXECUTOR_VOLUME_NAME` names it. `zacos9-macinstall` uses this to
  run an installer on a temporary Macintosh HD volume holding the installer
  and an Applications folder, and `zacos9-executor` uses it for its Browser
  (rooted at the Classic folder as `Classic`) and installed apps. Launches
  with host paths outside that folder still use the host `/` volume.
- **QuickTime movie playback and pictures.** Reports QuickTime 1.6.1 through
  Gestalt (`qtim`) and implements the Movie Toolbox and Movie Controller
  subset classic apps use in `quicktime.cpp`: opening movie files from
  resource-fork `moov` resources or flattened data forks, parsing
  movie/track/sample tables, Cinepak (`cvid`) and QuickTime Animation (`rle `)
  video, 8-bit and 16-bit PCM audio through the Sound Manager, GWorld drawing,
  playback timing and pause/resume/seek, and the `$A82A` Movie Controller
  component dispatch used by TIME Almanac and other 68K titles. Compressed
  QuickTime PICT pictures (`$8200`) are decoded with the Graphics (`smc `)
  codec in `qPicstuff.cpp`/`quicktime.cpp`, and the default
  missing-decompressor placeholder PICT after a decoded image is skipped.

The patch file name is kept for compatibility with the build script's URL.
