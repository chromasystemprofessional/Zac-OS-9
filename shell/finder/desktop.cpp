#include "desktop.h"
#include "desktopprinter.h"

#include "clippings.h"
#include "thumbnails.h"
#include "fileassoc.h"
#include "customthemes.h"

#include "vfs.h"

#include <LayerShellQt/window.h>
#include <QApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QFile>
#include <QGuiApplication>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QToolTip>
#include <QWindow>

#include <QHash>

#include "fileops.h"
#include "alert.h"
#include "tr.h"
#include "folderwindow.h"
#include "menudraw.h"
#include "localvolumes.h"
#include "fontdisc.h"
#include "netvolumes.h"
#include "patterns.h"
#include "custompatterns.h"
#include "platinumshell.h"
#include "programs.h"
#include "settings.h"
#include <algorithm>

/* How often the desktop checks what's mounted from the Network Browser:
 * nothing posts an event when a terminal runs fusermount3 -u or gio
 * mount -u by hand, so this is a poll, the same trade FileSharingPanel
 * already makes for who's connected (there, every 5 s). */
static constexpr int NET_VOLUMES_POLL_MS = 3000;

/* Desktop icon placement (not in the HIG; TODO: measure). */
static constexpr int ICON_MARGIN_RIGHT = 24;
static constexpr int ICON_MARGIN_TOP = 14;    /* below the menu bar */
static constexpr int ICON_MARGIN_BOTTOM = 32;
/* The icon grid: Preferences' Wide (as it always was) or Tight. */
static int cellW() {
	return tightGrid() ? 64 : 80;
}
/* Rows grow by however much the tallest name needs beyond one line. */
int Desktop::cellH() const {
	int extra = 0;
	std::vector<Item *> items = fixedItems();
	for (const auto &item : m_files) {
		items.push_back(item.get());
	}
	for (Item *item : items) {
		item->labelText();
		extra = std::max(extra, item->labelBoxHeight(item->label, 13) - 13);
	}
	return (tightGrid() ? 56 : 64) + extra;
}

/* The desktop pattern is chosen by id in ~/.config/zacos9/desktop.conf
 * ("pattern=ocean-ripple"); the Appearance control panel will write it.
 * Changes apply at once. */
static QString settingsDir() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/zacos9";
}

void Desktop::loadPattern() {
	QSettings settings(settingsDir() + "/desktop.conf", QSettings::IniFormat);
	const QByteArray id = settings.value("pattern").toString().toUtf8();
	const int pattern = desktopPatternFind(QString::fromUtf8(id));
	if (pattern != m_pattern) {
		m_pattern = pattern;
	}
	update();
}

Desktop::Desktop() {
	watchThumbnails(this);
	watchFileAssociations(this);
	watchDesktopPatterns(this, [this] { loadPattern(); update(); });
	watchDesktopWallpaper(this, [this] { update(); });
	platinumOnActiveClient(this, [this] { update(); });
	watchCustomThemes(this, [this] { update(); });
	watchDefaultPrinter(this, [this] { update(); });
	setAttribute(Qt::WA_OpaquePaintEvent);
	setMouseTracking(true);
	setAcceptDrops(true);
	m_editor.setEditingChanged([this](bool editing) { setImeEditing(editing); });
	m_renameTimer.setSingleShot(true);
	m_renameTimer.callOnTimeout([this] {
		Item *item = m_renameItem;
		m_renameItem = nullptr;
		beginRename(item);
	});
	m_state = FolderState::load(folderPath());
	/* A place outside the layout it was saved on is no place on any
	 * screen. Versions that followed a wrong screen size wrote such
	 * places; let those icons take free cells again, and remember where
	 * they land once the real size is known. */
	if (m_state.iconsLayout.isValid()) {
		for (auto it = m_state.icons.begin(); it != m_state.icons.end();) {
			const QPoint p = *it;
			if (p.x() < 0 || p.x() > m_state.iconsLayout.width() - PL_ICON_LARGE ||
					p.y() < MBAR_HEIGHT || p.y() > m_state.iconsLayout.height() - PL_ICON_LARGE) {
				it = m_state.icons.erase(it);
			} else {
				++it;
			}
		}
	}
	/* The startup disk shows the Macintosh view of this computer: a
	 * System Folder, Applications and Documents. Debian's own hierarchy
	 * is untouched underneath, and appears as a second disk when the
	 * registry asks for it (see vfs.h). */
	m_disk = std::make_unique<Item>();
	m_disk->stateKey = "::disk";
	m_disk->name = vfsVolumeName();
	m_disk->path = vfsRoot();
	m_disk->kind = PL_ICON_DISK;
	m_disk->isVirtual = true;
	m_disk->isDir = true;
	buildUnixDisk();
	m_vfsToken = vfsOnChange([this] {
		m_disk->name = vfsVolumeName();
		m_disk->resetLabels();
		buildUnixDisk();
		placeIcons();
		update();
	});

	m_trash = std::make_unique<Item>();
	m_trash->stateKey = "::trash";
	m_trash->name = tr9("Trash");
	m_trash->path = trashFilesPath();
	updateTrashIcon();

	QDir().mkpath(settingsDir());
	m_settingsWatcher.addPath(settingsDir());
	QObject::connect(&m_settingsWatcher, &QFileSystemWatcher::directoryChanged, [this] {
		loadPattern();
		QApplication::setDoubleClickInterval(pl_double_click_ms());
		QApplication::setCursorFlashTime(pl_caret_blink_ms());
		/* Preferences: the grid's spacing, the labels. */
		placeIcons();
		FolderWindow::preferencesChanged();
		/* Accent colour and highlight are read at paint time. */
		for (QWidget *w : QApplication::topLevelWidgets()) {
			w->update();
		}
	});
	/* The scale or resolution may have changed (Monitors panel): redraw so
	 * the desktop picture fills the new size instead of the old one. */
	const QString outputsFile = qEnvironmentVariable("XDG_RUNTIME_DIR") + "/zacos9-outputs-" +
		qEnvironmentVariable("WAYLAND_DISPLAY");
	if (QFileInfo::exists(outputsFile)) {
		m_settingsWatcher.addPath(outputsFile);
		QObject::connect(&m_settingsWatcher, &QFileSystemWatcher::fileChanged, [this] {
			placeIcons();
			update();
		});
	}
	loadPattern();

	QDir().mkpath(folderPath());
	m_watcher.addPath(folderPath());
	QDir().mkpath(trashFilesPath());
	m_watcher.addPath(trashFilesPath());
	QObject::connect(&m_watcher, &QFileSystemWatcher::directoryChanged,
		[this](const QString &dir) { Finder::instance().folderChanged(dir); });
	reload();

	refreshNetVolumes();
	m_netVolumesTimer.callOnTimeout([this] { refreshNetVolumes(); });
	m_netVolumesTimer.start(NET_VOLUMES_POLL_MS);

	refreshLocalVolumes();
	localVolumesOnChange([owner = QPointer<Desktop>(this)] {
		if (owner) {
			owner->refreshLocalVolumes();
		}
	});
	localVolumesOnError([](const QString &error) { Alert::ask(error, "OK", QString()); });
	localVolumesOnAutoplayMissing([](const QString &type) {
		QString disc = tr9("disc");
		if (type == QLatin1String("x-content/audio-cdda")) {
			disc = tr9("audio CD");
		} else if (type == QLatin1String("x-content/video-dvd")) {
			disc = tr9("video DVD");
		}
		const bool store = programExists("zacos9-store");
		const QString message = store
			? tr9("No player is installed for this %1. "
				"Install VLC from Software?").arg(disc)
			: tr9("No player is installed for this %1.").arg(disc);
		if (Alert::ask(message, store ? tr9("Open Software") : tr9("OK"),
				store ? tr9("Cancel") : QString())) {
			if (store) {
				platinumStartApplication(siblingProgram("zacos9-store"), {});
			}
		}
	});
	localVolumesMountAll();
}

Desktop::~Desktop() {
	if (m_vfsToken) {
		vfsOffChange(m_vfsToken);
	}
}

/* Debian's filesystem as a disk of its own, for looking at what the
 * Macintosh view leaves out. Off unless the registry turns it on. */
void Desktop::buildUnixDisk() {
	const bool want = vfsUnixVolumeShown();
	if (want == (m_unix != nullptr)) {
		return;
	}
	if (!want) {
		m_unix.reset();
		return;
	}
	m_unix = std::make_unique<Item>();
	m_unix->stateKey = "::unix";
	m_unix->name = displayName("/");
	m_unix->path = "/";
	m_unix->kind = PL_ICON_DISK;
	m_unix->isDir = true;
}

/* What's mounted from the Network Browser, as desktop disk icons. Skips
 * rebuilding (and so repainting, and so flickering a selection) when
 * nothing actually changed since the last poll. */
void Desktop::refreshNetVolumes() {
	const std::vector<NetVolume> found = netVolumes();
	if (found.size() == m_netVolumes.size()) {
		bool same = true;
		for (size_t i = 0; i < found.size() && same; i++) {
			same = m_netVolumes[i]->path == found[i].path;
		}
		if (same) {
			return;
		}
	}
	QSet<QString> selected;
	for (auto &item : m_netVolumes) {
		if (item->selected) {
			selected.insert(item->path);
		}
	}
	std::vector<std::unique_ptr<Item>> fresh;
	for (const NetVolume &v : found) {
		auto item = std::make_unique<Item>();
		item->stateKey = "::net:" + v.path;
		item->name = v.name;
		item->path = v.path;
		item->kind = PL_ICON_DISK;
		item->isDir = true;
		item->isNetworkVolume = true;
		item->selected = selected.contains(v.path);
		fresh.push_back(std::move(item));
	}
	m_pressItem = nullptr;
	clearDropTarget();
	m_netVolumes = std::move(fresh);
	placeIcons();
	update();
}

void Desktop::networkDisconnected(const QString &path) {
	m_pressItem = nullptr;
	clearDropTarget();
	m_netVolumes.erase(std::remove_if(m_netVolumes.begin(), m_netVolumes.end(),
		[&path](const auto &item) { return item->path == path; }), m_netVolumes.end());
	placeIcons();
	update();
	Finder::instance().notifyState();
}

void Desktop::checkFontDiscs(const std::vector<LocalVolume> &found) {
	char autoplay[16];
	if (pl_setting("media-autoplay", autoplay, sizeof(autoplay)) &&
			QByteArray(autoplay) == "false") {
		m_fontDiscs.clear();
		return;
	}
	/* Forget discs that have gone, so reinserting one asks again. */
	QSet<QString> present;
	for (const LocalVolume &volume : found) {
		if (volume.kind != MediaKind::OpticalData && volume.kind != MediaKind::LoopImage) {
			continue;
		}
		present.insert(volume.device.isEmpty() ? volume.path : volume.device);
	}
	const QStringList drives = QDir("/dev").entryList({ "sr*" }, QDir::System | QDir::Files, QDir::Name);
	for (const QString &drive : drives) {
		QFile size("/sys/class/block/" + drive + "/size");
		if (size.open(QIODevice::ReadOnly) && size.readAll().trimmed().toLongLong() > 0) {
			present.insert("/dev/" + drive);
		}
	}
	m_fontDiscs.intersect(present);

	const auto look = [this](const QString &mountPath, const QString &device, const QString &fallback) {
		const QString key = device.isEmpty() ? mountPath : device;
		if (key.isEmpty() || m_fontDiscs.contains(key)) {
			return;
		}
		/* Marked before the look: a drive whose contents are not fonts
		 * must not be probed again on every mount change. */
		m_fontDiscs.insert(key);
		FontDisc disc;
		if (!fontDiscLook(mountPath, device, &disc)) {
			return;
		}
		if (disc.name.isEmpty()) {
			disc.name = fallback;
		}
		const QString open = disc.openPath();
		if (open.isEmpty()) {
			return;
		}
		const QString name = disc.name.isEmpty() ? tr9("This disc") : disc.name;
		const QString message = disc.fontCount >= 10
			? tr9("“%1” contains at least %2 fonts. Open Font Case to preview and install them?")
				.arg(name).arg(disc.fontCount)
			: tr9("“%1” contains a font collection. Open Font Case to preview and install the fonts?")
				.arg(name);
		QTimer::singleShot(0, this, [message, open] {
			if (Alert::ask(message, tr9("Open Font Case"), tr9("Not Now"))) {
				platinumStartApplication(siblingProgram("zacos9-fontcase"), { open });
			}
		});
	};
	for (const LocalVolume &volume : found) {
		if (volume.kind == MediaKind::OpticalData || volume.kind == MediaKind::LoopImage) {
			look(volume.path, volume.device, volume.name);
		}
	}
	for (const QString &drive : drives) {
		if (present.contains("/dev/" + drive)) {
			look({}, "/dev/" + drive, "Disc in " + drive);
		}
	}
}

void Desktop::refreshLocalVolumes() {
	const std::vector<LocalVolume> found = localVolumes();
	checkFontDiscs(found);
	std::vector<VfsZacosVolume> zacos;
	for (const LocalVolume &volume : found) {
		if (volume.zacos) {
			zacos.push_back({ volume.path, volume.name, volume.zacosVersion });
		}
	}
	vfsSetZacosVolumes(zacos);
	/* Skip rebuild when nothing changed. A different medium can be
	 * mounted at the same path (a swapped disc or floppy), so compare
	 * the medium's identity as well as the mount point. */
	const auto sameVolume = [](const Item &item, const LocalVolume &volume) {
		return item.path == volume.path && item.name == volume.name &&
			item.mediaKind == volume.kind && item.volumeDevice == volume.device &&
			item.ejectable == volume.ejectable && item.mounted == volume.mounted &&
			item.activationUri == volume.activationUri;
	};
	if (found.size() == m_localVolumes.size()) {
		bool same = true;
		for (size_t i = 0; i < found.size() && same; i++) {
			same = sameVolume(*m_localVolumes[i], found[i]);
		}
		if (same) {
			return;
		}
	}
	QSet<QString> selected;
	for (auto &item : m_localVolumes) {
		if (item->selected) {
			selected.insert(item->path);
		}
	}
	std::vector<std::unique_ptr<Item>> fresh;
	for (const LocalVolume &v : found) {
		auto item = std::make_unique<Item>();
		item->stateKey = "::local:" + v.path;
		item->name = v.name;
		item->path = v.path;
		item->kind = PL_ICON_DISK;
		item->isDir = true;
		item->isLocalVolume = true;
		item->ejectable = v.ejectable;
		item->mediaKind = v.kind;
		item->volumeDevice = v.device;
		item->mounted = v.mounted;
		item->activationUri = v.activationUri;
		item->isUsbVolume = !localVolumeUsbDevice(v.path).isEmpty();
		item->selected = selected.contains(v.path);
		fresh.push_back(std::move(item));
	}
	m_localVolumes = std::move(fresh);
	placeIcons();
	update();
	Finder::instance().notifyState();
}

std::vector<Item *> Desktop::fixedItems() const {
	std::vector<Item *> out = { m_disk.get() };
	if (m_unix) {
		out.push_back(m_unix.get());
	}
	for (auto &item : m_localVolumes) {
		out.push_back(item.get());
	}
	for (auto &item : m_netVolumes) {
		out.push_back(item.get());
	}
	out.push_back(m_trash.get());
	return out;
}

bool Desktop::isFixed(const Item *item) const {
	if (item == m_disk.get() || item == m_trash.get() || item == m_unix.get()) {
		return true;
	}
	for (auto &v : m_localVolumes) {
		if (v.get() == item) {
			return true;
		}
	}
	for (auto &v : m_netVolumes) {
		if (v.get() == item) {
			return true;
		}
	}
	return false;
}

bool Desktop::selectedVolume() const {
	for (const auto &item : m_localVolumes) {
		if (item->selected) {
			return true;
		}
	}
	for (const auto &item : m_netVolumes) {
		if (item->selected) {
			return true;
		}
	}
	return false;
}

QString Desktop::folderPath() const {
	return QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
}

void Desktop::becomeLayerSurface() {
	winId(); /* create the native window */
	if (auto *lw = LayerShellQt::Window::get(windowHandle())) {
		lw->setLayer(LayerShellQt::Window::LayerBottom);
		lw->setAnchors(LayerShellQt::Window::Anchors(
			LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorBottom |
			LayerShellQt::Window::AnchorLeft | LayerShellQt::Window::AnchorRight));
		lw->setExclusiveZone(-1); /* full screen, under the menu bar too */
		lw->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityOnDemand);
		lw->setScope("zacos9-desktop");
	}
}

void Desktop::updateTrashIcon() {
	QDir trash(trashFilesPath());
	m_trash->kind = trash.exists() && !trash.isEmpty() ? PL_ICON_TRASH_FULL
		: PL_ICON_TRASH_EMPTY;
}

void Desktop::folderChanged(const QString &folder) {
	if (QDir(folder) == QDir(trashFilesPath())) {
		updateTrashIcon();
		update();
	}
	if (QDir(folder) == QDir(folderPath())) {
		reload();
	}
}

void Desktop::reload() {
	QSet<QString> selected;
	for (auto &item : m_files) {
		if (item->selected) {
			selected.insert(item->name);
		}
	}
	m_pressItem = nullptr;
	auto fresh = listFolder(folderPath());
	m_editor.retarget(fresh);
	m_renameTimer.stop();
	m_renameItem = nullptr;
	m_files = std::move(fresh);
	for (auto &item : m_files) {
		item->selected = selected.contains(item->name);
	}
	placeIcons();
	update();
}

/* When the desktop is not the size its icons were placed on,
 * each remembered place keeps its distance from the nearer edge: icons in
 * the right half move with the right edge, those in the bottom half (the
 * Trash) with the bottom, as Mac OS 9 kept the disks and the Trash in their
 * corners when the resolution changed. Places saved before the size was
 * remembered get it from the disk (top right) and the Trash (bottom right),
 * where they were put. */
void Desktop::followScreenSize() {
	const QSize now = size();
	if (now.width() <= 0 || now.height() <= 0) {
		return;
	}
	if (!m_state.iconsLayout.isValid()) {
		/* Places saved before the size was kept stay as they are; this is
		 * the size the next change is measured from. */
		m_state.iconsLayout = now;
		m_state.save(folderPath());
		return;
	}
	const QSize was = m_state.iconsLayout;
	if (was != now) {
		const int dx = now.width() - was.width(), dy = now.height() - was.height();
		for (auto it = m_state.icons.begin(); it != m_state.icons.end(); ++it) {
			QPoint p = *it;
			if (p.x() + PL_ICON_LARGE / 2 >= was.width() / 2) {
				p.rx() += dx;
			}
			if (p.y() + PL_ICON_LARGE / 2 >= was.height() / 2) {
				p.ry() += dy;
			}
			*it = p;
		}
		m_state.iconsLayout = now;
		m_state.save(folderPath());
	}
}

/* The disk first at top right, Desktop items in columns below it (right
 * to left), the Trash at bottom right. */
/* Placed icons stay where the user put them. Otherwise: the disk at top
 * right, Desktop items in columns below it (right to left), the Trash at
 * bottom right. */
/* The grid: columns from the right, rows stopping short of the Trash. */
std::function<QPoint(int)> Desktop::gridSlot(int *slotCount) const {
	const int right = width() - ICON_MARGIN_RIGHT - PL_ICON_LARGE;
	const int top = MBAR_HEIGHT + ICON_MARGIN_TOP;
	const int trashY = height() - ICON_MARGIN_BOTTOM - PL_ICON_LARGE - 16;
	const int w = cellW(), h = cellH();
	const int rows = std::max(1, (trashY - top) / h - 1);
	if (slotCount) {
		*slotCount = rows * std::max(1, right / w + 1);
	}
	return [=](int i) { return QPoint(right - (i / rows) * w, top + (i % rows) * h); };
}

void Desktop::placeIcons() {
	for (auto &item : m_files) {
		item->setIconLabelCell(cellW());
	}
	for (Item *item : fixedItems()) {
		item->setIconLabelCell(cellW());
	}
	const int right = width() - ICON_MARGIN_RIGHT - PL_ICON_LARGE;
	const QPoint trashHome(right, height() - ICON_MARGIN_BOTTOM - PL_ICON_LARGE - 16);
	if (m_sized) {
		followScreenSize();
	}
	QHash<QString, QPoint> placed = m_state.icons;
	QSet<QString> offScreen;
	/* A place that is off the screen now (the screen got smaller: another
	 * resolution, or Monitors' scale turned up) isn't used: the icon takes
	 * a free spot instead, as on a Mac, and goes back there if the screen
	 * grows again. Its label alone would show, and nothing could be
	 * clicked. The remembered place itself is kept. */
	for (auto it = placed.begin(); it != placed.end();) {
		const QPoint p = *it;
		if (p.x() < 0 || p.x() > width() - PL_ICON_LARGE ||
				p.y() < MBAR_HEIGHT || p.y() > height() - PL_ICON_LARGE) {
			offScreen.insert(it.key());
			it = placed.erase(it);
		} else {
			++it;
		}
	}
	if (!placed.contains(m_trash->key())) {
		placed.insert(m_trash->key(), trashHome);
	}
	std::vector<Item *> items = fixedItems();
	std::vector<Item *> files;
	for (auto &item : m_files) {
		files.push_back(item.get());
	}
	/* Kept arranged (View Options): the disks and Trash stay put, the
	 * files go in order into the free spots. */
	const IconViewOptions &o = m_state.options.icons;
	if (o.arrangement == IconArrangement::KeepArranged) {
		sortIcons(files, o.keepBy);
		for (Item *item : files) {
			placed.remove(item->key());
		}
	}
	items.insert(items.end(), files.begin(), files.end());
	::placeIcons(items, placed, gridSlot(nullptr), cellW(), cellH());
	/* Every icon keeps the place it now has: a refresh, a new file or a
	 * drag only fills free cells; it never reflows the icons around one
	 * that moved. Kept arranged, the files stay in that order instead. */
	if (m_sized && width() > 0 && height() > 0) {
		bool changed = false;
		for (Item *item : items) {
			if (o.arrangement == IconArrangement::KeepArranged && !isFixed(item)) {
				continue;
			}
			if (offScreen.contains(item->key())) {
				continue; /* kept for a bigger screen */
			}
			auto it = m_state.icons.find(item->key());
			if (it == m_state.icons.end() || *it != item->pos) {
				m_state.icons.insert(item->key(), item->pos);
				changed = true;
			}
		}
		if (changed) {
			m_state.save(folderPath());
		}
	}
}

/* Clean Up snaps the disks and files to the nearest free spot; Arrange
 * leaves the disks where they are and lays the desktop's files out in
 * order in the free spots, from the top right. The Trash keeps its
 * corner either way, and the grid (as placeIcons') stops short of it.
 * Kept arranged, Arrange changes the order kept. */
void Desktop::arrange(Arrange how) {
	IconViewOptions &o = m_state.options.icons;
	if (o.arrangement == IconArrangement::KeepArranged) {
		if (how != Arrange::CleanUp) {
			o.keepBy = how;
			m_state.save(folderPath());
			placeIcons();
			update();
		}
		return;
	}
	int count = 0;
	const auto slot = gridSlot(&count);
	std::vector<Item *> fixed = fixedItems();
	std::vector<Item *> files;
	for (auto &item : m_files) {
		files.push_back(item.get());
	}
	if (how == Arrange::CleanUp) {
		std::vector<Item *> all;
		for (Item *item : fixed) {
			if (item != m_trash.get()) {
				all.push_back(item);
			}
		}
		all.insert(all.end(), files.begin(), files.end());
		arrangeIcons(all, how, slot, count);
	} else {
		sortIcons(files, how);
		QHash<QString, QPoint> placed;
		for (Item *item : fixed) {
			placed.insert(item->key(), item->pos);
		}
		std::vector<Item *> all = fixed;
		all.insert(all.end(), files.begin(), files.end());
		::placeIcons(all, placed, slot, cellW(), cellH());
	}
	m_state.icons.clear();
	for (Item *item : fixedItems()) {
		m_state.icons.insert(item->key(), item->pos);
	}
	for (Item *item : files) {
		m_state.icons.insert(item->key(), item->pos);
	}
	m_state.save(folderPath());
	update();
}

void Desktop::setViewOptions(const ViewOptions &options) {
	const bool snapNow = options.icons.arrangement == IconArrangement::SnapToGrid &&
		m_state.options.icons.arrangement != IconArrangement::SnapToGrid;
	m_state.options = options;
	m_state.save(folderPath());
	if (snapNow) {
		arrange(Arrange::CleanUp);
	}
	placeIcons();
	update();
}

void Desktop::itemRenamed(const QString &from, const QString &to) {
	if (m_anchorPath == from) {
		m_anchorPath = to;
	}
	auto it = m_state.icons.find(from);
	if (it != m_state.icons.end()) {
		QPoint pos = *it;
		m_state.icons.erase(it);
		m_state.icons.insert(to, pos);
		m_state.save(folderPath());
	}
}

void Desktop::showEvent(QShowEvent *) {
	/* A screen the size of Qt's default widget sends no resize event; the
	 * desktop is at its screen's size all the same. */
	if (!m_sized && screen() && size() == screen()->size()) {
		m_sized = true;
		placeIcons();
	}
}

void Desktop::resizeEvent(QResizeEvent *) {
	m_sized = true;
	placeIcons();
	update();
}

/* General Controls' "Show Desktop when in background", off: while another
 * program is in front, only the pattern shows (zacos9-wm hides the
 * Sniffer's windows, and clicks here go nowhere). */
bool Desktop::iconsShown() const {
	char v[16];
	const uint32_t front = platinumActiveClient();
	return !(pl_setting("show-desktop", v, sizeof(v)) && strcmp(v, "false") == 0) || front == 0 ||
		front == static_cast<uint32_t>(QCoreApplication::applicationPid());
}

QImage Desktop::printImage() {
	Pixels px(width(), height());
	px.img.fill(Qt::white);
	/* The same order as the desktop: files, then the disks and the Trash. */
	std::vector<Item *> all;
	for (auto &item : m_files) {
		all.push_back(item.get());
	}
	std::vector<Item *> fixed = fixedItems();
	all.insert(all.end(), fixed.begin(), fixed.end());
	std::vector<std::pair<bool, bool>> flags;
	for (Item *item : all) {
		flags.push_back({ item->selected, item->dropTarget });
		item->selected = item->dropTarget = false;
	}
	for (Item *item : all) {
		paintIconItem(&px.c, *item, item->pos.x(), item->pos.y(), true);
	}
	for (size_t i = 0; i < all.size(); i++) {
		all[i]->selected = flags[i].first;
		all[i]->dropTarget = flags[i].second;
	}
	/* Only as far as the icons go. */
	QRect ink;
	for (int y = 0; y < px.img.height(); y++) {
		const QRgb *line = reinterpret_cast<const QRgb *>(px.img.constScanLine(y));
		for (int x = 0; x < px.img.width(); x++) {
			if ((line[x] & 0xFFFFFF) != 0xFFFFFF) {
				ink |= QRect(x, y, 1, 1);
			}
		}
	}
	return ink.isEmpty() ? QImage() : px.img.copy(ink.adjusted(-8, -8, 8, 8) & px.img.rect());
}

void Desktop::paintEvent(QPaintEvent *) {
	Pixels px(width(), height());
	pl_canvas *c = &px.c;
	desktopBackgroundFill(c, width(), height());
	if (!iconsShown()) {
		QPainter p(this);
		px.blit(p);
		return;
	}
	/* Desktop files first, then the disks, then the Trash: an icon can be
	 * put anywhere, so a disk may sit over a file, and it stays in front
	 * of it rather than disappearing under it. */
	for (auto &item : m_files) {
		const bool editing = m_editor.editing(item.get());
		paintIconItem(c, *item, item->pos.x(), item->pos.y(), true, !editing,
			FolderWindow::isOpen(item->path));
	}
	/* An open volume's icon shows the desktop pattern until its window
	 * closes, as Mac OS 9's Finder did. */
	const auto openWindow = [](const std::unique_ptr<Item> &item) {
		return item && FolderWindow::isOpen(item->path);
	};
	paintIconItem(c, *m_disk, m_disk->pos.x(), m_disk->pos.y(), true, true, openWindow(m_disk));
	if (m_unix) {
		paintIconItem(c, *m_unix, m_unix->pos.x(), m_unix->pos.y(), true, true, openWindow(m_unix));
	}
	for (auto &item : m_localVolumes) {
		paintIconItem(c, *item, item->pos.x(), item->pos.y(), true, true, openWindow(item));
	}
	for (auto &item : m_netVolumes) {
		paintIconItem(c, *item, item->pos.x(), item->pos.y(), true, true, openWindow(item));
	}
	paintIconItem(c, *m_trash, m_trash->pos.x(), m_trash->pos.y(), true);
	for (auto &item : m_files) {
		if (m_editor.editing(item.get())) {
			m_editor.paint(c, item->pos.x(), item->pos.y());
		}
	}
	/* Selected icons' labels, over their neighbours, in the same order as
	 * the icons themselves. */
	std::vector<Item *> all;
	for (auto &item : m_files) {
		if (!m_editor.editing(item.get())) {
			all.push_back(item.get());
		}
	}
	std::vector<Item *> selectedFixed = fixedItems();
	all.insert(all.end(), selectedFixed.begin(), selectedFixed.end());
	for (Item *item : all) {
		if (item->selected) {
			paintIconLabel(c, *item, item->pos.x(), item->pos.y(), true);
		}
	}
	if (m_marquee) {
		paintMarquee(c, QRect(m_marqueeStart, m_marqueeEnd).normalized());
	}
	QPainter p(this);
	px.blit(p);
}

Item *Desktop::itemAt(QPoint pos) {
	/* Topmost first, as they are painted: the Trash, then the volumes,
	 * then the startup disk, then the files. */
	std::vector<Item *> fixed = fixedItems();
	for (auto it = fixed.rbegin(); it != fixed.rend(); ++it) {
		Item *item = *it;
		if (iconItemContains(*item, item->pos.x(), item->pos.y(), pos, width())) {
			return item;
		}
	}
	for (auto it = m_files.rbegin(); it != m_files.rend(); ++it) {
		if (iconItemContains(**it, (*it)->pos.x(), (*it)->pos.y(), pos, width())) {
			return it->get();
		}
	}
	return nullptr;
}

std::vector<Item *> Desktop::selectedItems() {
	std::vector<Item *> out;
	for (Item *item : fixedItems()) {
		if (item->selected) {
			out.push_back(item);
		}
	}
	for (auto &item : m_files) {
		if (item->selected) {
			out.push_back(item.get());
		}
	}
	return out;
}

void Desktop::selectByName(const QString &name) {
	for (Item *item : fixedItems()) {
		item->selected = false;
	}
	m_anchorPath.clear();
	for (auto &item : m_files) {
		item->selected = item->name == name;
		if (item->selected && m_anchorPath.isEmpty()) {
			m_anchorPath = item->path;
		}
	}
	update();
}

std::vector<Item *> Desktop::allItems() {
	std::vector<Item *> all = fixedItems();
	for (auto &item : m_files) {
		all.push_back(item.get());
	}
	return all;
}

/* The order a Shift-click ranges over: icon reading order, top to bottom
 * and left to right. */
std::vector<Item *> Desktop::selectionOrder() {
	std::vector<Item *> items = allItems();
	std::sort(items.begin(), items.end(), [](const Item *a, const Item *b) {
		if (a->pos.y() != b->pos.y()) {
			return a->pos.y() < b->pos.y();
		}
		if (a->pos.x() != b->pos.x()) {
			return a->pos.x() < b->pos.x();
		}
		return a->visibleName() < b->visibleName();
	});
	return items;
}

Item *Desktop::anchorItem() {
	if (m_anchorPath.isEmpty()) {
		return nullptr;
	}
	for (Item *item : selectionOrder()) {
		if (item->path == m_anchorPath) {
			return item;
		}
	}
	return nullptr;
}

/* Shift-click: select every icon from the anchor to `target`, inclusive.
 * With no anchor (nothing was clicked yet), the click starts a new
 * selection there. */
void Desktop::selectRangeTo(Item *target) {
	if (!target) {
		return;
	}
	Item *anchor = anchorItem();
	std::vector<Item *> order = selectionOrder();
	auto first = anchor ? std::find(order.begin(), order.end(), anchor) : order.end();
	auto last = std::find(order.begin(), order.end(), target);
	if (first == order.end() || last == order.end()) {
		for (Item *item : allItems()) {
			item->selected = item == target;
		}
		m_anchorPath = target->path;
		return;
	}
	if (first > last) {
		std::swap(first, last);
	}
	for (Item *item : allItems()) {
		item->selected = false;
	}
	for (auto it = first; it != last + 1; ++it) {
		(*it)->selected = true;
	}
}

bool Desktop::renamable(const Item *item) const {
	/* The startup disk takes a name of the user's choosing, as on the Mac. */
	return item && (item == m_disk.get() || !isFixed(item));
}

void Desktop::beginRename(Item *item) {
	if (renamable(item) && item->selected) {
		m_editor.begin(item);
	}
}

void Desktop::mousePressEvent(QMouseEvent *e) {
	const QPoint pos = e->position().toPoint();
	/* A selection rectangle whose release never came (let go over another
	 * window) ends here, or dragging the next icon would draw it on. */
	m_marquee = false;
	m_marqueeBase.clear();
	if (Item *edited = m_editor.item()) {
		if (m_editor.contains(edited->pos.x(), edited->pos.y(), pos)) {
			return;
		}
		m_editor.commit();
	}
	Item *hit = itemAt(pos);
	if (isContextClick(e)) {
		/* As a plain click selects, then the contextual menu. */
		m_renameTimer.stop();
		if (!hit || !hit->selected) {
			for (Item *item : allItems()) {
				item->selected = item == hit;
			}
			m_anchorPath = hit ? hit->path : QString();
		}
		update();
		Finder::instance().showContextMenu(this, hit);
		return;
	}
	const bool extend = e->modifiers() & Qt::ShiftModifier;
	m_renameTimer.stop();
	m_renameItem = nullptr;
	if (renamable(hit) && hit->selected && !extend && selectedItems().size() == 1 &&
			iconLabelContains(*hit, hit->pos.x(), hit->pos.y(), pos, width())) {
		m_renameItem = hit;
		m_renamePressPos = pos;
		m_renameTimer.start(QApplication::doubleClickInterval());
	}
	if (extend) {
		if (hit) {
			selectRangeTo(hit);
		}
	} else {
		/* Checked before the loop: once it selects the icon, testing
		 * hit->selected would stop it clearing the icons after it, and a
		 * drag would carry their stale selection along too. */
		const bool hitSelected = hit && hit->selected;
		for (Item *item : allItems()) {
			if (!hitSelected) {
				/* Pressing a selected icon keeps the selection, to drag them all. */
				item->selected = item == hit;
			}
		}
		m_anchorPath = hit ? hit->path : QString();
	}
	if (!hit) {
		m_anchorPath.clear();
	}
	/* Pressing a selected icon keeps the selection, to drag them all; a
	 * plain click that never drags collapses it on release (below). A
	 * Shift-click is building a selection, so it is never collapsed. */
	m_pressItem = !extend && hit && hit->selected ? hit : nullptr;
	m_pressPos = e->position().toPoint();
	if (!hit && e->button() == Qt::LeftButton) {
		m_marquee = true;
		m_marqueeExtend = extend;
		m_marqueeBase.clear();
		for (Item *item : allItems()) {
			if (item->selected) {
				m_marqueeBase.insert(item->path);
			}
		}
		m_marqueeStart = m_marqueeEnd = pos;
	}
	update();
	/* Clicking the desktop brings the Finder forward. */
	Finder::instance().setFront(this);
	Finder::instance().notifyState();
}

void Desktop::mouseDoubleClickEvent(QMouseEvent *e) {
	m_renameTimer.stop();
	if (Item *hit = itemAt(e->position().toPoint())) {
		for (Item *item : allItems()) {
			item->selected = item == hit;
		}
		m_anchorPath = hit->path;
		update();
		Finder::instance().notifyState();
		if ((e->modifiers() & Qt::AltModifier) &&
				Finder::instance().closeApplicationWindow(hit)) {
			return;
		}
		Finder::instance().openItem(hit);
	}
}

void Desktop::selectAll() {
	m_editor.commit();
	const std::vector<Item *> items = allItems();
	for (Item *item : items) {
		item->selected = true;
	}
	m_anchorPath = items.empty() ? QString() : items.front()->path;
	update();
	Finder::instance().notifyState();
}

void Desktop::updateMarquee(QPoint pos) {
	m_marqueeEnd = QPoint(std::clamp(pos.x(), 0, width() - 1), std::clamp(pos.y(), 0, height() - 1));
	const QRect area = QRect(m_marqueeStart, m_marqueeEnd).normalized();
	for (Item *item : allItems()) {
		const bool base = m_marqueeBase.contains(item->path);
		item->selected = iconItemRect(*item, item->pos.x(), item->pos.y(), width()).intersects(area)
			? (!m_marqueeExtend || !base) : base;
	}
	update();
	Finder::instance().notifyState();
}

void Desktop::mouseMoveEvent(QMouseEvent *e) {
	if (e->buttons() == Qt::NoButton) {
		updateHoverTooltip(e->position().toPoint());
	} else {
		clearHoverTooltip();
	}
	if (m_marquee && (e->buttons() & Qt::LeftButton)) {
		updateMarquee(e->position().toPoint());
		return;
	}
	/* A click on a selected name, then a move with the button up, starts
	 * renaming, as in Mac OS 9: no hold or second click is needed. Small
	 * jitter between a double-click's two clicks is ignored. */
	if (!(e->buttons() & Qt::LeftButton) && m_renameItem && !m_editor.item() &&
			m_renameItem->selected &&
			(e->position().toPoint() - m_renamePressPos).manhattanLength() >=
				QApplication::startDragDistance()) {
		Item *item = m_renameItem;
		m_renameItem = nullptr;
		m_renameTimer.stop();
		beginRename(item);
		return;
	}
	if (!m_pressItem || !(e->buttons() & Qt::LeftButton) ||
			(e->position().toPoint() - m_pressPos).manhattanLength() <
				QApplication::startDragDistance()) {
		return;
	}
	std::vector<Item *> items;
	std::vector<QPoint> origins;
	/* Every icon moves about the desktop, as on a Mac. Disks and the Trash
	 * go nowhere else: with any of them, the drag only places icons (over
	 * a folder or dropped in a window, it does nothing). A local or network
	 * volume still ejects when it is dropped on the Trash. */
	bool placeOnly = false;
	for (Item *item : selectedItems()) {
		items.push_back(item);
		origins.push_back(item->pos);
		placeOnly |= isFixed(item);
	}
	m_pressItem = nullptr;
	m_renameTimer.stop();
	m_dragStart = m_pressPos;
	startItemDrag(this, items, origins, m_pressPos, placeOnly);
	Finder::instance().dragEnded();
}

void Desktop::leaveEvent(QEvent *e) {
	clearHoverTooltip();
	QWidget::leaveEvent(e);
}

void Desktop::updateHoverTooltip(QPoint pos) {
	Item *item = itemAt(pos);
	const QString tip = item && item->labelTruncated() ? item->name.toHtmlEscaped() : QString();
	if (toolTip() != tip) {
		setToolTip(tip);
		QToolTip::hideText();
	}
}

void Desktop::clearHoverTooltip() {
	if (!toolTip().isEmpty()) {
		setToolTip(QString());
	}
	QToolTip::hideText();
}

void Desktop::mouseReleaseEvent(QMouseEvent *) {
	if (m_pressItem) {
		/* A click without a drag on one of several selected icons selects
		 * only it, as the Mac did; a drag (which clears m_pressItem)
		 * moves them all. */
		for (Item *item : allItems()) {
			item->selected = item == m_pressItem;
		}
		m_pressItem = nullptr;
		update();
		Finder::instance().notifyState();
	}
	if (m_marquee) {
		m_marquee = false;
		m_marqueeBase.clear();
		update();
	}
}

Item *Desktop::dropTargetAt(QPoint pos, const QStringList &dragged) {
	Item *item = itemAt(pos);
	return item && acceptsDrops(*item) && !dragged.contains(item->path) ? item : nullptr;
}

void Desktop::clearDropTarget() {
	for (Item *item : allItems()) {
		item->dropTarget = false;
	}
	update();
}

void Desktop::dragEnterEvent(QDragEnterEvent *e) {
	if (iconsShown() && (e->mimeData()->hasUrls() || e->mimeData()->hasFormat(ALIAS_ITEMS_MIME) ||
			(e->source() == this && e->mimeData()->hasFormat(PLACE_ONLY_MIME)) ||
			(e->source() == nullptr && canMakeClipping(e->mimeData())) ||
			e->mimeData()->hasFormat(APPLICATION_ITEMS_MIME) ||
			e->mimeData()->hasFormat(STARTUP_ITEMS_MIME))) {
		e->acceptProposedAction();
	}
}

void Desktop::dragMoveEvent(QDragMoveEvent *e) {
	/* Icons that only move about the desktop take no folder as a target;
	 * the Trash still lights up for a volume that can be put away. */
	Item *target = nullptr;
	if (!e->mimeData()->hasFormat(PLACE_ONLY_MIME)) {
		target = dropTargetAt(e->position().toPoint(), draggedPaths(e->mimeData()));
	} else if (e->source() == this && selectedVolume() &&
			itemAt(e->position().toPoint()) == m_trash.get()) {
		target = m_trash.get();
	}
	for (Item *item : allItems()) {
		item->dropTarget = item == target;
	}
	update();
	e->acceptProposedAction();
	/* Folders and the disk spring open (the Trash too, on a Mac). */
	Finder::instance().springHover(target ? target->path : QString());
}

void Desktop::dragLeaveEvent(QDragLeaveEvent *) {
	clearDropTarget();
	Finder::instance().springHover(QString());
}

void Desktop::dropEvent(QDropEvent *e) {
	const bool placeOnly = e->mimeData()->hasFormat(PLACE_ONLY_MIME);
	if (placeOnly && e->source() != this) {
		e->ignore();
		return;
	}
	/* A place-only drag stays on the desktop; only the Trash is a
	 * destination, for a volume it can put away. */
	Item *target = nullptr;
	if (!placeOnly) {
		target = dropTargetAt(e->position().toPoint(), draggedPaths(e->mimeData()));
	} else if (e->source() == this && selectedVolume() &&
			itemAt(e->position().toPoint()) == m_trash.get()) {
		target = m_trash.get();
	}
	clearDropTarget();
	/* A disk dragged to the Trash is ejected; anything else dropped
	 * there goes in it, below. */
	if (target == m_trash.get() && e->source() == this) {
		bool ejected = false;
		for (Item *item : selectedItems()) {
			if (item->isNetworkVolume || item->isLocalVolume) {
				Finder::instance().ejectVolume(item->path, item->name, item->isNetworkVolume);
				ejected = true;
			}
		}
		if (ejected) {
			e->setDropAction(Qt::MoveAction);
			e->accept();
			return;
		}
	}
	if (e->source() == this && (placeOnly || (!target && !(e->modifiers() & Qt::AltModifier)))) {
		placeSelection(e->position().toPoint() - m_dragStart, e->modifiers());
		e->setDropAction(Qt::MoveAction);
		e->accept();
		return;
	}
	if (isClippingDrop(e)) {
		/* A clipping lands where it was dropped. */
		QPoint p = e->position().toPoint() - QPoint(PL_ICON_LARGE / 2, PL_ICON_LARGE / 2);
		dropClippings(e, target, folderPath(), [this, &p](const QString &into, const QStringList &made) {
			if (QDir(into) != QDir(folderPath())) {
				return;
			}
			for (const QString &path : made) {
				m_state.icons.insert(QFileInfo(path).fileName(), p);
				p += QPoint(0, PL_ICON_LARGE + 24);
			}
			m_state.save(folderPath());
		});
		return;
	}
	dropItems(e, target, folderPath(),
		[self = QPointer<Desktop>(this), drop = e->position().toPoint()]
		(const QString &into, const QStringList &made) {
			if (!self || QDir(into) != QDir(self->folderPath())) {
				return;
			}
			/* A file or alias dropped on the Desktop stays where it was let
			 * go, as a Mac's icons did: clear of nothing in particular, and
			 * movable afterwards like any other. */
			QPoint p = drop - QPoint(PL_ICON_LARGE / 2, PL_ICON_LARGE / 2);
			p.setX(std::clamp(p.x(), 0, self->width() - PL_ICON_LARGE));
			p.setY(std::clamp(p.y(), MBAR_HEIGHT, self->height() - PL_ICON_LARGE - 16));
			for (const QString &name : made) {
				self->m_state.icons.insert(QFileInfo(name).fileName(), p);
				p += QPoint(0, PL_ICON_LARGE + 24);
			}
			self->m_state.save(self->folderPath());
		});
	Finder::instance().dragEnded();
}

/* The selected icons moved by `delta` about the desktop, and kept there (on
 * the grid, if it snaps; kept arranged, the files go back in line). */
void Desktop::placeSelection(QPoint delta, Qt::KeyboardModifiers modifiers) {
	const IconArrangement arrangement = m_state.options.icons.arrangement;
	std::vector<Item *> moved;
	for (Item *item : selectedItems()) {
		/* Kept arranged, the files keep their order; disks and the
		 * Trash, outside it, stay where they are put. */
		if (!isFixed(item) && arrangement == IconArrangement::KeepArranged) {
			continue;
		}
		QPoint p = item->pos + delta;
		p.setX(std::clamp(p.x(), 0, width() - PL_ICON_LARGE));
		p.setY(std::clamp(p.y(), MBAR_HEIGHT, height() - PL_ICON_LARGE - 16));
		item->pos = p;
		moved.push_back(item);
		m_state.icons.insert(item->key(), p);
	}
	/* ⌘-dragged (Ctrl, as zacos9-wm hands ⌘ on), they snap too. */
	if ((arrangement == IconArrangement::SnapToGrid || (modifiers & Qt::ControlModifier)) &&
			!moved.empty()) {
		int count = 0;
		const auto slot = gridSlot(&count);
		QSet<int> taken;
		for (Item *item : allItems()) {
			if (std::find(moved.begin(), moved.end(), item) != moved.end()) {
				continue;
			}
			for (int s = 0; s < count; s++) {
				if (slot(s) == item->pos) {
					taken.insert(s);
					break;
				}
			}
		}
		for (Item *item : moved) {
			const int s = nearestFreeSlot(item->pos, slot, count, taken);
			if (s >= 0) {
				taken.insert(s);
				item->pos = slot(s);
				m_state.icons.insert(item->key(), item->pos);
			}
		}
	}
	m_state.save(folderPath());
	placeIcons();
	update();
}

void Desktop::setImeEditing(bool editing) {
	setAttribute(Qt::WA_InputMethodEnabled, editing);
	setProperty("zacos9TextField", editing);
	if (QInputMethod *ime = QGuiApplication::inputMethod()) {
		ime->update(Qt::ImQueryAll);
	}
	update();
}

void Desktop::inputMethodEvent(QInputMethodEvent *e) {
	if (m_editor.active() && m_editor.inputMethodEvent(e)) {
		return;
	}
	QWidget::inputMethodEvent(e);
}

QVariant Desktop::inputMethodQuery(Qt::InputMethodQuery query) const {
	if (m_editor.active() && m_editor.item()) {
		return m_editor.inputMethodQuery(query, m_editor.item()->pos);
	}
	return QWidget::inputMethodQuery(query);
}

void Desktop::keyPressEvent(QKeyEvent *e) {
	if (m_editor.key(e)) {
		return;
	}
	if (e->key() == Qt::Key_Space && Finder::instance().springOpenNow()) {
		e->accept();
		return;
	}
	if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) &&
			selectedItems().size() == 1) {
		beginRename(selectedItems().front());
		return;
	}
	if (!finderShortcut(e)) {
		QWidget::keyPressEvent(e);
	}
}
