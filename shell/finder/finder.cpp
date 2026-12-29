/* Before anything of Qt's: Qt defines `signals` as a keyword macro, and
 * GIO's D-Bus headers have a struct field of that name. */
#include <gio/gio.h>

#include "finder.h"

#include <sys/xattr.h>
#include <QMimeDatabase>

#include "clippings.h"
#include "cryptofiles.h"
#include "desktopprinter.h"
#include "printers.h"
#include "printwindow.h"
#include "findindex.h"
#include "platinumshell.h"
#include "programs.h"
#include "settings.h"
#include "autoplay.h"

#include <QCoreApplication>
#include <QApplication>
#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <algorithm>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QProgressDialog>
#include <QProcess>
#include <QMetaObject>
#include <QStandardPaths>
#include <QThread>
#include <QWidget>
#include <QTimer>

#include <QDirIterator>
#include <QTemporaryDir>
#include <QUrl>
#include <QUrlQuery>

#include "appdb.h"
#include "apptrash.h"
#include "../store/storeclient.h"
#include <QScopedValueRollback>
#include "fileops.h"
#include "alias.h"
#include <QFileDialog>
#include "localvolumes.h"
#include "diskinit.h"
#include "netvolumes.h"
#include "vfs.h"
#include "macclassic.h"
#include "searchsites.h"

#include "alert.h"
#include "tr.h"
#include "desktop.h"
#include "findwindow.h"
#include "folderpath.h"
#include "foldertricks.h"
#include "folderwindow.h"
#include "toybox.h"
#include "viewoptionsdialog.h"
#include "infowindow.h"
#include "resourcewindows.h"

/* Printing's messages don't stop you (Mac OS 9's didn't either). */
static void printProblem(const QString &message) {
	auto *alert = new Alert(message, "OK", QString());
	alert->setAttribute(Qt::WA_DeleteOnClose);
	alert->open();
}

Finder &Finder::instance() {
	static Finder finder;
	return finder;
}

QString Finder::socketPath() {
	QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR", "/tmp");
	QString display = qEnvironmentVariable("WAYLAND_DISPLAY", "wayland-0");
	return runtime + "/zacos9-finder." + display + ".sock";
}

/* Spring-loaded folders: on or off, and the delay (Mac OS 8's default
 * "medium", 900 ms; TODO: measure), from Preferences > General. */
void Finder::springHover(const QString &folder) {
	if (folder == m_springPath || (!folder.isEmpty() && !springLoadedFolders())) {
		return;
	}
	m_springPath = folder;
	if (!m_springTimer) {
		m_springTimer = new QTimer;
		m_springTimer->setSingleShot(true);
		QObject::connect(m_springTimer, &QTimer::timeout, [this] { springNow(); });
	}
	if (folder.isEmpty()) {
		m_springTimer->stop();
	} else {
		m_springTimer->start(springDelayMs());
	}
}

void Finder::springNow() {
	springOpenNow();
}

bool Finder::springOpenNow() {
	if (m_springPath.isEmpty() || !springLoadedFolders()) {
		return false;
	}
	if (m_springTimer) {
		m_springTimer->stop();
	}
	const QString folder = m_springPath;
	m_springPath.clear();
	const bool wasOpen = FolderWindow::isOpen(folder);
	FolderWindow *window = FolderWindow::open(folder);
	if (!wasOpen) {
		m_sprung.push_back(window);
	}
	return true;
}

void Finder::dragEnded() {
	springHover(QString());
	for (auto &w : m_sprung) {
		if (w) {
			w->close();
		}
	}
	m_sprung.clear();
}

void Finder::start(Desktop *desktop) {
	m_desktop = desktop;
	m_front = desktop;
	/* Edit > Paste follows the Clipboard, whoever filled it. */
	QObject::connect(QGuiApplication::clipboard(), &QClipboard::dataChanged,
		[this] { notifyState(); });
	platinumOnDragSpring([this] { springNow(); });
	FolderTricks::instance(); /* watches the folders with tricks attached */
	QLocalServer::removeServer(socketPath());
	m_server.listen(socketPath());
	QObject::connect(&m_server, &QLocalServer::newConnection, [this] {
		while (QLocalSocket *s = m_server.nextPendingConnection()) {
			m_clients.push_back(s);
			const QPointer<QLocalSocket> client(s);
			const auto receive = [this, client] {
				// Disconnection can also destroy this callback during a modal command.
				const QPointer<QLocalSocket> socket = client;
				while (socket && socket->canReadLine()) {
					QString line = QString::fromUtf8(socket->readLine()).trimmed();
					if (line.startsWith("cmd ")) {
						/* Run once the socket has finished delivering it: a
						 * command that serves the event loop (Refresh, an
						 * alert) would otherwise let a client that hangs up
						 * at once (zacos9-finder-ctl) delete the socket
						 * while Qt is still inside its readyRead. In order. */
						QTimer::singleShot(0, &m_server, [this, name = line.mid(4)] { command(name); });
					} else if (line.startsWith("afp-disconnected ")) {
						const QByteArray encoded = line.mid(17).toLatin1();
						const QByteArray bytes = QByteArray::fromHex(encoded);
						const QString path = QFile::decodeName(bytes);
						if (encoded.isEmpty() || bytes.toHex() != encoded ||
								bytes.contains('\0') || !QDir::isAbsolutePath(path)) {
							qWarning() << "Invalid AFP disconnection notification";
							continue;
						}
						if (m_desktop) {
							m_desktop->networkDisconnected(path);
						}
						const QString message = tr9("The server disk \"%1\" has been disconnected. "
							"Connect to the server again to use it. "
							"Unsaved changes may have been lost.").arg(QFileInfo(path).fileName());
						auto *alert = new Alert(message, "OK", QString());
						alert->setAttribute(Qt::WA_DeleteOnClose);
						alert->setWindowTitle(tr9("Server Disconnected"));
						alert->setAccessibleDescription(message);
						alert->open();
					}
				}
			};
			QObject::connect(s, &QLocalSocket::readyRead, s, receive);
			QObject::connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
			s->write((stateLine() + "\n").toUtf8());
			receive();
		}
	});
}

void Finder::replaceDesktop(Desktop *desktop) {
	if (m_front == m_desktop) {
		m_front = desktop;
	}
	m_desktop = desktop;
	notifyState();
}

FinderView *Finder::front() {
	return m_front ? m_front : m_desktop;
}

void Finder::setFront(FinderView *view) {
	if (m_front != view) {
		m_front = view;
		notifyState();
	}
}

void Finder::viewClosed(FinderView *view) {
	if (m_front == view) {
		m_front = m_desktop;
		notifyState();
	}
}

void Finder::closeAllWindows() {
	QList<QPointer<QWidget>> windows;
	for (QWidget *window : QApplication::topLevelWidgets()) {
		windows.append(window);
	}
	QWidget *desktop = m_desktop ? m_desktop->widget() : nullptr;
	for (const QPointer<QWidget> &window : windows) {
		if (window && window != desktop && window->windowType() == Qt::Window) {
			window->close();
		}
	}
}

/* A document File > Print can send somewhere: not a folder, a printer or
 * one of the Macintosh view's items. */
static bool isPrintable(const Item *item) {
	return !item->isVirtual && !item->isDir && item->kind != PL_ICON_PRINTER;
}

static bool isSpecial(const Item *item);

/* The Clipboard holds real files Paste can use (an application's entry
 * was copied as its real file, so it counts). */
static bool clipboardHasFiles() {
	const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
	if (!mime) {
		return false;
	}
	for (const QUrl &url : mime->urls()) {
		if (!url.isLocalFile()) {
			continue;
		}
		const QFileInfo info(url.toLocalFile());
		if (info.exists() || info.isSymLink()) {
			return true;
		}
	}
	return false;
}

QString Finder::stateLine() {
	FinderView *v = front();
	int selection = v ? static_cast<int>(v->selectedItems().size()) : 0;
	bool window = v && v != m_desktop;
	QDir trash(trashFilesPath());
	bool full = trash.exists() && !trash.isEmpty();
	auto *fw = dynamic_cast<FolderWindow *>(v);
	int list = !fw ? 0 : fw->viewMode() == FolderWindow::ViewMode::List ? 1
		: fw->viewMode() == FolderWindow::ViewMode::Buttons ? 2 : 0;
	int label = -1;
	if (v) {
		for (Item *item : v->selectedItems()) {
			if (label == -1) {
				label = item->labelIndex;
			} else if (label != item->labelIndex) {
				label = -1;
				break;
			}
		}
	}
	const auto items = v ? v->selectedItems() : std::vector<Item *>{};
	const bool erase = items.size() == 1 && items[0]->isLocalVolume &&
		diskCanEraseVolume(items[0]->path);
	/* Any selected disk, for Special > Eject. */
	const bool network = std::any_of(items.begin(), items.end(),
		[](const Item *i) { return i->isNetworkVolume; });
	const bool unmount = std::any_of(items.begin(), items.end(),
		[](const Item *i) { return i->isLocalVolume; });
	/* View > Sort List: the list's sort column and the columns shown. */
	const int sort = fw ? fw->sortColumn() : 0;
	const bool custom = fw && fw->columnsCustomized();
	unsigned columns = 0;
	if (fw) {
		for (int c : fw->columns()) {
			columns |= columnBit(c);
		}
	}
	/* View > as Window / as Pop-up Window, where zacos9-wm has pop-ups. */
	const bool popup = fw && fw->isPopup();
	/* Documents File > Print would print, for the contextual menu's Print. */
	const bool documents = std::any_of(items.begin(), items.end(), isPrintable);
	/* Edit > Cut can move real files, not the Finder's own items or disks. */
	const bool cuttable = std::any_of(items.begin(), items.end(),
		[](const Item *i) { return !isSpecial(i); });
	/* Edit > Paste: the Clipboard holds files that are still there. */
	const bool clipboard = clipboardHasFiles();
	/* File > Burn Image… and Special > Burn Disc…: one file the burner
	 * recognizes, or one blank optical volume. */
	const bool burnImage = items.size() == 1 && !items[0]->isLocalVolume &&
		!items[0]->isVirtual && QFileInfo(items[0]->path).isFile() &&
		(isOpticalImage(items[0]->path) ||
		 (isDiskImage(items[0]->path) && !isMacDiskImage(items[0]->path)));
	const bool burnDisc = items.size() == 1 && items[0]->isLocalVolume &&
		items[0]->mediaKind == MediaKind::OpticalBlank;
	const bool classicOldDog = items.size() == 1 && items[0]->kind == PL_ICON_CLASSIC &&
		isClassicApplication68k(items[0]->path);
	return QStringLiteral("state selection=%1 window=%2 trash=%3 view=%4 label=%5 erase=%6 network=%7 unmount=%8 sort=%9 columns=%10 custom=%11 popup=%12 popups=%13 documents=%14 clipboard=%15 cuttable=%16 burn_image=%17 burn_disc=%18 classic_old_dog=%19")
		.arg(selection).arg(window ? 1 : 0).arg(full ? 1 : 0).arg(list).arg(label).arg(erase ? 1 : 0)
		.arg(network ? 1 : 0).arg(unmount ? 1 : 0).arg(sort).arg(columns).arg(custom ? 1 : 0)
		.arg(popup ? 1 : 0).arg(platinumHasPopupWindows() ? 1 : 0).arg(documents ? 1 : 0)
		.arg(clipboard ? 1 : 0).arg(cuttable ? 1 : 0).arg(burnImage ? 1 : 0)
		.arg(burnDisc ? 1 : 0).arg(classicOldDog ? 1 : 0);
}

void Finder::notifyState() {
	QString line = stateLine();
	if (line == m_lastState) {
		return;
	}
	m_lastState = line;
	for (auto &c : m_clients) {
		if (c) {
			c->write((line + "\n").toUtf8());
		}
	}
}

void Finder::desktopIconsChanged() {
	if (m_desktop) {
		m_desktop->update();
	}
}

void Finder::command(const QString &name) {
	if (!pl_puppy_allows(name.toUtf8().constData())) {
		pl_beep(); /* Puppy Mode leaves it out (Sniffer Preferences) */
		return;
	}
	if (name.startsWith("force-quit ")) {
		/* "force-quit APP-ID NAME", from the Apple menu: Mac OS's own
		 * question first, as the menu bar can't ask it. */
		const QString rest = name.mid(11);
		const QString appId = rest.section(' ', 0, 0);
		const QString app = rest.section(' ', 1).trimmed();
		if (!appId.isEmpty() && Alert::ask(tr9("Force “%1” to quit? Any unsaved changes in it will be lost.")
				.arg(app.isEmpty() ? appId : app), tr9("Force Quit"))) {
			if (!platinumForceQuit(appId)) {
				Alert::ask(tr9("“%1” couldn't be forced to quit.").arg(app), "OK", QString());
			}
		}
	} else if (name == "add-to-favorites") {
		addToFavorites();
	} else if (name.startsWith("attach-trick ")) {
		const QString trick = name.mid(13);
		if (m_trickFolder.isEmpty() || !FolderTricks::instance().attach(m_trickFolder, trick)) {
			Alert::ask(tr9("“%1” couldn't be attached to “%2”.").arg(trick, displayName(m_trickFolder)),
				"OK", QString());
		}
	} else if (name.startsWith("remove-trick ")) {
		FolderTricks::instance().remove(m_trickFolder, name.mid(13));
	} else if (name == "open-folder-tricks") {
		const QString dir = FolderTricks::instance().tricksDir();
		QDir().mkpath(dir);
		openFolder(dir);
	} else if (name.startsWith("contextual ")) {
		bool ok = false;
		const int index = name.mid(11).toInt(&ok);
		QString error;
		if (ok && index >= 0 && index < m_contextCommands.size() &&
				!runContextCommand(m_contextCommands[index], m_contextPaths, &error)) {
			Alert::ask(error, "OK", QString());
		}
	} else if (name.startsWith("open-path ")) {
		openPath(name.mid(10));
	} else if (name.startsWith("reveal-path ")) {
		/* zacos9-finder-ctl: the folder it's in, opened, with it selected. */
		const QFileInfo info(name.mid(12));
		if (info.exists() || info.isSymLink()) {
			FolderWindow::open(info.absolutePath())->selectByName(info.fileName());
		}
	} else if (name.startsWith("label-path ")) {
		/* zacos9-finder-ctl: "label-path N<TAB>PATH". */
		const QString rest = name.mid(11);
		const int label = rest.section('\t', 0, 0).toInt();
		const QString path = rest.section('\t', 1);
		if (label >= 0 && label < PL_LABEL_COUNT && QFileInfo::exists(path) && writeLabel(path, label)) {
			folderChanged(QFileInfo(path).absolutePath());
		}
	} else if (name.startsWith("comment-path ")) {
		/* zacos9-finder-ctl: "comment-path PATH<TAB>TEXT" (Get Info's comment). */
		const QString rest = name.mid(13);
		const QByteArray path = QFile::encodeName(rest.section('\t', 0, 0));
		const QByteArray text = rest.section('\t', 1).toUtf8();
		if (QFileInfo::exists(QString::fromUtf8(path))) {
			if (text.isEmpty()) {
				removexattr(path.constData(), "user.xdg.comment");
			} else {
				setxattr(path.constData(), "user.xdg.comment", text.constData(), text.size(), 0);
			}
			folderChanged(QFileInfo(QString::fromUtf8(path)).absolutePath());
		}
	} else if (name.startsWith("path-menu ")) {
		/* The folder-path menu's choice; the first is the window's own. */
		const int i = name.mid(10).toInt();
		if (i > 0 && i < m_pathMenu.folders.size()) {
			QPointer<QWidget> from = m_pathMenu.from;
			openFolder(m_pathMenu.folders[i]);
			if (m_pathMenu.option && from) {
				from->close();
			}
		}
	} else if (name == "eject") {
		ejectSelection();
	} else if (name == "log-out") {
		logOut();
	} else if (name == "log-out-cancelled") {
		Alert::ask(tr9("Log Out was cancelled because a program didn't quit."), "OK", QString());
	} else if (name == "new-folder") {
		newFolder();
	} else if (name == "open") {
		openSelection();
	} else if (name == "close-window") {
		closeWindow();
	} else if (name == "move-to-trash") {
		moveSelectionToTrash();
	} else if (name == "cut") {
		cutSelection();
	} else if (name == "copy") {
		copySelection();
	} else if (name == "paste") {
		paste();
	} else if (name == "clear") {
		clearSelection();
	} else if (name == "empty-trash" || name == "empty-trash-option") {
		emptyTrash(name == "empty-trash-option");
	} else if (name == "burn-image" || name == "burn-disc") {
		const auto items = front() ? front()->selectedItems() : std::vector<Item *>{};
		QStringList arguments;
		if (name == "burn-disc") {
			if (items.size() != 1 || !items[0]->isLocalVolume ||
					items[0]->mediaKind != MediaKind::OpticalBlank ||
					items[0]->volumeDevice.isEmpty()) {
				Alert::ask(tr9("Select one blank disc to burn."), "OK", QString());
				return;
			}
			arguments = { "--device", items[0]->volumeDevice };
		} else {
			if (items.size() != 1 || items[0]->isLocalVolume || !QFileInfo(items[0]->path).isFile()) {
				Alert::ask(tr9("Select one disk image to burn."), "OK", QString());
				return;
			}
			arguments = { "--image", items[0]->path };
		}
		if (!platinumStartApplication(siblingProgram("zacos9-burner"), arguments)) {
			Alert::ask(tr9("Disc Burner couldn’t be opened."), "OK", QString());
		}
	} else if (name == "erase-disk") {
		const auto items = front() ? front()->selectedItems() : std::vector<Item *>{};
		if (items.size() != 1 || !items[0]->isLocalVolume) {
			Alert::ask(tr9("Select one USB disk on the desktop to erase."), "OK", QString());
		} else {
			diskEraseVolume(items[0]->path, items[0]->name);
		}
	} else if (name == "get-info") {
		getInfo();
	} else if (name == "get-info-sharing") {
		getInfo(true);
	} else if (name.startsWith("info /")) {
		/* Get Info for a path (scripts and other apps). */
		const QString path = QDir::cleanPath(name.mid(5));
		InfoWindow::open(path, path == "/" ? PL_ICON_DISK
			: QFileInfo(path).isDir() ? PL_ICON_FOLDER : PL_ICON_DOCUMENT, displayName(path));
	} else if (name == "show-clipboard") {
		showClipboardWindow();
	} else if (name == "select-all") {
		if (FinderView *v = front()) {
			v->selectAll();
		}
	} else if (name == "duplicate") {
		duplicate();
	} else if (name == "make-alias") {
		makeAlias();
	} else if (name == "put-away") {
		putAway();
	} else if (name == "disconnect-network") {
		unmountSelection(true);
	} else if (name == "unmount-disk") {
		unmountSelection(false);
	} else if (name == "show-original") {
		showOriginal();
	} else if (name.startsWith("label ")) {
		setLabel(name.mid(6).toInt());
	} else if (name == "classic") {
		QStringList disks;
		for (Item *item : front()->selectedItems()) {
			if (item->kind == PL_ICON_DISK_IMAGE && !item->isDir) {
				disks << item->path;
			}
		}
		launchClassic(disks);
	} else if (name == "open-in-old-dog") {
		if (FinderView *view = front()) {
			for (Item *item : view->selectedItems()) {
				if (item->kind == PL_ICON_CLASSIC && isClassicApplication68k(item->path)) {
					launchClassic({}, item->path);
					break;
				}
			}
		}
	} else if (name == "install-mac-classic") {
		if (FinderView *view = front()) {
			for (Item *item : view->selectedItems()) {
				if (item->kind == PL_ICON_CLASSIC && isClassicApplication68k(item->path)) {
					if (!platinumStartApplication(siblingProgram("zacos9-macinstall"),
							{ item->path })) {
						Alert::ask(tr9("The Mac Classic App Installer could not be opened."),
							"OK", QString());
					}
					break;
				}
			}
		}
	} else if (name == "refresh") {
		/* The fallback when a desktop entry appears without the
		 * application directories changing in a way we can see. */
		vfsRefresh();
	} else if (name == "show-unix-volume") {
		vfsSetUnixVolumeShown(!vfsUnixVolumeShown());
	} else if (name == "show-hidden-applications") {
		vfsShowAllHidden();
	} else if (name == "print") {
		printSelection();
	} else if (name == "page-setup") {
		showPageSetup();
	} else if (name == "print-window") {
		printWindow();
	} else if (name == "encrypt") {
		encryptSelection();
	} else if (name == "decrypt") {
		decryptSelection();
	} else if (name == "find") {
		/* A folder window in front: offered as the place to look. */
		auto *folder = dynamic_cast<FolderWindow *>(front());
		FindDialog::open(folder && !vfsIsVirtual(folder->folderPath()) ? folder->folderPath() : QString());
	} else if (name == "search-internet") {
		bool accepted = false;
		const QStringList searchChannels = webSearchChannels();
		if (searchChannels.isEmpty()) {
			Alert::ask(tr9("There are no Internet search sites. Add one to "
				"System Folder ▸ Internet Search Sites or to your own Internet "
				"Search Sites folder."), "OK", QString());
			return;
		}
		const QString channel = QInputDialog::getItem(nullptr, tr9("Search Internet"),
			tr9("Search the web with:"), searchChannels, 0, false, &accepted);
		if (!accepted) {
			return;
		}
		const QString words = QInputDialog::getText(nullptr, tr9("Search Internet"),
			tr9("Search for:"), QLineEdit::Normal, QString(), &accepted).trimmed();
		if (accepted && !words.isEmpty()) {
			QString error;
			if (!openWebSearch(channel, words, &error)) {
				Alert::ask(error, "OK", QString());
			}
		}
	} else if (name == "find-similar") {
		const std::vector<Item *> sel = front() ? front()->selectedItems() : std::vector<Item *>{};
		if (sel.size() == 1 && !sel[0]->isVirtual && !sel[0]->isDir) {
			FoundWindow::similarTo(sel[0]->path);
		} else {
			Alert::ask(tr9("Select one document to find items similar to it."), "OK", QString());
		}
	} else if (name == "index-selection") {
		indexSelection();
	} else if (name == "about") {
		AboutWindow::open();
	} else if (name == "clean-up" || name.startsWith("arrange ")) {
		static const QHash<QString, Arrange> by = {
			{ "clean-up", Arrange::CleanUp }, { "arrange name", Arrange::Name },
			{ "arrange modified", Arrange::Modified }, { "arrange created", Arrange::Created },
			{ "arrange size", Arrange::Size }, { "arrange kind", Arrange::Kind },
			{ "arrange label", Arrange::Label },
		};
		if (by.contains(name)) {
			front()->arrange(by.value(name));
		}
	} else if (name == "view-options") {
		/* Its dialog runs its own event loop: not inside the socket's
		 * read loop, whose socket may go away meanwhile. */
		QPointer<QWidget> view = front() ? front()->widget() : nullptr;
		QTimer::singleShot(0, [this, view] {
			if (view && front() && front()->widget() == view) {
				showViewOptions(front());
			}
		});
	} else if (name == "toy-box") {
		ToyBox::open();
	} else if (name == "reset-columns") {
		if (auto *fw = dynamic_cast<FolderWindow *>(front())) {
			fw->resetColumns();
		}
	} else if (name == "preferences") {
		showPreferences();
	} else if (name.startsWith("sort ")) {
		if (auto *fw = dynamic_cast<FolderWindow *>(front())) {
			for (int c = 0; c < COL_COUNT; c++) {
				if (name.mid(5) == QLatin1String(columnInfo(c).key)) {
					fw->sortBy(c);
				}
			}
		}
	} else if (name == "view-icons" || name == "view-list" || name == "view-buttons") {
		if (auto *fw = dynamic_cast<FolderWindow *>(front())) {
			fw->setViewMode(name == "view-list" ? FolderWindow::ViewMode::List
				: name == "view-buttons" ? FolderWindow::ViewMode::Buttons
				: FolderWindow::ViewMode::Icons);
		}
	} else if (name == "view-window" || name == "view-popup") {
		if (auto *fw = dynamic_cast<FolderWindow *>(front())) {
			fw->setPopup(name == "view-popup");
		}
	}
}

/* "untitled folder", then "untitled folder 2", ... as the Finder names them. */
static QString uniqueName(const QDir &dir, const QString &base) {
	if (!dir.exists(base)) {
		return base;
	}
	for (int i = 2;; i++) {
		QString name = base + " " + QString::number(i);
		if (!dir.exists(name)) {
			return name;
		}
	}
}

void Finder::newFolder() {
	FinderView *v = front();
	if (v->folderPath() == vfsRoot()) {
		/* The startup disk takes folders of the user's own. */
		const QString path = vfsNewFolder();
		if (!path.isEmpty()) {
			v->selectByName(vfsName(path));
			notifyState();
		}
		return;
	}
	if (vfsIsVirtual(v->folderPath())) {
		Alert::ask(tr9("New folders can't be made here. Home, and the "
			"folders inside it, hold your own files."), "OK", QString());
		return;
	}
	QDir dir(v->folderPath());
	dir.mkpath(".");
	QString name = uniqueName(dir, tr9("untitled folder"));
	if (dir.mkdir(name)) {
		folderChanged(dir.absolutePath());
		v->selectByName(name);
		notifyState();
	} else {
		Alert::ask(tr9("The folder could not be created in %1. Check folder permissions.")
			.arg(dir.absolutePath()), "OK", QString());
	}
}

static bool isExpandable(const QString &path);
static void resolveAliasForUser(const QString &aliasPath,
		std::function<void(const QFileInfo &)> done);

void Finder::openItem(Item *item) {
	if (!item->isVirtual && item->isAlias) {
		/* An alias of the Finder's own item names a virtual path. */
		QString virtualTarget;
		if (aliasVirtualTarget(item->path, &virtualTarget)) {
			const VNode *node = vfsNode(virtualTarget);
			if (!node) {
				Alert::ask(tr9("“%1” could not be opened. Its original is gone.").arg(item->visibleName()),
					"OK", QString());
				return;
			}
			Item resolved;
			resolved.name = node->name;
			resolved.path = virtualTarget;
			resolved.kind = node->icon;
			resolved.isVirtual = true;
			openItem(&resolved);
			return;
		}
		const QString aliasPath = item->path;
		const QString name = item->visibleName();
		resolveAliasForUser(aliasPath, [name](const QFileInfo &target) {
			if (target.filePath().isEmpty()) {
				return;
			}
			const QString path = target.absoluteFilePath();
			if (path.endsWith(QLatin1String(".desktop"))) {
				if (!appLaunchFile(path)) {
					Alert::ask(tr9("“%1” could not be opened. Its application may have been removed.").arg(name),
						"OK", QString());
				}
				return;
			}
			auto resolved = makeItem(QFileInfo(path));
			if (resolved) {
				Finder::instance().openItem(resolved.get());
			}
		});
		return;
	}
	if (appTrashMarker(item->path)) {
		Alert::ask(tr9("This application is queued for uninstall when Trash is emptied. "
			"Choose Put Away to cancel removal and return it to Applications."), "OK", QString());
		return;
	}
	{
		if (item->isVirtual) {
			const VNode *node = vfsNode(item->path);
			if (node && node->kind == VKind::Font) {
				ResourceDetails details;
				vfsResourceDetails(item->path, &details.metadata, &details.kind,
					&details.location, &details.sources, &details.access);
				InfoWindow::openVirtual(item->path, item->kind, item->name, details);
				return;
			}
			if (node && node->kind == VKind::Launcher) {
				const QString action = vfsBuiltinAction(item->path);
				if (action == "system-information") {
					openSystemInformation();
				} else if (action == "extensions-manager") {
					openExtensionsManager();
				} else if (action == "toy-box") {
					ToyBox::open();
				} else if (action == "clipboard") {
					showClipboardWindow();
				} else if (action == "system") {
					openSystemInformation();
				} else if (action == "sniffer") {
					/* Mac OS 9: double-clicking the Finder in the System
					 * Folder while it's running restarts it. */
					if (Alert::ask(tr9("Restart the Sniffer?"), tr9("Restart"), "Cancel")) {
						/* Kill the current Finder; the compositor's
						 * spawn is gone, so relaunch it ourselves. */
						QProcess::startDetached("pkill", { "-x", "zacos9-finder" });
						QTimer::singleShot(2000, [] {
							platinumStartApplication(siblingProgram("zacos9-finder"), {});
						});
					}
				} else if (!vfsLaunch(item->path)) {
					Alert::ask(tr9("%1 could not be opened. Its application may have been removed.")
						.arg(item->visibleName()), "OK", QString());
				}
				return;
			}
			if (node && node->kind == VKind::Resource) {
				if (node->resourceDirectory) {
					FolderWindow::open(item->path);
					return;
				}
				QString source;
				if (vfsResourceOpenPath(item->path, &source)) {
					if (!appOpenFile(source)) {
						Alert::ask(tr9("%1 could not be opened.").arg(item->visibleName()), "OK", QString());
					}
					return;
				}
				QStringList metadata;
				QString kind, location, sources, access;
				vfsResourceDetails(item->path, &metadata, &kind, &location, &sources, &access);
				ResourceDetails details;
				details.kind = kind;
				details.location = location;
				details.sources = sources;
				details.access = access;
				details.metadata = metadata;
				InfoWindow::openVirtual(item->path, item->kind, item->name, details);
				return;
			}
			const QString real = vfsOpensAs(item->path);
			FolderWindow::open(real.isEmpty() ? item->path : real);
			return;
		}
		if (item->kind == PL_ICON_FOLDER || item->kind == PL_ICON_DISK ||
				item->kind == PL_ICON_TRASH_EMPTY || item->kind == PL_ICON_TRASH_FULL) {
			/* An audio CD, blank disc or not-yet-mounted volume opens
			 * through its GVolume, not as a filesystem path. */
			if (item->isLocalVolume &&
					(!item->mounted || item->path.startsWith(QLatin1String("media:")) ||
					 item->mediaKind == MediaKind::OpticalAudio ||
					 item->mediaKind == MediaKind::OpticalBlank)) {
				openLocalVolume(item);
				return;
			}
			/* An installed ZacOS 9 disk opens in the Macintosh view, not
			 * as its Unix root. */
			const QString mac = item->isVirtual ? QString() :
				vfsZacosVolumeRoot(item->path);
			if (!mac.isEmpty()) {
				FolderWindow::open(mac);
				return;
			}
			QDir().mkpath(item->path);
			FolderWindow::open(item->path);
		} else if (item->kind == PL_ICON_DISK_IMAGE && isMacDiskImage(item->path)) {
			mountMacImage(item->path);
		} else if (item->kind == PL_ICON_DISK_IMAGE) {
			mountDiskImage(item->path);
		} else if (item->kind == PL_ICON_WINDOWS) {
			launchWindows(item->path);
		} else if (item->kind == PL_ICON_CLASSIC) {
			if (openMacVolumeImageFile(item)) {
				return;
			}
			if (isClassicApplication68k(item->path)) {
				if (looksLikeMacInstaller(item->path) &&
						programExists("zacos9-macinstall")) {
					/* 68K installers get a managed Macintosh volume and
					 * put their application in Mac Classic Apps. */
					if (!platinumStartApplication(siblingProgram("zacos9-macinstall"),
							{ item->path })) {
						launchExecutor(item->path);
					}
				} else {
					/* 68K programs run natively in Executor 2000. */
					launchExecutor(item->path);
				}
			} else {
				/* PowerPC-only (and unreadable) apps use Old Dog's Mac OS. */
				launchClassic({}, item->path);
			}
		} else if (const QString classicApp = classicApplicationForDocument(item->path);
				!classicApp.isEmpty()) {
			/* A classic document: open it in its 68K application. */
			launchExecutor(classicApp, { item->path });
		} else if (isExpandable(item->path)) {
			expandArchive(item->path);
		} else if (openMacVolumeImageFile(item)) {
			return;
		} else if (item->kind == PL_ICON_CLIPPING) {
			openClippingWindow(item->path);
		} else if (item->kind == PL_ICON_PRINTER) {
			openPrintQueue(desktopPrinterQueue(item->path));
		} else if (item->kind == PL_ICON_INTERNET_LOCATION) {
			const QString url = internetLocationUrl(item->path);
			if (url.isEmpty() || !appOpenUrl(url)) {
				Alert::ask((url.isEmpty() ? tr9("%1 could not be opened. It holds no address.")
					: tr9("%1 could not be opened.")).arg(item->visibleName()), "OK", QString());
			}
		} else if (item->kind >= PL_ICON_ROM_NES && item->kind <= PL_ICON_ROM_PS3) {
			/* A console game: Game Player runs it, regardless of the file's
			 * MIME type (a PlayStation 2 .iso has none of its own) or
			 * whether it is a PlayStation 3 game folder. */
			if (!platinumStartApplication(siblingProgram("zacos9-gameplayer"),
					{ "--play", item->path })) {
				Alert::ask(tr9("%1 could not be opened. Game Player may not be installed.")
					.arg(item->visibleName()), "OK", QString());
			}
		} else {
			if (!appOpenFile(item->path)) {
				Alert::ask(tr9("%1 could not be opened.").arg(item->visibleName()), "OK", QString());
			}
		}
	}
}

bool Finder::closeApplicationWindow(Item *item) {
	if (!item || item->kind != PL_ICON_APPLICATION) {
		return false;
	}
	QString appId;
	if (item->isVirtual) {
		const VNode *node = vfsNode(item->path);
		if (node && node->kind == VKind::Launcher) {
			appId = node->appId;
		}
	} else if (const AppEntry *app = appByFile(item->path)) {
		appId = app->id;
	}
	if (appId.isEmpty()) {
		return false;
	}
	return platinumCloseFrontAppWindow(appId);
}

void Finder::openLocalVolume(Item *item) {
	for (const LocalVolume &volume : localVolumes()) {
		if (volume.path != item->path) {
			continue;
		}
		if (volume.kind == MediaKind::OpticalBlank) {
			Alert::ask(tr9("“%1” is blank. There is nothing to open.").arg(volume.name),
				"OK", QString());
			return;
		}
		if (volume.kind == MediaKind::OpticalAudio) {
			const bool store = programExists("zacos9-store");
			const QString message = store
				? tr9("No player is installed for this audio CD. "
					"Install VLC from Software?")
				: tr9("No player is installed for this audio CD.");
			if (!mediaPlayAudioCd(volume.device) &&
					Alert::ask(message, store ? tr9("Open Software") : tr9("OK"),
						store ? tr9("Cancel") : QString())) {
				if (store) {
					platinumStartApplication(siblingProgram("zacos9-store"), {});
				}
			}
			return;
		}
		localVolumeOpen(volume, [name = volume.name](const QString &path,
				const QString &error) {
			if (!error.isEmpty()) {
				Alert::ask(error, "OK", QString());
			} else if (!path.isEmpty()) {
				FolderWindow::open(path);
			} else {
				Alert::ask(tr9("“%1” has no files to open.").arg(name),
					"OK", QString());
			}
		});
		return;
	}
	Alert::ask(tr9("The disk “%1” is no longer inserted.").arg(item->name),
		"OK", QString());
}

void Finder::mountMacImage(const QString &image) {
	auto *progress = new QProgressDialog(tr9("Mounting %1 read-only...").arg(QFileInfo(image).fileName()),
		QString(), 0, 0);
	progress->setWindowTitle(tr9("Mounting Disk"));
	progress->setCancelButton(nullptr);
	progress->setWindowModality(Qt::ApplicationModal);
	progress->setMinimumDuration(0);
	progress->show();
	platinumSetFrameStyle(progress, FrameStyle::MovableModal);
	localVolumeMountMacImage(image, [progress](const QString &path, const QString &error) {
		progress->hide();
		progress->deleteLater();
		if (!error.isEmpty()) {
			Alert::ask(tr9("The disk image could not be mounted. %1").arg(error), "OK", QString());
		} else {
			FolderWindow::open(path);
		}
	});
}

bool Finder::openMacVolumeImageFile(const Item *item) {
	if (!item || item->isVirtual || item->isDir) {
		return false;
	}
	QString image, entry;
	if (!macVolumeImageForPath(item->path, &image, &entry)) {
		return false;
	}
	const QString shownName = item->visibleName();
	QString cache = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
	if (cache.isEmpty()) {
		cache = QDir::homePath() + "/.cache";
	}
	const QString importRoot = cache + "/zacos9/mac-image-imports";
	QDir().mkpath(importRoot);
	auto *temporary = new QTemporaryDir(importRoot + "/import-XXXXXX");
	if (!temporary->isValid()) {
		delete temporary;
		Alert::ask(tr9("“%1” couldn’t be opened from the disk image.").arg(shownName),
			"OK", QString());
		return true;
	}
	auto *progress = new QProgressDialog(tr9("Opening “%1”…").arg(shownName),
		QString(), 0, 0);
	progress->setWindowTitle(tr9("Opening"));
	progress->setCancelButton(nullptr);
	progress->setWindowModality(Qt::ApplicationModal);
	progress->setMinimumDuration(0);
	progress->show();
	platinumSetFrameStyle(progress, FrameStyle::MovableModal);
	auto *p = new QProcess(QCoreApplication::instance());
	QObject::connect(p, &QProcess::finished,
		[this, p, progress, temporary, shownName, entry](int code, QProcess::ExitStatus status) {
			progress->hide();
			progress->deleteLater();
			p->deleteLater();
			const QString why = QString::fromUtf8(p->readAllStandardError())
				.trimmed().section('\n', -1);
			const QStringList files = QDir(temporary->path()).entryList(
				QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
			if (status != QProcess::NormalExit || code != 0 || files.isEmpty()) {
				Alert::ask(tr9("“%1” couldn’t be read from the disk image. %2").arg(shownName,
					why.isEmpty() ? tr9("The Mac disk reader stopped.") : why), "OK", QString());
				delete temporary;
				return;
			}
			/* --siblings also copied the files beside the app; find the
			 * double-clicked application among them. */
			const QString wanted = QFileInfo(entry).fileName();
			QString extracted;
			for (const QString &name : files) {
				const QString candidate = temporary->path() + "/" + name;
				if (name == wanted && isClassicApplication(candidate)) {
					extracted = candidate;
					break;
				}
			}
			for (const QString &name : files) {
				if (!extracted.isEmpty()) {
					break;
				}
				const QString candidate = temporary->path() + "/" + name;
				if (isClassicApplication(candidate)) {
					extracted = candidate;
				}
			}
			if (extracted.isEmpty()) {
				Alert::ask(tr9("“%1” isn’t a classic Mac application.").arg(shownName),
					"OK", QString());
				delete temporary;
				return;
			}
			const bool installer = looksLikeMacInstaller(extracted);
			QString error;
			const QString destination = placeExtractedClassicApp(extracted, installer, &error);
			delete temporary;
			if (destination.isEmpty()) {
				Alert::ask(error.isEmpty()
					? tr9("“%1” couldn’t be installed.").arg(shownName) : error,
					"OK", QString());
				return;
			}
			if (installer) {
				if (!platinumStartApplication(siblingProgram("zacos9-macinstall"),
						{ destination })) {
					Alert::ask(tr9("The Mac Classic App Installer could not be opened."),
						"OK", QString());
				}
			} else if (isClassicApplication68k(destination)) {
				launchExecutor(destination);
			} else {
				launchClassic({}, destination);
			}
		});
	QObject::connect(p, &QProcess::errorOccurred,
		[progress, temporary, p, shownName](QProcess::ProcessError e) {
			if (e != QProcess::FailedToStart) {
				return;
			}
			progress->hide();
			progress->deleteLater();
			p->deleteLater();
			delete temporary;
			Alert::ask(tr9("“%1” couldn’t be opened from the disk image: "
				"the Mac disk reader isn't installed.").arg(shownName), "OK", QString());
		});
	p->start("python3", { macHfsToolPath(), "--image", image,
		"--entry", entry, "--siblings", "--destination", temporary->path() });
	return true;
}

/* A generic disk image: UDisks sets up a read-only loop device, the
 * desktop mounts its filesystem, and the first mounted folder opens. */
void Finder::mountDiskImage(const QString &image) {
	auto *progress = new QProgressDialog(tr9("Mounting %1 read-only...").arg(QFileInfo(image).fileName()),
		QString(), 0, 0);
	progress->setWindowTitle(tr9("Mounting Disk"));
	progress->setCancelButton(nullptr);
	progress->setWindowModality(Qt::ApplicationModal);
	progress->setMinimumDuration(0);
	progress->show();
	platinumSetFrameStyle(progress, FrameStyle::MovableModal);
	auto completed = [progress](const QString &path, const QString &error) {
		progress->hide();
		progress->deleteLater();
		if (!error.isEmpty()) {
			Alert::ask(tr9("The disk image could not be mounted. %1").arg(error), "OK", QString());
		} else {
			FolderWindow::open(path);
		}
	};
	if (image.endsWith(QLatin1String(".cue"), Qt::CaseInsensitive)) {
		localVolumeMountCueImage(image, completed);
	} else {
		localVolumeMountImage(image, completed);
	}
}

/* ---- archives ------------------------------------------------------------------------ */

static bool isExpandable(const QString &path) {
	const QString lower = path.toLower();
	for (const char *s : { ".zip", ".7z", ".sit", ".sea", ".hqx", ".tar", ".tgz", ".tar.gz", ".tbz2", ".tar.bz2", ".txz", ".tar.xz" }) {
		if (lower.endsWith(QLatin1String(s))) {
			return true;
		}
	}
	return false;
}

void Finder::expandArchive(const QString &archive) {
	const QString tool = siblingProgram("zacos9-expand");
	auto *progress = new QProgressDialog(tr9("Expanding “%1”…").arg(QFileInfo(archive).fileName()),
		QString(), 0, 0);
	progress->setWindowTitle(tr9("Expanding"));
	progress->setCancelButton(nullptr);
	progress->setWindowModality(Qt::ApplicationModal);
	progress->setMinimumDuration(0);
	progress->setAutoClose(false);
	progress->setAutoReset(false);
	progress->show();
	platinumSetFrameStyle(progress, FrameStyle::MovableModal);
	auto *p = new QProcess;
	QObject::connect(p, &QProcess::finished, [this, p, progress, archive](int code, QProcess::ExitStatus status) {
		progress->hide();
		progress->deleteLater();
		p->deleteLater();
		const QString out = QString::fromUtf8(p->readAllStandardOutput()).trimmed();
		const QString why = QString::fromUtf8(p->readAllStandardError()).trimmed().section('\n', -1);
		if (status != QProcess::NormalExit || code != 0 || out.isEmpty()) {
			Alert::ask(tr9("“%1” couldn’t be expanded. %2").arg(QFileInfo(archive).fileName(),
				why.isEmpty() ? tr9("The expanding tool stopped.") : why), "OK", QString());
			return;
		}
		const QFileInfo result(out);
		const QString folder = result.absolutePath();
		folderChanged(folder);
		if (QDir(folder) == QDir(m_desktop->folderPath())) {
			m_desktop->selectByName(result.fileName());
		} else if (FolderWindow::isOpen(folder)) {
			FolderWindow::open(folder)->selectByName(result.fileName());
		}
	});
	QObject::connect(p, &QProcess::errorOccurred, [p, progress, archive](QProcess::ProcessError e) {
		if (e == QProcess::FailedToStart) {
			progress->hide();
			progress->deleteLater();
			p->deleteLater();
			Alert::ask(tr9("“%1” couldn’t be expanded: zacos9-expand isn't installed.")
				.arg(QFileInfo(archive).fileName()), "OK", QString());
		}
	});
	p->start(tool, { archive });
}

void Finder::openSelection() {
	for (Item *item : front()->selectedItems()) {
		openItem(item);
	}
}

static bool isSpecial(const Item *item);

/* Cut leaves a marker with the copied files: Paste moves those instead of
 * duplicating them. The GNOME form is written too, so a Cut made in
 * another file manager is understood, and ours elsewhere. */
static const char CUT_FILES_MIME[] = "application/x-zacos9-cut-files";
static const char GNOME_COPIED_FILES_MIME[] = "x-special/gnome-copied-files";

/* Copy's items go on the Clipboard, their names as text too. A Cut marks
 * them for moving; the originals stay where they are until Paste. */
static void putSelectionOnClipboard(FinderView *view, bool cut) {
	QStringList names, paths;
	for (Item *item : view->selectedItems()) {
		const QString name = item->visibleName();
		QString path;
		if (item->isVirtual) {
			/* An application copies its desktop entry, and a folder
			 * standing for a real one copies that folder: a duplicate,
			 * never an alias. A Flatpak export is a link to the entry;
			 * copy what it points at. The Finder's own items have no
			 * file Cut could move. */
			if (cut) {
				continue;
			}
			path = vfsRealCounterpart(item->path);
			const QString resolved = QFileInfo(path).canonicalFilePath();
			if (!resolved.isEmpty()) {
				path = resolved;
			}
		} else if (!isSpecial(item)) {
			path = item->path;
		}
		if (!path.isEmpty()) {
			if (!paths.contains(path)) {
				paths << path;
			}
		} else if (cut) {
			continue;
		}
		names << name;
	}
	if (names.isEmpty()) {
		return;
	}
	auto *mime = new QMimeData;
	QList<QUrl> urls;
	for (const QString &path : paths) {
		urls << QUrl::fromLocalFile(path);
	}
	if (!urls.isEmpty()) {
		mime->setUrls(urls);
	}
	mime->setText(names.join('\n'));
	/* The standard "cut" or "copy" line, then one URL per line. */
	QByteArray list = cut ? "cut\n" : "copy\n";
	for (const QUrl &url : urls) {
		list += url.toEncoded() + '\n';
	}
	mime->setData(GNOME_COPIED_FILES_MIME, list);
	if (cut) {
		mime->setData(CUT_FILES_MIME, QByteArray());
	}
	QGuiApplication::clipboard()->setMimeData(mime);
}

void Finder::copySelection() {
	if (FinderView *view = front()) {
		putSelectionOnClipboard(view, false);
	}
}

void Finder::cutSelection() {
	if (FinderView *view = front()) {
		putSelectionOnClipboard(view, true);
	}
}

/* Copy then Paste is Duplicate: the copied files, folders and aliases go
 * into the front view's folder with the Finder's "copy" names beside an
 * original of the same name. Unlike Make Alias, nothing here links. Cut
 * then Paste moves instead (within a disk; to another disk it copies, as
 * the Sniffer's drags do). */
void Finder::paste() {
	FinderView *view = front();
	if (!view) {
		return;
	}
	const QString destination = view->folderPath();
	const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
	const QList<QUrl> urls = mime ? mime->urls() : QList<QUrl>();
	const bool move = mime && (mime->hasFormat(CUT_FILES_MIME) ||
		(mime->hasFormat(GNOME_COPIED_FILES_MIME) &&
			mime->data(GNOME_COPIED_FILES_MIME).startsWith("cut")));
	QStringList paths;
	for (const QUrl &url : urls) {
		if (!url.isLocalFile()) {
			continue;
		}
		const QString path = url.toLocalFile();
		const QFileInfo info(path);
		if ((info.exists() || info.isSymLink()) && !paths.contains(path)) {
			paths << path;
		}
	}
	if (paths.isEmpty()) {
		pl_beep();
		return;
	}
	/* A read-only virtual folder can still take the user's aliases: they
	 * go into its real overlay. Files themselves cannot. */
	if (vfsIsVirtual(destination)) {
		const QString aliases = vfsAliasDirectory(destination);
		if (aliases.isEmpty()) {
			pl_beep();
			return;
		}
		QStringList aliasPaths;
		for (const QString &path : paths) {
			if (QFileInfo(path).isSymLink()) {
				aliasPaths << path;
			}
		}
		if (aliasPaths.size() != paths.size()) {
			Alert::ask(tr9("Only aliases can be pasted into the Macintosh view's read-only folders."),
				"OK", QString());
			return;
		}
		QDir().mkpath(aliases);
		if (!transferItems(aliasPaths, aliases, true).isEmpty()) {
			vfsAliasesChanged();
		}
		return;
	}
	if (destination.isEmpty() || !QFileInfo(destination).isDir() ||
			QDir(destination) == QDir(trashFilesPath())) {
		pl_beep();
		return;
	}
	for (const QString &folder : transferItems(paths, destination, !move)) {
		folderChanged(folder);
	}
}

/* Edit > Clear: the same as Move To Trash, without the Clipboard. */
void Finder::clearSelection() {
	moveSelectionToTrash();
}

static QString classicLauncher() {
	return siblingProgram("zacos9-classic");
}

static QString executorLauncher() {
	return siblingProgram("zacos9-executor");
}

/* Windows programs open in the Windows Installer (shell/wininstall), which
 * installs them, or runs one that needs no installing. */
void Finder::launchWindows(const QString &exe) {
	if (!platinumStartApplication(siblingProgram("zacos9-wininstall"), QStringList{ exe })) {
		Alert::ask(tr9("The Windows Installer could not be opened."), "OK", QString());
	}
}

/* The printer to use: `queue`, else yours; with none chosen, says so
 * and offers Printer Picker. */
static QString printerFor(const QString &queue) {
	const QString printer = queue.isEmpty() ? defaultPrinter() : queue;
	if (printer.isEmpty()) {
		/* No default: ask CUPS once more, which also tells us whether it is
		 * the printing service that is missing rather than the choice. */
		listPrinters();
		const QString problem = cupsProblem();
		if (!problem.isEmpty()) {
			Alert::ask(problem, "OK", QString());
			return QString();
		}
		if (Alert::ask(tr9("No printer has been chosen. Choose one in Printer Picker, then print again."),
				tr9("Printer Picker"), "Cancel")) {
			platinumStartApplication(siblingProgram("zacos9-printerpicker"), {});
		}
	}
	return printer;
}

void Finder::printSelection() {
	QStringList files;
	for (Item *item : front()->selectedItems()) {
		if (isPrintable(item)) {
			files << QFileInfo(item->path).canonicalFilePath(); /* through aliases */
		}
	}
	files.removeAll(QString());
	if (!files.isEmpty()) {
		printDocuments(files);
	}
}

void Finder::printWindow() {
	FinderView *v = front();
	auto *fw = dynamic_cast<FolderWindow *>(v);
	if (!v || (!fw && v != m_desktop)) {
		return;
	}
	const QString printer = printerFor(QString());
	if (printer.isEmpty()) {
		return;
	}
	const QString title = fw ? fw->windowTitle() : QStringLiteral("Desktop");
	const QImage image = fw ? fw->printImage() : m_desktop->printImage();
	if (image.isNull()) {
		printProblem(tr9("There's nothing in “%1” to print.").arg(title));
		return;
	}
	/* A PDF named for the window (the print job's name), gone once lp
	 * has taken it. */
	QTemporaryDir dir;
	const QString pdf = dir.path() + "/" + QString(title).replace('/', '-') + ".pdf";
	if (!dir.isValid() || writeWindowPdf(title, image, loadPageSetup(), pdf) == 0) {
		printProblem(tr9("“%1” couldn't be prepared for printing.").arg(title));
		return;
	}
	QString error;
	if (printFiles(printer, { pdf }, &error).isEmpty()) {
		printProblem(tr9("“%1” couldn't be printed. %2").arg(title, error));
	}
}

static QString cryptoSelectionPath(FinderView *view) {
	if (!view) {
		return {};
	}
	const std::vector<Item *> selected = view->selectedItems();
	if (selected.size() != 1 || selected.front()->isVirtual || selected.front()->isDir ||
			selected.front()->kind == PL_ICON_DISK || selected.front()->kind == PL_ICON_PRINTER) {
		Alert::ask(tr9("Select one regular file."), "OK", QString());
		return {};
	}
	const QString path = QFileInfo(selected.front()->path).canonicalFilePath();
	if (path.isEmpty() || !QFileInfo(path).isFile() || !QFileInfo(path).isReadable()) {
		Alert::ask(tr9("The selected file is not readable."), "OK", QString());
		return {};
	}
	return path;
}

static QString cryptoPassword(bool confirm) {
	bool accepted = false;
	QString password = QInputDialog::getText(nullptr, confirm ? tr9("Encrypt File") : tr9("Decrypt File"),
		confirm ? tr9("Enter a passphrase (at least 8 characters):") : tr9("Enter the passphrase:"),
		QLineEdit::Password, QString(), &accepted);
	if (!accepted) {
		return {};
	}
	if (password.contains('\n') || password.contains('\r') ||
			(confirm && password.size() < 8)) {
		Alert::ask(confirm
			? tr9("Use a passphrase of at least 8 characters without line breaks.")
			: tr9("The passphrase cannot contain a line break."), "OK", QString());
		password.fill(QChar('\0'));
		return {};
	}
	if (confirm) {
		QString repeated = QInputDialog::getText(nullptr, tr9("Encrypt File"), tr9("Re-enter the passphrase:"),
			QLineEdit::Password, QString(), &accepted);
		if (!accepted || repeated != password) {
			password.fill(QChar('\0'));
			repeated.fill(QChar('\0'));
			if (accepted) {
				Alert::ask(tr9("The passphrases did not match."), "OK", QString());
			}
			return {};
		}
		repeated.fill(QChar('\0'));
	}
	return password;
}

static QProgressDialog *cryptoProgress(const QString &text) {
	auto *progress = new QProgressDialog(text, QString(), 0, 0);
	progress->setWindowTitle(tr9("File Encryption"));
	progress->setCancelButton(nullptr);
	progress->setWindowModality(Qt::ApplicationModal);
	progress->setMinimumDuration(0);
	progress->show();
	platinumSetFrameStyle(progress, FrameStyle::MovableModal);
	return progress;
}

void Finder::encryptSelection() {
	const QString source = cryptoSelectionPath(front());
	if (source.isEmpty()) {
		return;
	}
	const QString destination = QFileDialog::getSaveFileName(nullptr, tr9("Encrypt File"),
		source + ".gpg", tr9("GPG encrypted files (*.gpg);;All files (*)"));
	if (destination.isEmpty()) {
		return;
	}
	if (QFileInfo(destination).absoluteFilePath() == source) {
		Alert::ask(tr9("The encrypted copy must be saved as a different file."), "OK", QString());
		return;
	}
	QString password = cryptoPassword(true);
	if (password.isEmpty()) {
		return;
	}
	auto *progress = cryptoProgress(tr9("Encrypting “%1”…").arg(QFileInfo(source).fileName()));
	encryptFile(source, destination, password, [progress, destination, password](bool ok,
			const QString &problem) mutable {
		progress->hide();
		progress->deleteLater();
		if (ok) {
			/* Mac OS 9's "Add to keychain": Decrypt then needn't ask. */
			if (Alert::ask(tr9("Encrypted copy saved to “%1”. Add its passphrase to your keychain, "
					"so Decrypt can open it without asking?").arg(QFileInfo(destination).fileName()),
					tr9("Add to Keychain"), tr9("Don't Add"))) {
				keychainStorePassphrase(destination, password, [](bool stored) {
					if (!stored) {
						Alert::ask(tr9("The passphrase couldn't be added to your keychain. "
							"Is the keychain unlocked?"), "OK", QString());
					}
				});
			}
			password.fill(QChar('\0'));
		} else {
			Alert::ask(tr9("The file could not be encrypted. %1").arg(problem), "OK", QString());
		}
	});
	password.fill(QChar('\0'));
}

void Finder::decryptSelection() {
	const QString source = cryptoSelectionPath(front());
	if (source.isEmpty()) {
		return;
	}
	QString suggested = source;
	if (suggested.endsWith(".gpg", Qt::CaseInsensitive)) {
		suggested.chop(4);
	} else {
		suggested += ".decrypted";
	}
	const QString destination = QFileDialog::getSaveFileName(nullptr, tr9("Decrypt File"),
		suggested, tr9("All files (*)"));
	if (destination.isEmpty()) {
		return;
	}
	if (QFileInfo(destination).absoluteFilePath() == source) {
		Alert::ask(tr9("The decrypted file must be saved as a different file."), "OK", QString());
		return;
	}
	/* The keychain's passphrase if it has one, else ask. */
	keychainFindPassphrase(source, [source, destination](QString password) {
		if (password.isEmpty()) {
			password = cryptoPassword(false);
		}
		if (password.isEmpty()) {
			return;
		}
		auto *progress = cryptoProgress(tr9("Decrypting “%1”…").arg(QFileInfo(source).fileName()));
		decryptFile(source, destination, password, [progress, destination](bool ok, const QString &problem) {
			progress->hide();
			progress->deleteLater();
			if (ok) {
				Alert::ask(tr9("Decrypted file saved to “%1”.").arg(QFileInfo(destination).fileName()),
					"OK", QString());
			} else {
				Alert::ask(tr9("The file could not be decrypted. %1").arg(problem), "OK", QString());
			}
		});
		password.fill(QChar('\0'));
	});
}

void Finder::printDocuments(const QStringList &files, const QString &queue) {
	const QString printer = printerFor(queue);
	if (printer.isEmpty()) {
		return;
	}
	/* Office documents print through LibreOffice, to this printer and
	 * without opening a window (--pt); others open in their program. */
	const QString office = QStandardPaths::findExecutable("libreoffice");
	const auto isOffice = [](const QString &f) {
		const QString type = QMimeDatabase().mimeTypeForFile(f).name();
		return type.startsWith("application/vnd.oasis.opendocument.") || type == "application/msword" ||
			type.startsWith("application/vnd.openxmlformats-officedocument.") ||
			type.startsWith("application/vnd.ms-") || type == "application/rtf" || type == "text/rtf";
	};
	QStringList printable, viaOffice, others;
	for (const QString &f : files) {
		(canPrintDirectly(f) ? printable : !office.isEmpty() && isOffice(f) ? viaOffice : others) << f;
	}
	QString error;
	if (!printable.isEmpty() && printFiles(printer, printable, &error).size() < printable.size()) {
		printProblem(tr9("Not everything could be printed. %1").arg(error));
	}
	for (const QString &f : viaOffice) {
		if (!QProcess::startDetached(office, { "--headless", "--pt", printer, f })) {
			printProblem(QString::fromUtf8("“%1” couldn't be printed with LibreOffice.").arg(QFileInfo(f).fileName()));
		}
	}
	QStringList failedToOpen;
	for (const QString &file : others) {
		if (!appOpenFile(file)) {
			failedToOpen << QFileInfo(file).fileName();
		}
	}
	if (!others.isEmpty() && failedToOpen.isEmpty()) {
		Alert::ask(others.size() == 1
			? tr9("“%1” is open in its application. Choose Print there to print it.")
				.arg(QFileInfo(others.first()).fileName())
			: tr9("%1 documents are open in their applications. Choose Print in each application to print them.")
				.arg(others.size()), "OK", QString());
	} else if (!failedToOpen.isEmpty()) {
		Alert::ask(tr9("Some documents could not be opened in their applications: %1.%2")
			.arg(failedToOpen.join(", "),
				others.size() > failedToOpen.size()
					? tr9(" The others were opened; choose Print in their applications.") : QString()),
			"OK", QString());
	}
}

void Finder::openPrintQueue(const QString &queue) {
	if (!platinumStartApplication(siblingProgram("zacos9-printqueue"), queue.isEmpty() ? QStringList()
			: QStringList{ queue })) {
		Alert::ask(tr9("The print queue couldn't be opened."), "OK", QString());
	}
}

void Finder::launchClassic(const QStringList &disks, const QString &openPath) {
	QStringList args;
	for (const QString &d : disks) {
		args << "--disk" << d;
	}
	if (!openPath.isEmpty()) {
		args << "--open" << openPath;
	}
	const uint32_t cookie = platinumBeginLaunch();
	auto *check = new QProcess(QCoreApplication::instance());
	auto *timeout = new QTimer(check);
	timeout->setSingleShot(true);
	QObject::connect(timeout, &QTimer::timeout, check, [check] {
		check->setProperty("launchTimedOut", true);
		check->kill();
	});
	QObject::connect(check, &QProcess::errorOccurred, check, [check, cookie](QProcess::ProcessError error) {
		if (error == QProcess::FailedToStart) {
			platinumCancelLaunch(cookie);
			Alert::ask(tr9("Old Dog could not be started: %1").arg(check->errorString()), "OK", QString());
			check->deleteLater();
		}
	});
	QObject::connect(check, &QProcess::finished, check,
		[check, timeout, args, cookie](int code, QProcess::ExitStatus status) {
			timeout->stop();
			platinumCancelLaunch(cookie);
			if (status != QProcess::NormalExit || code != 0) {
				QString why = QString::fromUtf8(check->readAllStandardError()).trimmed();
				if (why.isEmpty()) {
					why = check->property("launchTimedOut").toBool()
						? tr9("Old Dog's startup check timed out.") : tr9("Old Dog could not be started.");
				}
				Alert::ask(why, "OK", QString());
			} else if (!platinumStartApplication(classicLauncher(), args)) {
				Alert::ask(tr9("Old Dog could not be started."), "OK", QString());
			}
			check->deleteLater();
		});
	check->start(classicLauncher(), QStringList{ "--check" } + args);
	/* Checking the Classic folder on a cold cache under load can take
	 * longer than the old 15 seconds. */
	timeout->start(30000);
}

void Finder::launchExecutor(const QString &openPath, const QStringList &documents) {
	QStringList args = { "--open", openPath };
	for (const QString &document : documents) {
		args << "--document" << document;
	}
	const uint32_t cookie = platinumBeginLaunch();
	auto *check = new QProcess(QCoreApplication::instance());
	auto *timeout = new QTimer(check);
	timeout->setSingleShot(true);
	QObject::connect(timeout, &QTimer::timeout, check, [check] {
		check->setProperty("launchTimedOut", true);
		check->kill();
	});
	QObject::connect(check, &QProcess::errorOccurred, check,
		[this, check, cookie, openPath](QProcess::ProcessError error) {
			if (error == QProcess::FailedToStart) {
				platinumCancelLaunch(cookie);
				check->deleteLater();
				/* No Executor installed: classic behaviour is Old Dog. */
				launchClassic({}, openPath);
			}
		});
	QObject::connect(check, &QProcess::finished, check,
		[this, check, timeout, args, cookie, openPath](int code, QProcess::ExitStatus status) {
			timeout->stop();
			platinumCancelLaunch(cookie);
			if (status != QProcess::NormalExit || code != 0) {
				QString why = QString::fromUtf8(check->readAllStandardError()).trimmed();
				if (why.contains("isn't installed")) {
					/* Executor missing: Old Dog still runs the program. */
					launchClassic({}, openPath);
				} else {
					if (why.isEmpty()) {
						why = check->property("launchTimedOut").toBool()
							? "Executor 2000's startup check timed out." : "Executor 2000 could not be started.";
					}
					Alert::ask(why, "OK", QString());
				}
			} else if (!platinumStartApplication(executorLauncher(), args)) {
				Alert::ask(tr9("Executor 2000 could not be started."), "OK", QString());
			}
			check->deleteLater();
		});
	check->start(executorLauncher(), QStringList{ "--check" } + args);
	timeout->start(15000);
}

static bool isSpecial(const Item *item) {
	/* Virtual items stand for the Finder's own structure or for
	 * applications dpkg owns: duplicating or aliasing them would mean
	 * copying package files about, so the Finder leaves them alone. */
	return item->isVirtual || item->kind == PL_ICON_DISK ||
		item->kind == PL_ICON_TRASH_EMPTY || item->kind == PL_ICON_TRASH_FULL;
}

/* "Report copy" next to "Report" (Mac OS 8 naming). */
void Finder::duplicate() {
	FinderView *v = front();
	QStringList paths;
	for (Item *item : v->selectedItems()) {
		if (!isSpecial(item)) {
			paths << item->path;
		}
	}
	if (paths.isEmpty()) {
		return;
	}
	const QString folder = QFileInfo(paths.first()).absolutePath();
	for (const QString &d : transferItems(paths, folder, true)) {
		folderChanged(d);
	}
}

/* Labels live in an extended attribute on the item itself (an alias's
 * own, not its original's). The disk and Trash can't be labelled. */
void Finder::setLabel(int label) {
	if (label < 0 || label >= PL_LABEL_COUNT) {
		return;
	}
	QSet<QString> folders;
	for (Item *item : front()->selectedItems()) {
		if (item->isVirtual) {
			/* Kept as metadata, so it survives package upgrades. */
			if (!vfsSetLabel(item->path, label)) {
				Alert::ask(tr9("Labels aren't available for this read-only system resource."),
					"OK", QString());
			}
			continue;
		}
		if (isSpecial(item)) {
			continue;
		}
		if (writeLabel(item->path, label)) {
			folders.insert(QFileInfo(item->path).absolutePath());
		}
	}
	for (const QString &folder : folders) {
		folderChanged(folder);
	}
}

/* An alias is a symbolic link named "<name> alias"; its name shows in
 * italics. */
void Finder::makeAlias() {
	FinderView *v = front();
	if (!v) {
		return;
	}
	const QString desktopDir = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
	/* A read-only virtual folder keeps user aliases in a real overlay;
	 * make the alias there, so it appears in the folder itself. */
	const QString inPlace = vfsAliasDirectory(v->folderPath());
	QString lastName;
	QString folder;
	bool inView = false;
	for (Item *item : v->selectedItems()) {
		if (item->kind == PL_ICON_TRASH_EMPTY || item->kind == PL_ICON_TRASH_FULL) {
			continue;
		}
		if (item->isVirtual) {
			/* An application's links to its desktop file; a folder
			 * standing for a real one, to that folder; the Finder's own
			 * items (Applications, the System Folder, a control panel)
			 * name their virtual path. Where the folder can't hold the
			 * alias itself, it goes on the desktop, as the Mac did when
			 * it couldn't write one beside its original. */
			const VNode *node = vfsNode(item->path);
			const QString target = node && node->actionId.isEmpty()
				? vfsRealCounterpart(item->path) : QString();
			const QString destination = inPlace.isEmpty() ? desktopDir : inPlace;
			QString name;
			QDir().mkpath(destination);
			if (!target.isEmpty()) {
				name = createAlias(target, destination, item->name);
			} else if (node) {
				name = createVirtualAlias(item->path, destination, item->name);
			}
			if (!name.isEmpty()) {
				lastName = name;
				inView = !inPlace.isEmpty();
				if (!inView) {
					folder = desktopDir;
				}
			}
			continue;
		}
		QFileInfo info(item->path);
		folder = item->kind == PL_ICON_DISK ? v->folderPath() : info.absolutePath();
		const QString name = createAlias(item->path, folder,
			item->kind == PL_ICON_DISK ? item->name : info.fileName());
		if (!name.isEmpty()) {
			lastName = name;
			inView = !inPlace.isEmpty() && QDir(folder) == QDir(inPlace);
		}
	}
	if (!lastName.isEmpty()) {
		if (inView) {
			vfsAliasesChanged();
		} else {
			folderChanged(folder);
		}
		v->selectByName(lastName);
		notifyState();
	}
}

void Finder::ejectVolume(QString path, QString name, bool network) {
	if (!network) {
		for (const LocalVolume &volume : localVolumes()) {
			if (volume.path == path) {
				if (!localVolumeEject(volume)) {
					Alert::ask(tr9("The disk \"%1\" could not be unmounted. "
						"It may no longer be mounted.").arg(name), "OK", QString());
				}
				return;
			}
		}
	} else {
		for (const NetVolume &volume : netVolumes()) {
			if (volume.path == path) {
				QString error;
				if (!netVolumeEject(volume, &error)) {
					Alert::ask(error, "OK", QString());
				} else if (m_desktop) {
					m_desktop->networkDisconnected(path);
				}
				return;
			}
		}
	}
	Alert::ask(tr9("The disk \"%1\" is no longer mounted.").arg(name), "OK", QString());
}

void Finder::showContextMenu(FinderView *view, Item *hit) {
	setFront(view);
	const char *kind = !hit ? (view == m_desktop ? "desktop" : "window")
		: hit->kind == PL_ICON_TRASH_EMPTY || hit->kind == PL_ICON_TRASH_FULL ? "trash"
		: hit->isLocalVolume || hit->isNetworkVolume || hit->kind == PL_ICON_DISK ? "disk"
		: "icon";
	notifyState(); /* the menu's items follow this state, sent first */
	sendContextExtras(view, hit, kind);
	for (auto &c : m_clients) {
		if (c) {
			c->write(QByteArray("context ") + kind + "\n");
		}
	}
}

/* Before a contextual menu: the Folder Tricks for what was clicked
 * ("tricks <can attach>", then TAB "+name" for each attached and TAB
 * "*name" for each in the Folder Tricks folder) and the Contextual Menu
 * Items' commands that apply ("commands", then TAB "name" each). */
void Finder::sendContextExtras(FinderView *view, Item *hit, const char *kind) {
	const auto real = [](const QString &path) {
		return vfsIsVirtual(path) ? vfsRealCounterpart(path) : path;
	};
	m_contextPaths.clear();
	m_trickFolder.clear();
	if (!hit) {
		/* A window's background or the desktop: its folder. */
		const QString folder = real(view->folderPath());
		if (!folder.isEmpty() && QFileInfo(folder).isDir()) {
			m_contextPaths << folder;
			m_trickFolder = folder;
		}
	} else if (strcmp(kind, "icon") == 0 || strcmp(kind, "disk") == 0) {
		for (Item *item : view->selectedItems()) {
			const QString path = real(item->path);
			if (path.isEmpty()) {
				m_contextPaths.clear(); /* a command has to apply to them all */
				break;
			}
			m_contextPaths << path;
		}
		if (strcmp(kind, "icon") == 0 && m_contextPaths.size() == 1 &&
				QFileInfo(m_contextPaths.first()).isDir()) {
			m_trickFolder = m_contextPaths.first();
		}
	}
	m_contextCommands = contextCommands(contextItemsDir(), m_contextPaths);

	FolderTricks &tricks = FolderTricks::instance();
	QString line = m_trickFolder.isEmpty() ? "tricks 0" : "tricks 1";
	if (!m_trickFolder.isEmpty()) {
		for (const QString &name : tricks.attached(m_trickFolder)) {
			line += "\t+" + name;
		}
		for (const QString &name : tricks.available()) {
			line += "\t*" + name;
		}
	}
	QString commands = "commands";
	for (const ContextCommand &command : m_contextCommands) {
		commands += "\t" + command.name;
	}
	for (auto &c : m_clients) {
		if (c) {
			c->write((line + "\n" + commands + "\n").toUtf8());
		}
	}
}

void Finder::showPathMenu(FolderWindow *window, bool option) {
	setFront(window);
	m_pathMenu.from = window;
	m_pathMenu.folders = folderChain(window->folderPath());
	m_pathMenu.option = option;
	QStringList names;
	for (const QString &folder : m_pathMenu.folders) {
		names << folderTitle(folder).replace('\t', ' ').replace('\n', ' ');
	}
	for (auto &c : m_clients) {
		if (c) {
			c->write(("pathmenu " + names.join('\t') + "\n").toUtf8());
		}
	}
}

void Finder::openFolder(const QString &path) {
	const QString real = vfsIsVirtual(path) ? vfsOpensAs(path) : QString();
	FolderWindow::open(real.isEmpty() ? path : real);
}

void Finder::openEnclosing(bool closeThis) {
	FinderView *v = front();
	if (!v || v == m_desktop) {
		return;
	}
	const QString parent = enclosingFolder(v->folderPath());
	if (parent.isEmpty()) {
		pl_sound_event("alert");
		return;
	}
	QWidget *was = v->widget();
	openFolder(parent);
	if (closeThis && was) {
		was->close();
	}
}

void Finder::addToFavorites() {
	FinderView *v = front();
	if (!v) {
		return;
	}
	const QString favorites = favoritesPath();
	QDir().mkpath(favorites);
	for (Item *item : v->selectedItems()) {
		if (item->kind == PL_ICON_TRASH_EMPTY || item->kind == PL_ICON_TRASH_FULL) {
			continue;
		}
		/* The Macintosh view's folders and applications through what they
		 * stand for; an alias, through its original. */
		QString target = item->path;
		if (item->isVirtual) {
			const VNode *node = vfsNode(item->path);
			target = node && node->actionId.isEmpty() ? vfsRealCounterpart(item->path) : QString();
		} else if (item->isAlias) {
			target = QFileInfo(item->path).symLinkTarget();
		}
		if (target.isEmpty()) {
			Alert::ask(tr9("“%1” can't be added to Favorites.").arg(item->visibleName()), "OK", QString());
			continue;
		}
		createAlias(target, favorites, item->visibleName(), QString());
	}
	folderChanged(favorites);
}

void Finder::indexSelection() {
	QStringList folders;
	for (Item *item : front() ? front()->selectedItems() : std::vector<Item *>{}) {
		const QString path = item->isVirtual ? vfsRealCounterpart(item->path) : item->path;
		if (!path.isEmpty() && QFileInfo(path).isDir()) {
			folders << path;
		}
	}
	if (folders.isEmpty() && front() && !vfsIsVirtual(front()->folderPath()) &&
			QFileInfo(front()->folderPath()).isDir()) {
		folders << front()->folderPath();
	}
	if (folders.isEmpty()) {
		Alert::ask(tr9("Select a folder or disk to index."), "OK", QString());
		return;
	}
	auto left = std::make_shared<int>(folders.size());
	auto errors = std::make_shared<QStringList>();
	for (const QString &folder : folders) {
		indexAddFolder(folder, [left, errors, folders](const QString &error) {
			if (!error.isEmpty()) {
				*errors << error;
			}
			if (--*left == 0) {
				Alert::ask(errors->isEmpty()
					? (folders.size() == 1
						? tr9("“%1” will be indexed in the background. Find can search its contents "
							"once that's done.").arg(displayName(folders.first()))
						: tr9("The %1 folders will be indexed in the background. Find can search their contents "
							"once that's done.").arg(folders.size()))
					: errors->first(), "OK", QString());
			}
		});
	}
}

void Finder::openPath(const QString &path) {
	const QFileInfo info(path);
	if (!info.exists() && !info.isSymLink()) {
		Alert::ask(tr9("“%1” could not be found.").arg(info.fileName()), "OK", QString());
		return;
	}
	auto item = makeItem(info);
	if (item) {
		openItem(item.get());
	}
}

void Finder::ejectSelection() {
	struct Disk {
		QString path, name;
		bool network;
	};
	QList<Disk> disks;
	for (const Item *item : front() ? front()->selectedItems() : std::vector<Item *>{}) {
		if (item->isLocalVolume || item->isNetworkVolume) {
			disks.append({ item->path, item->name, item->isNetworkVolume });
		}
	}
	if (disks.isEmpty()) {
		Alert::ask(tr9("Select a disk on the desktop to eject."), "OK", QString());
		return;
	}
	for (const Disk &disk : disks) {
		ejectVolume(disk.path, disk.name, disk.network);
	}
}

void Finder::logOut() {
	if (!Alert::ask(tr9("Are you sure you want to quit all programs and log out now?"), tr9("Log Out"))) {
		return;
	}
	/* The menu bar sees every program's windows: it asks them to close
	 * (each can still ask to save) and ends the session once they have. */
	for (auto &c : m_clients) {
		if (c) {
			c->write("logout\n");
		}
	}
}

void Finder::unmountSelection(bool network) {
	const auto items = front() ? front()->selectedItems() : std::vector<Item *>{};
	if (items.size() != 1 || (network ? !items[0]->isNetworkVolume : !items[0]->isLocalVolume)) {
		Alert::ask(network ? tr9("Select one network disk on the desktop to disconnect.") :
			tr9("Select one mounted disk on the desktop to unmount."), "OK", QString());
		return;
	}
	ejectVolume(items[0]->path, items[0]->name, network);
}

/* Put Away: Trash items go back where they came from (freedesktop
 * trashinfo "Path="). */
void Finder::putAway() {
	const QString trash = trashFilesPath();
	const QString info = QFileInfo(trash).absolutePath() + "/info";
	QStringList changed;
	bool restoredApplication = false;
	struct Selected {
		QString path, name;
		bool local, network;
	};
	QList<Selected> selected;
	for (const Item *item : front()->selectedItems()) {
		selected.append({ item->path, item->name, item->isLocalVolume, item->isNetworkVolume });
	}
	for (const auto &item : selected) {
		if (item.local || item.network) {
			ejectVolume(item.path, item.name, item.network);
			continue;
		}
		if (QFileInfo(item.path).absolutePath() != QDir(trash).absolutePath()) {
			continue; /* only things in the Trash can be put away */
		}
		if (appTrashMarker(item.path)) {
			QString error;
			if (!appTrashRestore(item.path, &error)) {
				Alert::ask(error, "OK", QString());
			}
			restoredApplication = true;
			continue;
		}
		QFile f(info + "/" + item.name + ".trashinfo");
		if (!f.open(QIODevice::ReadOnly)) {
			continue;
		}
		QString original;
		for (const QByteArray &line : f.readAll().split('\n')) {
			if (line.startsWith("Path=")) {
				original = QUrl::fromPercentEncoding(line.mid(5).trimmed());
			}
		}
		f.close();
		if (original.isEmpty() || QFileInfo::exists(original) ||
				!QDir().mkpath(QFileInfo(original).absolutePath())) {
			continue;
		}
		if (QDir().rename(item.path, original)) {
			QFile::remove(f.fileName());
			changed << QFileInfo(original).absolutePath();
		}
	}
	changed.removeDuplicates();
	if (restoredApplication) {
		vfsRefresh();
	}
	for (const QString &d : changed) {
		folderChanged(d);
	}
	folderChanged(trash);
}

/* Resolves an alias, reconnecting by identity; on failure explains and offers
 * to choose a new original. An empty result means nothing to open. */
static QFileInfo resolveAliasChoice(const QString &aliasPath, const AliasResolution &r) {
	const QString name = QFileInfo(aliasPath).fileName();
	if (!r.error.isEmpty()) {
		Alert::ask(r.error, "OK", QString());
	}
	if (r.state == AliasState::Ok || r.state == AliasState::Reconnected) {
		return QFileInfo(r.target);
	}
	if (r.state == AliasState::Changed) {
		if (Alert::ask(tr9("The original for “%1” has been replaced by a different item. "
				"Use the new item?").arg(name), tr9("Use New Item"), "Cancel")) {
			QString error;
			if (aliasReconnect(aliasPath, r.target, &error)) {
				return QFileInfo(r.target);
			}
			Alert::ask(error, "OK", QString());
		}
		return QFileInfo();
	}
	const Alert::Choice choice = Alert::choose(aliasProblemText(r.state) +
		tr9(" Choose a new original for “%1”?").arg(name), tr9("Choose File…"), tr9("Cancel"), tr9("Choose Folder…"));
	if (choice == Alert::Cancel) {
		return QFileInfo();
	}
	const QString chosen = choice == Alert::Other ?
		QFileDialog::getExistingDirectory(nullptr, tr9("Fix Alias"), QFileInfo(aliasPath).absolutePath()) :
		QFileDialog::getOpenFileName(nullptr, tr9("Fix Alias"), QFileInfo(aliasPath).absolutePath());
	QString error;
	if (!chosen.isEmpty()) {
		if (aliasReconnect(aliasPath, chosen, &error)) {
			return QFileInfo(chosen);
		}
		Alert::ask(error, "OK", QString());
	}
	return QFileInfo();
}

static void resolveAliasForUser(const QString &aliasPath,
		std::function<void(const QFileInfo &)> done) {
	auto *worker = QThread::create([aliasPath, done = std::move(done)]() mutable {
		const AliasResolution result = aliasResolve(aliasPath);
		QCoreApplication *app = QCoreApplication::instance();
		if (!app) {
			return;
		}
		QMetaObject::invokeMethod(app, [aliasPath, result, done = std::move(done)]() mutable {
			done(resolveAliasChoice(aliasPath, result));
		}, Qt::QueuedConnection);
	});
	QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
	worker->start();
}

/* Show Original: the folder holding an alias's target, with it selected. */
void Finder::showOriginal() {
	for (Item *item : front()->selectedItems()) {
		if (!item->isAlias) {
			continue;
		}
		const QString path = item->path;
		/* The Finder's own item: reveal the node in the folder holding
		 * it, rather than looking for a file. */
		QString virtualTarget;
		if (aliasVirtualTarget(path, &virtualTarget)) {
			const VNode *node = vfsNode(virtualTarget);
			if (node) {
				FolderWindow *w = FolderWindow::open(vfsPathFor(node->parentId()));
				w->selectByName(node->name);
				Finder::instance().notifyState();
			}
			return;
		}
		resolveAliasForUser(path, [](const QFileInfo &target) {
			if (target.filePath().isEmpty()) {
				return;
			}
			FolderWindow *w = FolderWindow::open(target.absolutePath());
			w->selectByName(target.fileName());
			Finder::instance().notifyState();
		});
		return;
	}
}

/* Info on each selected item, or on the front window's folder; `sharing`
 * shows Sharing rather than General Information. */
void Finder::getInfo(bool sharing) {
	FinderView *v = front();
	std::vector<Item *> items = v->selectedItems();
	const int view = sharing ? InfoWindow::Sharing : InfoWindow::General;
	if (items.empty() && v != m_desktop) {
		if (vfsIsVirtual(v->folderPath())) {
			const QString path = v->folderPath();
			QStringList metadata;
			ResourceDetails details;
			vfsResourceDetails(path, &metadata, &details.kind, &details.location,
				&details.sources, &details.access);
			details.name = vfsShownName(path);
			details.metadata = metadata;
			InfoWindow::openVirtual(path, PL_ICON_FOLDER, details.name, details);
		} else {
			InfoWindow::open(v->folderPath(), PL_ICON_FOLDER, displayName(v->folderPath()), view);
		}
	}
	for (Item *item : items) {
		if (item->isVirtual) {
			/* Get Info reads a file. Show the one the item stands for:
			 * a folder's real directory, or an application's desktop
			 * entry. Curated items have no single file, so they carry
			 * their own virtual details. */
			const QString real = vfsRealCounterpart(item->path);
			const VNode *node = vfsNode(item->path);
			const bool app = node && node->kind == VKind::Launcher &&
				node->actionId.isEmpty() && !node->appId.isEmpty();
			if (!real.isEmpty() && !app) {
				InfoWindow::open(real, item->kind, item->visibleName(), view);
			} else {
				QStringList metadata;
				ResourceDetails details;
				vfsResourceDetails(item->path, &metadata, &details.kind, &details.location,
					&details.sources, &details.access);
				details.name = item->visibleName();
				details.metadata = metadata;
				/* An application's icon is its desktop entry's, even
				 * though the window shows the virtual item's details. */
				InfoWindow::openVirtual(item->path, item->kind, item->visibleName(), details,
					app ? real : QString());
			}
			continue;
		}
		const QString mac = vfsZacosVolumeRoot(item->path);
		if (!mac.isEmpty()) {
			QStringList metadata;
			ResourceDetails details;
			vfsResourceDetails(mac, &metadata, &details.kind, &details.location,
				&details.sources, &details.access);
			details.name = item->name;
			details.metadata = metadata;
			InfoWindow::openVirtual(mac, item->kind, item->name, details);
			continue;
		}
		InfoWindow::open(item->path, item->kind, item->visibleName(), view);
	}
}

void Finder::closeWindow() {
	FinderView *v = front();
	if (v && v != m_desktop) {
		v->widget()->close();
	}
}

void Finder::moveSelectionToTrash() {
	FinderView *v = front();
	QStringList changed;
	QStringList paths;
	for (Item *item : v->selectedItems()) {
		if (item->kind != PL_ICON_DISK && item->kind != PL_ICON_TRASH_EMPTY &&
				item->kind != PL_ICON_TRASH_FULL) {
			paths << item->path;
		}
	}
	QStringList startupIds;
	QStringList fontFiles;
	for (const QString &path : paths) {
		const QString fontFile = vfsFontFile(path);
		if (!fontFile.isEmpty()) {
			fontFiles << fontFile;
			continue;
		}
		const QString startupId = vfsStartupItemId(path);
		if (!startupId.isEmpty()) {
			startupIds << startupId;
			continue;
		}
		if (vfsIsAppFolder(path)) {
			const QString id = vfsNode(path)->appId;
			QString error;
			if (appTrashQueue(id, &error)) {
				changed << trashFilesPath();
				vfsRefresh();
			} else {
				Alert::ask(error, "OK", QString());
			}
			continue;
		}
		/* A folder the user made on the startup disk: gone if empty. */
		if (vfsIsUserFolder(path)) {
			if (!vfsDeleteUserFolder(path)) {
				Alert::ask(QStringLiteral("“%1” isn't empty. Move what's inside it to the "
					"Trash first.").arg(displayName(path)), "OK", QString());
			}
			continue;
		}
		/* The disk and the Trash itself can't go in the Trash, and
		 * neither can anything else in the Macintosh view: there is no
		 * file to move. */
		if (vfsIsVirtual(path) || path == trashFilesPath() ||
				QDir(path).isRoot()) {
			continue;
		}
		if (QFile::moveToTrash(path)) {
			changed << QFileInfo(path).absolutePath();
		}
	}
	if (!startupIds.isEmpty()) {
		removeFromStartupItems(startupIds);
	}
	if (!fontFiles.isEmpty()) {
		trashFontFiles(fontFiles);
	}
	changed.removeDuplicates();
	for (const QString &folder : changed) {
		folderChanged(folder);
	}
	if (!changed.isEmpty()) {
		pl_sound_event("trash-move");
	}
	folderChanged(trashFilesPath());
}

/* Locked as the Mac meant it (Find's "is locked"): it can't be changed.
 * Removing an alias doesn't touch its original, so links never are. */
static bool trashLocked(const QFileInfo &info) {
	return !info.isSymLink() && !info.isWritable();
}

/* Removes what isn't locked under `path`: true if all of it went. A
 * locked folder keeps all it holds (its entries can't be removed). */
static bool removeUnlocked(const QString &path) {
	const QFileInfo info(path);
	if (trashLocked(info)) {
		return false;
	}
	if (info.isSymLink() || !info.isDir()) {
		return QFile::remove(path);
	}
	bool all = true;
	for (const QFileInfo &child : QDir(path).entryInfoList(
			QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
		all = removeUnlocked(child.absoluteFilePath()) && all;
	}
	return all && QDir().rmdir(path);
}

/* Option-Empty Trash: locked items are unlocked (they're ours) and go too. */
static bool removeForced(const QString &path) {
	const QFileInfo info(path);
	if (info.isSymLink() || !info.isDir()) {
		return QFile::remove(path);
	}
	QFile::setPermissions(path, info.permissions() | QFileDevice::ReadOwner |
		QFileDevice::WriteOwner | QFileDevice::ExeOwner);
	bool all = true;
	for (const QFileInfo &child : QDir(path).entryInfoList(
			QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
		all = removeForced(child.absoluteFilePath()) && all;
	}
	return all && QDir().rmdir(path);
}

void Finder::emptyTrash(bool option) {
	static bool emptying = false;
	if (emptying) {
		return;
	}
	QScopedValueRollback<bool> guard(emptying, true);
	const QString files = trashFilesPath();
	QString queueError;
	const auto applications = appTrashEntries(&queueError);
	if (!queueError.isEmpty()) {
		Alert::ask(queueError, "OK", QString());
		return;
	}
	int count = 0, locked = 0;
	qint64 bytes = 0;
	QDirIterator it(files, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
		QDir::System, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		it.next();
		count++;
		locked += trashLocked(it.fileInfo()) ? 1 : 0;
		bytes += it.fileInfo().isFile() ? it.fileInfo().size() : 0;
	}
	if (count == 0) {
		return;
	}
	/* The Mac asks first. */
	QString message = count == 1
		? tr9("The Trash contains 1 item, which uses %1 of disk space. Are you sure you "
			"want to permanently remove it?").arg(finderSize(bytes))
		: tr9("The Trash contains %1 items, which use %2 of disk space. Are you sure you "
			"want to permanently remove them?").arg(count).arg(finderSize(bytes));
	if (!applications.empty()) {
		QStringList names;
		for (const auto &entry : applications) {
			names << entry.name + " (" + entry.origin + ")";
		}
		message += tr9("\n\nThis will uninstall: %1. Personal application data is kept. "
			"Debian removal may also remove dependent packages.").arg(names.join(", "));
	}
	/* Locked items stay, and the Mac says so even without the warning. */
	const bool keepLocked = locked > 0 && !option;
	if (keepLocked) {
		message += locked == 1
			? tr9("\n\n1 locked item will stay in the Trash. To remove it too, "
				"hold down Option while you choose Empty Trash.")
			: tr9("\n\n%1 locked items will stay in the Trash. To remove them too, "
				"hold down Option while you choose Empty Trash.").arg(locked);
	}
	/* Without the warning (the Trash's Get Info), or with Option, it
	 * empties at once; uninstalling applications still asks. */
	if (((trashWarns() && !option) || keepLocked || !applications.empty()) &&
			!Alert::ask(message)) {
		return;
	}
	if (!applications.empty()) {
		QProgressDialog progress(tr9("Uninstalling applications..."), QString(), 0, 0);
		progress.setWindowTitle(tr9("Uninstalling Applications"));
		progress.setWindowModality(Qt::ApplicationModal);
		progress.setMinimumDuration(0);
		progress.setCancelButton(nullptr);
		progress.show();
		platinumSetFrameStyle(&progress, FrameStyle::MovableModal);
		quint64 completed = 0;
		QStringList returned;
		for (const auto &entry : applications) {
			progress.setLabelText(QString(tr9("Uninstalling %1 (%2 of %3). Personal data is kept."))
				.arg(entry.name).arg(completed + 1).arg(applications.size()));
			QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
			appRefresh();
			const AppEntry *app = appById(entry.id);
			bool ok = true;
			QString error;
			/* Nothing to uninstall safely: it goes back to Applications
			 * rather than keep the rest of the Trash from emptying. */
			QString why;
			if (app && (app->systemUtility || !app->userInstalled)) {
				why = "it is now a system utility or an automatically installed dependency";
			} else if (app && app->origin != entry.origin) {
				why = "its install source has changed";
			}
			if (!why.isEmpty()) {
				if (!appTrashRestore(entry.path, &error)) {
					progress.hide();
					Alert::ask(error, "OK", QString());
					vfsRefresh();
					folderChanged(files);
					return;
				}
				returned << QStringLiteral("“%1” was not uninstalled because %2. It is back in "
					"Applications.").arg(entry.name, why);
				++completed;
				vfsRefresh();
				continue;
			}
			const QString source = entry.origin.section(':', 0, 0);
			const QString id = entry.origin.section(':', 1);
			bool installed = source == "flatpak" ? flatpakInstalled(id, &ok, &error)
				: packagesInstalled({ id }, &ok, &error);
			if (ok && installed) {
				if (source == "flatpak") {
					runFlatpak({ "uninstall", "--noninteractive", "--", id }, &ok, &error);
				} else {
					runAppstoreHelper({ "remove", id }, &ok, &error);
				}
				if (ok) {
					installed = source == "flatpak" ? flatpakInstalled(id, &ok, &error)
						: packagesInstalled({ id }, &ok, &error);
					if (ok && installed) {
						ok = false;
						error = tr9("The uninstall command finished, but the application is still installed: %1")
							.arg(entry.name);
					}
				}
			}
			if (ok) {
				ok = appTrashRemove(entry.path, &error);
			}
			if (!ok) {
				progress.hide();
				qWarning().noquote() << error;
				Alert::ask(error + tr9("\nThe application remains queued in Trash; Put Away cancels removal."),
					"OK", QString());
				vfsRefresh();
				folderChanged(files);
				return;
			}
			++completed;
			vfsRefresh();
		}
		progress.hide();
		if (!returned.isEmpty()) {
			Alert::ask(returned.join("\n\n"), "OK", QString());
		}
	}
	if (!appTrashEntries(&queueError).empty() || !queueError.isEmpty()) {
		Alert::ask(queueError.isEmpty() ? "New applications were queued while emptying Trash. "
			"Empty Trash again to confirm their removal." : queueError, "OK", QString());
		folderChanged(files);
		return;
	}
	/* Each item, and its record for Put Away once it's all gone. */
	const QString info = QFileInfo(files).absolutePath() + "/info";
	bool all = true;
	for (const QFileInfo &entry : QDir(files).entryInfoList(
			QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
		const QString path = entry.absoluteFilePath();
		if (option ? removeForced(path) : removeUnlocked(path)) {
			QFile::remove(info + "/" + entry.fileName() + ".trashinfo");
		} else {
			all = false;
		}
	}
	if (all) {
		QDir(info).removeRecursively();
	} else if (!keepLocked) {
		Alert::ask(tr9("The Trash could not be completely emptied."), "OK", QString());
		folderChanged(files);
		return;
	}
	QDir().mkpath(files);
	pl_sound_event("trash-empty");
	folderChanged(files);
}

void Finder::folderChanged(const QString &folder) {
	const QString abs = QDir(folder).absolutePath();
	refreshUserFontCache(abs);
	FolderWindow::reloadAll(abs);
	FoundWindow::reloadAll();
	if (m_desktop) {
		m_desktop->folderChanged(abs);
	}
	notifyState();
}
