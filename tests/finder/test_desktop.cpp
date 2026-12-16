#include <QApplication>
#include <QDir>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QImage>
#include <QLineEdit>
#include <QMimeData>
#include <QMessageBox>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <cstdio>
#include <unistd.h>

#include <QLabel>
#include <QScrollBar>
#include <QStyleOptionSlider>
#include "filechooserportal.h"
#include "alert.h"
#include "alias.h"
#include "appdb.h"
#include "apptrash.h"
#include "fileops.h"
#include "finder.h"
#include "foldertricks.h"
#include "folderstate.h"
#include "infowindow.h"
#include "items.h"
#include "labeleditor.h"
#include "localvolumes.h"
#include "zacos9style.h"
#include "vfs.h"
#include "viewoptions.h"

#define private public
#define protected public
#include "desktop.h"
#include "folderwindow.h"
#undef protected
#undef private

static int failures;

static std::vector<LocalVolume> fixtureVolumes;
static QString ejectedFixture;
std::vector<LocalVolume> localVolumes() { return fixtureVolumes; }
QString localVolumeUsbDevice(const QString &) { return {}; }
void localVolumesOnChange(std::function<void()>) {}
void localVolumesOnError(std::function<void(const QString &)>) {}
void localVolumesOnAutoplayMissing(std::function<void(const QString &)>) {}
void localVolumeMountMacImage(const QString &,
		std::function<void(const QString &, const QString &)> completed) {
	completed({}, "Disk image mounting is unavailable in the desktop fixture.");
}
void localVolumeMountImage(const QString &,
		std::function<void(const QString &, const QString &)> completed) {
	completed({}, "Disk image mounting is unavailable in the desktop fixture.");
}
void localVolumeMountCueImage(const QString &,
		std::function<void(const QString &, const QString &)> completed) {
	completed({}, "CUE/BIN image mounting is unavailable in the desktop fixture.");
}
void localVolumeOpen(const LocalVolume &,
		std::function<void(const QString &, const QString &)> completed) {
	completed({}, "Volume mounting is unavailable in the desktop fixture.");
}
void localVolumesMountAll() {}
void localVolumesOnMountFailed(std::function<void(const QString &)>) {}
void localVolumeMountDevice(const QString &) {}
void localVolumeInhibitMount(const QString &, bool) {}
bool localVolumeEject(const LocalVolume &volume) {
	ejectedFixture = volume.path;
	return true;
}
bool localVolumePathShown(const QString &) { return false; }
QString localVolumeLabelForPath(const QString &path) {
	for (const LocalVolume &volume : fixtureVolumes) {
		if (!volume.name.isEmpty() && volume.path.startsWith('/') &&
				QDir::cleanPath(volume.path) == QDir::cleanPath(path)) {
			return volume.name;
		}
	}
	return {};
}

static void check(bool ok, const char *message) {
	QTextStream(stdout) << (ok ? "ok    " : "FAIL  ") << message << "\n";
	failures += !ok;
}

static bool write(const QString &path) {
	QFile file(path);
	return file.open(QIODevice::WriteOnly) && file.write("saved data") == 10;
}

static void append16(QByteArray &data, int value) {
	data.append(static_cast<char>((value >> 8) & 0xFF));
	data.append(static_cast<char>(value & 0xFF));
}

static void append32(QByteArray &data, quint32 value) {
	data.append(static_cast<char>((value >> 24) & 0xFF));
	data.append(static_cast<char>((value >> 16) & 0xFF));
	data.append(static_cast<char>((value >> 8) & 0xFF));
	data.append(static_cast<char>(value & 0xFF));
}

/* A classic resource fork with just enough map for macResourceTypes: a
 * Sound Sets file names snd/snd#, an Appearance theme names thme. */
static QByteArray resourceFork(const QList<QByteArray> &types) {
	const quint32 dataOffset = 256;
	QByteArray data;
	for (const QByteArray &type : types) {
		append32(data, type.size());
		data += type;
	}
	QByteArray typeList;
	append16(typeList, types.size() - 1);
	int referenceList = 2 + 8 * types.size();
	for (const QByteArray &type : types) {
		typeList += type;
		append16(typeList, 0);
		append16(typeList, referenceList);
		referenceList += 12;
	}
	for (int i = 0; i < types.size(); i++) {
		append16(typeList, 128 + i);
		append16(typeList, 0xFFFF);
		typeList.append('\0');
		typeList.append(static_cast<char>((i * 4 >> 16) & 0xFF));
		typeList.append(static_cast<char>((i * 4 >> 8) & 0xFF));
		typeList.append(static_cast<char>((i * 4) & 0xFF));
		append32(typeList, 0);
	}
	QByteArray map;
	append32(map, dataOffset);
	append32(map, dataOffset + data.size());
	append32(map, data.size());
	append32(map, 28 + typeList.size());
	append32(map, 0);
	append16(map, 0);
	append16(map, 0);
	append16(map, 28);
	append16(map, 28 + typeList.size());
	map += typeList;
	QByteArray fork;
	append32(fork, dataOffset);
	append32(fork, dataOffset + data.size());
	append32(fork, data.size());
	append32(fork, map.size());
	fork += QByteArray(dataOffset - 16, '\0');
	fork += data;
	fork += map;
	return fork;
}

static void settle() {
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < 100) {
		QApplication::processEvents(QEventLoop::AllEvents, 10);
	}
}

static bool waitFor(const std::function<bool()> &condition, int timeoutMs = 3000) {
	QElapsedTimer timer;
	timer.start();
	while (!condition() && timer.elapsed() < timeoutMs) {
		QApplication::processEvents(QEventLoop::AllEvents, 10);
	}
	return condition();
}

static bool hasFile(Desktop &desktop, const QString &name) {
	for (const auto &item : desktop.m_files) {
		if (item->name == name) {
			return true;
		}
	}
	return false;
}

static void closeAlert() {
	QTimer::singleShot(0, [] {
		for (QWidget *widget : QApplication::topLevelWidgets()) {
			if (auto *alert = dynamic_cast<Alert *>(widget)) {
				alert->accept();
			}
		}
	});
}

int main(int argc, char **argv) {
	if (argc == 2 && QByteArray(argv[1]) == "--check-app-trash") {
		QCoreApplication app(argc, argv);
		QString error;
		const auto entries = appTrashEntries(&error);
		return error.isEmpty() && entries.size() == 1 &&
			entries.front().id == "com.example.TrashTest.desktop" ? 0 : 1;
	}
	QTemporaryDir home;
	qputenv("HOME", home.path().toUtf8());
	qputenv("XDG_CONFIG_HOME", (home.path() + "/config").toUtf8());
	qputenv("XDG_DATA_HOME", (home.path() + "/data").toUtf8());
	qputenv("XDG_DATA_DIRS", (home.path() + "/data").toUtf8());
	qputenv("XDG_RUNTIME_DIR", home.path().toUtf8());
	QDir().mkpath(home.path() + "/config");
	QFile userDirs(home.path() + "/config/user-dirs.dirs");
	check(userDirs.open(QIODevice::WriteOnly), "create test XDG desktop mapping");
	userDirs.write("XDG_DESKTOP_DIR=\"$HOME/Work Desktop\"\n");
	userDirs.close();
	QDir().mkpath(home.path() + "/data/applications");
	QImage appIcon(32, 32, QImage::Format_ARGB32);
	appIcon.fill(0xff336699);
	const QString appIconPath = home.path() + "/desktop-test.png";
	check(appIcon.save(appIconPath), "create isolated application icon");
	QFile launcher(home.path() + "/data/applications/desktop-test.desktop");
	check(launcher.open(QIODevice::WriteOnly), "create isolated application launcher");
	launcher.write(("[Desktop Entry]\nType=Application\nName=Desktop Test\nExec=true\nIcon=" +
		appIconPath + "\n").toUtf8());
	launcher.close();
	QApplication app(argc, argv);
	Item regularDisk;
	regularDisk.kind = PL_ICON_DISK;
	Item usbDisk;
	usbDisk.kind = PL_ICON_DISK;
	usbDisk.isUsbVolume = true;
	Pixels regularDiskPixels(PL_ICON_LARGE, PL_ICON_LARGE);
	Pixels usbDiskPixels(PL_ICON_LARGE, PL_ICON_LARGE);
	paintIcon(&regularDiskPixels.c, regularDisk, 0, 0, PL_ICON_LARGE, false);
	paintIcon(&usbDiskPixels.c, usbDisk, 0, 0, PL_ICON_LARGE, false);
	bool usbBadgeDiffers = false;
	bool diskRemainsVisible = false;
	for (int y = 0; y < PL_ICON_LARGE; y++) {
		for (int x = 0; x < PL_ICON_LARGE; x++) {
			const bool same = regularDiskPixels.img.pixel(x, y) == usbDiskPixels.img.pixel(x, y);
			if (x >= PL_ICON_LARGE / 2 && y >= PL_ICON_LARGE / 2) {
				usbBadgeDiffers |= !same;
			} else {
				diskRemainsVisible |= same;
			}
		}
	}
	check(usbBadgeDiffers && diskRemainsVisible,
		"USB volume icon overlays a USB badge on the drive without replacing it");
	{
		/* Archives are packages of files, not blank documents. */
		const std::vector<uint32_t> *zip = documentIcon("application/zip", PL_ICON_LARGE);
		const std::vector<uint32_t> *sit = documentIcon("application/x-stuffit", PL_ICON_LARGE);
		const std::vector<uint32_t> *hqx = documentIcon("application/mac-binhex40", PL_ICON_LARGE);
		Pixels page(PL_ICON_LARGE, PL_ICON_LARGE);
		pl_icon_paint(&page.c, 0, 0, PL_ICON_DOCUMENT, PL_ICON_LARGE, false);
		bool differs = false;
		if (zip && zip->size() == PL_ICON_LARGE * PL_ICON_LARGE) {
			for (int y = 0; y < PL_ICON_LARGE && !differs; y++) {
				for (int x = 0; x < PL_ICON_LARGE && !differs; x++) {
					differs = (*zip)[static_cast<size_t>(y) * PL_ICON_LARGE + x] !=
						page.img.pixel(x, y);
				}
			}
		}
		check(zip && sit && hqx && zip->size() == PL_ICON_LARGE * PL_ICON_LARGE &&
				zip == sit && zip == hqx && differs,
				"archives get their own zipped-page icon");
	}
	{
		/* Mac OS 9 marks an open item's icon with black dots on alternate
		 * pixels; the icon's own colours stay behind them. */
		Pixels solid(48, 48), open(48, 48);
		pl_fill(&solid.c, 0, 0, 47, 47, 0xFF808080u);
		pl_fill(&open.c, 0, 0, 47, 47, 0xFF808080u);
		paintIconItem(&solid.c, regularDisk, 8, 8, true, false, false);
		paintIconItem(&open.c, regularDisk, 8, 8, true, false, true);
		int mismatches = 0;
		for (int y = 8; y < 8 + PL_ICON_LARGE; y++) {
			for (int x = 8; x < 8 + PL_ICON_LARGE; x++) {
				const QRgb base = solid.img.pixel(x, y);
				const bool covered = base != 0xFF808080u;
				const QRgb want = covered && (((x - 8) + (y - 8)) & 1) != 0
					? 0xFF000000u : base;
				mismatches += open.img.pixel(x, y) != want;
			}
		}
		check(mismatches == 0,
			"an open desktop icon keeps its colours and gets black dots");
	}
	for (bool selected : { false, true }) {
		Pixels desktopDisk(PL_ICON_LARGE, PL_ICON_LARGE);
		Pixels desktopUsb(PL_ICON_LARGE, PL_ICON_LARGE);
		paintIcon(&desktopDisk.c, regularDisk, 0, 0, PL_ICON_LARGE, selected);
		paintIcon(&desktopUsb.c, usbDisk, 0, 0, PL_ICON_LARGE, selected);
		check(fileChooserDriveIcon(false, selected) == desktopDisk.img &&
			fileChooserDriveIcon(true, selected) == desktopUsb.img,
			"file chooser drive icons match the Finder desktop's drive icons");
	}
	Pixels smallUsb(PL_ICON_SMALL, PL_ICON_SMALL);
	Pixels expectedSmallUsb(PL_ICON_SMALL, PL_ICON_SMALL);
	Pixels usbBadge(PL_ICON_SMALL, PL_ICON_SMALL);
	paintIcon(&smallUsb.c, usbDisk, 0, 0, PL_ICON_SMALL, false);
	pl_icon_paint(&expectedSmallUsb.c, 0, 0, PL_ICON_DISK, PL_ICON_SMALL, false);
	pl_icon_paint(&usbBadge.c, 0, 0, PL_ICON_EXT_USB, PL_ICON_SMALL, false);
	const QImage smallBadge = usbBadge.img.scaled(8, 8,
		Qt::IgnoreAspectRatio, Qt::FastTransformation);
	pl_image(&expectedSmallUsb.c, 8, 8,
		reinterpret_cast<const uint32_t *>(smallBadge.constBits()), 8, 8);
	check(smallUsb.img == expectedSmallUsb.img,
		"small USB drive icon uses the complete scaled USB badge");
	app.setStyle(new Zacos9Style);
	QMessageBox prompt;
	check(prompt.palette().color(QPalette::Window) == QColor(0xDD, 0xDD, 0xDD) &&
		prompt.palette().color(QPalette::WindowText) == QColor(Qt::black),
		"Qt application prompts inherit the ZacOS Platinum palette");
	{
		/* Scroll bars: an arrow at each end and a fixed thumb; with Smart
		 * Scrolling, both arrows at the end and a thumb sized to the page. */
		QScrollBar bar(Qt::Vertical);
		bar.setRange(0, 300);
		bar.setPageStep(100);
		bar.resize(16, 200);
		QStyleOptionSlider opt;
		opt.initFrom(&bar);
		opt.orientation = Qt::Vertical;
		opt.minimum = 0;
		opt.maximum = 300;
		opt.pageStep = 100;
		opt.sliderPosition = 0;
		opt.rect = QRect(0, 0, 16, 200);
		auto rect = [&](QStyle::SubControl sub) {
			return app.style()->subControlRect(QStyle::CC_ScrollBar, &opt, sub, &bar);
		};
		const bool apart = rect(QStyle::SC_ScrollBarSubLine).top() == 0 &&
			rect(QStyle::SC_ScrollBarSlider).height() == SB_THUMB + 2;
		pl_setting_set("smart-scrolling", "true");
		const QRect up = rect(QStyle::SC_ScrollBarSubLine), down = rect(QStyle::SC_ScrollBarAddLine);
		const int thumb = rect(QStyle::SC_ScrollBarSlider).height();
		pl_setting_set("smart-scrolling", nullptr);
		check(apart && up.bottom() >= down.top() - 1 && up.top() > 150 &&
			thumb > 35 && thumb < 60,
			"Qt scroll bars: arrows apart and a fixed thumb, or with Smart Scrolling together and a quarter-page thumb");
	}

	Desktop desktop;
	desktop.resize(1024, 768);
	desktop.show();
	Finder::instance().start(&desktop);
	const size_t connectedDiskCount = desktop.m_netVolumes.size();
	for (const QString &command : { QStringLiteral("disconnect-network"), QStringLiteral("unmount-disk") }) {
		desktop.selectByName(QString());
		bool explained = false;
		QTimer::singleShot(0, [&] {
			if (auto *alert = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
				explained = true;
				alert->reject();
			}
		});
		Finder::instance().command(command);
		check(explained, "disk commands refuse an invalid selection with an explicit dialog");
	}
	{
		QLocalSocket transient;
		transient.connectToServer(Finder::socketPath());
		check(waitFor([&] { return transient.canReadLine(); }),
			"a transient command client connects before opening a modal alert");
		transient.readAll();
		bool disconnectedDuringAlert = false;
		QTimer disconnectClient;
		disconnectClient.setInterval(5);
		QObject::connect(&disconnectClient, &QTimer::timeout, [&] {
			if (auto *alert = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
				disconnectClient.stop();
				transient.abort();
				disconnectedDuringAlert = true;
				QTimer::singleShot(50, alert, &QDialog::reject);
			}
		});
		disconnectClient.start();
		transient.write("cmd disconnect-network\n");
		check(waitFor([&] { return disconnectedDuringAlert; }),
			"a command client can disconnect while its alert runs a nested event loop");
		settle();
		QLocalSocket afterAlert;
		afterAlert.connectToServer(Finder::socketPath());
		check(waitFor([&] { return afterAlert.canReadLine(); }),
			"Finder still accepts clients after the modal command's socket is deleted");
	}
	{
		/* zacos9-finder-ctl sends a command and hangs up at once. Refresh
		 * serves GLib's main loop, which is Qt's: the hang-up must not
		 * delete the socket while it is still delivering the command. */
		for (int i = 0; i < 3; i++) {
			QLocalSocket transient;
			transient.connectToServer(Finder::socketPath());
			waitFor([&] { return transient.canReadLine(); });
			transient.write("cmd refresh\n");
			transient.flush();
			transient.abort();
			settle();
		}
		QLocalSocket afterRefresh;
		afterRefresh.connectToServer(Finder::socketPath());
		check(waitFor([&] { return afterRefresh.canReadLine(); }),
			"a client hanging up during Refresh leaves Finder running");
	}
	auto disconnectedDisk = std::make_unique<Item>();
	disconnectedDisk->name = "adam's home";
	disconnectedDisk->path = home.path() + "/network/adam's home";
	disconnectedDisk->kind = PL_ICON_DISK;
	disconnectedDisk->isDir = true;
	disconnectedDisk->isNetworkVolume = true;
	const QString disconnectedPath = disconnectedDisk->path;
	desktop.m_pressItem = disconnectedDisk.get();
	desktop.m_netVolumes.push_back(std::move(disconnectedDisk));
	desktop.selectByName(QString());
	desktop.m_netVolumes.back()->selected = true;
	QLocalSocket stateClient;
	stateClient.connectToServer(Finder::socketPath());
	check(waitFor([&] { return stateClient.canReadLine(); }),
		"menu bar can read selected network-disk state");
	const QByteArray networkState = stateClient.readLine();
	check(networkState.contains("network=1 unmount=0"),
		"network disk enables only the dedicated disconnect command");
	stateClient.disconnectFromServer();
	QLocalSocket client;
	client.connectToServer(Finder::socketPath());
	check(waitFor([&] { return client.state() == QLocalSocket::ConnectedState; }),
		"AFP daemon can connect to Finder's existing notification socket");
	client.write("afp-disconnected " + QFile::encodeName(disconnectedPath).toHex() + "\n");
	client.disconnectFromServer();
	QWidget *disconnectedAlert = nullptr;
	check(waitFor([&] {
		for (QWidget *window : QApplication::topLevelWidgets()) {
			if (window->windowTitle() == "Server Disconnected" && window->isVisible()) {
				disconnectedAlert = window;
				return true;
			}
		}
		return false;
	}), "a real AFP disconnect notification displays a dialog immediately");
	check(desktop.m_netVolumes.size() == connectedDiskCount && desktop.m_pressItem == nullptr &&
		std::none_of(desktop.m_netVolumes.begin(), desktop.m_netVolumes.end(),
			[&](const auto &item) { return item->path == disconnectedPath; }),
		"disconnected disk icon and stale press pointer are removed before the dialog");
	if (disconnectedAlert) {
		check(disconnectedAlert->accessibleDescription().contains("adam's home") &&
			disconnectedAlert->accessibleDescription().contains("has been disconnected"),
			"the disconnect dialog identifies the server disk and explains what happened");
		disconnectedAlert->close();
	}
	settle();
	/* Removable media draw their own icons, and a different medium at
	 * the same mount point refreshes the item instead of keeping the old
	 * name and picture. */
	const QString discPath = home.path() + "/Disc";
	const QString floppyPath = home.path() + "/Floppy";
	const QString zipPath = home.path() + "/Zip";
	check(QDir().mkpath(discPath) && QDir().mkpath(floppyPath) && QDir().mkpath(zipPath),
		"create the media icon fixtures");
	fixtureVolumes.clear();
	LocalVolume discVolume;
	discVolume.name = "Audio Disc";
	discVolume.path = discPath;
	discVolume.ejectable = true;
	discVolume.kind = MediaKind::OpticalAudio;
	discVolume.device = "/dev/sr0";
	LocalVolume floppyVolume;
	floppyVolume.name = "Floppy Disk";
	floppyVolume.path = floppyPath;
	floppyVolume.ejectable = true;
	floppyVolume.kind = MediaKind::Floppy;
	floppyVolume.device = "/dev/fd0";
	LocalVolume zipVolume;
	zipVolume.name = "Zip Disk";
	zipVolume.path = zipPath;
	zipVolume.ejectable = true;
	zipVolume.kind = MediaKind::Zip;
	zipVolume.device = "/dev/sdz1";
	fixtureVolumes.push_back(std::move(discVolume));
	fixtureVolumes.push_back(std::move(floppyVolume));
	fixtureVolumes.push_back(std::move(zipVolume));
	desktop.refreshLocalVolumes();
	check(desktop.m_localVolumes.size() == 3 &&
		desktop.m_localVolumes[0]->iconKind() == PL_ICON_AUDIO_CD &&
		desktop.m_localVolumes[1]->iconKind() == PL_ICON_FLOPPY &&
		desktop.m_localVolumes[2]->iconKind() == PL_ICON_ZIP,
		"audio CDs, floppies and Zip disks draw their own icons");
	fixtureVolumes[0].name = "Movie DVD";
	fixtureVolumes[0].kind = MediaKind::OpticalData;
	fixtureVolumes[0].device = "/dev/sr1";
	desktop.refreshLocalVolumes();
	check(desktop.m_localVolumes.size() == 3 &&
		desktop.m_localVolumes[0]->name == "Movie DVD" &&
		desktop.m_localVolumes[0]->iconKind() == PL_ICON_OPTICAL &&
		desktop.m_localVolumes[0]->volumeDevice == "/dev/sr1",
		"a different medium at the same mount point refreshes its name, icon and device");
	fixtureVolumes.clear();
	desktop.refreshLocalVolumes();
	check(desktop.m_localVolumes.empty(), "removed media leave the desktop");
	const QString usbPath = home.path() + "/USB Disk";
	LocalVolume usbVolume;
	usbVolume.name = "USB Disk";
	usbVolume.path = usbPath;
	usbVolume.ejectable = true;
	usbVolume.kind = MediaKind::Usb;
	usbVolume.device = "/dev/sdz1";
	fixtureVolumes.push_back(std::move(usbVolume));
	desktop.refreshLocalVolumes();
	check(displayName(usbPath) == "USB Disk", "a mounted volume is named by its label");
	FolderWindow *volumeWindow = FolderWindow::open(usbPath);
	check(volumeWindow && volumeWindow->windowTitle() == "USB Disk",
		"a Sniffer window for a mounted volume is titled with its label");
	if (volumeWindow) {
		volumeWindow->close();
	}
	desktop.selectByName(QString());
	desktop.m_localVolumes.back()->selected = true;
	QLocalSocket usbStateClient;
	usbStateClient.connectToServer(Finder::socketPath());
	check(waitFor([&] { return usbStateClient.canReadLine(); }), "menu bar receives USB disk state");
	check(usbStateClient.readLine().contains("network=0 unmount=1"),
		"local USB disk enables Unmount Disk, not Disconnect Network Drive");
	Finder::instance().command("unmount-disk");
	check(ejectedFixture == usbPath, "Unmount Disk routes the selected USB disk to the local eject helper");
	usbStateClient.disconnectFromServer();
	fixtureVolumes.clear();
	desktop.refreshLocalVolumes();

	/* Audio CDs and blank discs have no filesystem mount, but they still
	 * get a desktop icon and Put Away ejects their drive. */
	LocalVolume audioVolume;
	audioVolume.name = "Audio CD";
	audioVolume.path = "media:/dev/sr0";
	audioVolume.ejectable = true;
	audioVolume.kind = MediaKind::OpticalAudio;
	audioVolume.device = "/dev/sr0";
	audioVolume.mounted = false;
	audioVolume.activationUri = "cdda://sr0";
	LocalVolume blankVolume;
	blankVolume.name = "Blank Disc";
	blankVolume.path = "media:/dev/sr1";
	blankVolume.ejectable = true;
	blankVolume.kind = MediaKind::OpticalBlank;
	blankVolume.device = "/dev/sr1";
	blankVolume.mounted = false;
	fixtureVolumes.push_back(std::move(audioVolume));
	fixtureVolumes.push_back(std::move(blankVolume));
	desktop.refreshLocalVolumes();
	check(desktop.m_localVolumes.size() == 2 &&
		desktop.m_localVolumes[0]->iconKind() == PL_ICON_AUDIO_CD &&
		desktop.m_localVolumes[1]->iconKind() == PL_ICON_OPTICAL &&
		!desktop.m_localVolumes[0]->mounted &&
		desktop.m_localVolumes[0]->activationUri == "cdda://sr0",
		"an unmounted audio CD and blank disc still get desktop icons");
	desktop.selectByName(QString());
	desktop.m_localVolumes[0]->selected = true;
	Finder::instance().command("unmount-disk");
	check(ejectedFixture == "media:/dev/sr0",
		"Put Away routes an unmounted disc to the media eject helper");
	fixtureVolumes.clear();
	desktop.refreshLocalVolumes();

	const QString windowsShare = home.path() + "/gvfs/smb-share:server=test,share=Menu Test";
	const QString tools = home.path() + "/menu-tools";
	check(QDir().mkpath(windowsShare) && QDir().mkpath(tools), "create isolated SMB command fixture");
	QFile gioMock(tools + "/gio");
	check(gioMock.open(QIODevice::WriteOnly), "create mock SMB unmount command");
	gioMock.write("#!/bin/sh\n[ \"$1\" = mount ] && [ \"$2\" = -u ] && "
		"[ \"$3\" = 'smb://test/Menu%20Test' ] || exit 9\n"
		"rmdir \"$XDG_RUNTIME_DIR/gvfs/smb-share:server=test,share=Menu Test\"\n");
	gioMock.close();
	check(QFile::setPermissions(gioMock.fileName(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
		"make mock SMB command executable");
	const QByteArray oldPath = qgetenv("PATH");
	qputenv("PATH", tools.toUtf8() + ":" + oldPath);
	desktop.refreshNetVolumes();
	desktop.selectByName(QString());
	for (auto &item : desktop.m_netVolumes) {
		item->selected = item->path == windowsShare;
	}
	Finder::instance().command("disconnect-network");
	check(!QFileInfo::exists(windowsShare) &&
		std::none_of(desktop.m_netVolumes.begin(), desktop.m_netVolumes.end(),
			[&](const auto &item) { return item->path == windowsShare; }),
		"Disconnect Network Drive runs SMB unmount and immediately removes only that disk");
	bool warned = false;
	for (QWidget *window : QApplication::topLevelWidgets()) {
		warned |= window->windowTitle() == "Server Disconnected" && window->isVisible();
	}
	check(!warned, "intentional network disconnect does not show an unexpected-disconnection dialog");
	check(QDir().mkpath(windowsShare) && gioMock.open(QIODevice::WriteOnly | QIODevice::Truncate),
		"create a refused SMB unmount fixture");
	gioMock.write("#!/bin/sh\nprintf 'gio: smb://test/Menu%%20Test/: The share is busy\\n' >&2\nexit 0\n");
	gioMock.close();
	desktop.refreshNetVolumes();
	desktop.selectByName(QString());
	for (auto &item : desktop.m_netVolumes) {
		item->selected = item->path == windowsShare;
	}
	bool failureExplained = false;
	QTimer::singleShot(0, [&] {
		auto *closeAlert = new QTimer(&desktop);
		QObject::connect(closeAlert, &QTimer::timeout, closeAlert, [&, closeAlert] {
			if (auto *alert = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
				failureExplained = true;
				alert->reject();
				closeAlert->stop();
				closeAlert->deleteLater();
			}
		});
		closeAlert->start(10);
	});
	Finder::instance().command("disconnect-network");
	check(failureExplained && QFileInfo::exists(windowsShare) &&
		std::any_of(desktop.m_netVolumes.begin(), desktop.m_netVolumes.end(),
			[&](const auto &item) { return item->path == windowsShare; }),
		"failed SMB unmount reports an error and retains its disk even when gio exits zero");
	check(QDir().rmdir(windowsShare), "remove mock SMB mount fixture");
	desktop.refreshNetVolumes();
	qputenv("PATH", oldPath);
	Finder::instance().command("about");
	QWidget *aboutWindow = nullptr;
	for (QWidget *window : QApplication::topLevelWidgets()) {
		if (window->windowTitle() == "About This Computer" && window->isVisible()) {
			aboutWindow = window;
			break;
		}
	}
	check(aboutWindow && aboutWindow->width() >= 600 && aboutWindow->height() >= 250,
		"About This Computer opens its own readable, spacious summary instead of System Information");
	if (aboutWindow) {
		aboutWindow->close();
	}
	settle();
	const QString path = desktop.folderPath();
	check(path == home.path() + "/Work Desktop", "Finder uses the configured real Desktop");
	check(write(path + "/External file"), "application saves a file directly to Desktop");
	check(QDir().mkdir(path + "/External folder"), "application creates a Desktop folder");
	settle();
	check(hasFile(desktop, "External file") && hasFile(desktop, "External folder"),
		"filesystem watcher displays external Desktop files and folders");
	{
		/* Shift-clicking a desktop icon selects the batch between it and
		 * the last icon clicked, in reading order. */
		for (const char *name : { "Range A", "Range B", "Range C", "Range D" }) {
			write(path + "/" + name);
		}
		check(waitFor([&] {
			return hasFile(desktop, "Range A") && hasFile(desktop, "Range B") &&
				hasFile(desktop, "Range C") && hasFile(desktop, "Range D");
		}), "create desktop range selection fixtures");
		auto find = [&](const QString &name) -> Item * {
			for (auto &item : desktop.m_files) {
				if (item->name == name) {
					return item.get();
				}
			}
			return nullptr;
		};
		Item *a = find("Range A"), *b = find("Range B"), *c = find("Range C"), *d = find("Range D");
		const auto click = [&](Item *item, Qt::KeyboardModifiers mods) {
			const QPoint pos = item->pos + QPoint(PL_ICON_LARGE / 2, PL_ICON_LARGE / 2);
			QMouseEvent press(QEvent::MouseButtonPress, QPointF(pos), QPointF(pos),
				Qt::LeftButton, Qt::LeftButton, mods);
			desktop.mousePressEvent(&press);
			QMouseEvent release(QEvent::MouseButtonRelease, QPointF(pos), QPointF(pos),
				Qt::LeftButton, Qt::NoButton, mods);
			desktop.mouseReleaseEvent(&release);
		};
		const auto selected = [&] {
			QStringList names;
			for (Item *item : desktop.selectedItems()) {
				names << item->name;
			}
			names.sort();
			return names;
		};
		check(a && b && c && d, "find the desktop range selection fixtures");
		if (a && b && c && d) {
			click(a, Qt::NoModifier);
			click(d, Qt::ShiftModifier);
			check(selected() == QStringList{ "Range A", "Range B", "Range C", "Range D" },
				"Shift-clicking a desktop icon selects the batch between them");
			click(d, Qt::NoModifier);
			click(b, Qt::ShiftModifier);
			check(selected() == QStringList{ "Range B", "Range C", "Range D" },
				"Shift-clicking upward selects a desktop range in reading order");
			click(b, Qt::NoModifier);
			click(c, Qt::ShiftModifier);
			check(selected() == QStringList{ "Range B", "Range C" },
				"a further Shift-click extends from the same desktop anchor");
		}
		for (const char *name : { "Range A", "Range B", "Range C", "Range D" }) {
			QFile::remove(path + "/" + name);
		}
		check(waitFor([&] {
			return !hasFile(desktop, "Range A") && !hasFile(desktop, "Range B") &&
				!hasFile(desktop, "Range C") && !hasFile(desktop, "Range D");
		}), "remove desktop range selection fixtures");
	}
	check(desktop.m_disk && desktop.m_trash &&
		desktop.m_disk->isVirtual && !desktop.m_trash->path.isEmpty(),
		"startup disk and Trash remain separate from real Desktop files");
	{
		/* Mac OS 9 keeps an icon's name on one line; the desktop cell
		 * bounds it with a middle ellipsis so labels do not run over
		 * their neighbours, and the grid rows stay put. */
		const int rows = desktop.cellH();
		const QString longName = "A desktop file with a rather long name that stays on one line";
		write(path + "/" + longName);
		check(waitFor([&] { return hasFile(desktop, longName); }) && desktop.cellH() == rows,
			"a long name on the desktop stays on one line and the rows do not grow");
		Item *item = nullptr;
		for (auto &candidate : desktop.m_files) {
			if (candidate->name == longName) {
				item = candidate.get();
			}
		}
		const Text whole(longName, 100000, PL_FONT_VIEWS);
		check(item && item->label.lines == 1 && item->iconLabelInk > 0 &&
				item->labelText().inkWidth() <= item->iconLabelInk &&
				item->labelText().inkWidth() < whole.inkWidth() &&
				QString::fromUtf8(item->labelText().t->utf8).contains(QStringLiteral("…")),
			"a long desktop name is elided within its cell, not wrapped");
		check(item && iconItemRect(*item, item->pos.x(), item->pos.y(), desktop.width()).width() <=
				item->iconLabelInk + 4,
			"the desktop label box stays inside its cell");
		if (item) {
			const QPoint onIcon = item->pos + QPoint(PL_ICON_LARGE / 2, PL_ICON_LARGE / 2);
			QMouseEvent hover(QEvent::MouseMove, onIcon,
				desktop.mapToGlobal(onIcon), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
			QApplication::sendEvent(&desktop, &hover);
			check(desktop.toolTip() == longName,
				"hovering a shortened desktop name shows the complete name");
			const QPoint empty(20, desktop.height() / 2);
			QMouseEvent away(QEvent::MouseMove, empty,
				desktop.mapToGlobal(empty), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
			QApplication::sendEvent(&desktop, &away);
			check(desktop.toolTip().isEmpty(),
				"moving off the icon clears the name tooltip");
			desktop.m_editor.begin(item);
			check(desktop.m_editor.text() == longName,
				"editing a long desktop name still shows the whole name");
			desktop.m_editor.cancel();
		}
		QFile::remove(path + "/" + longName);
		check(waitFor([&] { return !hasFile(desktop, longName); }) && desktop.cellH() == rows,
			"and the rows stay put when it goes");
	}
	{
		/* A click on a selected name, then a move with the button up,
		 * starts renaming as Mac OS 9 did; no hold or second click. */
		desktop.selectByName("External file");
		Item *item = nullptr;
		for (auto &candidate : desktop.m_files) {
			if (candidate->name == "External file") {
				item = candidate.get();
			}
		}
		check(item && item->selected, "select a desktop file name for renaming");
		if (item) {
			const QPoint label(item->pos.x() + PL_ICON_LARGE / 2,
				item->pos.y() + PL_ICON_LARGE + 6);
			QMouseEvent press(QEvent::MouseButtonPress, QPointF(label), QPointF(label),
				Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			desktop.mousePressEvent(&press);
			desktop.mouseReleaseEvent(nullptr);
			const QPoint moved = label + QPoint(QApplication::startDragDistance() + 4, 0);
			QMouseEvent move(QEvent::MouseMove, QPointF(moved), QPointF(moved),
				Qt::NoButton, Qt::NoButton, Qt::NoModifier);
			desktop.mouseMoveEvent(&move);
			check(desktop.m_editor.active() && desktop.m_editor.item() == item,
				"clicking a selected name and moving the mouse starts renaming");
			desktop.m_editor.cancel();
			desktop.selectByName(QString());
		}
	}
	{
		/* A disk and a file may share a remembered spot: the person put
		 * them there, so both stay, and the disk is drawn in front. A
		 * disk dragged to any point keeps exactly that point. */
		fixtureVolumes.clear();
		LocalVolume dataDisk;
		dataDisk.name = "ZacData";
		dataDisk.path = home.path() + "/ZacData";
		dataDisk.kind = MediaKind::Disk;
		dataDisk.device = "/dev/sdz9";
		fixtureVolumes.push_back(std::move(dataDisk));
		desktop.refreshLocalVolumes();
		Item *volume = desktop.m_localVolumes.empty() ? nullptr : desktop.m_localVolumes.front().get();
		Item *file = nullptr;
		for (auto &item : desktop.m_files) {
			if (item->name == "External file") {
				file = item.get();
				break;
			}
		}
		check(volume && file, "create the disk-over-file layout fixture");
		if (volume && file) {
			const QHash<QString, QPoint> saved = desktop.m_state.icons;
			desktop.m_state.icons.clear();
			desktop.m_state.icons.insert(file->key(), QPoint(200, 200));
			desktop.m_state.icons.insert(volume->key(), QPoint(208, 223));
			desktop.placeIcons();
			check(volume->pos == QPoint(208, 223) && file->pos == QPoint(200, 200),
				"a disk keeps a remembered place even when it overlaps a file");
			desktop.selectByName(QString());
			volume->selected = true;
			const QPoint dropped(196, 214);
			desktop.placeSelection(dropped - volume->pos, Qt::NoModifier);
			check(volume->pos == dropped &&
					desktop.m_state.icons.value(volume->key()) == dropped,
				"a disk can be dragged to any point on the desktop and stays there");
			desktop.placeIcons();
			check(volume->pos == dropped,
				"and a later refresh leaves it exactly there");
			/* Drawn last, the Trash is in front where a volume overlaps it. */
			desktop.m_state.icons.insert(volume->key(), desktop.m_trash->pos);
			desktop.placeIcons();
			check(desktop.itemAt(desktop.m_trash->pos +
					QPoint(PL_ICON_LARGE / 2, PL_ICON_LARGE / 2)) == desktop.m_trash.get(),
				"the Trash is clicked where a volume overlaps it");
			desktop.selectByName(QString());
			desktop.m_state.icons = saved;
			desktop.placeIcons();
		}
		fixtureVolumes.clear();
		desktop.refreshLocalVolumes();
	}
	{
		/* The disk and the Trash move about the desktop and stay put, as on
		 * a Mac; dragged anywhere else they carry nothing. */
		const QPoint diskWas = desktop.m_disk->pos, trashWas = desktop.m_trash->pos;
		desktop.selectByName(QString());
		desktop.m_disk->selected = desktop.m_trash->selected = true;
		desktop.placeSelection(QPoint(-200, 40), Qt::NoModifier);
		check(desktop.m_disk->pos == diskWas + QPoint(-200, 40) &&
				desktop.m_trash->pos.x() == trashWas.x() - 200,
			"the startup disk and the Trash can be moved about the desktop");
		const FolderState saved = FolderState::load(desktop.folderPath());
		check(saved.icons.value("::disk") == desktop.m_disk->pos &&
				saved.icons.value("::trash") == desktop.m_trash->pos,
			"and stay where they were put");
		const IconArrangement arranged = desktop.m_state.options.icons.arrangement;
		desktop.m_state.options.icons.arrangement = IconArrangement::KeepArranged;
		desktop.placeSelection(QPoint(0, 60), Qt::NoModifier);
		check(desktop.m_disk->pos == diskWas + QPoint(-200, 100),
			"disks move even while the files are kept arranged");
		desktop.m_state.options.icons.arrangement = arranged;
		const QPoint before = desktop.m_disk->pos;
		QMimeData place;
		place.setData(ICON_MOVE_MIME, QByteArray());
		place.setData(PLACE_ONLY_MIME, QByteArray());
		QDropEvent foreign(QPointF(10, 400), Qt::MoveAction, &place, Qt::LeftButton, Qt::NoModifier);
		desktop.dropEvent(&foreign);
		check(!foreign.isAccepted() && desktop.m_disk->pos == before,
			"a disk-and-Trash drag is taken by nothing but its own desktop");
		{
			/* A selection rectangle let go of over another window never
			 * sees its release. Pressing an icon after it selects that icon
			 * alone, and moving it draws no rectangle on from the old start. */
			const QPoint disk = desktop.m_disk->pos;
			QPoint empty(-1, -1);
			for (int dx = 8; dx < 200 && empty.x() < 0; dx += 8) {
				if (!desktop.itemAt(disk + QPoint(-dx, 4))) {
					empty = disk + QPoint(-dx, 4);
				}
			}
			const QPoint trash = desktop.m_trash->pos + QPoint(PL_ICON_LARGE / 2, PL_ICON_LARGE / 2);
			const auto mouse = [&](QEvent::Type type, QPoint at) {
				QMouseEvent e(type, QPointF(at), QPointF(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
				if (type == QEvent::MouseButtonPress) {
					desktop.mousePressEvent(&e);
				} else {
					desktop.mouseMoveEvent(&e);
				}
			};
			desktop.selectByName(QString());
			mouse(QEvent::MouseButtonPress, empty);
			mouse(QEvent::MouseMove, empty + QPoint(-4, -2));
			mouse(QEvent::MouseButtonPress, trash);
			mouse(QEvent::MouseMove, trash + QPoint(2, 1));
			check(empty.x() >= 0 && desktop.itemAt(trash) == desktop.m_trash.get() &&
					!desktop.m_marquee && desktop.m_trash->selected && !desktop.m_disk->selected &&
					desktop.selectedItems().size() == 1,
				"pressing an icon after a selection rectangle lost its release selects that icon alone");
			desktop.mouseReleaseEvent(nullptr);
			desktop.selectByName(QString());
		}
		{
			/* A click (press and release, no drag) on one of several
			 * selected icons selects only it, as Mac OS 9 did; the press
			 * alone keeps them so a drag moves them all. */
			desktop.selectByName(QString());
			desktop.m_disk->selected = true;
			desktop.m_trash->selected = true;
			const QPoint centre = desktop.m_disk->pos + QPoint(PL_ICON_LARGE / 2, PL_ICON_LARGE / 2);
			QMouseEvent press(QEvent::MouseButtonPress, QPointF(centre), QPointF(centre),
				Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			desktop.mousePressEvent(&press);
			check(desktop.m_disk->selected && desktop.m_trash->selected,
				"pressing one of several selected desktop icons keeps them for a drag");
			QMouseEvent release(QEvent::MouseButtonRelease, QPointF(centre), QPointF(centre),
				Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
			desktop.mouseReleaseEvent(&release);
			check(desktop.m_disk->selected && !desktop.m_trash->selected &&
					desktop.selectedItems().size() == 1,
				"releasing without a drag selects only the clicked desktop icon");
			desktop.selectByName(QString());
		}
		{
			/* Pressing an unselected icon drops the old selection at once,
			 * so a drag carries only the icon under the pointer. */
			desktop.selectByName("External file");
			check(desktop.selectedItems().size() == 1,
				"select a desktop file for the press test");
			const QPoint centre = desktop.m_disk->pos + QPoint(PL_ICON_LARGE / 2, PL_ICON_LARGE / 2);
			QMouseEvent press(QEvent::MouseButtonPress, QPointF(centre), QPointF(centre),
				Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			desktop.mousePressEvent(&press);
			check(desktop.m_disk->selected && desktop.selectedItems().size() == 1,
				"pressing an unselected desktop icon releases the earlier selection before a drag");
			desktop.mouseReleaseEvent(nullptr);
			desktop.selectByName(QString());
		}
		/* A place saved on a bigger screen (Monitors' scale turned back
		 * up) is off this one: the icon takes a free spot instead, can be
		 * clicked, and keeps its saved place for when the screen grows. */
		Item *external = nullptr;
		for (auto &item : desktop.m_files) {
			if (item->name == "External file") {
				external = item.get();
			}
		}
		const QPoint offScreen(desktop.width() + 500, 60);
		desktop.m_state.icons.insert("External file", offScreen);
		desktop.placeIcons();
		check(external && external->pos.x() >= 0 &&
				external->pos.x() <= desktop.width() - PL_ICON_LARGE &&
				desktop.itemAt(external->pos + QPoint(16, 16)) == external,
			"an icon saved off the screen comes back onto it, and can be clicked");
		check(desktop.m_state.icons.value("External file") == offScreen,
			"and keeps its saved place for a bigger screen");
		desktop.m_state.icons.remove("External file");
		desktop.placeIcons();
		{
			/* Places made on a smaller screen (another resolution, or a
			 * virtual machine's screen growing after login) keep their
			 * distance from the nearer edge: right-half icons follow the
			 * right edge, bottom-half ones the bottom; the others stay. */
			const QHash<QString, QPoint> savedIcons = desktop.m_state.icons;
			const QSize now = desktop.size();
			const QSize was(now.width() - 200, now.height() - 100);
			desktop.m_state.icons.clear();
			desktop.m_state.icons.insert("::disk", QPoint(was.width() - 60, 10));
			desktop.m_state.icons.insert("::trash", QPoint(was.width() - 60, was.height() - 60));
			desktop.m_state.icons.insert("External file", QPoint(20, 20));
			desktop.m_state.iconsLayout = was;
			desktop.placeIcons();
			check(desktop.m_state.icons.value("::disk") == QPoint(now.width() - 60, 10) &&
					desktop.m_state.icons.value("::trash") == QPoint(now.width() - 60, now.height() - 60) &&
					desktop.m_state.icons.value("External file") == QPoint(20, 20),
				"a bigger screen keeps icons by the nearer edge");
			check(desktop.m_state.iconsLayout == now &&
					FolderState::load(desktop.folderPath()).iconsLayout == now,
				"and remembers the size they are placed on");
			desktop.placeIcons();
			check(desktop.m_state.icons.value("::disk") == QPoint(now.width() - 60, 10),
				"placing again on the same screen moves nothing");
			desktop.m_state.icons = savedIcons;
			desktop.m_state.iconsLayout = now;
			desktop.placeIcons();
		}
		/* Moving one icon no longer reflows the others: the desktop is
		 * spatial, not an auto-arranged list. */
		Item *externalFile = nullptr, *externalFolder = nullptr;
		for (auto &item : desktop.m_files) {
			if (item->name == "External file") {
				externalFile = item.get();
			} else if (item->name == "External folder") {
				externalFolder = item.get();
			}
		}
		check(externalFile && externalFolder, "find two desktop icons for the free-placement test");
		if (externalFile && externalFolder) {
			const QPoint fileWas = externalFile->pos, folderWas = externalFolder->pos;
			desktop.selectByName("External file");
			desktop.placeSelection(QPoint(-19, 23), Qt::NoModifier);
			check(externalFile->pos == fileWas + QPoint(-19, 23) &&
					externalFolder->pos == folderWas &&
					desktop.m_state.icons.value(externalFolder->key()) == folderWas,
				"moving a desktop icon leaves the others exactly where they were");
			externalFile->pos = fileWas;
			desktop.m_state.icons.insert(externalFile->key(), fileWas);
			desktop.placeIcons();
		}
		{
			/* Starting again: the widget begins at Qt's default size,
			 * which is not the screen's. Nothing may move or be saved
			 * until it has the screen's size. */
			desktop.m_state.save(desktop.folderPath());
			const QHash<QString, QPoint> savedIcons = desktop.m_state.icons;
			const QSize savedLayout = desktop.m_state.iconsLayout;
			Desktop restarted;
			check(!restarted.m_sized && restarted.m_state.icons == savedIcons,
				"a restart at the widget's default size does not move the saved icons");
			check(FolderState::load(restarted.folderPath()).icons == savedIcons,
				"and does not save moved places either");
			restarted.resize(desktop.size());
			restarted.show();
			check(restarted.m_sized && restarted.m_state.icons == savedIcons &&
					restarted.m_disk->pos == savedIcons.value("::disk") &&
					restarted.m_trash->pos == savedIcons.value("::trash"),
				"once at the screen's size, the icons come back where they were put");
			check(restarted.m_state.iconsLayout == savedLayout,
				"and the remembered layout is unchanged");
		}
		{
			/* Places written outside the layout they were saved on by the
			 * version that followed a wrong screen size are forgotten, so
			 * those icons can be placed again instead of staying hidden. */
			const FolderState saved = FolderState::load(desktop.folderPath());
			FolderState corrupt = saved;
			corrupt.iconsLayout = QSize(1024, 768);
			corrupt.icons.insert("::trash", QPoint(5000, 5000));
			corrupt.icons.insert("External file", QPoint(20, 20));
			corrupt.save(desktop.folderPath());
			Desktop repaired;
			check(!repaired.m_state.icons.contains("::trash") &&
					repaired.m_state.icons.value("External file") == QPoint(20, 20),
				"a place outside the layout it was saved on is forgotten");
			saved.save(desktop.folderPath());
		}
		{
			/* A file dragged from a folder lands where it was let go, not
			 * in the next free cell at the side. */
			const QString from = home.path() + "/Drag Source";
			const QString source = from + "/Dropped at point";
			check(QDir().mkpath(from) && write(source),
				"create a file to drag from a folder onto the desktop");
			QMimeData mime;
			mime.setUrls({ QUrl::fromLocalFile(source) });
			const QPoint dropAt(240, 180);
			QDropEvent drop(QPointF(dropAt), Qt::MoveAction, &mime,
				Qt::LeftButton, Qt::NoModifier);
			desktop.dropEvent(&drop);
			check(drop.isAccepted() &&
					waitFor([&] { return hasFile(desktop, "Dropped at point"); }),
				"a file dragged from a folder onto the desktop arrives");
			Item *dropped = nullptr;
			for (auto &item : desktop.m_files) {
				if (item->name == "Dropped at point") {
					dropped = item.get();
				}
			}
			const QPoint landed = dropAt - QPoint(PL_ICON_LARGE / 2, PL_ICON_LARGE / 2);
			check(dropped && dropped->pos == landed &&
					desktop.m_state.icons.value("Dropped at point") == landed,
				"and lands where it was dropped, not in a free cell");
			QFile::remove(desktop.folderPath() + "/Dropped at point");
			desktop.m_state.icons.remove("Dropped at point");
			desktop.m_state.save(desktop.folderPath());
			desktop.reload();
		}
		desktop.m_disk->pos = diskWas;
		desktop.m_trash->pos = trashWas;
		desktop.m_state.icons.remove("::disk");
		desktop.m_state.icons.remove("::trash");
		desktop.m_state.save(desktop.folderPath());
		desktop.selectByName(QString());
	}
	/* The contextual menu's Print: offered for documents, not folders. */
	const auto stateWith = [&](const QString &name) {
		desktop.selectByName(name);
		Finder::instance().setFront(&desktop);
		QLocalSocket probe;
		probe.connectToServer(Finder::socketPath());
		QByteArray line;
		waitFor([&] { return probe.canReadLine() && !(line = probe.readLine()).isEmpty(); });
		probe.disconnectFromServer();
		return line;
	};
	check(stateWith("External folder").contains("documents=0"),
		"a selected folder offers no Print in its contextual menu");
	check(stateWith("External file").contains("documents=1"),
		"a selected document offers Print in its contextual menu");
	/* A folder's contextual menu offers Folder Tricks; attaching one. */
	const QString tricksDir = FolderTricks::instance().tricksDir();
	check(QDir().mkpath(tricksDir) && write(tricksDir + "/Tidy Up") &&
		QFile::setPermissions(tricksDir + "/Tidy Up", QFile::ReadOwner | QFile::WriteOwner |
			QFile::ExeOwner), "a program in the Folder Tricks folder");
	desktop.selectByName("External folder");
	{
		QLocalSocket menu;
		menu.connectToServer(Finder::socketPath());
		check(waitFor([&] { return menu.canReadLine(); }),
			"menu bar connects for the contextual menu");
		menu.readAll(); /* the state the Sniffer greets it with */
		Item *folder = nullptr;
		for (const auto &item : desktop.m_files) {
			folder = item->name == "External folder" ? item.get() : folder;
		}
		QByteArray lines;
		Finder::instance().showContextMenu(&desktop, folder);
		waitFor([&] { lines += menu.readAll(); return lines.contains("context icon\n"); });
		check(lines.contains("tricks 1\t*Tidy Up\ncommands\ncontext icon\n"),
			"the folder's menu offers the Folder Tricks folder's programs");
		Finder::instance().command("attach-trick Tidy Up");
		check(FolderTricks::instance().attached(path + "/External folder") ==
			QStringList({ "Tidy Up" }), "Attach a Folder Trick attaches it to that folder");
		Finder::instance().command("remove-trick Tidy Up");
		check(FolderTricks::instance().attached(path + "/External folder").isEmpty(),
			"Remove a Folder Trick takes it off");
		menu.disconnectFromServer();
	}
	/* Print Window and Print Desktop, on stand-ins for CUPS's lpstat and lp
	 * that keep what they were given. */
	{
		const QString cups = home.path() + "/cups", spool = home.path() + "/spool";
		check(QDir().mkpath(cups) && QDir().mkpath(spool), "stand-in CUPS folders");
		const auto program = [&](const QString &name, const QByteArray &body) {
			return write(cups + "/" + name) && [&] {
				QFile f(cups + "/" + name);
				return f.open(QIODevice::WriteOnly) && f.write("#!/bin/sh\n" + body) > 0 &&
					f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
			}();
		};
		check(program("lpstat", "echo 'system default destination: Laser'\n") &&
			program("lp", "for last; do :; done\nprintf '%s\\n' \"$@\" > '" +
				spool.toUtf8() + "/args'\ncp \"$last\" '" + spool.toUtf8() + "/job.pdf'\n"
				"echo 'request id is Laser-7 (1 file(s))'\n"), "stand-in lpstat and lp");
		qputenv("ZACOS9_CUPS_BIN", cups.toUtf8());
		desktop.selectByName("External file");
		const QImage desk = desktop.printImage();
		check(!desk.isNull() && desk.width() < desktop.width(),
			"Print Desktop draws the icons, cut down to where they are");
		Finder::instance().setFront(&desktop);
		Finder::instance().command("print-window");
		QFile job(spool + "/job.pdf"), args(spool + "/args");
		check(job.open(QIODevice::ReadOnly) && job.read(5) == "%PDF-",
			"Print Desktop sends a PDF to the printer");
		check(args.open(QIODevice::ReadOnly) && args.readAll().contains("Laser\n-t\nDesktop.pdf\n"),
			"on your printer, named for the desktop");
		auto *window = FolderWindow::open(path + "/External folder");
		check(window && !window->printImage().isNull(), "Print Window draws a folder window");
		QFile::remove(spool + "/job.pdf");
		Finder::instance().setFront(window);
		Finder::instance().command("print-window");
		args.close();
		check(QFile::exists(spool + "/job.pdf") && args.open(QIODevice::ReadOnly) &&
			args.readAll().contains("-t\nExternal folder.pdf\n"), "Print Window prints the window");
		window->close();
		qunsetenv("ZACOS9_CUPS_BIN");
		settle();
	}
	desktop.selectByName(QString());
	Finder::instance().command("new-folder");
	check(hasFile(desktop, "untitled folder"), "New Folder works on Desktop");
	desktop.selectByName("External folder");
	Finder::instance().command("make-alias");
	check(QFileInfo(path + "/External folder alias").isSymLink(),
		"Make Alias creates a navigable filesystem folder link on Desktop");
	auto alias = makeItem(QFileInfo(path + "/External folder alias"));
	check(alias->isAlias && alias->isDir && alias->kind == PL_ICON_FOLDER,
		"folder aliases keep folder navigation and alias appearance");
	for (const QString &name : { QStringLiteral("Windows.exe"),
			QStringLiteral("Installer.msi"), QStringLiteral("Disk.dmg"),
			QStringLiteral("Document.txt"), QStringLiteral("Classic app") }) {
		const QString original = path + "/" + name;
		check(write(original), "create alias icon target");
		if (name == "Classic app") {
			QDir().mkpath(path + "/.finf");
			QFile finderInfo(path + "/.finf/" + name);
			check(finderInfo.open(QIODevice::WriteOnly) && finderInfo.write("APPL") == 4,
				"create classic application Finder metadata");
		}
		const QString aliasName = createAlias(original, path, name);
		auto originalItem = makeItem(QFileInfo(original));
		auto linkedItem = makeItem(QFileInfo(path + "/" + aliasName));
		check(!aliasName.isEmpty() && linkedItem->isAlias &&
			linkedItem->name == aliasName && linkedItem->path != original &&
			linkedItem->nameFont() == PL_FONT_VIEWS_ITALIC &&
			linkedItem->iconKind() == originalItem->iconKind() &&
			iconKindFor(linkedItem->path) == iconKindFor(original),
			"alias inherits target icon without losing alias identity or italic label");
		const QString chainedName = createAlias(linkedItem->path, path, aliasName);
		check(!chainedName.isEmpty() &&
			makeItem(QFileInfo(path + "/" + chainedName))->iconKind() == originalItem->iconKind(),
			"alias chains inherit the final target icon");
	}
	qputenv("ZACOS9_SHARING_CONF", (home.path() + "/config").toUtf8());
	QFile sharedFolders(home.path() + "/config/shared-folders");
	check(sharedFolders.open(QIODevice::WriteOnly) &&
		sharedFolders.write(("External folder\t" + path + "/External folder\n").toUtf8()) > 0,
		"create isolated shared-folder configuration");
	sharedFolders.close();
	check(makeItem(QFileInfo(alias->path))->iconKind() == PL_ICON_SHARED_FOLDER &&
		makeItem(QFileInfo(alias->path))->iconKind() ==
			makeItem(QFileInfo(path + "/External folder"))->iconKind(),
		"shared-folder alias inherits the original shared-folder icon");
	Finder::instance().openItem(alias.get());
	check(waitFor([&] { return FolderWindow::isOpen(path + "/External folder"); }),
		"opening folder alias opens its real contents");
	const auto copied = transferItems({alias->path}, path, true);
	check(!copied.isEmpty() && QFileInfo(alias->path + " copy").isSymLink(),
		"Option-copy preserves a folder alias rather than copying its target");
	check(QFileInfo(alias->path + " copy").symLinkTarget() == path + "/External folder",
		"copied alias still points to original folder");

	QFileDialog dialog(nullptr, "Save");
	dialog.setOption(QFileDialog::DontUseNativeDialog);
	dialog.setAcceptMode(QFileDialog::AcceptSave);
	const QString privateDisk = home.path() + "/data/zacos9/Zacintosh HD";
	QDir().mkpath(privateDisk + "/System Folder");
	dialog.setSidebarUrls({QUrl::fromLocalFile(home.path())});
	dialog.show();
	settle();
	check(dialog.sidebarUrls().contains(QUrl::fromLocalFile(path)) &&
		dialog.sidebarUrls().contains(QUrl::fromLocalFile(privateDisk)) &&
		dialog.sidebarUrls().contains(QUrl::fromLocalFile(home.path())) &&
		dialog.sidebarUrls().contains(QUrl::fromLocalFile("/")),
		"Qt save dialog adds Desktop, Zacintosh HD and mounted disks without replacing places");
	check(QDir::cleanPath(dialog.directory().absolutePath()) == QDir::cleanPath(path),
		"Qt save dialog defaults to the XDG Desktop");
	dialog.setDirectory(path);
	check(dialog.directory().absolutePath() == path, "save chooser navigates to Desktop");
	dialog.setDirectory(alias->path);
	settle();
	auto *filename = dialog.findChild<QLineEdit *>("fileNameEdit");
	check(filename != nullptr, "save dialog offers a filename field");
	if (filename) {
		filename->setText("From application");
	}
	check(dialog.selectedFiles().size() == 1 && write(dialog.selectedFiles().front()) &&
		QFile::exists(path + "/External folder/From application"),
		"application save chooser follows Desktop folder alias to its target");
	dialog.hide();
	QFileDialog explicitDialog(nullptr, "Explicit save location");
	explicitDialog.setOption(QFileDialog::DontUseNativeDialog);
	explicitDialog.setAcceptMode(QFileDialog::AcceptSave);
	const QString explicitFolder = path + "/External folder";
	explicitDialog.setDirectory(explicitFolder);
	explicitDialog.show();
	settle();
	check(QDir::cleanPath(explicitDialog.directory().absolutePath()) ==
		QDir::cleanPath(explicitFolder),
		"Qt save dialog preserves an application-selected non-default directory");
	explicitDialog.hide();

	const QString backed = vfsNewFolder();
	auto virtualItem = makeItem(QFileInfo(path + "/External folder"));
	virtualItem->name = "Folder shortcut";
	virtualItem->path = backed;
	virtualItem->isVirtual = true;
	std::unique_ptr<QMimeData> virtualMime(itemDragMime({virtualItem.get()}));
	check(virtualMime->hasFormat(ALIAS_ITEMS_MIME) && !virtualMime->hasUrls(),
		"virtual drag exposes alias payload, never movable package paths");
	QDropEvent virtualDrop(QPointF(10, 400), Qt::MoveAction | Qt::LinkAction,
		virtualMime.get(), Qt::LeftButton, Qt::NoModifier);
	const QHash<QString, QPoint> beforeAlias = desktop.m_state.icons;
	desktop.dropEvent(&virtualDrop);
	check(virtualDrop.isAccepted() && virtualDrop.dropAction() == Qt::LinkAction &&
		QFileInfo(path + "/Folder shortcut alias").isSymLink(),
		"virtual backed/app drag onto Desktop creates alias, never moves original");
	{
		Item *shortcut = nullptr;
		for (auto &item : desktop.m_files) {
			if (item->name == "Folder shortcut alias") {
				shortcut = item.get();
			}
		}
		bool othersKept = true;
		for (auto it = beforeAlias.constBegin(); it != beforeAlias.constEnd(); ++it) {
			othersKept &= desktop.m_state.icons.value(it.key()) == it.value();
		}
		check(shortcut && shortcut->pos == QPoint(0, 384),
			"a dropped alias stays where it was let go");
		check(othersKept, "and leaves the desktop's other icons where they were");
	}
	bool appAlias = false;
	for (auto &item : vfsList(vfsRoot() + "applications")) {
		if (vfsRealCounterpart(item->path) == launcher.fileName()) {
			std::unique_ptr<QMimeData> appMime(itemDragMime({item.get()}));
			QDropEvent appDrop(QPointF(10, desktop.height() - 100), Qt::MoveAction | Qt::LinkAction,
				appMime.get(), Qt::LeftButton, Qt::NoModifier);
			desktop.dropEvent(&appDrop);
			const QString shortcut = path + "/" + item->name + " alias";
			auto shortcutItem = makeItem(QFileInfo(shortcut));
			appAlias = appDrop.isAccepted() && QFileInfo(shortcut).symLinkTarget() == launcher.fileName()
				&& shortcutItem->kind == PL_ICON_APPLICATION &&
				QFileInfo::exists(launcher.fileName());
			check(!item->customIcon32.empty() && !item->customIcon16.empty() &&
				shortcutItem->customIcon32 == item->customIcon32 &&
				shortcutItem->customIcon16 == item->customIcon16,
				"application alias inherits original large and small custom icons");
			const QString chainedName = createAlias(shortcut, path, "Application chain");
			auto chained = makeItem(QFileInfo(path + "/" + chainedName));
			check(!chainedName.isEmpty() && chained->isAlias &&
				chained->kind == PL_ICON_APPLICATION &&
				chained->customIcon32 == item->customIcon32 &&
				chained->customIcon16 == item->customIcon16,
				"application alias chain inherits final target custom icons");
		}
	}
	check(appAlias, "dragging actual Applications entry creates a launchable alias without moving launcher");

	/* Copy then Paste is a duplicate, never an alias: an application's
	 * desktop entry is copied as a real file. */
	{
		auto *appsWindow = FolderWindow::open(vfsPathFor("applications"));
		check(appsWindow, "open Applications for the copy test");
		if (appsWindow) {
			appsWindow->selectByName("Desktop Test");
			Finder::instance().setFront(appsWindow);
			Finder::instance().copySelection();
			Finder::instance().setFront(&desktop);
			Finder::instance().paste();
			settle();
			const QString pasted = path + "/desktop-test.desktop";
			check(QFileInfo(pasted).isFile() && !QFileInfo(pasted).isSymLink() &&
				QFileInfo(pasted).size() == QFileInfo(launcher.fileName()).size(),
				"copying an application and pasting makes a real duplicate, not an alias");
			QFile::remove(pasted);
			desktop.reload();

			/* The read-only Applications folder holds the user's aliases
			 * in its overlay, among the applications. */
			Finder::instance().setFront(appsWindow);
			appsWindow->selectByName("Desktop Test");
			Finder::instance().command("make-alias");
			const QString inPlace = vfsAliasDirectory(vfsPathFor("applications")) +
				"/Desktop Test alias";
			bool shownAlias = false;
			for (auto &item : vfsList(vfsPathFor("applications"))) {
				shownAlias |= item->name == "Desktop Test alias" && item->isAlias;
			}
			check(QFileInfo(inPlace).isSymLink() && shownAlias,
				"an application alias can live in read-only Applications");
			QFile::remove(inPlace);
			vfsAliasesChanged();

			/* Copy an alias on the Desktop and paste it into Applications:
			 * it is duplicated into that folder's overlay. */
			Finder::instance().setFront(&desktop);
			desktop.selectByName("Desktop Test alias");
			Finder::instance().copySelection();
			Finder::instance().setFront(appsWindow);
			Finder::instance().paste();
			const QString pastedAlias = vfsAliasDirectory(vfsPathFor("applications")) +
				"/Desktop Test alias";
			check(QFileInfo(pastedAlias).isSymLink(),
				"a copied alias can be pasted into read-only Applications");
			QFile::remove(pastedAlias);
			vfsAliasesChanged();

			/* Dragging an alias in from the Desktop also leaves it in the
			 * Applications overlay. */
			const QString draggedAlias = path + "/Dragged alias";
			check(QFile::link(launcher.fileName(), draggedAlias),
				"create an alias to drag into Applications");
			auto *dragMime = new QMimeData;
			dragMime->setUrls({ QUrl::fromLocalFile(draggedAlias) });
			QDropEvent aliasDrop(QPointF(10, 10), Qt::MoveAction, dragMime,
				Qt::LeftButton, Qt::NoModifier);
			dropItems(&aliasDrop, nullptr, vfsPathFor("applications"));
			const QString draggedIn = vfsAliasDirectory(vfsPathFor("applications")) +
				"/Dragged alias";
			check(aliasDrop.isAccepted() && QFileInfo(draggedIn).isSymLink() &&
				!QFileInfo::exists(draggedAlias),
				"an alias dragged into read-only Applications is kept there");
			QFile::remove(draggedIn);
			vfsAliasesChanged();

			appsWindow->close();
			settle();
		}
	}

	/* A classic Sound Sets file is a resource fork too, but it belongs in
	 * Appearance > Sound Sets, not Theme Files. The drop used to be sent to
	 * Theme Files just because it had a fork, which imported a sound set as
	 * an appearance theme. */
	{
		const QString dest = vfsOpensAs(vfsPathFor("system-folder/appearance/sound-themes"));
		QDir().mkpath(dest);
		const QString themeFiles = QStandardPaths::writableLocation(
			QStandardPaths::GenericDataLocation) + "/zacos9/appearance/Theme Files";
		const QString source = home.path() + "/DrawingBoard Sound Set";
		QFile data(source);
		check(data.open(QIODevice::WriteOnly), "create a classic sound set");
		data.close();
		QFile fork(source + ".resource");
		const bool wroteFork = fork.open(QIODevice::WriteOnly) &&
			fork.write(resourceFork({ "snd ", "snd#", "sdid" })) > 0;
		fork.close();
		check(wroteFork && QFile::rename(source + ".resource", home.path() +
			"/._DrawingBoard Sound Set"), "give the sound set its resource fork");
		QMimeData *mime = new QMimeData;
		mime->setUrls({ QUrl::fromLocalFile(source) });
		QDropEvent drop(QPointF(10, 10), Qt::CopyAction, mime,
			Qt::LeftButton, Qt::NoModifier);
		dropItems(&drop, nullptr, vfsPathFor("system-folder/appearance/sound-themes"));
		settle();
		check(drop.isAccepted() &&
			QFileInfo::exists(dest + "/DrawingBoard Sound Set") &&
			QFileInfo::exists(dest + "/._DrawingBoard Sound Set") &&
			!QFileInfo::exists(themeFiles + "/DrawingBoard Sound Set"),
			"a sound set dropped on Sound Sets stays there, not in Theme Files");
	}

	/* The Finder's own items: Applications, the System Folder and what's
	 * inside them have no file to link to, but can be aliased too. The
	 * root is read-only, so the aliases live in its user overlay and show
	 * in the root window. */
	{
		auto *rootWindow = FolderWindow::open(vfsRoot());
		Finder::instance().setFront(rootWindow);
		rootWindow->selectByName("Applications");
		Finder::instance().command("make-alias");
		std::vector<std::unique_ptr<Item>> rootItems = vfsList(vfsRoot());
		Item *appsAliasItem = nullptr;
		for (auto &item : rootItems) {
			if (item->name == "Applications alias") {
				appsAliasItem = item.get();
			}
		}
		const QString appsAliasPath = appsAliasItem ? appsAliasItem->path : QString();
		QString virtualTarget;
		check(appsAliasItem && QFileInfo(appsAliasPath).isSymLink() &&
			aliasVirtualTarget(appsAliasPath, &virtualTarget) &&
			virtualTarget == vfsPathFor("applications"),
			"Make Alias creates an alias of Applications, naming its virtual path");
		check(appsAliasItem && appsAliasItem->isAlias && appsAliasItem->isDir &&
			appsAliasItem->kind == PL_ICON_APPLICATIONS_FOLDER &&
			appsAliasItem->nameFont() == PL_FONT_VIEWS_ITALIC,
			"the Applications alias keeps the folder icon and italic alias label");
		if (appsAliasItem) {
			Finder::instance().openItem(appsAliasItem);
			check(waitFor([&] { return FolderWindow::isOpen(vfsPathFor("applications")); }),
				"opening the alias opens Applications");
		}

		Finder::instance().setFront(rootWindow);
		rootWindow->selectByName("System Folder");
		Finder::instance().command("make-alias");
		rootItems = vfsList(vfsRoot());
		Item *systemAliasItem = nullptr;
		for (auto &item : rootItems) {
			if (item->name == "System Folder alias") {
				systemAliasItem = item.get();
			}
		}
		const QString systemAliasPath = systemAliasItem ? systemAliasItem->path : QString();
		check(systemAliasItem && QFileInfo(systemAliasPath).isSymLink() &&
			systemAliasItem->isAlias && systemAliasItem->kind == PL_ICON_SYSTEM_FOLDER,
			"the System Folder can be made into an alias with its own icon");
		if (systemAliasItem) {
			Finder::instance().openItem(systemAliasItem);
			check(waitFor([&] { return FolderWindow::isOpen(vfsPathFor("system-folder")); }),
				"opening the alias opens the System Folder");
		}

		/* A control panel is an item, not a file: its alias opens it. */
		QFile panelEntry(home.path() + "/data/applications/zacos9-mouse.desktop");
		check(panelEntry.open(QIODevice::WriteOnly) &&
			panelEntry.write("[Desktop Entry]\nType=Application\nName=Mouse\n"
				"Exec=zacos9-controlpanel mouse\nCategories=Settings;X-ZacOS9-ControlPanel;\n") > 0,
			"create an isolated control panel for the alias test");
		panelEntry.close();
		vfsRefresh();
		auto *panels = FolderWindow::open(vfsPathFor("system-folder/control-panels"));
		Finder::instance().setFront(panels);
		panels->selectByName("Mouse");
		Finder::instance().command("make-alias");
		const QString mouseAlias = path + "/Mouse alias";
		QString mouseTarget;
		auto mouseAliasItem = makeItem(QFileInfo(mouseAlias));
		check(QFileInfo(mouseAlias).isSymLink() &&
			aliasVirtualTarget(mouseAlias, &mouseTarget) &&
			mouseTarget == vfsPathFor("system-folder/control-panels/zacos9-controlpanel-mouse") &&
			mouseAliasItem->kind == PL_ICON_CP_MOUSE,
			"an item in the System Folder can be aliased and keeps its icon");

		Finder::instance().setFront(rootWindow);
		rootWindow->selectByName("Applications alias");
		Finder::instance().command("show-original");
		auto *rootAgain = FolderWindow::open(vfsRoot());
		check(waitFor([&] {
				const auto selected = rootAgain->selectedItems();
				return !selected.empty() && selected.front()->name == "Applications";
			}), "Show Original reveals Applications in the startup disk");
		if (!appsAliasPath.isEmpty()) {
			QFile::remove(appsAliasPath);
		}
		if (!systemAliasPath.isEmpty()) {
			QFile::remove(systemAliasPath);
		}
		vfsAliasesChanged();

		/* Dragging one of the Finder's own folders to Desktop aliases it. */
		std::unique_ptr<Item> utilities;
		for (auto &item : vfsList(vfsPathFor("applications"))) {
			if (item->name == "Utilities") {
				utilities = std::move(item);
			}
		}
		if (utilities) {
			std::unique_ptr<QMimeData> utilitiesMime(itemDragMime({utilities.get()}));
			QDropEvent utilitiesDrop(QPointF(10, 720), Qt::MoveAction | Qt::LinkAction,
				utilitiesMime.get(), Qt::LeftButton, Qt::NoModifier);
			desktop.dropEvent(&utilitiesDrop);
			check(utilitiesDrop.isAccepted() && utilitiesDrop.dropAction() == Qt::LinkAction &&
				QFileInfo(path + "/Utilities alias").isSymLink(),
				"dragging a Finder folder to Desktop creates an alias of it");
		} else {
			check(false, "the Utilities folder is in Applications for the alias drag");
		}
	}

	/* Startup Items: drag an application in, then drag it to the Trash. */
	const QString startupFolder = vfsStartupItemsPath();
	const QString autostartFile = home.path() + "/config/autostart/desktop-test.desktop";
	bool startupAdded = false;
	for (auto &item : vfsList(vfsRoot() + "applications")) {
		if (vfsRealCounterpart(item->path) == launcher.fileName()) {
			std::unique_ptr<QMimeData> appMime(itemDragMime({item.get()}));
			QDropEvent startupDrop(QPointF(10, 10), Qt::MoveAction | Qt::LinkAction,
				appMime.get(), Qt::LeftButton, Qt::NoModifier);
			dropItems(&startupDrop, nullptr, startupFolder);
			startupAdded = startupDrop.isAccepted() && startupDrop.dropAction() == Qt::LinkAction &&
				waitFor([&] { return QFileInfo::exists(autostartFile); }) &&
				QFileInfo::exists(launcher.fileName());
		}
	}
	check(startupAdded, "an application dropped into Startup Items is set to open at login "
		"and stays in Applications");
	std::unique_ptr<Item> startupItem;
	for (auto &item : vfsList(startupFolder)) {
		if (vfsStartupItemId(item->path) == "desktop-test.desktop") {
			startupItem = std::move(item);
		}
	}
	check(startupItem && startupItem->name == "Desktop Test" && !startupItem->customIcon32.empty(),
		"the new startup item shows under the application's name and icon");
	if (startupItem) {
		std::unique_ptr<QMimeData> startupMime(itemDragMime({startupItem.get()}));
		check(startupMime->hasFormat(STARTUP_ITEMS_MIME) && !startupMime->hasUrls(),
			"a startup item drags as its desktop-file ID, never as a file path");
		QDropEvent elsewhere(QPointF(10, 10), Qt::MoveAction | Qt::LinkAction, startupMime.get(),
			Qt::LeftButton, Qt::NoModifier);
		dropItems(&elsewhere, nullptr, path);
		check(!elsewhere.isAccepted() && QFileInfo::exists(autostartFile),
			"a startup item dropped anywhere but the Trash stays a startup item");
		QDropEvent intoTrash(QPointF(10, 10), Qt::MoveAction | Qt::LinkAction, startupMime.get(),
			Qt::LeftButton, Qt::NoModifier);
		dropItems(&intoTrash, nullptr, trashFilesPath());
		check(intoTrash.isAccepted() &&
			waitFor([&] { return !QFileInfo::exists(autostartFile); }) &&
			QFileInfo::exists(trashFilesPath() + "/desktop-test.desktop"),
			"dragging a startup item to the Trash stops it opening at login");
		QMimeData back;
		back.setUrls({ QUrl::fromLocalFile(trashFilesPath() + "/desktop-test.desktop") });
		QDropEvent backDrop(QPointF(10, 10), Qt::MoveAction | Qt::CopyAction | Qt::LinkAction,
			&back, Qt::LeftButton, Qt::NoModifier);
		dropItems(&backDrop, nullptr, startupFolder);
		check(backDrop.isAccepted() && waitFor([&] { return QFileInfo::exists(autostartFile); }) &&
			waitFor([&] { return !QFileInfo::exists(trashFilesPath() + "/desktop-test.desktop"); }),
			"dragging it back out of the Trash makes it a startup item again");
		QFile::remove(autostartFile);
		vfsRefresh();
	}
	QMimeData notApp;
	notApp.setUrls({ QUrl::fromLocalFile(path + "/External file") });
	QDropEvent notAppDrop(QPointF(10, 10), Qt::MoveAction | Qt::CopyAction | Qt::LinkAction,
		&notApp, Qt::LeftButton, Qt::NoModifier);
	bool notAppAlert = false;
	QTimer dismissNotApp;
	dismissNotApp.setInterval(10);
	QObject::connect(&dismissNotApp, &QTimer::timeout, [&] {
		if (auto *alert = dynamic_cast<Alert *>(QApplication::activeModalWidget())) {
			notAppAlert = true;
			alert->reject();
		}
	});
	dismissNotApp.start();
	dropItems(&notAppDrop, nullptr, startupFolder);
	waitFor([&] { return notAppAlert && !QApplication::activeModalWidget(); });
	dismissNotApp.stop();
	check(notAppAlert && QFileInfo::exists(path + "/External file") &&
		!QDir(home.path() + "/config/autostart").entryList({ "*.desktop" }).contains("External file"),
		"a document dropped into Startup Items is refused with an explanation and is not moved");
	std::unique_ptr<QMimeData> fixedMime(itemDragMime({desktop.m_disk.get()}));
	check(fixedMime->hasFormat(ICON_MOVE_MIME) && !fixedMime->hasFormat(ALIAS_ITEMS_MIME),
		"startup disk stays fixed; synthetic system nodes never become filesystem links");

	QMimeData fileMime;
	fileMime.setUrls({QUrl::fromLocalFile(path + "/External file")});
	QDropEvent linkDrop(QPointF(10, 400), Qt::MoveAction | Qt::LinkAction, &fileMime,
		Qt::LeftButton, Qt::ControlModifier | Qt::AltModifier);
	dropItems(&linkDrop, nullptr, path);
	check(linkDrop.isAccepted() && QFileInfo(path + "/External file alias").isSymLink() &&
		QFile::exists(path + "/External file"), "Command-Option drag makes alias without moving file");
	check(!transferItems({path + "/External file"}, alias->path, false).isEmpty() &&
		QFile::exists(path + "/External folder/External file"), "drop into folder alias writes to target");
	closeAlert();
	check(transferItems({path + "/External folder"}, alias->path, true).isEmpty(),
		"copy into one's own folder alias is rejected before recursion");
	check(QFile::link(path + "/missing", path + "/External file alias 2"),
		"create dangling alias collision");
	check(createAlias(path + "/External folder", path, "External file") == "External file alias 3",
		"alias naming also avoids dangling links");
	auto unavailable = makeItem(QFileInfo(path + "/External file alias 2"));
	check(unavailable->isAlias && unavailable->kind == PL_ICON_DOCUMENT,
		"unavailable alias retains alias identity with a generic icon");
	check(QFile::link(path + "/Loop alias", path + "/Loop alias"),
		"create looping alias fixture");
	auto loop = makeItem(QFileInfo(path + "/Loop alias"));
	check(loop->isAlias && loop->kind == PL_ICON_DOCUMENT,
		"looping alias resolves safely to a generic icon");
	bool missingAliasPrompt = false;
	QTimer dismissMissingAlias;
	dismissMissingAlias.setInterval(10);
	QObject::connect(&dismissMissingAlias, &QTimer::timeout, [&] {
		if (auto *alert = dynamic_cast<Alert *>(QApplication::activeModalWidget())) {
			missingAliasPrompt = true;
			alert->reject();
		}
	});
	dismissMissingAlias.start();
	Finder::instance().openItem(unavailable.get());
	const bool dismissed = waitFor([&] {
		return missingAliasPrompt && !QApplication::activeModalWidget();
	});
	dismissMissingAlias.stop();
	check(dismissed && !QFileInfo::exists(path + "/missing") &&
		!FolderWindow::isOpen(unavailable->path),
		"opening missing alias reports failure without creating a replacement target");
	closeAlert();
	QDropEvent unsupportedLink(QPointF(10, 400), Qt::MoveAction, &fileMime, Qt::LeftButton,
		Qt::ControlModifier | Qt::AltModifier);
	dropItems(&unsupportedLink, nullptr, path);
	check(!unsupportedLink.isAccepted(),
		"source without link support is never told to delete its original after alias creation");

	const QString toTrash = path + "/External folder alias copy";
	QMimeData trashMime;
	trashMime.setUrls({QUrl::fromLocalFile(toTrash)});
	/* Dropped on the Desktop's own Trash icon, as a drag from the Desktop
	 * lands: through dropEvent, which once kept it for network volumes. */
	QDropEvent trashDrop(QPointF(desktop.m_trash->pos + QPoint(PL_ICON_LARGE / 2, PL_ICON_LARGE / 2)),
		Qt::MoveAction, &trashMime, Qt::LeftButton, Qt::NoModifier);
	check(desktop.itemAt(trashDrop.position().toPoint()) == desktop.m_trash.get(),
		"the Trash icon is under the drop point");
	desktop.dropEvent(&trashDrop);
	check(trashDrop.isAccepted() && !QFileInfo(toTrash).isSymLink() &&
		QFile::exists(path + "/External folder/From application"),
		"trashing folder alias removes link without deleting target or saved contents");

	const QString apps = home.path() + "/data/applications";
	auto fixture = [&](const QString &name, const QByteArray &data, bool executable = false) {
		QFile file(name);
		check(file.open(QIODevice::WriteOnly), "open uninstall fixture");
		check(file.write(data) == data.size(), "write uninstall fixture");
		file.close();
		if (executable) {
			check(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
				"make mock uninstall command executable");
		}
	};
	fixture(apps + "/com.example.TrashTest.desktop",
		"[Desktop Entry]\nType=Application\nName=Trash Test\nExec=/bin/true\n"
		"X-Flatpak=com.example.TrashTest\n");
	fixture(apps + "/unowned.desktop",
		"[Desktop Entry]\nType=Application\nName=Unowned\nExec=/bin/sh\nX-Flatpak=invalid\n");
	QDir().mkpath(home.path() + "/commands");
	fixture(home.path() + "/commands/flatpak", R"SH(#!/bin/sh
echo "$*" >> "$TEST_TRASH_ROOT/calls"
case "$2" in
list) [ -f "$TEST_TRASH_ROOT/installed" ] && echo com.example.TrashTest; exit 0 ;;
uninstall)
 if [ -f "$TEST_TRASH_ROOT/fail" ]; then echo "Mock uninstall failed" >&2; exit 1; fi
 if [ -f "$TEST_TRASH_ROOT/leave-installed" ]; then exit 0; fi
 rm "$TEST_TRASH_ROOT/installed"
 rm "$TEST_TRASH_ROOT/data/applications/com.example.TrashTest.desktop"
 ;;
*) exit 2 ;;
esac
)SH", true);
	fixture(home.path() + "/commands/apt-helper", R"SH(#!/bin/sh
echo "$*" >> "$TEST_TRASH_ROOT/calls"
case "$1" in
installed)
 if [ -f "$TEST_TRASH_ROOT/data/applications/desktop-test.desktop" ]; then
  printf '%s\tyes\n' "$2"
 else
  printf '%s\tno\n' "$2"
 fi ;;
remove) rm "$TEST_TRASH_ROOT/data/applications/desktop-test.desktop" ;;
*) exit 2 ;;
esac
)SH", true);
	qputenv("PATH", (home.path() + "/commands:/usr/bin:/bin").toUtf8());
	fixture(home.path() + "/commands/pkexec",
		"#!/bin/sh\n[ \"$1\" = \"$ZACOS9_APPSTORE_HELPER\" ] || exit 2\nexec \"$@\"\n", true);
	qputenv("TEST_TRASH_ROOT", home.path().toUtf8());
	qputenv("ZACOS9_APPSTORE_HELPER", (home.path() + "/commands/apt-helper").toUtf8());
	fixture(home.path() + "/installed", "installed");
	fixture(home.path() + "/personal-data", "keep");
	// Let GIO expire its fixture catalog, then resolve all origins again.
	QElapsedTimer appTimer;
	appTimer.start();
	while (appTimer.elapsed() < 600) {
		settle();
	}
	vfsRefresh();
	QString error;
	check(!appTrashQueue("unowned.desktop", &error) && !error.isEmpty(),
		"unsupported uninstall sources are reported without queueing");
	const QString appPath = vfsPathFor("applications/com.example.TrashTest.desktop");
	auto *applicationsWindow = FolderWindow::open(vfsPathFor("applications"));
	Finder::instance().setFront(applicationsWindow);
	applicationsWindow->selectByName("Trash Test");
	Finder::instance().command("move-to-trash");
	auto queued = appTrashEntries(&error);
	check(error.isEmpty() && queued.size() == 1 && QFile::exists(home.path() + "/installed"),
		"Move To Trash queues the application without uninstalling it");
	check(!vfsNode(appPath), "queued application is hidden from Applications");
	vfsRefresh();
	check(appTrashEntries(&error).size() == 1 && !vfsNode(appPath),
		"queue survives catalog reload using its persisted Trash record");
	QProcess restarted;
	bool restartDone = false;
	QObject::connect(&restarted, &QProcess::finished, [&] { restartDone = true; });
	restarted.start(QCoreApplication::applicationFilePath(), { "--check-app-trash" });
	QElapsedTimer restartTimer;
	restartTimer.start();
	while (!restartDone && restartTimer.elapsed() < 5000) {
		QApplication::processEvents();
	}
	if (!restartDone) {
		restarted.kill();
	}
	check(restartDone && restarted.exitCode() == 0,
		"a separate process reads the queued app after restart");
	if (!queued.empty()) {
		auto recordItem = makeItem(QFileInfo(queued.front().path));
		check(recordItem->name == "Trash Test" && recordItem->kind == PL_ICON_APPLICATION,
			"Trash displays the application name and icon rather than the record filename");
		auto *trashWindow = FolderWindow::open(trashFilesPath());
		Finder::instance().setFront(trashWindow);
		trashWindow->selectByName("Trash Test");
		Finder::instance().command("put-away");
		check(appTrashEntries(&error).empty() && vfsNode(appPath),
			"Put Away cancels uninstall and restores Applications");
	}
	auto appItems = vfsList(vfsPathFor("applications"));
	for (auto &item : appItems) {
		if (item->path == appPath) {
			std::unique_ptr<QMimeData> mime(itemDragMime({item.get()}));
			check(mime->hasFormat(APPLICATION_ITEMS_MIME), "application drag carries its uninstall identity");
			QDropEvent drop(QPointF(), Qt::MoveAction | Qt::LinkAction, mime.get(),
				Qt::LeftButton, Qt::NoModifier);
			dropItems(&drop, desktop.m_trash.get(), path);
			check(drop.isAccepted() && drop.dropAction() == Qt::MoveAction,
				"drag-to-Trash queues rather than aliases the application");
			settle();
		}
	}
	check(appTrashEntries(&error).size() == 1 && !vfsNode(appPath),
		"application drag populates the persistent uninstall queue");
	const auto currentQueue = appTrashEntries(&error);
	if (!currentQueue.empty()) {
		TrashedApplication decoded;
		check(!appTrashRead(home.path() + "/personal-data", &decoded, &error),
			"ordinary files are never interpreted as uninstall records");
		QFile record(currentQueue.front().path);
		check(record.open(QIODevice::ReadOnly), "read valid queue fixture");
		const QByteArray validRecord = record.readAll();
		record.close();
		fixture(currentQueue.front().path, "{}");
		check(!appTrashRead(currentQueue.front().path, &decoded, &error) && !error.isEmpty(),
			"malformed queue metadata is rejected explicitly");
		fixture(currentQueue.front().path, validRecord);
		check(appTrashQueue("com.example.TrashTest.desktop", &error) &&
			appTrashEntries(&error).size() == 1, "repeated queueing does not duplicate removal");
	}
	QTimer::singleShot(0, [] {
		if (auto *alert = dynamic_cast<Alert *>(QApplication::activeModalWidget())) {
			alert->reject();
		}
	});
	Finder::instance().emptyTrash();
	check(appTrashEntries(&error).size() == 1 && QFile::exists(home.path() + "/installed"),
		"canceling Empty Trash leaves the app installed and queued");
	QTimer confirmations;
	confirmations.setInterval(10);
	QObject::connect(&confirmations, &QTimer::timeout, [] {
		if (auto *alert = dynamic_cast<Alert *>(QApplication::activeModalWidget())) {
			alert->accept();
		}
	});
	fixture(apps + "/com.example.TrashTest.desktop",
		"[Desktop Entry]\nType=Application\nName=Trash Test\nExec=/bin/true\n"
		"X-Flatpak=com.example.TrashTest\nCategories=Settings;\n");
	vfsRefresh();
	confirmations.start();
	Finder::instance().emptyTrash();
	confirmations.stop();
	check(appTrashEntries(&error).empty() && QFile::exists(home.path() + "/installed"),
		"an already queued app that becomes a system tool is not uninstalled but put back");
	check(QDir(trashFilesPath()).isEmpty(),
		"an app that can't be uninstalled doesn't keep the rest of the Trash from emptying");
	fixture(apps + "/com.example.TrashTest.desktop",
		"[Desktop Entry]\nType=Application\nName=Trash Test\nExec=/bin/true\n"
		"X-Flatpak=com.example.TrashTest\n");
	vfsRefresh();
	check(appTrashQueue("com.example.TrashTest.desktop", &error) &&
		QFile::link(path + "/External folder", toTrash) && QFile::moveToTrash(toTrash),
		"queue the app again beside an ordinary alias");
	fixture(home.path() + "/fail", "fail");
	confirmations.start();
	Finder::instance().emptyTrash();
	confirmations.stop();
	check(appTrashEntries(&error).size() == 1 && QFile::exists(home.path() + "/installed"),
		"failed uninstall retains its record and application for retry or Put Away");
	check(!QDir(trashFilesPath()).entryList({ "External folder alias copy*" }).isEmpty(),
		"failed uninstall does not delete unrelated ordinary Trash contents");
	QFile::remove(home.path() + "/fail");
	fixture(home.path() + "/leave-installed", "keep");
	confirmations.start();
	Finder::instance().emptyTrash();
	confirmations.stop();
	check(appTrashEntries(&error).size() == 1 && QFile::exists(home.path() + "/installed"),
		"a successful command that leaves the app installed does not clear its queue record");
	QFile::remove(home.path() + "/leave-installed");
	const auto *packagedApp = appById("desktop-test.desktop");
	const QString package = packagedApp && packagedApp->origin.startsWith("dpkg:")
		? packagedApp->origin.section(':', 1) : QString();
	check(appTrashQueue("desktop-test.desktop", &error), "Debian application can also be queued");
	vfsRefresh();
	confirmations.start();
	Finder::instance().emptyTrash();
	confirmations.stop();
	check(appTrashEntries(&error).empty() && QDir(trashFilesPath()).isEmpty() &&
		!QFile::exists(home.path() + "/installed") &&
		!QFile::exists(apps + "/desktop-test.desktop"),
		"Empty Trash uninstalls both source types and clears only completed records");
	check(QFile::exists(home.path() + "/personal-data"), "uninstall keeps personal application data");
	QFile calls(home.path() + "/calls");
	check(calls.open(QIODevice::ReadOnly), "open mock uninstall command log");
	const QByteArray commands = calls.readAll();
	check(commands.contains("--user uninstall --noninteractive -- com.example.TrashTest"),
		"Flatpak uninstall is user-scoped and does not delete data");
	check(!package.isEmpty() && commands.split('\n').contains("remove " + package.toUtf8()) &&
		!commands.contains("purge"),
		"Debian uninstall uses the existing helper without purging configuration");

	/* Warn before emptying off (the Trash's Get Info): it empties without
	 * asking, but queued applications still ask before uninstalling. */
	setTrashWarns(false);
	check(!trashWarns(), "Warn before emptying can be turned off");
	fixture(trashFilesPath() + "/Old draft", "draft");
	bool asked = false;
	QTimer::singleShot(0, [&asked] {
		if (auto *alert = dynamic_cast<Alert *>(QApplication::activeModalWidget())) {
			asked = true;
			alert->reject();
		}
	});
	Finder::instance().emptyTrash();
	settle();
	check(!asked && QDir(trashFilesPath()).isEmpty(),
		"without the warning, Empty Trash empties at once");

	/* Locked items (they can't be changed) stay, and it says so even
	 * without the warning; Option-Empty Trash removes them too, unasked.
	 * Root bypasses the permission bits, so this cannot be tested there. */
	if (geteuid() != 0) {
		const QString trashInfo = QFileInfo(trashFilesPath()).absolutePath() + "/info";
		QDir().mkpath(trashInfo);
		fixture(trashFilesPath() + "/Loose", "loose");
		fixture(trashFilesPath() + "/Locked note", "locked");
		QDir().mkpath(trashFilesPath() + "/Locked folder");
		fixture(trashFilesPath() + "/Locked folder/Inside", "inside");
		for (const char *name : { "Loose", "Locked note", "Locked folder" }) {
			fixture(trashInfo + "/" + name + ".trashinfo", "[Trash Info]\nPath=/tmp/x\n");
		}
		QFile::setPermissions(trashFilesPath() + "/Locked note", QFileDevice::ReadOwner);
		QFile::setPermissions(trashFilesPath() + "/Locked folder",
			QFileDevice::ReadOwner | QFileDevice::ExeOwner);
		QString question;
		QTimer::singleShot(0, [&question] {
			if (auto *alert = dynamic_cast<Alert *>(QApplication::activeModalWidget())) {
				question = alert->findChild<QLabel *>() ? alert->findChild<QLabel *>()->text() : "asked";
				alert->accept();
			}
		});
		Finder::instance().emptyTrash();
		settle();
		check(!question.isEmpty(), "with locked items, Empty Trash asks even without the warning");
		check(!QFile::exists(trashFilesPath() + "/Loose") && !QFile::exists(trashInfo + "/Loose.trashinfo") &&
			QFile::exists(trashFilesPath() + "/Locked note") &&
			QFile::exists(trashFilesPath() + "/Locked folder/Inside") &&
			QFile::exists(trashInfo + "/Locked note.trashinfo") &&
			QFile::exists(trashInfo + "/Locked folder.trashinfo"),
			"and the locked items stay, with their records for Put Away; the rest goes");
		asked = false;
		QTimer::singleShot(0, [&asked] {
			if (auto *alert = dynamic_cast<Alert *>(QApplication::activeModalWidget())) {
				asked = true;
				alert->reject();
			}
		});
		Finder::instance().emptyTrash(true);
		settle();
		check(!asked && QDir(trashFilesPath()).isEmpty(),
			"Option-Empty Trash removes locked items too, without asking");
	} else {
		std::printf("skip  locked Trash items (permissions are bypassed as root)\n");
	}
	fixture(apps + "/com.example.TrashTest.desktop",
		"[Desktop Entry]\nType=Application\nName=Trash Test\nExec=/bin/true\n"
		"X-Flatpak=com.example.TrashTest\n");
	vfsRefresh();
	check(appTrashQueue("com.example.TrashTest.desktop", &error), "queue an app with the warning off");
	vfsRefresh();
	asked = false;
	QTimer::singleShot(0, [&asked] {
		if (auto *alert = dynamic_cast<Alert *>(QApplication::activeModalWidget())) {
			asked = true;
			alert->reject();
		}
	});
	Finder::instance().emptyTrash();
	check(asked && appTrashEntries(&error).size() == 1,
		"uninstalling applications still asks first with the warning off");
	setTrashWarns(true);
	for (QWidget *widget : QApplication::topLevelWidgets()) {
		if (dynamic_cast<FolderWindow *>(widget)) {
			widget->close();
		}
	}
	settle();
	return failures ? 1 : 0;
}
