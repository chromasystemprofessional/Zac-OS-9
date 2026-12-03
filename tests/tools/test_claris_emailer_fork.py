import json
import sys
from pathlib import Path

root = Path(sys.argv[1])
fork = root / "tools" / "claris-emailer" / "fork"

series = fork / "series"
assert series.is_file(), "the fork has no series file"
patches = [line.strip() for line in series.read_text().splitlines()
           if line.strip() and not line.lstrip().startswith("#")]
assert patches, "the series is empty"

seen = set()
for name in patches:
    patch = fork / "patches" / name
    assert patch.is_file(), f"missing patch {name}"
    text = patch.read_text()
    assert text.startswith("diff --git a/"), f"{name} is not a git-style patch"
    assert ".." not in name and "/" not in name, f"bad patch name {name}"
    seen.add(name)

branding = fork / "patches" / "0001-claris-emailer-branding-and-menus.patch"
assert branding.is_file(), "the branding patch is missing"
text = branding.read_text()
for expected in ("src/mainwindow.c", "src/main.c", "src/gtk/about.c",
                 "src/common/version.h.in"):
    assert f"a/{expected}" in text, f"the branding patch no longer touches {expected}"
assert 'N_("_Mail")' in text, "the Mail menu is missing"
assert 'N_("_Setup")' in text, "the Setup menu is missing"
assert 'N_("_Window")' in text, "the Window menu is missing"

folder = fork / "patches" / "0002-claris-emailer-folder-menu.patch"
assert folder.is_file(), "the Folder menu patch is missing"
folder_text = folder.read_text()
for expected in ("folderview_new_folder_cb", "folderview_new_subfolder_cb",
                 "folderview_edit_folder_cb", "folderview_delete_folder_cb",
                 '"/Menu/Folder"'):
    assert expected in folder_text, f"the Folder menu patch is missing {expected}"
assert "0002-claris-emailer-folder-menu.patch" in series.read_text(), \
    "the Folder menu patch is not in the series"

splash = fork / "patches" / "0003-claris-emailer-splash.patch"
assert splash.is_file(), "the splash patch is missing"
splash_text = splash.read_text()
for expected in ("claris_splash_show", "claris_splash_wait",
                 'get_rc_dir(), G_DIR_SEPARATOR_S, "splash.png"'):
    assert expected in splash_text, f"the splash patch is missing {expected}"
assert "0003-claris-emailer-splash.patch" in series.read_text(), \
    "the splash patch is not in the series"

cards = fork / "patches" / "0004-claris-emailer-card-address-book.patch"
assert cards.is_file(), "the Address Book card patch is missing"
cards_text = cards.read_text()
for expected in ("GtkFlowBox", "addressbook_cards_refresh",
                 "addressbook_card_new", '"View/Cards"',
                 '_("Address Book")'):
    assert expected in cards_text, \
        f"the Address Book card patch is missing {expected}"
assert "0004-claris-emailer-card-address-book.patch" in series.read_text(), \
    "the Address Book card patch is not in the series"

setup = fork / "patches" / "0005-claris-emailer-setup-menu.patch"
assert setup.is_file(), "the Setup menu patch is missing"
setup_text = setup.read_text()
for expected in ("Configuration/EasySetup", "Configuration/MailActions",
                 "Configuration/Schedules", "Configuration/Signatures",
                 "Configuration/Destinations", "Configuration/Accounts",
                 "Configuration/ServiceProviders",
                 "Configuration/CurrentLocation",
                 "emailer_schedules_open",
                 "emailer_service_providers_open",
                 "Claris Emailer Setup",
                 "Claris Emailer is now ready"):
    assert expected in setup_text, f"the Setup menu patch is missing {expected}"
assert "0005-claris-emailer-setup-menu.patch" in series.read_text(), \
    "the Setup menu patch is not in the series"

about = fork / "patches" / "0006-claris-emailer-about-artwork.patch"
assert about.is_file(), "the About artwork patch is missing"
about_text = about.read_text()
for expected in ("about_logo", '"about.png"', "PRIV_PIXMAP_CLAWS_MAIL_LOGO"):
    assert expected in about_text, f"the About artwork patch is missing {expected}"
assert "0006-claris-emailer-about-artwork.patch" in series.read_text(), \
    "the About artwork patch is not in the series"

groups = fork / "patches" / "0007-claris-emailer-address-book-groups.patch"
assert groups.is_file(), "the Address Book group card patch is missing"
groups_text = groups.read_text()
for expected in ("addressbook_group_card_new",
                 "addressbook_email_card_new",
                 "ADDR_ITEM_GROUP", "ADDR_ITEM_EMAIL",
                 "ngettext(\"Group, %d address\""):
    assert expected in groups_text, \
        f"the Address Book group card patch is missing {expected}"
assert "0007-claris-emailer-address-book-groups.patch" in series.read_text(), \
    "the Address Book group card patch is not in the series"

mail = fork / "patches" / "0008-claris-emailer-mail-menu.patch"
assert mail.is_file(), "the Mail menu patch is missing"
mail_text = mail.read_text()
for expected in ("Message/ConnectNow", "Message/ConnectAgain",
                 "Message/ExecuteSchedule", "Message/GoToNewMail",
                 "ShowLongHeaders", "New _Message", "_File..."):
    assert expected in mail_text, f"the Mail menu patch is missing {expected}"
assert "0008-claris-emailer-mail-menu.patch" in series.read_text(), \
    "the Mail menu patch is not in the series"

file_edit = fork / "patches" / "0009-claris-emailer-file-edit-menus.patch"
assert file_edit.is_file(), "the File/Edit menu patch is missing"
file_edit_text = file_edit.read_text()
for expected in ("File/SaveAsText", "Save As _Text...", "_Quit",
                 "Copy to _Address Book", "Edit/AddSenderToAB"):
    assert expected in file_edit_text, \
        f"the File/Edit menu patch is missing {expected}"
assert "0009-claris-emailer-file-edit-menus.patch" in series.read_text(), \
    "the File/Edit menu patch is not in the series"

signatures = fork / "patches" / "0010-claris-emailer-signatures-manager.patch"
assert signatures.is_file(), "the Signatures manager patch is missing"
signatures_text = signatures.read_text()
for expected in ("emailer_signatures_open", "emailer_signature_save",
                 "Signature file: %s", "emailer_signature_account_changed"):
    assert expected in signatures_text, \
        f"the Signatures manager patch is missing {expected}"
assert "0010-claris-emailer-signatures-manager.patch" in series.read_text(), \
    "the Signatures manager patch is not in the series"

window = fork / "patches" / "0011-claris-emailer-window-menu.patch"
assert window.is_file(), "the Window menu patch is missing"
window_text = window.read_text()
for expected in ("Error _Log", '"AddressBook", "Tools/AddressBook"',
                 '"/Menu/View", "Toolbar"',
                 "View/ShowHide/Toolbar/TextBelowIcon"):
    assert expected in window_text, \
        f"the Window menu patch is missing {expected}"
assert "0011-claris-emailer-window-menu.patch" in series.read_text(), \
    "the Window menu patch is not in the series"

schedules = fork / "patches" / "0012-claris-emailer-schedules-send.patch"
assert schedules.is_file(), "the Schedules send patch is missing"
schedules_text = schedules.read_text()
for expected in ("emailer_send_queue_after_check",
                 "inc_send_queue_idle",
                 "Send queued messages after checking mail",
                 "procmsg_send_queue"):
    assert expected in schedules_text, \
        f"the Schedules send patch is missing {expected}"
assert "0012-claris-emailer-schedules-send.patch" in series.read_text(), \
    "the Schedules send patch is not in the series"

connection = fork / "patches" / "0013-claris-emailer-connection-status.patch"
assert connection.is_file(), "the Connection Status patch is missing"
connection_text = connection.read_text()
for expected in ("emailer_connection_status_open", "Connection _Status",
                 "session_stats", "Go _Offline"):
    assert expected in connection_text, \
        f"the Connection Status patch is missing {expected}"
assert "0013-claris-emailer-connection-status.patch" in series.read_text(), \
    "the Connection Status patch is not in the series"

cards = fork / "patches" / "0014-claris-emailer-card-attributes.patch"
assert cards.is_file(), "the card attributes patch is missing"
cards_text = cards.read_text()
for expected in ("person->listAttrib", "UserAttribute", "190, 112",
                 "ADDRESSBOOK_HEIGHT\t480"):
    assert expected in cards_text, \
        f"the card attributes patch is missing {expected}"
assert "0014-claris-emailer-card-attributes.patch" in series.read_text(), \
    "the card attributes patch is not in the series"

folder_list = fork / "patches" / "0015-claris-emailer-folder-list.patch"
assert folder_list.is_file(), "the Folder List patch is missing"
folder_list_text = folder_list.read_text()
for expected in ("toggle_folder_list_cb", "View/ShowFolderList",
                 "Folder _List", "folderview->scrolledwin"):
    assert expected in folder_list_text, \
        f"the Folder List patch is missing {expected}"
assert "0015-claris-emailer-folder-list.patch" in series.read_text(), \
    "the Folder List patch is not in the series"

browser = fork / "patches" / "0016-claris-emailer-browser-menu.patch"
assert browser.is_file(), "the Browser menu patch is missing"
browser_text = browser.read_text()
for expected in ("browser_cb", "View/Browser", "_Browser",
                 "gtk_window_present"):
    assert expected in browser_text, \
        f"the Browser menu patch is missing {expected}"
assert "0016-claris-emailer-browser-menu.patch" in series.read_text(), \
    "the Browser menu patch is not in the series"

run_script = fork / "patches" / "0017-claris-emailer-run-script.patch"
assert run_script.is_file(), "the Run Script patch is missing"
run_script_text = run_script.read_text()
for expected in ("run_script_cb", "Run _Script", "g_spawn_async",
                 "GTK_FILE_CHOOSER_ACTION_OPEN"):
    assert expected in run_script_text, \
        f"the Run Script patch is missing {expected}"
assert "0017-claris-emailer-run-script.patch" in series.read_text(), \
    "the Run Script patch is not in the series"

toolbar_buttons = fork / "patches" / "0018-claris-emailer-toolbar-buttons.patch"
assert toolbar_buttons.is_file(), "the toolbar buttons patch is missing"
toolbar_text = toolbar_buttons.read_text()
for expected in ("A_FIND", "A_CONNECTION_LOG", "A_FILE_MESSAGE",
                 "summary_search", "log_window_show", "summary_move_to",
                 '"connection_log"', '"file_message"'):
    assert expected in toolbar_text, \
        f"the toolbar buttons patch is missing {expected}"
assert "0018-claris-emailer-toolbar-buttons.patch" in series.read_text(), \
    "the toolbar buttons patch is not in the series"

build = fork / "build-claris-emailer.sh"
assert build.is_file(), "the fork has no build script"
assert "patch -p1" in build.read_text(), "the build script does not apply the series"

package = root / "packaging" / "claris-emailer"
for path in ("build-deb.sh", "debian/control", "debian/rules",
             "debian/changelog", "debian/source/format",
             "debian/zacos9-claris-emailer.install"):
    assert (package / path).is_file(), f"missing packaging file {path}"
control = (package / "debian" / "control").read_text()
assert "Package: zacos9-claris-emailer" in control, "wrong package name"
assert "Build-Depends: debhelper-compat" in control, "the package has no build deps"
rules = (package / "debian" / "rules").read_text()
assert "--prefix=/usr/lib/zacos9/claris-emailer" in rules, "wrong private prefix"
assert (root / ".github" / "workflows" / "claris-emailer.yml").is_file(), \
    "the package workflow is missing"

installer = root / "tools" / "claris-emailer" / "install-claris-emailer.sh"
installer_text = installer.read_text()
for expected in ("CE_FORK_URL", "zacos9-claris-emailer_amd64.deb",
                 "download_fork_deb", "sha256sum -c"):
    assert expected in installer_text, \
        f"the Claris Emailer setup is missing {expected}"

release = (root / ".github" / "workflows" / "debian.yml").read_text()
for expected in ("Build the Claris Emailer package",
                 "zacos9-claris-emailer_amd64.deb",
                 "ci-artifacts/zacos9-claris-emailer_*.deb"):
    assert expected in release, \
        f"the release workflow is missing {expected}"

registry = json.loads((root / "share" / "zacos9" / "classic-apps.json").read_text())
emailer = [app for app in registry["apps"]
           if app.get("id", "").startswith("claris-emailer")]
assert len(emailer) == 1, "there must be exactly one Claris Emailer adapter"
entry = emailer[0]
assert entry["match"] == {"name": "Claris Emailer", "version": "2.0"}, entry["match"]
assert entry["native"]["desktop"] == "claris-emailer"
assert entry["native"]["ready"] == "~/.config/claris-emailer/ready"
assert entry["native"]["package"] == "zacos9-claris-emailer"
assert entry["setup"].endswith("install-claris-emailer.sh"), entry["setup"]
bridge = (root / "shell" / "classicbridge" / "main.cpp").read_text()
assert "candidate.adapter.prompt" in bridge, \
    "the Classic Applications bridge does not show the adapter prompt"

print("ok    Claris Emailer fork series and branding patch")
