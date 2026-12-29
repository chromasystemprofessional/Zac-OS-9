# Mac disks and disk images

Sniffer mounts recognized **HFS, HFS+ (including HFSX) and APFS** volumes
read-only. Physical disks are discovered at startup and when connected;
double-click a disk image to mount it and open its contents. Mounted volumes
appear as desktop disk icons. Active local administrators (members of the
`sudo` group) can mount and eject read-only Mac disks without entering a
password, including at startup after reboot. This uses the same polkit mount
rule as ordinary local disks; no administrator password is saved or cached.
Other users, remote sessions, and inactive sessions retain the action's
administrator-authentication requirement. This does not unlock encrypted
volumes or save network-share passwords.

Read-only mounting is intentional: neither the filesystem driver nor an
image's loop device is allowed to write to the source. Mounts also disable
device nodes, setuid programs and executable files. Linux does not offer safe
write support for every Mac filesystem, especially APFS.

Desktop icons and Finder folder windows use each Mac volume's own label
instead of the loop-device name. Classic HFS stores volume and file names in
MacRoman; the helper decodes
the volume label and mounts HFS with the `mac_roman` codepage and
`iocharset=utf8`, so characters such as ™ are preserved. Without the codepage
Qt stops listing a folder at the first non-UTF-8 name and hides the rest,
including HyperCard stacks. HFS+ labels come from the stored Unicode name.
Existing mounts from older versions also read the label back from the mounted
volume; ejecting and remounting stores it in the mount record.

For ISO/UDF, FAT/exFAT, ext, NTFS, MBR/GPT and CUE/BIN images, see
[Removable media](removable-media.md).

## Images

Supported containers:

- Raw filesystem images and Apple Partition Map/GPT disk images (`.img`,
  `.dsk`, `.hfv`, `.hda`, `.image`, and recognized `.cdr`/`.toast`/`.iso` files).
- Disk Copy 4.2 images, with the data portion separated from header and tags.
- Disk Copy 6 NDIF images whose `bcem` resource map arrives in a `._name`
  AppleDouble companion, `.rsrc` copy or HFS named fork; stored, zero and
  ADC-compressed chunks are rebuilt into a raw copy. KenCode chunks are
  refused.
- Unencrypted UDIF `.dmg` files, expanded with `dmg2img`.
- `.sparseimage` files, read through `libmodi` and copied to a sparse raw file.
- `.sparsebundle` directories, reconstructed from their band files.

Supported Mac partitions in an image are mounted, not just the first one.
For APFS, only normal data/system volumes are mounted. Finder shows each as
a desktop disk using its stored name (for example, **Chromasystem SSD**),
and opens the first normal volume directly instead of a numbered container.
Selecting either volume of a system/data pair and ejecting unmounts the whole
container.

The Debian reader exposes names but not APFS volume roles through its public
API. Helper volumes are therefore excluded by their exact standard names,
ignoring case and surrounding whitespace: Preboot, Recovery, VM, Update,
xART, iSCPreboot, Hardware and Diagnostics. A volume named "Recovery Documents"
or "VM Projects" is not excluded. Custom-renamed helper volumes cannot be
identified automatically by this reader.

The reader is invoked once per volume with a numeric, one-based index: its
advertised `-f all` option is not implemented by the Debian reader. Failed
container mounts roll back the volumes already mounted; eject unmounts every
child before releasing the image's loop device.
Mount detection uses the kernel mount table, since some APFS FUSE roots
cannot be stat'ed even when mounted. Rollback also checks the volume whose
reader failed, so a mount created before an error is not left behind. If
cleanup cannot unmount a busy volume, its original error is retained and a
recovery disk icon allows another eject attempt. Eject can also recover
unrecorded child mounts left by earlier versions.
Reopening an already mounted image reuses its mounts.
Eject and remount existing containers, or restart the session after reboot,
to apply filtering and names to mounts created by an older version.

Converted images live temporarily in `$XDG_CACHE_HOME/zacos9/mac-images`
(normally `~/.cache/zacos9/mac-images`). They can require substantial free
space; the source is not overwritten. Images larger than 2 TiB are rejected.
Eject the desktop icons using **Put Away** or drag them to Trash. Once the
last image partition is ejected, the loop device and its converted copy are
removed. Failed ejects keep the backing image rather than deleting data still
in use.

To use a raw image in Classic instead, select it and choose **Classic** from
the menu. Eject it from Sniffer first, so the emulator cannot modify a
filesystem that Sniffer is browsing.

The kernel's HFS/HFS+ driver exposes only data forks, so files inside a
mounted Mac volume have no resource forks or Finder information in Sniffer.
Opening or copying a file from a mounted volume reads its catalog entry and
forks directly from the backing image (`tools/mac-hfs.py --entry`) and copies
it out with `.finf` and `.rsrc` sidecars. Opening a classic Mac application
also copies the files and folders in the same image folder (up to 64 MiB of
support files). While the image is mounted, `zacos9-executor` also attaches
its backing image to Executor as a Mac volume, so classic programs can see
the disc (PowerCD needs its CD volume this way). 68K applications go to
`~/Classic/Applications` and
**Applications ▸ Mac Classic Apps** (installer apps open the Mac Classic App
Installer), and PowerPC classic applications open in Old Dog. This also
applies to applications on a read-only mounted HFS or HFS+ image whose data
fork is empty because their code is only in the resource fork, such as
PageMaker 2.0a.

Dropping the mounted Mac volume's desktop icon (or a raw HFS/HFS+ disk image
file) on **Applications** installs its main classic Mac application directly:
the matching `APPL` is extracted from the backing image with its forks and
Finder info into `~/Classic/Applications`, and appears in **Applications ▸
Mac Classic Apps**. Small support files beside the application are installed
with it (as with The Print Shop); other applications, Finder Desktop files
and a large companion data folder stay on the mounted image (for example,
dragging **TIME Almanac** installs **1994 TIME Almanac**, leaving the disc's
`TIME` data and helper apps on the disc). A confirmation dialog reports the
installed application. Installer volumes still open the Mac Classic App
Installer.

## Limits

This is not universal Mac-format or encryption support. MFS, CoreStorage,
FileVault/encrypted images, APFS Fusion configurations, KenCode-compressed
Disk Copy images and older proprietary image formats are not supported by
this integration. A compressed Disk Copy 6 image needs its resource fork
(the `._name` AppleDouble companion or another copied resource fork); a data
fork alone cannot be decoded. APFS support is limited
to the installed `libfsapfs` reader; some compressed files, newer features or
damaged volumes may not be readable. Image format errors are reported;
recognized Mac-volume mount failures are not passed to disk initialization.
APFS and CoreStorage/FileVault disks are excluded from the
disk-initialization/erase helper.

Already mounted volumes and non-Mac filesystems retain their existing mount
behavior. Kernel HFS/HFS+ support, UDisks2, polkit, `python3-gi`, `dmg2img`,
`libmodi1`, `libfsapfs-utils`, FUSE and ACL tools are required. The release
package installs the userspace dependencies and the read-only helper's polkit action.

## Tests

`mac-disks` tests source preservation, container preparation, read-only loop
setup, pinned read-only block descriptors, mount restrictions, partition
discovery, rollback and eject cleanup without touching physical disks.
Finder's image recognition is covered by `finder-vfs`; existing hotplug and
disk-initialization tests cover the surrounding behavior.
`mount-authorization` executes the JavaScript rule with mocked action IDs and
subjects, checking local/active/admin combinations and ensuring unrelated,
encrypted-unlock, and other-user actions are not granted.
