# Burning discs and writing USB images

Disc Burner writes a disk image to a blank CD or DVD, or to a USB disk. It
is part of the desktop (`shell/burner/`) and is started from the Sniffer:

- **File ▸ Burn Image…** or **Special ▸ Burn Image…** with one disk image
  selected. The window lists the blank optical drives and the USB disks it
  can write to; choose one.
- **Special ▸ Burn Disc…** with a blank disc selected. The same window opens
  with that drive already chosen.
- The contextual menu has the same two commands.
- **Applications ▸ Utilities ▸ Disc Burner** opens it with no image chosen,
  so an image can be dragged in or chosen with **Choose…**. **Choose…** uses
  the ZacOS Open dialog (the same file chooser the desktop gives other
  programs); if the portal is unavailable it falls back to Qt's dialog.
- `zacos9-burner --image PATH` and `zacos9-burner --device /dev/sr0` open it
  with either choice made; the Sniffer uses these.

## What it writes

| Image | CD/DVD | USB |
|---|---|---|
| ISO 9660 or UDF (`.iso`, most DVD images) | yes, with `xorriso` | yes, byte for byte |
| CUE/BIN, data or audio | yes, with `cdrdao` | no |
| FAT, ext, NTFS, HFS and other raw disk images | no | yes, byte for byte |
| Mac `.dmg` / `.sparseimage` | no | no |
| Audio CD from WAV/MP3 files | no | no |
| DVD-Video from a `VIDEO_TS` folder | no | no |
| Blu-ray | no | no |

The image is written exactly as it is. A hybrid image that carries an ISO
9660/UDF filesystem and also a Mac or GPT partition table is burned as its
optical filesystem. An ISO written to a USB disk boots only when the image
itself is a hybrid image; Disc Burner does not add a partition table or a
boot loader.

## How it writes

- **Optical** runs as the person using the desktop. Debian's udev rules give
  the active user access to `ID_CDROM` block devices, so no administrator
  password is needed. ISO/UDF images go through `xorriso -as cdrecord`;
  CUE/BIN images go through `cdrdao write`. The drive is ejected when
  **Eject when done** is on.
- **USB** goes through `zacos9-disk-helper write-image` with `pkexec`, so
  writing it needs an administrator's password. The helper accepts only a
  whole physical USB disk, rechecks its identity and mount topology, unmounts
  its user volumes, opens it exclusively, copies the image, optionally reads
  it back, and refreshes udev.
- **Verify after writing** (USB only) reads the written data back and
  compares it with the image. A disc write reports the writer's own
  completion status; there is no read-back pass.
- The last USB phase is **Flushing to the disk…**. The kernel accepts the
  image into its cache quickly; the bar becomes indeterminate while the USB
  drive actually writes it, then verification follows if it is on.
- Closing the window or pressing **Cancel** while writing asks first. A
  cancelled CD-R is a coaster; a cancelled USB write leaves a partial image.

## What the window shows

The **Destination** list has one row for each blank CD/DVD drive and each
eligible USB whole disk, with its name, size and device. Images that cannot
go to a disc leave only the USB rows usable, and vice versa. A Mac disk image
is refused with an explanation; it is still read-only in the Sniffer.

## Limits

- Audio CD authoring, DVD-Video folder authoring, Blu-ray, and Mac HFS/DMG
  images written to a disc are not supported.
- Compressed images (`.zip`, `.gz`, `.xz`) are not unpacked; use an
  uncompressed ISO or IMG.
- Only blank discs are offered. Erasing a used CD-RW or DVD-RW before
  writing is not in this version.
- A USB image write erases the entire disk, including every partition. The
  disk helper refuses a disk carrying an encrypted, LVM, RAID, ZFS or APFS
  signature; erase that disk in Disk Setup first.
- Real optical and USB hardware still needs validation (see the hardware
  checks in [Project status](../PROJECT_STATUS.md)).

## Code and tests

| Part | Where |
|---|---|
| The window, destinations, progress | `shell/burner/burnerwindow.cpp` |
| Command lines and progress parsing | `shell/burner/burn.cpp` |
| USB image writer, unmounting, verification | `system/disks/zacos9-disk-helper` (`write-image`) |
| Menu items and gating | `shell/menubar/menus.c`, `shell/finder/finder.cpp` |
| Image recognition | `shell/files/items.cpp` (`isOpticalImage`) |

Tests: `burner-command`, `burner-window`, `disk-helper`, `erase-disk-menu`
and `disk-initialization-ui`.
