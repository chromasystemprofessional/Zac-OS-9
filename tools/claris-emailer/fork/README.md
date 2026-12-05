# Claws Mail fork for Claris Emailer

This is the patch series for the Claris Emailer edition of Claws Mail.  The
base is Debian's Claws Mail 4.3.1; the patches are applied to a copy of its
source before building.  The fork keeps Claws Mail's mail engine, accounts and
file formats, and changes the interface towards Claris Emailer 2.0.

Nothing from Claris is in this directory.  The Claris Emailer artwork stays in
the user's own profile, installed by `tools/claris-emailer/install-claris-emailer.sh`.

## Build it

```sh
# once, if you haven't the Claws build dependencies
sudo apt build-dep claws-mail

tools/claris-emailer/fork/build-claris-emailer.sh
```

The script gets the 4.3.1 source with `apt-get source` (or uses
`CLAWS_SRC=/path/to/claws-mail-4.3.1`), applies `series`, configures and
installs to `~/.local/opt/claris-emailer`.  Then run the Claris Emailer setup
again so its launcher uses the fork:

```sh
tools/claris-emailer/install-claris-emailer.sh
```

Without the fork the setup uses Debian's `claws-mail`; both use the same
Claris Emailer profile and artwork.

The same build is packaged as `zacos9-claris-emailer` (private prefix
`/usr/lib/zacos9/claris-emailer`, no conflict with Debian's `claws-mail`);
see [`packaging/claris-emailer`](../../packaging/claris-emailer/README.md).

## What is in this series

| Patch | What |
| --- | --- |
| `0001-claris-emailer-branding-and-menus.patch` | Claris Emailer name in titles, About, exit prompt and status messages; Emailer's menu titles (File, Edit, Mail, Folder, Setup, Window, SCRIPTS); the address book and the connection/error logs move to Window. |
| `0002-claris-emailer-folder-menu.patch` | Emailer's Folder menu: New Folder, New Subfolder, Open Folder, Edit Folder and Delete Folder, acting on the selected folder. |
| `0003-claris-emailer-splash.patch` | The Mercury splash from the user's `splash.png`, shown while the program starts (at least 1.2 s).  No `splash.png` means no splash. |
| `0004-claris-emailer-card-address-book.patch` | A card file in the Address Book: the same people drawn as cards, switched with View > List view / Card view; a card selects its address, Return or double-click edits it. |
| `0005-claris-emailer-setup-menu.patch` | Emailer's Setup menu (Easy Setup, Mail Actions, Schedules, Signatures, Destinations, Accounts, Service Providers, Current Location, Preferences), a branded Easy Setup wizard, a Schedules dialog and a Service Providers summary; Claws Mail's setup items move under Setup > Claws Mail. |
| `0006-claris-emailer-about-artwork.patch` | Uses the Emailer wordmark from the profile (`about.png`) in the About box; stock Claws Mail keeps its own logo. |
| `0007-claris-emailer-address-book-groups.patch` | Draws groups, and group member lists, as cards; group cards show the member count and remarks. |
| `0008-claris-emailer-mail-menu.patch` | Emailer's Mail menu first (New Message, Reply, Forward, File, Show Long Headers, Connect Now/Again, Execute Schedule, Go to New Mail), with Claws Mail's message tools below. |
| `0009-claris-emailer-file-edit-menus.patch` | Emailer's File and Edit menus first (Save, Save As Text, Page Setup, Print, Quit; Copy, Select All, Find, Copy to Address Book), with Claws Mail's file/edit tools below. |
| `0010-claris-emailer-signatures-manager.patch` | Setup > Signatures becomes a real window: choose an account, edit its signature file and save. |
| `0011-claris-emailer-window-menu.patch` | Emailer's Window items first (Address Book, Error Log, Toolbar styles), with Claws Mail's view tools below. |
| `0012-claris-emailer-schedules-send.patch` | Adds "Send queued messages after checking mail" to Schedules; automatic checks send queued mail when enabled. |
| `0013-claris-emailer-connection-status.patch` | Window > Connection Status: online/offline, account and servers, session counts, and a button to switch. |
| `0014-claris-emailer-card-attributes.patch` | Up to two custom attributes on person cards, and a taller Address Book window for more card rows. |
| `0015-claris-emailer-folder-list.patch` | Window > Folder List: a check item that hides or shows the folder pane and keeps its width. |
| `0016-claris-emailer-browser-menu.patch` | Window > Browser: brings the main message browser to the front. |
| `0017-claris-emailer-run-script.patch` | SCRIPTS > Run Script...: choose an executable and run it in its folder; Claws Mail's tools stay below. |
| `0018-claris-emailer-toolbar-buttons.patch` | Emailer's Find, Connection Log and File Message toolbar actions: Claws Mail's search window, network log, and Move to Folder dialog, with their own artwork names. |

## Roadmap

The rest of the Claris Emailer edition is deliberately later patches, so each
piece can be reviewed and tested alone:

Data import is out of scope for this edition.  Claws Mail's own accounts,
mail formats and import tools are used instead; no Emailer database parser
ships.

## Licence

Claws Mail is GPL-3.0-or-later; these patches are released under the same
licence.  The Claris Emailer name, artwork and data remain the user's own.
