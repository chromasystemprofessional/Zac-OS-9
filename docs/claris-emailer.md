# Claris Emailer 2.0 workspace (Claws Mail)

This is the native Claris Emailer 2.0-style workspace: the Debian Claws Mail
email client with a dedicated profile, Emailer's application icon and toolbar
buttons, Emailer's button words, and a GTK theme coloured from Emailer's own
wordmark and Mercury splash.  It is not the Classic Claris Emailer in Old Dog.
Old Dog keeps running the real Emailer; this workspace is where mail is read
on the Linux side.

## Final install path (per user)

| What | Path |
| --- | --- |
| Stable launcher | `~/.local/bin/claris-emailer` |
| Claws Mail profile, toolbar and pixmap theme | `~/.config/claris-emailer` |
| GTK theme | `~/.local/share/themes/ClarisEmailer` |
| Desktop entry | `~/.local/share/applications/claris-emailer.desktop` |
| Desktop icon | `~/.local/share/icons/claris-emailer.png` |
| Cached copy of the user's Emailer app | `~/.cache/zacos9/claris-emailer/app` |

The launcher keeps this workspace apart from the person's normal Claws Mail:
it passes `--alternate-config-dir ~/.config/claris-emailer`, so both mail
clients can run at once.  `exec -a claris-emailer` gives the window and the
global menu bar the Claris Emailer name instead of "claws-mail".

## Bringing the artwork over from Old Dog

No Claris artwork is shipped with ZacOS.  The installer reads the user's own
Claris Emailer 2.0 application and writes its icons, labels and colours into
the user's Claws Mail profile.

1. Install Claws Mail, which Debian provides as `claws-mail`.
2. Run the installer:

   ```sh
   tools/claris-emailer/install-claris-emailer.sh
   ```

   or, from an installed system:

   ```sh
   /usr/share/zacos9/tools/claris-emailer/install-claris-emailer.sh
   ```

3. The installer finds Claris Emailer in this order:

   - `~/Classic/Claris Emailer Folder` (an extracted copy with `.rsrc`)
   - another extracted copy in `~/Classic`
   - the Macintosh HD image in Old Dog, `~/Classic/Macintosh HD (PPC).dsk`,
     read with `tools/mac-hfs.py`
   - `CE_SOURCE=/path/to/Claris Emailer Folder` if given explicitly

   It reads `Claris Emailer`'s resource fork, not the data fork, so the
   artwork survives even though Linux's HFS driver drops resource forks.

4. Launch **Claris Emailer** from Applications, or run:

   ```sh
   claris-emailer
   ```

   The first launch is Claws Mail's normal account wizard; the account lives
   in the Claris Emailer profile, not in `~/.claws-mail`.

## What the workspace reproduces

- Application icon: the 32 px `icl8` colour icon and its `ICN#` mask, enlarged
  with nearest-neighbour pixels for the desktop icon.
- Toolbar: Emailer's own 11 buttons in its order: **Connect Now**, **Folders
  with Unprocessed Mail**, **Connection Log**, **New Message**, **Reply**,
  **Forward**, **File Message**, **Address Book**, **Print**, **Find**,
  **Delete**, with Emailer's words from `STR# 522` and its three groups.
  Connection Log opens Claws Mail's network log, Find opens its search
  window, and File Message moves the selected messages to a folder.
- Toolbar icons: the user's 32 px `icl8` colour icons cut out with their
  `ICN#` masks, at Emailer's large toolbar size, so the buttons are square
  and the icons fill them.  The folder tree uses Emailer's folder and trash
  artwork at Claws Mail's 24 px size.  Icons that only exist at 16 px are
  enlarged for the toolbars.
- Window layout: a new profile starts with Emailer's browser arrangement.
  The in-window menu bar is hidden (the desktop's menu bar stays), as are the
  quick-search bar, the status bar, the column headers and the message view,
  so a message opens in its own window.  The folder pane shows only the
  Folder column, and the message list shows Status, Subject, From, Date, Tags
  and To.  Existing profiles keep the layout the person chose; **View ▸
  Show/Hide** and **Preferences** bring the other pieces back.
- Compose window: a Claws Mail compose toolbar with Emailer's words **Send
  Now**, **Queue Message** and **Save As Draft** from `STR# 1025`, plus
  **Attach**, **Address**, **Spelling** and **Close**.
- Colours: Claris blue sampled from the `PICT 132` wordmark becomes the
  selection and link colour; Mercury orange from `PICT 135` becomes the
  progress colour; a thin Claris blue rule sits under the toolbar.
- Application name and icons: **Claris Emailer** in Applications and in the
  global menu bar, with Emailer's application icon.

### Differences that Claws Mail cannot remove

- Without the Claris Emailer edition (below), the menus stay Claws Mail's
  (File, Edit, View, Message, Tools, Configuration, Help).  With it, the
  top-level titles and the Folder menu are Emailer's; the contents inside the
  other menus are still Claws Mail's.
- The toolbar starts as icons only, like Emailer's large toolbar, so the
  icon fills the button.  **View > Toolbar > Text Below Icon** brings Claws
  Mail's labels back; the words stay Emailer's, the widgets are Claws Mail's.
- With the edition, the Address Book can show the current book as a card
  file (**View > Card view**) or as Claws Mail's list (**View > List view**).
  A card selects its address; Return or a double-click edits it.  People,
  groups and group members all get cards; group cards show the member count.
- Emailer's Mercury splash and `Claris Emailer` wordmark are extracted from
  the user's own installation; the edition shows them as a startup splash
  and as the About box artwork.  Stock Claws Mail has no splash screen and
  keeps its own About artwork.
- Emailer's Setup menu is recreated with Claws Mail's equivalents: **Easy
  Setup** opens the setup wizard, **Mail Actions** opens Filtering,
  **Schedules** sets automatic mail checking, **Signatures** and
  **Destinations** open the current account's settings, **Accounts** opens
  the account manager, **Service Providers** lists the configured accounts,
  **Current Location** switches online/offline, and **Preferences** opens
  Claws Mail's preferences.  The original Claws Mail setup items are under
  **Setup > Claws Mail**.
- Emailer-only services (Claris OfficeMail, AOL, CompuServe) have no Claws
  Mail equivalent; Service Providers shows the standard POP3, IMAP and SMTP
  accounts instead.  Accounts, SMTP/POP/IMAP settings and mail are not copied
  from the Classic application; the first launch configures them in the
  Claris Emailer profile.
- The Classic Claris Emailer keeps running in Old Dog.

## Claris Emailer edition (the Claws Mail fork)

The menus are built into Claws Mail, so the Emailer menu bar is a fork rather
than a profile setting.  `tools/claris-emailer/fork` carries a small patch
series against Debian's Claws Mail 4.3.1; the first patch gives the fork
Emailer's name and top-level menu titles (File, Edit, Mail, Folder, Setup,
Window, SCRIPTS, Help), moves the address book and the connection/error logs
to Window, and changes the title, About, exit prompt and CLI wording.  The
second adds Emailer's Folder menu: New Folder, New Subfolder, Open Folder,
Edit Folder and Delete Folder for the selected folder.  The third shows the
Mercury splash (`splash.png` in the profile, made by the setup from the
user's PICT resources) while the program starts, for at least 1.2 seconds.
The fourth turns the Address Book's list into a card file: a hidden List/Cards
notebook draws each person in the current book as a card, and the Address
Book's **View** menu switches between **List view** and **Card view**.  A
card selects the same address as its list row; Return or a double-click
opens it.  Search and edits refresh the cards with the list.

The fifth recreates Emailer's **Setup** menu: **Easy Setup**, **Mail
Actions**, **Schedules**, **Signatures**, **Destinations**, **Accounts**,
**Service Providers**, **Current Location** (Online/Offline) and
**Preferences**, with Claws Mail's original setup items under **Setup >
Claws Mail**.  Easy Setup is the Claris Emailer setup wizard and uses the
Emailer application icon from the profile; Schedules edits Claws Mail's
automatic-check interval, and Service Providers lists each account's
protocol, receive server and send server.

The sixth replaces the Claws Mail logo in the About box with the Emailer
wordmark (`about.png` in the profile, made by the setup from PICT 128/132).
The rest of the About box keeps Claws Mail's version, engine and credits.

The seventh draws Address Book groups as cards too, and group member lists
as cards when a group is selected; group cards show the member count and
remarks.

The fourteenth adds up to two custom attributes (for example a phone number)
to person cards and makes the Address Book window taller so more card rows
are visible.

The eighth starts on Emailer's menu contents with the **Mail** menu:
**New Message**, **Reply...**, **Forward**, **File...**, **Show Long
Headers**, **Connect Now...**, **Connect Again**, **Execute Schedule** and
**Go to New Mail**, followed by Claws Mail's message tools (receive, send
queue, reply-to, forwarding options, move/copy/delete, marks, tags and so
on).  The Claws-only items stay available below a separator.

The ninth does the same for **File** (**Save**, **Save As Text...**,
**Page Setup...**, **Print...**, **Quit**) and **Edit** (**Copy**, **Select
All**, **Find...**, **Copy to Address Book**), with Claws Mail's file and
edit tools below.  Emailer items with no Claws Mail equivalent (Open, Close,
Cut/Paste, Undo, spelling, Print One, address-book import/export) are not
shown yet.

The tenth makes **Setup > Signatures** a real window: choose an account, edit
its signature file in place, and save.  Accounts whose signature comes from a
command, or that have no signature file, are shown read-only.

The eleventh puts Emailer's **Window** items first: **Address Book**,
**Error Log** and a **Toolbar** style submenu, followed by Claws Mail's view
tools (show/hide, columns, layout, sort, threads, go to, encoding, message
source, headers, parts, filtering log and so on).

The twelfth adds **Send queued messages after checking mail** to the
Schedules window.  When enabled, each automatic receive check sends the
messages waiting in Claws Mail's queue folders once the check finishes.

The thirteenth adds **Connection Status** to Window: it shows online/offline,
the current account and its POP3/IMAP/NNTP and SMTP servers, the session
message counts, and a button to switch online or offline.

The fifteenth adds **Folder List** to Window, a check item that hides or
shows the folder pane and keeps its width.

The sixteenth adds **Browser** to Window; it brings the main message browser
window to the front (the main window is the browser in the Claws Mail
edition).

The seventeenth adds **Run Script...** to the top of **SCRIPTS**.  It opens
a file chooser, checks that the chosen file is executable, and runs it in its
own folder; Claws Mail's tools remain below the separator.  This gives the
SCRIPTS menu a real scripting action instead of only Claws Mail's tools.

The eighteenth adds the three Emailer toolbar buttons Claws Mail had no
action for: **Find** opens Claws Mail's search window, **Connection Log**
opens its network log, and **File Message** opens the Move to Folder dialog
for the selected messages.  It also gives them their own pixmap names, so
the profile can supply Emailer's magnifier, log document and filing artwork
without borrowing another Claws Mail icon.

Build it once on the machine:

```sh
sudo apt build-dep claws-mail
tools/claris-emailer/fork/build-claris-emailer.sh
```

The fork installs to `~/.local/opt/claris-emailer`; re-run the Claris
Emailer setup so its launcher uses that binary.  Without it the setup keeps
using Debian's `claws-mail`, and the same artwork/profile is used either way.
`CE_CLAWS=/path/to/claws-mail` selects a different binary explicitly.

The same fork is available as the `zacos9-claris-emailer` package, which
installs under `/usr/lib/zacos9/claris-emailer` without replacing Debian's
`claws-mail`:

```sh
sudo apt build-dep claws-mail
packaging/claris-emailer/build-deb.sh
```

The release workflow publishes the `.deb` with the tagged ZacOS release under
a stable `zacos9-claris-emailer_amd64.deb` name (plus the versioned package
and `SHA256SUMS`).  It is also part of the regular ISO package set and of
Software Update's package set: `zacos9` recommends it, the ISO installs it,
and an update installs it alongside the desktop packages.  The Claris
Emailer setup only downloads the package when it is missing (for example on
an older system), verifies it against `SHA256SUMS`, and installs it; on a
current system it finds the installed fork and just builds the profile.
`CE_FORK_URL=...` selects another URL and `CE_FORK_URL=` disables the
download.  You can still install it with Software,
`sudo apt install ./zacos9-claris-emailer_*.deb`, or pass
`CE_FORK_DEB=/path/to/zacos9-claris-emailer_*.deb`; run the setup again after
installing so the launcher points at the fork.  See
[`packaging/claris-emailer`](../packaging/claris-emailer/README.md).

The edition is complete at this level.  Importing the Classic Emailer data
is out of scope: the workspace keeps Claws Mail's accounts, mail formats and
import tools, and no Emailer database parser ships.  See
[`tools/claris-emailer/fork/README.md`](../tools/claris-emailer/fork/README.md)
for the patch list and roadmap.

## Automatic offer at login

The generic `zacos9-classic-bridge` runs from an XDG autostart entry.  Its
Claris Emailer adapter is the entry in `share/zacos9/classic-apps.json`; the
setup script is `tools/claris-emailer/install-claris-emailer.sh`.

When it finds **Claris Emailer 2.0 or later** in Old Dog and the native
workspace is not set up, it shows a **Classic Applications** window with:

> Claris Emailer 2.0 is installed in Old Dog. Set up the native Claris
> Emailer workspace in your Applications folder?
>
> **Set Up**   **Later**   **Don't Ask**

**Set Up** runs the installer.  On a current system the
`zacos9-claris-emailer` package is already there (the ISO and Software
Update carry it); on an older system the installer downloads and verifies
it from the release.  It then extracts the user's Emailer artwork and says
Claris Emailer is in Applications.  **Later** remembers the choice for 14 days.  **Don't
Ask** stops the offer.  If the workspace is already set up, the check exits
silently; if Old Dog has no Claris Emailer 2.0, it also exits silently.
Claris Emailer 1.x folders are not offered.

See [Classic applications](classic-apps.md) for the catalog, registry and
adapter design.

## Resetting the workspace

Delete `~/.config/claris-emailer` (accounts, mail and the generated artwork)
and `~/.local/share/themes/ClarisEmailer`, then run the installer again.
Delete only the profile to start with a fresh mail account; delete only the
GTK theme to return to the ZacOS 9 theme.
