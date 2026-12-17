# Home folder on another disk

A person's home folder can live on a data disk while it stays at
`/home/NAME`. That is the point of this feature: every program, AppArmor
profile, AFP/Samba home share, backup script and `$HOME` keeps the same
path. The files are at `MOUNT/Users/NAME` on the data disk, and
`/home/NAME` is a bind mount to that folder, made at start-up.

It is not the same as changing the account's home path (`usermod -d`):
that moves `$HOME` and breaks things that assume `/home`, such as AFP's
`basedir regex`.

## Moving a home

1. Open **Control Panels > Users**, choose the person, and click **Open…**.
2. Click **Home Folder…**. The sheet shows where the home is now and
   lists the Linux disks mounted at start-up, with their free space. Choose
   the disk, such as **ZacData** (`/mnt/data`).
3. Confirm **Move at Next Start-up**.
4. Restart. Before the login window, ZacOS 9 copies the home to a staging
   folder on the disk, checks the copy, swaps the old `/home/NAME` for the
   bind mount, and only then removes the old folder.

The move is deliberately not done while the person is logged in: open
files, Flatpak data and the desktop itself would be copied in an
inconsistent state. Nothing changes until the restart, and the old home
stays until the copy has checked out. If anything fails, the old home is
put back and the fstab line is removed.

To cancel a move before restarting, open **Home Folder…** again and choose
**Cancel Move**, or run:

```sh
sudo /usr/libexec/zacos9/zacos9-home-helper cancel alice
```

The sheet also shows the other states: **Move scheduled** (with **Restart
Now** and **Cancel Move**), **on ZacData** (the move is active; moving it back
is not one click yet), and **move failed** (the old home is still in use; try
again, and the reason is shown). The Users panel's account details show
**On ZacData**, **Moving to ZacData at next start-up** or **The last move
failed** under the home folder path.

The move can take a while (it is a full copy). The login window waits for
`zacos9-home-move.service` to finish, so nobody can open the old copy
while it is being replaced.

## Requirements

- A Linux file system: ext2, ext3, ext4, btrfs, XFS or F2FS. NTFS,
  exFAT and FAT keep no Unix ownership or permissions, so they cannot hold
  a home folder; material that lives on them can be moved with aliases
  instead.
- The data disk mounted at start-up from `/etc/fstab`, at a path without
  spaces, and normally connected. A USB disk that is often away should
  not hold a home: the login guard would refuse that person while it is
  gone.
- Enough free space: the size of the home plus 1% (at least 256 MB).
- A standard `/home/NAME` home and a person account. The Guest account is
  refused because its home is emptied at every login; system accounts are
  refused too.

The data disk's own fstab line is not changed. The helper adds one marked
block for the person:

```
# zacos9 home: alice
/mnt/data/Users/alice /home/alice none bind,nofail,exec,suid,x-systemd.requires-mounts-for=/mnt/data 0 0
# end zacos9 home: alice
```

`x-systemd.requires-mounts-for` makes the bind mount wait for the data
disk. `nofail` lets the computer still start if the disk is missing; the
login guard below then refuses that person rather than silently using an
empty folder on the main disk.

`exec` and `suid` keep the home a normal home even when the data disk is
mounted `noexec` or `nosuid` for its other folders. Programs in the home,
such as a standalone SheepShaver built by `emulation/build-emulators.sh`,
must run, and file capabilities such as `cap_sys_rawio` must be honoured;
without them Old Dog can stop before its window appears. The data disk's
own fstab line is not changed. At start-up the helper also repairs a bind
line written by an older release, before the login window.

The helper keeps its record in `/etc/zacos9/home/NAME`:

```
user=alice
home=/home/alice
mount=/mnt/data
target=/mnt/data/Users/alice
uuid=…
state=active
```

A scheduled move is in `/var/lib/zacos9/home-move/NAME` until the
start-up service finishes it.

## The login guard

`zacos9-home-move.service` only handles scheduled moves. The guard is a PAM
profile, `/usr/share/pam-configs/zacos9-home`, which puts
`zacos9-home-check` in `common-account`. For a person with a moved home it
checks that `/home/NAME` is an exact mount point on the expected file
system UUID and that it is writable. If not, the login is refused.

The login window also asks the helper before starting the session, so it
can say **“The disk that holds alice's home folder isn't connected.
Connect it and try again.”** instead of a generic login failure. PAM is
still the hard guard for a text console, SSH and autologin.

If the package says PAM has local changes, run `sudo pam-auth-update` and
make sure **ZacOS 9 home folder on another disk** is on; otherwise only the
login window's check is active.

If the disk is gone, connect it (or restart with it connected). If it is
lost for good, an administrator can detach the home from a root console;
the data on the disk is kept:

```sh
sudo zacos9-home-helper detach alice
```

There is deliberately no silent fallback to an empty `/home/NAME` on the
main disk: that is how a person would start using a second, empty home.

## Detaching and deleting

`detach USER` stops using the data disk, removes the fstab block and the
helper's record, and keeps `MOUNT/Users/USER`. The person must be logged
out. Moving the data back by hand is an ordinary copy:

```sh
sudo rsync -aHAX /mnt/data/Users/alice/ /home/alice/
sudo chown -R alice:alice /home/alice
```

The Users panel calls `remove USER --keep-data` before deleting an
account, so accountsservice never reaches through the bind mount. **Delete
Everything** uses `--delete-data`, which removes the copy only when it
still carries the helper's marker. A folder the helper did not make is
never deleted.

## The helper

`system/home/zacos9-home-helper` does the work. It is installed in
`/usr/libexec/zacos9`, not on `PATH`. Read-only commands need no privileges;
moves, detach and remove run as root through `pkexec`, under
`org.zacos9.home`.

```sh
/usr/libexec/zacos9/zacos9-home-helper status
/usr/libexec/zacos9/zacos9-home-helper info USER             # one person's state, for the Users panel
/usr/libexec/zacos9/zacos9-home-helper plan USER MOUNT [--skip-cache]
/usr/libexec/zacos9/zacos9-home-helper move USER MOUNT [--skip-cache]
/usr/libexec/zacos9/zacos9-home-helper cancel USER
/usr/libexec/zacos9/zacos9-home-helper apply                  # move service; also repairs active mounts
/usr/libexec/zacos9/zacos9-home-helper check [USER]   # zacos9-home-check, PAM
/usr/libexec/zacos9/zacos9-home-helper detach USER
/usr/libexec/zacos9/zacos9-home-helper remove USER --keep-data|--delete-data
```

`plan` prints what it would do and changes nothing. `--skip-cache` leaves
`~/.cache` and the Trash on the old home; the Users panel uses it because
both are rebuilt when needed and can be large.

`status` prints one tab-separated line per moved home: user, state, home,
mount, target, UUID, mounted, free. `info` is the same for one person as
key/value lines, including the last move's error; the Users panel reads it
for the Home Folder sheet.

## Tests

`home-helper` (`tests/home/test_helper.py`) runs the helper against
stand-ins for `findmnt`, `mount`, `umount` and `loginctl`, a temporary
root and a real `rsync`: planning and refusals, scheduling and cancelling,
the start-up copy and bind, executable files and extended attributes in
the copy, an active home from an older release getting `exec` and `suid`
back at start-up, the login guard, detach, a failed mount putting the old
home back, a retry using and updating the completed copy, and deleting an
account's copy. `home-folder-sheet`
(`tests/users/test_homefolder.cpp`) runs the Users panel's sheet with a
fake helper through local, pending, active, failed and missing-helper
states.

## Not done yet

- **Setup Assistant and the installer** do not offer the choice while an
  account is first made; the Users panel is the way for now.
- **One-click undo** is not there; `detach` and the copy above are.
- **Encryption** is whatever the data disk already has. ZacOS 9 does not
  add LUKS to it.
- **A disk that is often unplugged** is not suitable; use the Sniffer's
  aliases for documents instead.
