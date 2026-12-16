/*
 * The Macintosh view of this computer: the startup disk's curated
 * hierarchy, the Applications folder built from XDG desktop entries, and
 * what the Finder will and won't let you do to either.
 *
 * The test builds a private XDG environment in a temporary directory, so
 * it sees only the desktop entries it writes itself and touches nothing
 * the real desktop owns.
 */
#include <cstdlib>
#include <unistd.h>

#include <algorithm>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QSaveFile>
#include <functional>

#include <glib.h>

#include "appdb.h"
#include "apptrash.h"
#include "controlpanels.h"
#include "cueimage.h"
#include "items.h"
#include "macclassic.h"
#include "programs.h"
#include "resources.h"
#include "folderpath.h"
#include "vfs.h"

static int fails;

QString localVolumeLabelForPath(const QString &) { return {}; }

static void check(bool ok, const QString &what) {
	QTextStream(stdout) << (ok ? "ok    " : "FAIL  ") << what << "\n";
	fails += !ok;
}

static QString appsDir, homeAppsDir, root;

static void writeEntry(const QString &dir, const QString &file, const QString &body) {
	QDir().mkpath(dir);
	QFile f(dir + "/" + file);
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		f.write(body.toUtf8());
	}
}

static bool writeBytes(const QString &path, const QByteArray &data) {
	QFile f(path);
	return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(data) == data.size();
}

static void append16(QByteArray &data, quint16 value) {
	data.append(static_cast<char>((value >> 8) & 0xFF));
	data.append(static_cast<char>(value & 0xFF));
}

static void append32(QByteArray &data, quint32 value) {
	data.append(static_cast<char>((value >> 24) & 0xFF));
	data.append(static_cast<char>((value >> 16) & 0xFF));
	data.append(static_cast<char>((value >> 8) & 0xFF));
	data.append(static_cast<char>(value & 0xFF));
}

struct MacResource {
	QByteArray type;
	int id = -16455;
	QByteArray body;
};

/* A classic Mac resource fork, as tests/themeinstaller builds them: data
 * section at 256, then the map naming each resource's offset. */
static QByteArray resourceFork(const QList<MacResource> &resources) {
	const quint32 dataOffset = 256;
	QByteArray data;
	QList<int> offsets;
	for (const MacResource &resource : resources) {
		offsets << data.size();
		append32(data, resource.body.size());
		data += resource.body;
	}
	QList<QByteArray> types;
	for (const MacResource &resource : resources) {
		if (!types.contains(resource.type)) {
			types << resource.type;
		}
	}
	QByteArray typeList;
	append16(typeList, types.size() - 1);
	int referenceList = 2 + 8 * types.size();
	for (const QByteArray &type : types) {
		int count = 0;
		for (const MacResource &resource : resources) {
			count += resource.type == type;
		}
		typeList += type;
		append16(typeList, count - 1);
		append16(typeList, referenceList);
		referenceList += 12 * count;
	}
	for (const QByteArray &type : types) {
		for (int i = 0; i < resources.size(); i++) {
			if (resources[i].type != type) {
				continue;
			}
			append16(typeList, resources[i].id);
			append16(typeList, 0xFFFF);
			typeList.append('\0');
			typeList.append(static_cast<char>((offsets[i] >> 16) & 0xFF));
			typeList.append(static_cast<char>((offsets[i] >> 8) & 0xFF));
			typeList.append(static_cast<char>(offsets[i] & 0xFF));
			append32(typeList, 0);
		}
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

/* A small classic HFS volume with two root APPL applications, for testing
 * installation from a mounted Mac disk image. */
static QByteArray makeTestHfsVolume() {
	auto put16 = [](QByteArray &data, int offset, quint16 value) {
		data[offset] = static_cast<char>((value >> 8) & 0xFF);
		data[offset + 1] = static_cast<char>(value & 0xFF);
	};
	auto put32 = [](QByteArray &data, int offset, quint32 value) {
		data[offset] = static_cast<char>((value >> 24) & 0xFF);
		data[offset + 1] = static_cast<char>((value >> 16) & 0xFF);
		data[offset + 2] = static_cast<char>((value >> 8) & 0xFF);
		data[offset + 3] = static_cast<char>(value & 0xFF);
	};
	auto keyFor = [](quint32 parent, const QByteArray &name) {
		QByteArray key;
		key.append(static_cast<char>(1 + 4 + 1 + name.size()));
		key.append('\0');
		append32(key, parent);
		key.append(static_cast<char>(name.size()));
		key += name;
		return key;
	};
	auto fileRecord = [&](quint32 id, const QByteArray &creator, int rsrcBlock,
			int rsrcBlocks, quint32 rsrcSize) {
		QByteArray record(102, '\0');
		put16(record, 0, 0x0200);
		record.replace(4, 4, "APPL");
		record.replace(8, 4, creator);
		put32(record, 20, id);
		put32(record, 36, rsrcSize);
		put16(record, 86, rsrcBlock);
		put16(record, 88, rsrcBlocks);
		return record;
	};
	const QByteArray appFork = resourceFork({
		MacResource{ "CODE", 0, QByteArray(16, '\0') },
	});
	QByteArray image(40 * 512, '\0');
	image[1024] = 'B';
	image[1025] = 'D';
	put16(image, 1024 + 18, 40);
	put32(image, 1024 + 20, 512);
	put16(image, 1024 + 28, 3);
	put32(image, 1024 + 130, 0);
	put32(image, 1024 + 146, 1024);
	put16(image, 1024 + 150, 0);
	put16(image, 1024 + 152, 2);

	const int alloc = 3 * 512;
	QByteArray header(512, '\0');
	header[8] = 1;
	put16(header, 14, 1);
	put32(header, 16, 1);
	put32(header, 20, 2);
	put32(header, 24, 1);
	put32(header, 28, 1);
	put16(header, 32, 512);
	put16(header, 34, 37);
	put32(header, 36, 2);
	put32(header, 40, 0);
	image.replace(alloc, 512, header);

	const QList<QPair<QByteArray, QByteArray>> records = {
		{ keyFor(2, "1994 TIME Almanac"),
			fileRecord(40, "TMal", 5, 2, appFork.size()) },
		{ keyFor(2, "TeachText for System 7"),
			fileRecord(41, "ttxt", 8, 2, appFork.size()) },
	};
	QByteArray leaf(512, '\0');
	leaf[8] = static_cast<char>(0xFF);
	leaf[9] = 1;
	put16(leaf, 10, records.size());
	int offset = 14;
	for (int i = 0; i < records.size(); i++) {
		put16(leaf, 510 - 2 * i, offset);
		const QByteArray &key = records[i].first;
		leaf.replace(offset, key.size(), key);
		offset += key.size();
		if (offset & 1) {
			offset++;
		}
		const QByteArray &record = records[i].second;
		leaf.replace(offset, record.size(), record);
		offset += record.size();
	}
	image.replace(alloc + 512, 512, leaf);
	image.replace(alloc + 5 * 512, appFork.size(), appFork);
	image.replace(alloc + 8 * 512, appFork.size(), appFork);
	return image;
}

/* An AppleDouble companion holding that fork. */
static QByteArray appleDouble(const QByteArray &fork) {
	QByteArray data;
	data.append(QByteArray("\x00\x05\x16\x07", 4));
	append32(data, 0x00020000);
	data += QByteArray(16, '\0');
	append16(data, 2);
	append32(data, 9);
	append32(data, 50);
	append32(data, 32);
	append32(data, 2);
	append32(data, 82);
	append32(data, fork.size());
	data += QByteArray(32, '\0');
	data += fork;
	return data;
}

/* An ordinary application entry, as most packages write one. */
static QString entry(const QString &name, const QString &exec = "/bin/true",
		const QString &extra = QString()) {
	return "[Desktop Entry]\nType=Application\nName=" + name +
		"\nExec=" + exec + "\n" + extra;
}

/* Give GIO's file monitors time to be served: it drops its cached list
 * of desktop entries only once they have been, and inotify takes a
 * moment to deliver. appRefresh() serves whatever is waiting. */
static void settle() {
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < 600) {
		g_main_context_iteration(nullptr, FALSE);
		QCoreApplication::processEvents();
		usleep(2000);
	}
	appRefresh();
	vfsRefresh();
}

/* The names in a virtual folder. */
static QStringList namesIn(const QString &path) {
	QStringList out;
	for (const auto &item : vfsList(path)) {
		out << item->name;
	}
	return out;
}

static QString appFolder(const QString &desktopId) {
	return vfsPathFor("applications/" + desktopId);
}

static QString pathNamed(const QString &path, const QString &name) {
	for (const auto &item : vfsList(path)) {
		if (item->name == name) {
			return item->path;
		}
	}
	return {};
}

static bool waitFor(const std::function<bool()> &condition) {
	QElapsedTimer timer;
	timer.start();
	while (!condition() && timer.elapsed() < 3000) {
		g_main_context_iteration(nullptr, FALSE);
		QCoreApplication::processEvents();
		usleep(2000);
	}
	return condition();
}

int main(int argc, char **argv) {
	QTemporaryDir tmp;
	if (!tmp.isValid()) {
		return 1;
	}
	root = tmp.path();
	/* A private XDG environment: our entries only, and nothing of the
	 * real desktop's is read or written. Set before Qt or GIO look. */
	const QString dataHome = root + "/data";
	const QString dataDirs = root + "/system";
	const QString flatpakData = dataHome + "/flatpak/exports/share";
	appsDir = dataDirs + "/applications";
	homeAppsDir = dataHome + "/applications";
	setenv("XDG_DATA_HOME", dataHome.toUtf8().constData(), 1);
	setenv("XDG_DATA_DIRS", (flatpakData + ":" + dataDirs).toUtf8().constData(), 1);
	setenv("XDG_CONFIG_HOME", (root + "/config").toUtf8().constData(), 1);
	setenv("HOME", root.toUtf8().constData(), 1);
	setenv("XDG_CURRENT_DESKTOP", "ZacOS9", 1);
	/* The fake dpkg-query below answers the test's own files itself: a full
	 * system's dpkg file database is large, and asking it for fifty temp
	 * paths takes longer than the query allows. /bin/true, asked for
	 * elsewhere, still goes to the real dpkg-query. */
	setenv("ZACOS9_TEST_VFS_ROOT", root.toUtf8().constData(), 1);
	const QString resourceRoot = root + "/resource-fixtures";
	setenv("ZACOS9_RESOURCE_TEST_ROOT", resourceRoot.toUtf8().constData(), 1);
	QDir().mkpath(appsDir);
	/* The control panels, as installed: Control Panels lists them. */
	for (const QFileInfo &entry : QDir(ZACOS9_DESKTOP_ENTRIES).entryInfoList({ "*.desktop" })) {
		QFile file(entry.filePath());
		if (file.open(QIODevice::ReadOnly) && file.readAll().contains("X-ZacOS9-ControlPanel")) {
			QFile::copy(entry.filePath(), appsDir + "/" + entry.fileName());
		}
	}
	QDir().mkpath(homeAppsDir);
	QDir().mkpath(resourceRoot + "/sounds/user/pack");
	QDir().mkpath(resourceRoot + "/sounds/system");
	QDir().mkpath(resourceRoot + "/support/user/appearance");
	QDir().mkpath(resourceRoot + "/support/system");
	QDir().mkpath(resourceRoot + "/startup/user");
	QDir().mkpath(resourceRoot + "/startup/system");
	QDir().mkpath(resourceRoot + "/dpkg");
	QDir().rmdir(resourceRoot + "/support/system");
	QFile::link("/etc", resourceRoot + "/support/system");
	writeEntry(resourceRoot + "/sounds/user/pack", "chime.wav", "sound data");
	writeEntry(resourceRoot + "/support/user/appearance", "theme.txt", "theme data");
	writeEntry(resourceRoot + "/startup/user", "enabled.desktop",
		"[Desktop Entry]\nType=Application\nName=Fixture Startup\nExec=sh -c secret-command\n");
	writeEntry(resourceRoot + "/startup/user", "disabled.desktop",
		"[Desktop Entry]\nType=Application\nName=Disabled Fixture\nExec=sh -c secret-command\nHidden=true\n");
	writeEntry(resourceRoot + "/startup/user", "network.desktop",
		"[Desktop Entry]\nType=Application\nName=Network Fixture\nExec=sh -c secret-command\n"
		"X-ZacOS9-NetworkMount=true\n");
	writeEntry(resourceRoot + "/dpkg", "status",
		"Package: other\nVersion: 1.0\n\nPackage: zacos9\nVersion: 0.1.27-fixture\n"
		"Status: install ok installed\n\n");
	QFile::link(resourceRoot + "/sounds/user/pack/chime.wav",
		resourceRoot + "/sounds/user/alias.wav");
	QFile::link("/etc/passwd", resourceRoot + "/sounds/user/escape");
	QFile::link(resourceRoot + "/sounds/user/missing",
		resourceRoot + "/sounds/user/broken");
	QFile::link(resourceRoot + "/sounds/user", resourceRoot + "/sounds/user/loop");
	QFile::link("/etc", resourceRoot + "/support/user/appearance/escape");
	const QString aptState = root + "/apt/extended_states";
	setenv("ZACOS9_APT_STATE", aptState.toUtf8().constData(), 1);
	writeEntry(root + "/apt", "extended_states",
		"Package: finder-auto-demo\nArchitecture: amd64\nAuto-Installed: 1\n\n"
		"Package: finder-auto-suite\nArchitecture: amd64\nAuto-Installed: 1\n\n");
	writeEntry(root + "/bin", "dpkg",
		"#!/bin/sh\n"
		"case \"$2\" in\n"
		"*/automatic.desktop|*/auto-terminal.desktop) printf 'finder-auto-demo:amd64: %s\\n' \"$2\" ;;\n"
		"*/suite.desktop) printf 'finder-auto-suite:amd64: %s\\n' \"$2\" ;;\n"
		"*/manual.desktop|*/qps.desktop) printf 'finder-manual-demo: %s\\n' \"$2\" ;;\n"
		"*) exec /usr/bin/dpkg \"$@\" ;;\n"
		"esac\n");
	/* appdb asks once for every desktop entry and its Exec= program, and
	 * once for their versions: answer all the paths in the one call. */
	writeEntry(root + "/bin", "dpkg-query",
		"#!/bin/sh\n"
		"[ -n \"${ZACOS9_TEST_PKG_LOG:-}\" ] && printf '%s\\n' \"$*\" >> \"$ZACOS9_TEST_PKG_LOG\"\n"
		"case \"$1\" in\n"
		"-S)\n"
		"	sleep 0.1\n"
		"	shift\n"
		"	rest=\n"
		"	status=1\n"
		"	for path in \"$@\"; do\n"
		"		case \"$path\" in\n"
		"		*/automatic.desktop|*/auto-terminal.desktop) printf 'finder-auto-demo:amd64: %s\\n' \"$path\"; status=0 ;;\n"
		"		*/suite.desktop) printf 'finder-auto-suite:amd64: %s\\n' \"$path\"; status=0 ;;\n"
		"		*/manual.desktop|*/qps.desktop) printf 'finder-manual-demo: %s\\n' \"$path\"; status=0 ;;\n"
		"		\"$ZACOS9_TEST_VFS_ROOT\"/*) : ;;\n"
		"		*) rest=\"$rest $path\" ;;\n"
		"		esac\n"
		"	done\n"
		"	if [ -n \"$rest\" ]; then\n"
		"		/usr/bin/dpkg-query -S $rest\n"
		"		[ $? = 0 ] && status=0\n"
		"	fi\n"
		"	exit $status ;;\n"
		"-W)\n"
		"	format=${2#-f=}\n"
		"	shift 2\n"
		"	# The whole installed set, for source-package ownership.\n"
		"	if [ $# -eq 0 ]; then\n"
		"		printf 'finder-suite\\t\\tinstall ok installed\\n'\n"
		"		printf 'finder-auto-suite\\tfinder-suite\\tinstall ok installed\\n'\n"
		"		printf 'finder-auto-demo\\t\\tinstall ok installed\\n'\n"
		"		printf 'finder-manual-demo\\t\\tinstall ok installed\\n'\n"
		"		exit 0\n"
		"	fi\n"
		"	rest=\n"
		"	for package in \"$@\"; do\n"
		"		case \"$package\" in\n"
		"		finder-auto-demo|finder-auto-demo:*) printf 'finder-auto-demo\\t1.0\\t\\n' ;;\n"
		"		finder-auto-suite|finder-auto-suite:*) printf 'finder-auto-suite\\t1.0\\tfinder-suite\\n' ;;\n"
		"		finder-manual-demo|finder-manual-demo:*) printf 'finder-manual-demo\\t1.0\\t\\n' ;;\n"
		"		*) rest=\"$rest $package\" ;;\n"
		"		esac\n"
		"	done\n"
		"	[ -n \"$rest\" ] && exec /usr/bin/dpkg-query -W -f=\"$format\" $rest\n"
		"	exit 0 ;;\n"
		"esac\n"
		"exec /usr/bin/dpkg-query \"$@\"\n");
	/* GIO drops a desktop entry whose Exec program isn't on PATH; the
	 * Mac Classic Apps launchers run zacos9-executor. */
	writeEntry(root + "/bin", "zacos9-executor", "#!/bin/sh\nexit 0\n");
	for (const QString name : { "dpkg", "dpkg-query", "zacos9-executor" }) {
		QFile::setPermissions(root + "/bin/" + name,
			QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
	}
	setenv("PATH", (root + "/bin:" + QString::fromLocal8Bit(qgetenv("PATH"))).toUtf8().constData(), 1);
	const QString pkgLog = root + "/dpkg-query.log";
	setenv("ZACOS9_TEST_PKG_LOG", pkgLog.toUtf8().constData(), 1);

	/* A QGuiApplication (not just QCoreApplication), offscreen: so icon
	 * resolution (QIcon::fromTheme, which needs a QPA platform to
	 * rasterize into) runs for real instead of skipping itself the way
	 * it does for a tool with no GUI platform at all. */
	QGuiApplication app(argc, argv);
	QStandardPaths::setTestModeEnabled(false);
	/* The build tree's assets, not a zacos9 installed on the host: the
	 * System Folder's Internet Search Sites and the alert sounds come
	 * from here. */
	const QString assets = sourceTreePath("assets");
	if (!assets.isEmpty()) {
		qputenv("ZACOS9_DATA", assets.toUtf8());
	}

	/* ---- pasted custom icons ------------------------------------------ */
	const QString iconFixture = root + "/custom-icon-fixture.dat";
	writeEntry(root, "custom-icon-fixture.dat", "fixture");
	QImage pasted(48, 24, QImage::Format_ARGB32);
	pasted.fill(0xffff0000);
	check(writeCustomIconImage(iconFixture, pasted),
		"a pasted picture is stored as a bounded custom icon");
	const QImage storedIcon = customIconImage(iconFixture);
	check(storedIcon.size() == QSize(32, 32) &&
		storedIcon.pixel(16, 16) == 0xffff0000 && qAlpha(storedIcon.pixel(0, 0)) == 0,
		"custom icons persist as centered 32x32 transparent PNGs");
	const auto iconItem = makeItem(QFileInfo(iconFixture));
	check(iconItem && iconItem->customIcon32.size() == 32 * 32 &&
		iconItem->customIcon32[16 * 32 + 16] == 0xffff0000,
		"Finder items use the persisted custom icon");
	check(!writeCustomIconImage(iconFixture, QImage()),
		"an empty Clipboard image is rejected without replacing the icon");
	check(!writeCustomIconImage(iconFixture, QImage(4097, 1, QImage::Format_ARGB32)),
		"oversized pictures are rejected before encoding");
	check(clearCustomIconImage(iconFixture) && customIconImage(iconFixture).isNull(),
		"clearing a custom icon removes its persisted metadata");

	/* ---- classic Mac folder and file icons ----------------------------- */
	/* The icon a Mac OS 9 folder carries in Icon\r's resource fork, kept
	 * by StuffIt extraction as an AppleDouble ._Icon\r companion. */
	QByteArray icl8(32 * 32, char(0x2A)); /* standard palette: #CCCCFF */
	QByteArray icn(128, '\0');
	icn += QByteArray(128, char(0xFF));
	icn[128] = char(0x7F); /* (0, 0) stays transparent */
	const QByteArray classicFork = resourceFork({
		MacResource{ "icl8", -16455, icl8 },
		MacResource{ "ICN#", -16455, icn },
	});
	const QString classicFolder = root + "/Mac Icon Folder";
	QDir().mkpath(classicFolder);
	check(writeBytes(classicFolder + "/Icon\r", QByteArray()) &&
		writeBytes(classicFolder + "/._Icon\r", appleDouble(classicFork)),
		"a folder gets the classic Icon\\r resource-fork pair");
	const QImage classicIcon = customIconImage(classicFolder);
	check(classicIcon.size() == QSize(32, 32) &&
		classicIcon.pixel(16, 16) == qRgb(0xCC, 0xCC, 0xFF) &&
		qAlpha(classicIcon.pixel(0, 0)) == 0,
		"a classic folder icon is decoded with its palette and mask");
	const auto classicItem = makeItem(QFileInfo(classicFolder));
	check(classicItem && classicItem->customIcon32.size() == 32 * 32 &&
		classicItem->customIcon32[16 * 32 + 16] == qRgb(0xCC, 0xCC, 0xFF),
		"Finder items use the classic folder icon");

	const QString classicFile = root + "/Mac Icon File.txt";
	writeEntry(root, "Mac Icon File.txt", "x");
	check(writeBytes(root + "/._Mac Icon File.txt", appleDouble(classicFork)),
		"a file gets its AppleDouble resource fork");
	const QImage classicFileIcon = customIconImage(classicFile);
	check(!classicFileIcon.isNull() &&
		classicFileIcon.pixel(16, 16) == qRgb(0xCC, 0xCC, 0xFF),
		"a file's classic resource-fork icon is shown too");

	const QString brokenFolder = root + "/Broken Mac Icon";
	QDir().mkpath(brokenFolder);
	writeBytes(brokenFolder + "/._Icon\r", QByteArray("not a resource fork"));
	check(customIconImage(brokenFolder).isNull(),
		"a malformed classic icon sidecar is ignored");

	/* ---- 68K Classic apps for Executor 2000 --------------------------- */
	const QString macApps = root + "/Mac Applications";
	QDir().mkpath(macApps + "/.finf");
	QDir().mkpath(macApps + "/.rsrc");
	auto classicApp = [&macApps](const QString &name, const QByteArray &fork,
			const QByteArray &creator = QByteArray(4, '\0')) {
		const QString path = macApps + "/" + name;
		writeBytes(path, "app");
		writeBytes(macApps + "/.finf/" + name,
			QByteArray("APPL") + creator + QByteArray(24, '\0'));
		if (!fork.isEmpty()) {
			writeBytes(macApps + "/.rsrc/" + name, fork);
		}
		return path;
	};
	const QString app68k = classicApp("68K App", resourceFork({
		MacResource{ "CODE", 0, QByteArray(16, '\0') },
		MacResource{ "CODE", 1, QByteArray(16, '\0') },
		MacResource{ "cfrg", 0, QByteArray(16, '\0') },
	}));
	const QString appPpc = classicApp("PPC App", resourceFork({
		MacResource{ "cfrg", 0, QByteArray(16, '\0') },
	}));
	const QString appOtherCode = classicApp("Other Code App", resourceFork({
		MacResource{ "CODE", 1, QByteArray(16, '\0') },
	}));
	const QString appBroken = classicApp("Broken Fork App", QByteArray("not a resource fork"));
	const QString appNoFork = classicApp("No Fork App", QByteArray());
	const QString appCodeType = classicApp("Code But Not App", resourceFork({
		MacResource{ "CODE", 0, QByteArray(16, '\0') },
	}));
	writeBytes(macApps + "/.finf/Code But Not App", QByteArray("TEXT") + QByteArray(28, '\0'));
	check(isClassicApplication(app68k) && isClassicApplication68k(app68k),
		"a classic app with CODE 0 runs natively in Executor 2000");
	check(isClassicApplication(appPpc) && !isClassicApplication68k(appPpc),
		"a PowerPC-only classic app stays with Old Dog");
	check(isClassicApplication(appOtherCode) && !isClassicApplication68k(appOtherCode),
		"CODE without resource 0 is not a 68K launchable app");
	check(isClassicApplication(appBroken) && !isClassicApplication68k(appBroken),
		"a malformed resource fork is not treated as 68K");
	check(isClassicApplication(appNoFork) && !isClassicApplication68k(appNoFork),
		"an app with no resource fork stays with Old Dog");
	check(!isClassicApplication68k(appCodeType),
		"a non-APPL file with CODE 0 is not a classic app");

	const QString simpleText = classicApp("SimpleText", resourceFork({
		MacResource{ "CODE", 0, QByteArray(16, '\0') },
	}), "ttxt");
	classicApp("A PPC Text App", resourceFork({
		MacResource{ "cfrg", 0, QByteArray(16, '\0') },
	}), "ttxt");
	const QString notes = macApps + "/Notes";
	writeBytes(notes, "text");
	writeBytes(macApps + "/.finf/Notes",
		QByteArray("TEXT") + QByteArray("ttxt") + QByteArray(24, '\0'));
	const QString wildDoc = macApps + "/Stack";
	writeBytes(wildDoc, "stack");
	writeBytes(macApps + "/.finf/Stack",
		QByteArray("STAK") + QByteArray("WILD") + QByteArray(24, '\0'));
	QByteArray docType, docCreator;
	check(classicFileInfo(notes, &docType, &docCreator) &&
		docType == "TEXT" && docCreator == "ttxt",
		"a classic document's .finf gives its type and creator");
	const QByteArray oldRoot = qgetenv("ZACOS9_EXECUTOR_DIR");
	qputenv("ZACOS9_EXECUTOR_DIR", macApps.toUtf8());
	check(classicApplicationForDocument(notes) == simpleText,
		"a classic document finds its 68K application by creator");
	check(classicApplicationForDocument(wildDoc).isEmpty(),
		"a document whose application is PowerPC-only finds no native app");
	if (oldRoot.isNull()) {
		qunsetenv("ZACOS9_EXECUTOR_DIR");
	} else {
		qputenv("ZACOS9_EXECUTOR_DIR", oldRoot);
	}

	/* ---- Mac Classic Apps and the Mac Classic App Installer ----------- */
	const QString classicRoot = root + "/Classic";
	const QString classicApps = classicRoot + "/Applications";
	QDir().mkpath(classicApps + "/.finf");
	QDir().mkpath(classicApps + "/.rsrc");
	auto storeClassicApp = [&classicApps](const QString &name, const QByteArray &fork,
			const QByteArray &creator = QByteArray(4, '\0')) {
		const QString path = classicApps + "/" + name;
		writeBytes(path, "app");
		writeBytes(classicApps + "/.finf/" + name,
			QByteArray("APPL") + creator + QByteArray(24, '\0'));
		if (!fork.isEmpty()) {
			writeBytes(classicApps + "/.rsrc/" + name, fork);
		}
		return path;
	};
	storeClassicApp("Mac Classic App", resourceFork({
		MacResource{ "CODE", 0, QByteArray(16, '\0') },
	}));
	storeClassicApp("Mac PPC App", resourceFork({
		MacResource{ "cfrg", 0, QByteArray(16, '\0') },
	}));
	const QByteArray oldExecutorDir = qgetenv("ZACOS9_EXECUTOR_DIR");
	qputenv("ZACOS9_EXECUTOR_DIR", classicRoot.toUtf8());
	check(syncMacClassicApps(), "syncing installs a launcher for a 68K app in Classic/Applications");
	const QString entriesDir = homeAppsDir;
	const QStringList entries = QDir(entriesDir).entryList(
		{ "macclassic-*.desktop" }, QDir::Files);
	check(entries.size() == 1, "one launcher is written, not one for the PPC-only app");
	QString entryBody;
	if (!entries.isEmpty()) {
		QFile f(entriesDir + "/" + entries.first());
		if (f.open(QIODevice::ReadOnly)) {
			entryBody = QString::fromUtf8(f.readAll());
		}
	}
	check(entryBody.contains("Name=Mac Classic App\n") &&
		entryBody.contains("Exec=zacos9-executor --open \"" + classicApps +
			"/Mac Classic App\"") &&
		entryBody.contains("Categories=X-ZacOS9-MacClassicApp;"),
		"its launcher runs Executor 2000 and carries the Mac Classic Apps category");
	check(!syncMacClassicApps(),
		"syncing again leaves an unchanged launcher alone");

	/* Staging an installer creates a Macintosh HD volume holding the
	 * installer and an empty Applications folder. */
	QDir().mkpath(classicRoot + "/.finf");
	QDir().mkpath(classicRoot + "/.rsrc");
	const QString installer = classicRoot + "/Install Test App";
	writeBytes(installer, "installer");
	writeBytes(classicRoot + "/.finf/Install Test App",
		QByteArray("APPL") + QByteArray("test") + QByteArray(24, '\0'));
	writeBytes(classicRoot + "/.rsrc/Install Test App", resourceFork({
		MacResource{ "CODE", 0, QByteArray(16, '\0') },
	}));
	check(looksLikeMacInstaller(installer) &&
		looksLikeMacInstaller(classicRoot + "/My Setup") &&
		!looksLikeMacInstaller(classicApps + "/Mac Classic App"),
		"installer-like names are recognized for direct opening");
	QString staging, stagingError;
	check(prepareMacInstallStaging(installer, &staging, &stagingError) &&
		QFileInfo(staging + "/Applications").isDir() &&
		QFileInfo(staging + "/Install Test App").isFile() &&
		QFileInfo(staging + "/.finf/Install Test App").isFile() &&
		QFileInfo(staging + "/.rsrc/Install Test App").isFile(),
		"an installer is staged with its .finf and .rsrc sidecars on a Macintosh HD volume");
	if (!staging.isEmpty()) {
		const QString installed = staging + "/Applications/Installed Classic";
		writeBytes(installed, "installed");
		QDir().mkpath(staging + "/Applications/.finf");
		writeBytes(staging + "/Applications/.finf/Installed Classic",
			QByteArray("APPL") + QByteArray(4, '\0') + QByteArray(24, '\0'));
		QDir().mkpath(staging + "/Applications/.rsrc");
		writeBytes(staging + "/Applications/.rsrc/Installed Classic", resourceFork({
			MacResource{ "CODE", 0, QByteArray(16, '\0') },
		}));
		QString collectError;
		const QStringList added = collectMacInstalledApps(staging, "Install Test App",
			&collectError);
		check(added == QStringList{ "Installed Classic" } &&
			QFileInfo(classicApps + "/Installed Classic").isFile() &&
			QFileInfo(classicApps + "/.rsrc/Installed Classic").isFile() &&
			!QFileInfo::exists(staging),
			"an installed 68K app is moved into Classic/Applications and the staging volume removed");
		check(QFileInfo::exists(entriesDir) &&
			(syncMacClassicApps(), QDir(entriesDir).entryList(
				{ "macclassic-*.desktop" }, QDir::Files).size() >= 1),
			"the installed app is registered with the sync");
		const QStringList afterInstall = QDir(entriesDir).entryList(
			{ "macclassic-*.desktop" }, QDir::Files);
		bool hasInstalled = false;
		for (const QString &f : afterInstall) {
			QFile file(entriesDir + "/" + f);
			if (file.open(QIODevice::ReadOnly) &&
					QString::fromUtf8(file.readAll()).contains("Name=Installed Classic\n")) {
				hasInstalled = true;
			}
		}
		check(hasInstalled, "the installed app has its own Mac Classic Apps launcher");
	}
	const QString ppcInstaller = classicRoot + "/Install PPC App";
	writeBytes(ppcInstaller, "ppc installer");
	writeBytes(classicRoot + "/.finf/Install PPC App",
		QByteArray("APPL") + QByteArray(4, '\0') + QByteArray(24, '\0'));
	writeBytes(classicRoot + "/.rsrc/Install PPC App", resourceFork({
		MacResource{ "cfrg", 0, QByteArray(16, '\0') },
	}));
	QString ppcStaging, ppcError;
	check(!prepareMacInstallStaging(ppcInstaller, &ppcStaging, &ppcError) &&
		ppcError.contains("PowerPC"),
		"a PowerPC-only installer is sent to Old Dog, not staged for Executor");

	/* A file on a read-only HFS image mount maps back to the image and its
	 * path inside it, and an extracted app moves into Mac Classic Apps. */
	const QString imageMount = root + "/mounted-mac";
	QDir().mkpath(imageMount);
	writeBytes(imageMount + "/PageMaker 2.0a", QByteArray());
	const QString imagePath = root + "/Program.dsk";
	writeBytes(imagePath, "image");
	const QString records = root + "/mac-records";
	QDir().mkpath(records);
	writeEntry(records, "7-1.json", QString::fromUtf8(QJsonDocument(QJsonObject{
		{ "path", imageMount },
		{ "paths", QJsonArray{ imageMount } },
		{ "name", "Program Disk" },
		{ "device", "/dev/loop99" },
		{ "backingImage", imagePath },
	}).toJson(QJsonDocument::Compact)));
	const QByteArray oldRecords = qgetenv("ZACOS9_MAC_MOUNT_RECORDS");
	qputenv("ZACOS9_MAC_MOUNT_RECORDS", records.toUtf8());
	QString mappedImage, mappedEntry;
	check(macVolumeImageForPath(imageMount + "/PageMaker 2.0a",
			&mappedImage, &mappedEntry) &&
		mappedImage == imagePath && mappedEntry == "PageMaker 2.0a",
		"a file inside a mounted Mac image maps to its backing image and entry");
	QString mountedImage, mountedLabel;
	check(macVolumeImageForMount(imageMount, &mountedImage, &mountedLabel) &&
		mountedImage == imagePath && mountedLabel == "Program Disk",
		"a mounted Mac image's root maps to its backing image and label");

	/* The TIME Almanac case: dropping the mounted volume on Applications
	 * extracts its main 68K app, not helper apps or the disc's data. */
	const QString volumeImagePath = root + "/Time Almanac.iso";
	writeBytes(volumeImagePath, makeTestHfsVolume());
	QStringList installedFromVolume, handoffFromVolume;
	QString volumeInstallError;
	check(installMacVolumeApplications(volumeImagePath, "TIME Almanac",
			&installedFromVolume, &handoffFromVolume, &volumeInstallError) &&
		installedFromVolume == QStringList{ "1994 TIME Almanac" } &&
		handoffFromVolume.isEmpty() && volumeInstallError.isEmpty() &&
		QFileInfo(classicApps + "/1994 TIME Almanac").isFile() &&
		QFileInfo(classicApps + "/.finf/1994 TIME Almanac").isFile() &&
		QFileInfo(classicApps + "/.rsrc/1994 TIME Almanac").isFile() &&
		!QFileInfo::exists(classicApps + "/TeachText for System 7"),
		"dragging a mounted Mac disk image to Applications installs its main 68K app");
	const std::vector<MacClassicApp> installedApps = macClassicApps();
	check(installedApps.size() >= 2 &&
		std::any_of(installedApps.begin(), installedApps.end(),
			[](const MacClassicApp &a) { return a.name == "1994 TIME Almanac"; }),
		"the app installed from the disk image is registered in Mac Classic Apps");
	QStringList noAppsInstalled, noAppsHandoff;
	QString noAppsError;
	writeBytes(root + "/Empty.dsk", QByteArray(1024, '\0'));
	check(!installMacVolumeApplications(root + "/Empty.dsk", "Empty",
			&noAppsInstalled, &noAppsHandoff, &noAppsError) &&
		!noAppsError.isEmpty(),
		"a disk image with no classic applications reports why it wasn't installed");
	if (oldRecords.isNull()) {
		qunsetenv("ZACOS9_MAC_MOUNT_RECORDS");
	} else {
		qputenv("ZACOS9_MAC_MOUNT_RECORDS", oldRecords);
	}
	const QString importDir = root + "/mac-import";
	QDir().mkpath(importDir + "/.finf");
	QDir().mkpath(importDir + "/.rsrc");
	writeBytes(importDir + "/Mounted Classic", "app");
	writeBytes(importDir + "/.finf/Mounted Classic",
		QByteArray("APPL") + QByteArray(4, '\0') + QByteArray(24, '\0'));
	writeBytes(importDir + "/.rsrc/Mounted Classic", resourceFork({
		MacResource{ "CODE", 0, QByteArray(16, '\0') },
	}));
	writeBytes(importDir + "/Mounted Support", "support");
	writeBytes(importDir + "/.finf/Mounted Support",
		QByteArray("PICT") + QByteArray(4, '\0') + QByteArray(24, '\0'));
	writeBytes(importDir + "/.rsrc/Mounted Support", resourceFork({
		MacResource{ "PICT", 128, QByteArray(16, '\0') },
	}));
	QString placeError;
	const QString placed = placeExtractedClassicApp(importDir + "/Mounted Classic",
		false, &placeError);
	check(placed == classicApps + "/Mounted Classic" &&
		QFileInfo(classicApps + "/Mounted Classic").isFile() &&
		QFileInfo(classicApps + "/.rsrc/Mounted Classic").isFile() &&
		QFileInfo(classicApps + "/.finf/Mounted Classic").isFile() &&
		QFileInfo(classicApps + "/Mounted Support").isFile() &&
		QFileInfo(classicApps + "/.rsrc/Mounted Support").isFile() &&
		QFileInfo(classicApps + "/.finf/Mounted Support").isFile() &&
		placeError.isEmpty(),
		"an app extracted from a mounted Mac image and its support files go into Mac Classic Apps");
	/* Keep ZACOS9_EXECUTOR_DIR on this test's Classic folder while the
	 * application list is built, then restore it with the rest. */

	/* Mac OS 8.5 grouped those resources in an 'icns' icon suite. */
	QByteArray suiteEntries;
	suiteEntries += "icl8";
	append32(suiteEntries, 8 + icl8.size());
	suiteEntries += icl8;
	suiteEntries += "ICN#";
	append32(suiteEntries, 8 + icn.size());
	suiteEntries += icn;
	QByteArray suite("icns");
	append32(suite, 8 + suiteEntries.size());
	suite += suiteEntries;
	const QByteArray suiteFork = resourceFork({
		MacResource{ "icns", -16455, suite },
	});
	const QString suiteFolder = root + "/Mac Suite Folder";
	QDir().mkpath(suiteFolder + "/.rsrc");
	check(writeBytes(suiteFolder + "/Icon\r", QByteArray()) &&
		writeBytes(suiteFolder + "/.rsrc/Icon\r", suiteFork),
		"a folder gets an icns icon suite in a Netatalk rsrc folder");
	const QImage suiteIcon = customIconImage(suiteFolder);
	check(!suiteIcon.isNull() && suiteIcon.size() == QSize(32, 32) &&
		suiteIcon.pixel(16, 16) == qRgb(0xCC, 0xCC, 0xFF) &&
		qAlpha(suiteIcon.pixel(0, 0)) == 0,
		"an icns icon suite is decoded with its palette and mask");
	const auto suiteItem = makeItem(QFileInfo(suiteFolder));
	check(suiteItem && suiteItem->customIcon32.size() == 32 * 32 &&
		suiteItem->customIcon32[16 * 32 + 16] == qRgb(0xCC, 0xCC, 0xFF),
		"Finder items use an icns suite icon");

	QByteArray badSuite("icns");
	append32(badSuite, 4);
	const QString badSuiteFolder = root + "/Broken Suite Folder";
	QDir().mkpath(badSuiteFolder + "/.rsrc");
	check(writeBytes(badSuiteFolder + "/Icon\r", QByteArray()) &&
		writeBytes(badSuiteFolder + "/.rsrc/Icon\r", resourceFork({
			MacResource{ "icns", -16455, badSuite },
		})) && customIconImage(badSuiteFolder).isNull(),
		"a malformed icns icon suite is ignored");

	/* ---- discovery ---------------------------------------------------- */
	writeEntry(appsDir, "simpletext.desktop", entry("SimpleText"));
	writeEntry(appsDir, "calculator.desktop",
		entry("Calculator", "/bin/true", "Categories=Utility;\n"));
	/* An app that also calls itself a development tool is not a utility
	 * just because it lists Utility too: ChatGPT's entry is
	 * "Utility;Development;". */
	writeEntry(appsDir, "chatgpt.desktop",
		entry("ChatGPT", "/bin/true", "Categories=Utility;Development;\n"));
	/* An entry written for this desktop only shows too. */
	writeEntry(appsDir, "ours-only.desktop", entry("Only Ours", "/bin/true", "OnlyShowIn=ZacOS9;\n"));
	/* What Applications leaves out: the system's own applications (listed
	 * when the ISO is built), ZacOS 9's own pieces, Wine's uninstallers. */
	writeEntry(dataDirs + "/zacos9", "base-applications",
		"builtin.desktop\nfoot.desktop\nflasher.desktop\nsystem-twin.desktop\n"
		"xscreensaver-settings.desktop\n");
	/* A utility ZacOS 9 ships (Applications > Utilities), though the
	 * system came with it. */
	writeEntry(appsDir, "flasher.desktop",
		entry("Disk Flasher", "/bin/true", "Categories=Utility;X-ZacOS9-Utility;\n"));
	writeEntry(appsDir, "builtin.desktop", entry("Came With The System"));
	writeEntry(appsDir, "automatic.desktop", entry("Automatic Dependency"));
	writeEntry(appsDir, "manual.desktop", entry("Explicitly Installed"));
	/* An automatic package from the same source as a manual one is a
	 * metapackage or transitional package's component: installing
	 * "libreoffice" or "keepassxc" leaves its desktop entries there. */
	writeEntry(appsDir, "suite.desktop",
		entry("Suite App", "/bin/true", "Categories=Graphics;\n"));
	/* System is not enough to move an application of another kind out of
	 * Applications. */
	writeEntry(appsDir, "system-game.desktop",
		entry("System Game", "/bin/true", "Categories=Game;System;\n"));
	/* A desktop environment's terminal: an automatic dependency, but
	 * still a tool installed since the system. */
	writeEntry(appsDir, "auto-terminal.desktop",
		entry("Auto Terminal", "/bin/true", "Categories=System;TerminalEmulator;\n"));
	writeEntry(appsDir, "system-twin.desktop",
		entry("SimpleText", "/bin/true", "Categories=System;\n"));
	for (const auto &utility : std::vector<std::pair<QString, QString>>{
			{ "qps", "System" }, { "pcmanfm-qt", "FileManager;Utility;Core;Qt" },
			{ "pcmanfm-qt-desktop-pref", "Settings;Qt;DesktopSettings" },
			{ "mc", "ConsoleOnly;Utility;FileManager;System;FileTools" },
			{ "mcedit", "Utility;TextEditor" },
			{ "xscreensaver-settings", "Settings;DesktopSettings;Security" },
			{ "system-config-printer", "Settings;System;Printing" } }) {
		writeEntry(appsDir, utility.first + ".desktop",
			entry(utility.first, "/bin/true", "Categories=" + utility.second + ";\n"));
	}
	writeEntry(appsDir, "zacos9-somepanel.desktop", entry("A ZacOS Panel"));
	/* One of ZacOS 9's own that it files in Utilities (Disk Setup). */
	writeEntry(appsDir, "zacos9-diskthing.desktop", entry("A ZacOS Disk Tool", "/bin/true",
		"Categories=System;Utility;X-ZacOS9-Utility;\nOnlyShowIn=ZacOS9;\n"));
	/* Disk Setup's entry names no Icon=: its icon is in the built-in set. */
	writeEntry(appsDir, "zacos9-disksetup.desktop", entry("Disk Setup", "/bin/true",
		"Categories=System;Utility;X-ZacOS9-Utility;\nOnlyShowIn=ZacOS9;\n"));
	writeEntry(homeAppsDir + "/wine/Programs/Notepad Plus", "Notepad Plus.desktop",
		entry("Notepad Plus", "env WINEPREFIX=/nonexistent wine C:\\\\np.exe"));
	writeEntry(homeAppsDir + "/wine/Programs/Notepad Plus", "Uninstall Notepad Plus.desktop",
		entry("Uninstall Notepad Plus", "env WINEPREFIX=/nonexistent wine C:\\\\unins.exe"));
	/* Every way an entry asks not to be shown. */
	writeEntry(appsDir, "hidden.desktop",
		"[Desktop Entry]\nType=Application\nName=Hidden One\n"
		"Exec=/bin/true\nHidden=true\n");
	writeEntry(appsDir, "nodisplay.desktop",
		"[Desktop Entry]\nType=Application\nName=NoDisplay One\n"
		"Exec=/bin/true\nNoDisplay=true\n");
	writeEntry(appsDir, "othershell.desktop",
		"[Desktop Entry]\nType=Application\nName=Only Elsewhere\n"
		"Exec=/bin/true\nOnlyShowIn=GNOME;\n");
	writeEntry(appsDir, "notus.desktop",
		"[Desktop Entry]\nType=Application\nName=Not Here\n"
		"Exec=/bin/true\nNotShowIn=ZacOS9;\n");
	writeEntry(appsDir, "missingbin.desktop",
		entry("Missing Binary", "/bin/true", "TryExec=/nonexistent/program\n"));
	settle();

	/* Package ownership is asked once for all of them, not once per
	 * application (one dpkg process per desktop entry and Exec= program
	 * was minutes on a slow disk). */
	{
		QFile log(pkgLog);
		QStringList calls;
		if (log.open(QIODevice::ReadOnly)) {
			calls = QString::fromUtf8(log.readAll()).split('\n', Qt::SkipEmptyParts);
		}
		int ownerCalls = 0;
		for (const QString &call : calls) {
			ownerCalls += call.startsWith(QLatin1String("-S "));
		}
		check(ownerCalls >= 1 && ownerCalls <= 2,
			"package ownership is one dpkg-query for every application");
	}
	bool allNamed = true;
	for (const AppEntry &app : appList()) {
		allNamed &= !app.name.isEmpty() && !app.folderName.isEmpty();
	}
	check(allNamed, "every discovered application has a complete name");

	/* A caller answered during a refresh must get the previous whole
	 * list, never the one being built (the Finder used to draw launchers
	 * whose names had not been worked out yet). */
	{
		const int before = static_cast<int>(appList().size());
		writeEntry(appsDir, "late.desktop", entry("Late Arrival", "/bin/true"));
		int during = -1;
		bool fired = false;
		QTimer::singleShot(10, [&during, &fired] {
			during = static_cast<int>(appList().size());
			fired = true;
		});
		appRefresh();
		check(fired, "the refresh serves events while dpkg answers");
		check(during == before,
			"a list asked for during a refresh is the previous whole one");
		check(static_cast<int>(appList().size()) == before + 1,
			"and the one after it has the new application");
	}

	QStringList apps = namesIn(vfsPathFor("applications"));
	const QString systemFolder = vfsPathFor("system-folder");
	const QStringList systemNames = namesIn(systemFolder);
	for (const QString name : { "Sounds", "Startup Items", "Shutdown Items",
			"Application Support", "Device Drivers", "Network", "System Logs",
			"Software Components", "Extensions", "Extensions (Disabled)",
			"Zac Menu Items", "Zac Menu Items (Disabled)", "System Information", "Extensions Manager", "Favorites" }) {
		check(systemNames.contains(name), "System Folder contains " + name);
	}
	check(vfsOpensAs(vfsPathFor("system-folder/shutdown-items")) ==
			dataHome + "/zacos9/Shutdown Items",
		"Shutdown Items stands for the folder zacos9-shutdown-items runs");
	check(vfsOpensAs(vfsPathFor("system-folder/zac-menu-items")) ==
			root + "/config/zacos9/ZacOS 9 Menu Items",
		"Zac Menu Items stands for the folder the Zac menu reads");
	check(vfsOpensAs(vfsPathFor("system-folder/zac-menu-items-disabled")) ==
			root + "/config/zacos9/ZacOS 9 Menu Items (Disabled)",
		"Zac Menu Items (Disabled) is beside it, where the Zac menu doesn't look");
	check(!namesIn(vfsPathFor("applications/utilities")).contains("System Information") &&
		!namesIn(vfsPathFor("applications/utilities")).contains("Extensions Manager"),
		"the trusted System Information and Extensions Manager launchers stay in the System Folder");
	const QString sounds = vfsPathFor("system-folder/sounds");
	const QString userSounds = pathNamed(sounds, "User");
	check(!userSounds.isEmpty() && !pathNamed(sounds, "Computer").isEmpty(),
		"sound roots are discovered at runtime as virtual collections");
	const QString pack = pathNamed(userSounds, "pack");
	const QString sound = pathNamed(pack, "chime.wav");
	check(!pack.isEmpty() && !sound.isEmpty(),
		"allowlisted sound descendants retain virtual identities");
	check(vfsIsSounds(sounds) && vfsIsSounds(userSounds) &&
		!vfsIsSounds(pathNamed(sounds, "Computer")),
		"Sounds and its User collection are where a dragged alert sound goes");
	check(vfsAcceptsDrops(sounds) && vfsAcceptsDrops(userSounds) &&
		!vfsAcceptsDrops(pathNamed(sounds, "Computer")) && !vfsAcceptsDrops(pack),
		"they take a dragged sound; the installed set and a subfolder do not");
	check(pathNamed(userSounds, "alias.wav") != QString(),
		"a symlink resolving inside an allowlisted source remains browsable");
	check(pathNamed(userSounds, "escape").isEmpty() &&
		pathNamed(userSounds, "broken").isEmpty() &&
		pathNamed(userSounds, "loop").isEmpty(),
		"broken, looping and out-of-root symlinks are not exposed");
	const QString support = vfsPathFor("system-folder/application-support");
	const QString userSupport = pathNamed(support, "User");
	check(!userSupport.isEmpty() && pathNamed(support, "Computer").isEmpty() &&
		pathNamed(pathNamed(userSupport, "appearance"), "escape").isEmpty(),
		"support aliases reject symlinks that escape the allowlisted root");
	QString soundSource;
	QString directResourceSource;
	const bool directResourceOpen = resourceOpenPath("sounds", "user:pack/chime.wav",
		&directResourceSource);
	check(vfsResourceOpenPath(sound, &soundSource) &&
		soundSource == resourceRoot + "/sounds/user/pack/chime.wav",
		"an alias opens only after canonical-root validation (" + soundSource + ", " +
			(vfsNode(sound) ? vfsNode(sound)->resourceProvider + ":" +
				vfsNode(sound)->resourceKey + ":" +
				QString::number(vfsNode(sound)->resourceDirectory) : QStringLiteral("no node")) +
			", direct=" + QString::number(directResourceOpen) + ':' + directResourceSource +
			", root=" + resourceTestFixtureRoot() + ")");
	check(vfsRealCounterpart(sound).isEmpty() && vfsOpensAs(pack).isEmpty(),
		"resource aliases cannot escape to unrestricted filesystem navigation");
	check(!vfsCanRename(pack) && !vfsCanRename(sound) && !vfsCanDelete(pack) &&
		!vfsAcceptsDrops(pack) && !vfsSetLabel(sound, 2) &&
		!vfsRename(sound, "renamed.wav") && !vfsIsAppFolder(sound),
		"read-only resource capabilities reject rename, delete, labels, drops and app-trash handling");
	QStringList resourceInfo;
	QString resourceKind, resourceLocation, resourceSource, resourceAccess;
	const bool soundDetails = vfsResourceDetails(sound, &resourceInfo, &resourceKind,
		&resourceLocation, &resourceSource, &resourceAccess);
	check(soundDetails && resourceKind.contains("file", Qt::CaseInsensitive) &&
		resourceSource == soundSource &&
		resourceAccess.contains("read-only", Qt::CaseInsensitive) &&
		resourceLocation.contains("Sounds"),
		"resource Get Info reports its kind, location, source and effective access (" +
			resourceKind + ", " + resourceLocation + ", " + resourceSource + ", " +
			resourceAccess + ")");
	const QString startupItems = vfsPathFor("system-folder/startup-items");
	const QString startupEntry = pathNamed(startupItems, "Fixture Startup");
	check(!startupEntry.isEmpty() &&
		pathNamed(startupItems, "Disabled Fixture").isEmpty(),
		"startup discovery includes enabled entries and excludes disabled entries");
	const QString networkEntry = pathNamed(startupItems, "Network Fixture");
	const VNode *networkNode = vfsNode(networkEntry);
	check(!networkEntry.isEmpty() && networkNode &&
		networkNode->icon == PL_ICON_NETWORK_DISK,
		"a saved network disk wears the network-disk icon in Startup Items");
	vfsResourceDetails(startupEntry, &resourceInfo, &resourceKind, &resourceLocation,
		&resourceSource, &resourceAccess);
	check(resourceInfo.join('\n').contains("opens at login") &&
		!resourceInfo.join('\n').contains("secret-command"),
		"startup metadata never reveals or executes desktop-entry command text");
	check(vfsIsStartupItems(startupItems) && vfsAcceptsDrops(startupItems) &&
		vfsStartupItemsPath() == startupItems && !vfsIsStartupItems(startupEntry),
		"Startup Items is a drop target for applications");
	check(vfsStartupItemId(startupEntry) == "enabled.desktop" &&
		vfsStartupItemId(startupItems).isEmpty() &&
		vfsStartupItemId(vfsPathFor("system-folder/sounds")).isEmpty(),
		"each startup item names its desktop-file ID, so the Trash removes exactly that entry");
	const QString logs = vfsPathFor("system-folder/system-logs");
	check(pathNamed(logs, "Protected system logs") != QString(),
		"System Logs presents a protected-information explanation, not log contents");
	check(vfsNode(vfsPathFor("system-folder/sounds/../../etc")) == nullptr &&
		!vfsResourceOpenPath(vfsPathFor("system-folder/sounds/../../etc"), &soundSource) &&
		resourceChildren("untrusted-provider").empty(),
		"provider/path traversal attempts fail closed");
	const QStringList systemInfo = systemInformation();
	check(systemInfo.join('\n').contains("0.1.27-fixture") &&
		systemInfo.join('\n').contains("Distribution:") &&
		systemInfo.join('\n').contains("Kernel:") &&
		systemInfo.join('\n').contains("Processor:") &&
		systemInfo.join('\n').contains("Memory:") &&
		systemInfo.join('\n').contains("Storage devices:") &&
		systemInfo.join('\n').contains("Network:") &&
		systemInfo.join('\n').contains("Audio:") &&
		systemInfo.join('\n').contains("Loaded hardware drivers:") &&
		systemInfo.join('\n').contains("Uptime:"),
		"System Information reports installed version and the required hardware/system fields");
	check(!extensionInformation().isEmpty(),
		"Extensions discovery reports loaded drivers or an explicit unavailable state");
	const QString disabledExtensions = vfsPathFor("system-folder/extensions-disabled");
	check(!namesIn(disabledExtensions).isEmpty(),
		"Extensions (Disabled) always lists extensions or an explicit empty state");
	check(vfsLaunch(vfsPathFor("system-folder/system-information")) &&
		vfsLaunch(vfsPathFor("system-folder/extensions-manager")),
		"the only built-in launch actions are the two trusted provider windows");
	check(!vfsLaunch(vfsPathFor("system-folder/fonts")),
		"resource folders do not become launchable commands");
	QDir(resourceRoot + "/sounds/system").removeRecursively();
	check(pathNamed(sounds, "Computer").isEmpty(),
		"a source removed after startup disappears during lazy rediscovery");
	QDir(resourceRoot + "/sounds/user").removeRecursively();
	check(pathNamed(sounds, "No sound folders found") != QString(),
		"missing sound directories yield a safe informational entry");
	QDir().mkpath(resourceRoot + "/sounds/user/pack");
	writeEntry(resourceRoot + "/sounds/user/pack", "chime.wav", "sound data");
	QFile::link(resourceRoot + "/sounds/user/pack/chime.wav",
		resourceRoot + "/sounds/user/alias.wav");
	QFile::link("/etc/passwd", resourceRoot + "/sounds/user/escape");
	QFile::link(resourceRoot + "/sounds/user/missing",
		resourceRoot + "/sounds/user/broken");
	QFile::link(resourceRoot + "/sounds/user", resourceRoot + "/sounds/user/loop");

	check(apps.contains("SimpleText"), "an installed application appears in Applications");
	check(vfsName(vfsPathFor("applications/simpletext.desktop")) == "SimpleText",
		"a hidden system tool of the same name does not rename it");

	/* A custom icon given to an application through its virtual Get Info
	 * shows in Applications, like any other item's. */
	const QString simpleApp = pathNamed(vfsPathFor("applications"), "SimpleText");
	QImage appIcon(48, 24, QImage::Format_ARGB32);
	appIcon.fill(0xffff0000);
	check(writeCustomIconImage(simpleApp, appIcon),
		"an application accepts a custom icon through its virtual path");
	bool appIconShown = false;
	for (const auto &item : vfsList(vfsPathFor("applications"))) {
		if (item->path == simpleApp && item->customIcon32.size() == PL_ICON_LARGE * PL_ICON_LARGE) {
			appIconShown = item->customIcon32[16 * PL_ICON_LARGE + 16] == 0xffff0000;
		}
	}
	check(appIconShown, "Applications shows the application's custom icon");
	check(customIconImage(simpleApp).size() == QSize(PL_ICON_LARGE, PL_ICON_LARGE) &&
		customIconImage(simpleApp).pixel(16, 16) == 0xffff0000,
		"Get Info reads the same application icon");
	check(clearCustomIconImage(simpleApp), "an application's custom icon can be removed");
	check(!apps.contains("Calculator"),
		"an application the user installed as a utility is not loose in Applications");
	check(namesIn(vfsPathFor("applications/utilities")).contains("Calculator"),
		"it is in Applications > Utilities instead");
	check(apps.contains("ChatGPT") &&
			!namesIn(vfsPathFor("applications/utilities")).contains("ChatGPT"),
		"an app with another main category is in Applications, not Utilities");
	check(!apps.contains("Hidden One"), "Hidden=true is not shown");
	check(!apps.contains("NoDisplay One"), "NoDisplay=true is not shown");
	check(!apps.contains("Only Elsewhere"), "OnlyShowIn for another desktop is not shown");
	check(!apps.contains("Not Here"), "NotShowIn for this desktop is not shown");
	check(!apps.contains("Missing Binary"), "a failing TryExec is not shown");
	check(apps.contains("Utilities"), "Utilities is a folder in Applications");
	check(!apps.isEmpty() && apps.first() == "Utilities",
		"Utilities is pinned first, to be easy to find");
	check(apps.contains("Mac Classic Apps"), "Mac Classic Apps is a folder in Applications");
	check(!apps.contains("Mac Classic App") && !apps.contains("Installed Classic"),
		"classic apps are not loose in Applications");
	const QStringList macClassicMenu = namesIn(vfsPathFor("applications/mac-classic-apps"));
	check(macClassicMenu.contains("Mac Classic App") &&
		macClassicMenu.contains("Installed Classic") &&
		!macClassicMenu.contains("Mac PPC App"),
		"Applications > Mac Classic Apps lists the synced 68K apps, not PowerPC-only ones");
	const QString installedClassicPath = pathNamed(vfsPathFor("applications/mac-classic-apps"),
		"Installed Classic");
	const VNode *installedClassicNode = vfsNode(installedClassicPath);
	check(installedClassicPath.startsWith(vfsPathFor("applications/mac-classic-apps") + "/") &&
		installedClassicNode && installedClassicNode->kind == VKind::Launcher &&
		!installedClassicNode->appId.isEmpty(),
		"a Mac Classic Apps item is an application launcher");
	check(!apps.contains("Disk Flasher"), "a shipped utility is not loose in Applications");
	check(namesIn(vfsPathFor("applications/utilities")).contains("Disk Flasher"),
		"shipped tools are accessible in Applications > Utilities");
	check(!namesIn(vfsPathFor("applications/utilities")).contains("SimpleText"),
		"an ordinary application stays in Applications");
	check(!apps.contains("Automatic Dependency") && apps.contains("Explicitly Installed"),
		"automatic Debian dependencies stay out, explicit Debian installs stay in Applications");
	check(apps.contains("Suite App"),
		"a metapackage's automatic component stays in Applications");
	check(apps.contains("System Game"),
		"an application of another kind with a System category stays in Applications");
	check(appById("automatic.desktop") &&
		appById("automatic.desktop")->origin == "dpkg:finder-auto-demo",
		"architecture-qualified desktop ownership keeps a supported package uninstall identity");
	for (const QString name : { "qps", "pcmanfm-qt-desktop-pref", "mc",
			"mcedit", "system-config-printer" }) {
		check(!apps.contains(name) &&
				namesIn(vfsPathFor("applications/utilities")).contains(name),
			"a system tool the user installed is in Utilities: " + name);
	}
	check(!apps.contains("Auto Terminal") &&
			namesIn(vfsPathFor("applications/utilities")).contains("Auto Terminal"),
		"an automatic system tool installed since the system is in Utilities");
	check(!apps.contains("xscreensaver-settings") &&
			!namesIn(vfsPathFor("applications/utilities")).contains("xscreensaver-settings"),
		"a system tool on the installation image stays out of both");
	check(!apps.contains("pcmanfm-qt") &&
			namesIn(vfsPathFor("applications/utilities")).contains("pcmanfm-qt"),
		"a file manager the user installed as a utility is in Utilities");
	QString trashError;
	check(!appTrashQueue("qps.desktop", &trashError) && !trashError.isEmpty(),
		"system tools cannot be queued for uninstall");
	check(!appTrashQueue("automatic.desktop", &trashError) && !trashError.isEmpty(),
		"automatic dependencies cannot be queued for uninstall");
	check(vfsAcceptsDrops(vfsPathFor("applications/utilities")) &&
		vfsIsApplications(vfsPathFor("applications/utilities")),
		"Utilities is an application-installation drop target, as part of Applications");
	check(apps.contains("Only Ours"), "an entry for this desktop only is shown");
	check(!apps.contains("Came With The System"), "an application the system came with is not shown");
	check(!apps.contains("A ZacOS Panel"), "ZacOS 9's own entries are not shown");
	check(!apps.contains("A ZacOS Disk Tool") &&
			namesIn(vfsPathFor("applications/utilities")).contains("A ZacOS Disk Tool") &&
			!namesIn(vfsPathFor("applications/utilities")).contains("A ZacOS Panel"),
		"ZacOS 9's own utilities (Disk Setup) are in Applications > Utilities");
	const AppEntry *diskSetup = appById("zacos9-disksetup.desktop");
	const uint32_t *diskSetupIcon = pl_icon(PL_ICON_APP_DISKSETUP, PL_ICON_LARGE);
	check(diskSetup && diskSetupIcon &&
			diskSetup->icon32.size() == PL_ICON_LARGE * PL_ICON_LARGE &&
			std::equal(diskSetup->icon32.begin(), diskSetup->icon32.end(), diskSetupIcon),
		"Disk Setup shows its built-in icon");
	check(apps.contains("Notepad Plus"), "a Windows program installed through Wine is shown");
	check(!apps.contains("Uninstall Notepad Plus"), "its Wine uninstaller is not shown");
	const int markWatch = vfsOnChange([] {});
	writeEntry(root + "/apt", "extended_states",
		"Package: finder-auto-demo\nArchitecture: amd64\nAuto-Installed: 0\n");
	check(waitFor([&] { return namesIn(vfsPathFor("applications")).contains("Automatic Dependency"); }),
		"marking a dependency manual updates Applications without rewriting its launcher");
	writeEntry(root + "/apt", "extended_states",
		"Package: finder-auto-demo\nArchitecture: amd64\nAuto-Installed: 1\n\n");
	check(waitFor([&] { return !namesIn(vfsPathFor("applications")).contains("Automatic Dependency"); }),
		"marking an app automatic removes it from Applications");
	vfsOffChange(markWatch);

	/* Removing an app from Classic/Applications removes its launcher. */
	QFile::remove(classicApps + "/Installed Classic");
	QFile::remove(classicApps + "/.finf/Installed Classic");
	QFile::remove(classicApps + "/.rsrc/Installed Classic");
	QFile::remove(classicApps + "/Mounted Classic");
	QFile::remove(classicApps + "/.finf/Mounted Classic");
	QFile::remove(classicApps + "/.rsrc/Mounted Classic");
	QFile::remove(classicApps + "/Mounted Support");
	QFile::remove(classicApps + "/.finf/Mounted Support");
	QFile::remove(classicApps + "/.rsrc/Mounted Support");
	syncMacClassicApps();
	bool staleClassicEntry = false;
	for (const QString &f : QDir(entriesDir).entryList(
			{ "macclassic-*.desktop" }, QDir::Files)) {
		QFile file(entriesDir + "/" + f);
		if (file.open(QIODevice::ReadOnly) &&
				QString::fromUtf8(file.readAll()).contains("Name=Installed Classic\n")) {
			staleClassicEntry = true;
		}
	}
	check(!staleClassicEntry, "a removed classic app's launcher is removed by the sync");
	if (oldExecutorDir.isNull()) {
		qunsetenv("ZACOS9_EXECUTOR_DIR");
	} else {
		qputenv("ZACOS9_EXECUTOR_DIR", oldExecutorDir);
	}
	writeEntry(homeAppsDir, "automatic.desktop", entry("User Dependency Override"));
	settle();
	check(namesIn(vfsPathFor("applications")).contains("User Dependency Override"),
		"user-local launchers are kept even when overriding an automatic package");

	/* First Flatpak install creates the export directories after startup. */
	int appChanges = 0;
	appOnChange([&] { ++appChanges; });
	int folderChanges = 0;
	const int flatpakWatch = vfsOnChange([&] { ++folderChanges; });
	const QString flatpakApps = flatpakData + "/applications";
	const QString chaskiId = "com.a_chacon.chaski.desktop";
	const QString exported = dataHome + "/flatpak/app/chaski/export/share/applications";
	QDir().mkpath(flatpakData + "/icons/hicolor/64x64/apps");
	writeEntry(flatpakData + "/icons/hicolor", "index.theme",
		"[Icon Theme]\nName=Hicolor\nDirectories=64x64/apps\n"
		"[64x64/apps]\nSize=64\nType=Fixed\nContext=Applications\n");
	QImage flatpakIcon(64, 64, QImage::Format_ARGB32);
	flatpakIcon.fill(0xff123456);
	check(flatpakIcon.save(flatpakData + "/icons/hicolor/64x64/apps/com.a_chacon.chaski.png"),
		"the first Flatpak export supplies an application icon");
	writeEntry(exported, chaskiId, entry("Chaski", "/bin/true",
		"Categories=Network;News;\nIcon=com.a_chacon.chaski\nX-Flatpak=com.a_chacon.chaski\n"));
	QDir().mkpath(flatpakApps);
	check(QFile::link(exported + "/" + chaskiId, flatpakApps + "/" + chaskiId),
		"the Flatpak fixture exports a symlinked launcher");
	check(waitFor([&] { return appChanges > 0 && folderChanges > 0 && appById(chaskiId); }),
		"first Flatpak install is discovered automatically without manual refresh");
	if (const AppEntry *chaski = appById(chaskiId)) {
		check(chaski->name == "Chaski" && chaski->origin == "flatpak:com.a_chacon.chaski",
			"the newly exported app keeps its name and Flatpak identity");
		check(!chaski->icon32.empty(), "icons from a newly created Flatpak export tree resolve");
	}
	check(namesIn(vfsPathFor("applications")).contains("Chaski"),
		"the newly exported app appears in Applications");
	const int changesBeforeRemoval = appChanges;
	check(QFile::remove(flatpakApps + "/" + chaskiId), "the fixture removes the exported launcher");
	check(waitFor([&] { return appChanges > changesBeforeRemoval && !appById(chaskiId); }),
		"removing a Flatpak launcher refreshes Applications automatically");
	check(QDir().rmdir(flatpakApps), "the fixture removes its empty export applications directory");
	QDir().mkpath(flatpakApps);
	check(QFile::link(exported + "/" + chaskiId, flatpakApps + "/" + chaskiId),
		"the fixture recreates the export applications directory and launcher");
	check(waitFor([&] { return appById(chaskiId) &&
		namesIn(vfsPathFor("applications")).contains("Chaski"); }),
		"a replaced Flatpak export directory is watched again");
	QFile::remove(flatpakApps + "/" + chaskiId);
	check(waitFor([&] { return !appById(chaskiId); }),
		"removal after directory replacement is noticed");
	vfsOffChange(flatpakWatch);

	/* ---- the startup disk --------------------------------------------- */
	const QString sharedDocuments = root + "/Shared";
	QFile initialRegistry(vfsRegistryPath());
	check(initialRegistry.open(QIODevice::ReadOnly), "read the startup disk fixture registry");
	QJsonObject initialMapping = QJsonDocument::fromJson(initialRegistry.readAll()).object();
	initialRegistry.close();
	QJsonArray initialNodes = initialMapping.value("nodes").toArray();
	for (int i = 0; i < initialNodes.size(); ++i) {
		QJsonObject node = initialNodes[i].toObject();
		if (node.value("id").toString() == "shared-documents") {
			node.insert("backing", sharedDocuments);
			initialNodes[i] = node;
		}
	}
	initialMapping.insert("nodes", initialNodes);
	QSaveFile fixtureRegistry(vfsRegistryPath());
	const QByteArray mappingData = QJsonDocument(initialMapping).toJson();
	check(fixtureRegistry.open(QIODevice::WriteOnly) &&
		fixtureRegistry.write(mappingData) == mappingData.size() && fixtureRegistry.commit(),
		"Shared Documents uses a private fixture, not the host's /home/Shared");
	vfsRefresh();
	const QStringList expectedStartupItems{ "System Folder", "Applications", "Home" };
	QStringList volume = namesIn(vfsRoot());
	check(volume.contains("System Folder"), "the startup disk holds a System Folder");
	check(volume.contains("Applications"), "the startup disk holds Applications");
	check(!volume.contains("Documents"), "Documents is gone: Home holds it");
	check(volume.contains("Home"), "the startup disk holds the user's Home folder");
	check(!volume.contains("Utilities"), "Utilities lives inside Applications, not on the startup disk");
	check(volume == expectedStartupItems,
		"the startup disk lists exactly its curated items when Shared Documents is absent");
	check(QDir().mkdir(sharedDocuments), "create the private Shared Documents folder");
	vfsRefresh();
	check(namesIn(vfsRoot()) == (expectedStartupItems + QStringList{ "Shared Documents" }),
		"an existing Shared Documents folder appears exactly once on the startup disk");
	check(vfsRealCounterpart(vfsPathFor("shared-documents")) == sharedDocuments,
		"Shared Documents opens its configured real folder");
	check(QDir().rmdir(sharedDocuments), "remove the private Shared Documents folder");
	vfsRefresh();
	check(namesIn(vfsRoot()) == expectedStartupItems,
		"Shared Documents disappears when its backing folder is removed");
	for (const QString unix_ : { "usr", "etc", "bin", "var", "lib", "proc", "sys", "home" }) {
		check(!volume.contains(unix_), "the startup disk does not show /" + unix_);
	}

	QStringList system = namesIn(vfsPathFor("system-folder"));
	check(system.contains("Control Panels"), "the System Folder holds Control Panels");
	check(system.contains("Extensions"), "the System Folder holds Extensions");
	check(system.contains("Fonts"), "the System Folder holds Fonts");
	check(system.contains("Preferences"), "the System Folder holds Preferences");

	const VNode *sysNode = vfsNode(vfsPathFor("system-folder"));
	check(sysNode && sysNode->icon == PL_ICON_SYSTEM_FOLDER,
		"the System Folder has its own icon");
	const VNode *appsNode = vfsNode(vfsPathFor("applications"));
	const VNode *homeNode = vfsNode(vfsPathFor("home"));
	check(appsNode && appsNode->icon == PL_ICON_APPLICATIONS_FOLDER && homeNode &&
		homeNode->icon == PL_ICON_HOME_FOLDER, "Applications and Home have their own icons");
	const VNode *fontsNode = vfsNode(vfsPathFor("system-folder/fonts"));
	const VNode *favNode = vfsNode(vfsPathFor("system-folder/favorites"));
	const VNode *extNode = vfsNode(vfsPathFor("system-folder/extensions"));
	check(fontsNode && fontsNode->icon == PL_ICON_SF_FONTS && favNode && favNode->icon == PL_ICON_SF_FAVORITES &&
		extNode && extNode->icon == PL_ICON_SF_EXTENSIONS, "the System Folder's folders have their emblems");

	QStringList panels = namesIn(vfsPathFor("system-folder/control-panels"));
	check(panels.contains("Appearance") && panels.contains("File Sharing") &&
		panels.contains("TCP/IP"), "Control Panels lists the control panels");
	check(panels.contains("Bluetooth") && panels.contains("Users") && panels.contains("Walkies") &&
		panels.contains("Keychain Access"), "Control Panels has every panel the Zac menu has");
	const VNode *mouse = vfsNode(vfsPathFor("system-folder/control-panels/zacos9-controlpanel-mouse"));
	const VNode *napTime =
		vfsNode(vfsPathFor("system-folder/control-panels/zacos9-controlpanel-energysaver"));
	check(mouse && mouse->icon == PL_ICON_CP_MOUSE && napTime && napTime->icon == PL_ICON_EXT_POWER,
		"each control panel has its own icon, as in the Zac menu");

	/* Control Panels (Disabled): the panels the user turned off, still
	 * their own entries, for dragging back as Mac OS 9's Extensions
	 * Manager did. */
	const QString controlPanels = vfsPathFor("system-folder/control-panels");
	const QString disabledPanels = vfsPathFor("system-folder/control-panels-disabled");
	check(namesIn(vfsPathFor("system-folder")).contains("Control Panels (Disabled)"),
		"the System Folder holds Control Panels (Disabled)");
	check(vfsIsControlPanels(controlPanels) && vfsIsControlPanelsDisabled(disabledPanels),
		"the two control-panel folders know themselves");
	const VNode *disabledNode = vfsNode(disabledPanels);
	check(disabledNode && disabledNode->icon == PL_ICON_CONTROL_PANELS &&
		disabledNode->kind == VKind::PanelsDisabled,
		"the (Disabled) folder has Control Panels' icon");
	check(namesIn(disabledPanels).isEmpty(), "and is empty while every panel is on");

	/* One turned off moves there, keeping its icon, its place and its
	 * entry's id; the panel itself is still there to open. */
	check(pl_control_panel_set_enabled("zacos9-mouse.desktop", false), "a panel can be turned off");
	vfsRefresh();
	check(namesIn(disabledPanels) == QStringList{ "Mouse" },
		"which moves it to Control Panels (Disabled)");
	check(!namesIn(controlPanels).contains("Mouse"), "and out of Control Panels");
	const VNode *offMouse = vfsNode(disabledPanels + "/zacos9-controlpanel-mouse");
	check(offMouse && offMouse->kind == VKind::Launcher && offMouse->icon == PL_ICON_CP_MOUSE &&
		offMouse->panelId == "zacos9-mouse.desktop",
		"keeping its icon, its place and its entry's id");
	check(offMouse && offMouse->program == "zacos9-controlpanel" && offMouse->args == QStringList{ "mouse" },
		"and still a control panel, to open from there too");
	check(pl_control_panel_set_enabled("zacos9-mouse.desktop", true), "turned back on");
	vfsRefresh();
	check(namesIn(disabledPanels).isEmpty() && namesIn(controlPanels).contains("Mouse"),
		"which puts it back in Control Panels, and leaves (Disabled) empty");

	/* A registry written before the folder existed gains it, keeping what
	 * the user set. */
	QFile olderRegistry(vfsRegistryPath());
	QJsonObject older = olderRegistry.open(QIODevice::ReadOnly) ?
		QJsonDocument::fromJson(olderRegistry.readAll()).object() : QJsonObject();
	olderRegistry.close();
	QJsonArray olderNodes;
	for (const QJsonValue &value : older.value("nodes").toArray()) {
		QJsonObject node = value.toObject();
		const QString id = node.value("id").toString();
		if (id == "system-folder/control-panels-disabled" ||
				id == "applications/mac-classic-apps") {
			continue;
		}
		if (id == "applications") {
			node.insert("excludeCategories", QJsonArray{ "X-ZacOS9-Utility" });
		}
		olderNodes.append(node);
	}
	older.insert("nodes", olderNodes);
	older.insert("version", 19);
	if (olderRegistry.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		olderRegistry.write(QJsonDocument(older).toJson());
		olderRegistry.close();
	}
	vfsRefresh();
	check(namesIn(vfsPathFor("system-folder")).contains("Control Panels (Disabled)"),
		"a registry written before the folder existed gains it");
	check(namesIn(vfsPathFor("applications")).contains("Mac Classic Apps") &&
		!namesIn(vfsPathFor("applications")).contains("Mac Classic App") &&
		namesIn(vfsPathFor("applications/mac-classic-apps")).contains("Mac Classic App"),
		"an older registry gains Mac Classic Apps and excludes it from Applications");

	/* ---- an application appears as a direct launcher in Applications --- */
	const VNode *launcher = vfsNode(vfsPathFor("applications/simpletext.desktop"));
	check(launcher && launcher->kind == VKind::Launcher &&
		launcher->icon == PL_ICON_APPLICATION, "an application is a direct launcher");
	check(launcher && launcher->appId == "simpletext.desktop",
		"identity is the desktop file id, not the display name");
	check(namesIn(appFolder("simpletext.desktop")).empty(),
		"a launcher has no children of its own");

	writeEntry(appsDir, "browser.desktop", entry("Browser", "/bin/true"));

	/* ---- where an application came from --------------------------------- */
	/* Keep a real package lookup here. Ubuntu can provide true through
	 * coreutils-from-uutils. */
	QString trueOrigin;
	if (const AppEntry *coreutil = appById("simpletext.desktop")) {
		trueOrigin = coreutil->origin;
		const QString package = trueOrigin.section(':', 1, 1);
		check(trueOrigin.startsWith("dpkg:") &&
			(package == "coreutils" || package == "coreutils-from-uutils" || package == "rust-coreutils"),
			"an application's package is found from its executable");
		check(!coreutil->version.isEmpty(), "and its installed version");
	} else {
		check(false, "simpletext.desktop was not found to check its origin");
	}

	/* A Flatpak export names its own application id; it is never
	 * attributed to the "flatpak" package that merely runs it. Real
	 * Exec on a Flatpak export runs the flatpak binary itself (e.g.
	 * "/usr/bin/flatpak run org.example.Flatpak"); GIO requires Exec's
	 * program to actually resolve or it drops the entry outright (true
	 * even with no TryExec key), and this sandbox has no flatpak
	 * installed, so /bin/true stands in for it here. */
	writeEntry(appsDir, "org.example.Flatpak.desktop",
		entry("Flatpak App", "/bin/true", "X-Flatpak=org.example.Flatpak\n"));
	settle();
	if (const AppEntry *flatpak = appById("org.example.Flatpak.desktop")) {
		check(flatpak->origin == "flatpak:org.example.Flatpak",
			"a Flatpak export is identified by its own application id");
	} else {
		check(false, "the Flatpak entry was not discovered");
	}

	/* A hand-written launcher using the same executable resolves to the same package. */
	writeEntry(appsDir, "handwritten.desktop", entry("Handwritten", "/bin/true"));
	settle();
	if (const AppEntry *handwritten = appById("handwritten.desktop")) {
		check(!trueOrigin.isEmpty() && handwritten->origin == trueOrigin,
			"two entries exec'ing the same program share its package, not a guess each");
	}

	/* ---- icons -------------------------------------------------------- */
	/* mousepad.desktop ships a real icon in the hicolor theme on a
	 * standard Debian desktop; a made-up name resolves to nothing. */
	writeEntry(appsDir, "org.xfce.mousepad.desktop",
		entry("Mousepad", "/usr/bin/true", "Icon=org.xfce.mousepad\n"));
	writeEntry(appsDir, "noicon.desktop",
		entry("No Icon", "/bin/true", "Icon=this-icon-does-not-exist-anywhere\n"));
	settle();
	if (const AppEntry *mousepad = appById("org.xfce.mousepad.desktop")) {
		if (!mousepad->icon32.empty()) {
			check(mousepad->icon32.size() == 32 * 32, "a resolved icon is 32x32 ARGB");
			check(mousepad->icon16.size() == 16 * 16, "and 16x16 for the small views");
			bool anyOpaque = false;
			for (uint32_t px : mousepad->icon32) {
				anyOpaque = anyOpaque || (px >> 24) != 0;
			}
			check(anyOpaque, "the resolved icon has some non-transparent pixels");
		} else {
			/* Our own sandbox deliberately keeps XDG_DATA_DIRS away
			 * from the real /usr/share/icons, so this is expected here
			 * even when the real desktop would resolve it; that is not
			 * a failure of the resolver. */
			check(true, "mousepad's icon isn't reachable from this test's "
				"sandboxed XDG_DATA_DIRS; skipping its shape check");
		}
	}
	if (const AppEntry *noIcon = appById("noicon.desktop")) {
		check(noIcon->icon32.empty(),
			"an icon name that resolves to nothing falls back cleanly, not to garbage");
	}

	/* ---- duplicate names ---------------------------------------------- */
	writeEntry(appsDir, "files-one.desktop", entry("Files"));
	writeEntry(appsDir, "files-two.desktop", entry("Files"));
	settle();
	apps = namesIn(vfsPathFor("applications"));
	check(!apps.contains("Files"), "two applications called Files aren't both just Files");
	check(apps.contains("Files (files-one)") && apps.contains("Files (files-two)"),
		"each is told apart by its desktop file id");
	check(apps.count("Files (files-one)") == 1, "and each appears once");

	/* ---- XDG precedence ----------------------------------------------- */
	/* The same id in XDG_DATA_HOME wins over the system one. */
	writeEntry(homeAppsDir, "simpletext.desktop", entry("SimpleText Override"));
	settle();
	apps = namesIn(vfsPathFor("applications"));
	check(apps.contains("SimpleText Override"),
		"an entry in XDG_DATA_HOME overrides the system one of that id");
	check(!apps.contains("SimpleText"), "and the overridden one does not also appear");

	/* ---- launching ---------------------------------------------------- */
	const QString stamp = root + "/launched";
	writeEntry(appsDir, "toucher.desktop",
		entry("Toucher", "/usr/bin/touch " + stamp + " %f"));
	settle();
	check(appLaunch("toucher.desktop"), "an application launches by its desktop file id");
	QElapsedTimer waited;
	waited.start();
	while (!QFile::exists(stamp) && waited.elapsed() < 5000) {
		usleep(20000);
	}
	check(QFile::exists(stamp), "launching ran the program named by Exec");
	check(!appLaunch("not-installed.desktop"), "launching an entry that isn't there fails");
	writeEntry(appsDir, "broken-launch.desktop",
		entry("Broken Launch", "/nonexistent/zacos9-launch-test"));
	check(!appLaunch("broken-launch.desktop"), "a failed process launch is reported");
	const QString document = root + "/document.txt";
	const QString documentStamp = root + "/document-launched";
	writeEntry(root, "document.txt", "launch feedback test\n");
	writeEntry(appsDir, "document-handler.desktop",
		entry("Document Handler", "/usr/bin/touch " + documentStamp + " %f",
			"MimeType=text/plain;\n"));
	writeEntry(root + "/config", "mimeapps.list",
		"[Default Applications]\ntext/plain=document-handler.desktop;\n");
	settle();
	check(appOpenFile(document), "a document opens with its registered application");
	waited.restart();
	while (!QFile::exists(documentStamp) && waited.elapsed() < 5000) {
		usleep(20000);
	}
	check(QFile::exists(documentStamp), "document opening launches the default handler");
	check(!appOpenFile(root + "/missing-document"), "a missing document reports an error");

	/* ---- what the Finder allows --------------------------------------- */
	const QString appsPath = vfsPathFor("applications");
	const QString appPath = appFolder("browser.desktop"); /* the launcher itself */
	check(!vfsCanDelete(appPath), "an application can't be thrown away");
	check(!vfsCanDelete(appsPath), "the Applications folder can't be thrown away");
	check(!vfsCanDelete(vfsPathFor("system-folder")),
		"the System Folder can't be thrown away");
	check(vfsAcceptsDrops(appsPath), "Applications takes drops (it installs install files)");
	check(vfsIsApplications(appsPath), "and is known as Applications");
	check(!vfsIsApplications(vfsPathFor("home")), "Home isn't Applications");
	check(vfsAcceptsDrops(vfsPathFor("system-folder")), "the System Folder takes drops (it routes theme files to Theme Files)");
	check(vfsAcceptsDrops(vfsPathFor("home")), "Home takes drops");
	check(vfsCanRename(appPath), "an application can be renamed");

	/* ---- hiding an application (never uninstalling it) ----------------- */
	check(vfsIsAppFolder(appPath), "an application launcher is recognized as one");
	check(!vfsIsAppFolder(appsPath), "the Applications folder itself is not");
	check(vfsSetLabel(appPath, 3), "give it a label, to check it isn't lost");
	check(vfsHideApplication(appPath), "an application can be hidden");
	apps = namesIn(vfsPathFor("applications"));
	check(!apps.contains("Browser"), "a hidden application no longer appears");
	check(vfsNode(appPath) != nullptr,
		"but its node, and so its remembered label and position, still exist");
	vfsRefresh();
	apps = namesIn(vfsPathFor("applications"));
	check(!apps.contains("Browser"), "hiding an application outlasts a reload, same as a rename");
	vfsShowAllHidden();
	apps = namesIn(vfsPathFor("applications"));
	check(apps.contains("Browser"), "Show All Applications brings it back");
	check(vfsLabel(appPath) == 3, "bringing it back did not also clear its label");
	check(!vfsHideApplication(appsPath), "the Applications folder itself can't be hidden");

	/* ---- Get Info reads the real thing an item stands for -------------- */
	check(vfsRealCounterpart(appPath).endsWith("browser.desktop"),
		"Get Info on an application reads its desktop entry");
	check(vfsRealCounterpart(vfsPathFor("home")).startsWith(root),
		"Get Info on Home reads its real directory");
	check(vfsRealCounterpart(vfsPathFor("system-folder")).isEmpty(),
		"a curated folder stands for nothing on disk");
	QStringList folderInfo;
	QString folderKind, folderLocation, folderSource, folderAccess;
	check(vfsResourceDetails(vfsPathFor("system-folder"), &folderInfo, &folderKind,
			&folderLocation, &folderSource, &folderAccess) && folderKind == "system folder" &&
			folderInfo.join('\n').contains("Version: 0.1.27-fixture") &&
			folderInfo.join('\n').contains("Package ownership: ZacOS 9"),
		"Get Info on the System Folder shows its version and origin");

	/* ---- folders standing for real directories ------------------------ */
	const QString documents = vfsOpensAs(vfsPathFor("home"));
	check(!documents.isEmpty() && QDir(documents).exists(),
		"Home opens a real directory, made if it was missing");
	check(documents.startsWith(root), "and it is inside the home folder, not a system one");
	const QString prefs = vfsOpensAs(vfsPathFor("system-folder/preferences"));
	const QString desktopPatterns = vfsOpensAs(vfsPathFor("system-folder/appearance/desktop-patterns"));
	check(desktopPatterns == dataHome + "/zacos9/appearance/Desktop Patterns" &&
		QDir(desktopPatterns).exists(), "System Folder exposes a writable custom desktop patterns folder");
	const QString wallpaper = vfsOpensAs(vfsPathFor("system-folder/appearance/wallpaper"));
	check(wallpaper == dataHome + "/zacos9/appearance/Wallpaper" && QDir(wallpaper).exists(),
		"Appearance contains a writable Wallpaper folder");
	check(!namesIn(vfsPathFor("system-folder")).contains("Wallpaper"),
		"Wallpaper is not directly inside System Folder");
	check(vfsOpensAs(vfsPathFor("system-folder/appearance/theme-files")) ==
		dataHome + "/zacos9/appearance/Theme Files",
		"Appearance contains a custom preset Theme Files folder");
	check(vfsOpensAs(vfsPathFor("system-folder/appearance/sound-themes")) ==
		dataHome + "/zacos9/appearance/Sound Sets",
		"Appearance contains a custom Sound Sets folder");
	check(prefs == root + "/config", "Preferences stands for the XDG config directory");
	const QString sites = vfsOpensAs(vfsPathFor("system-folder/internet-search-sites"));
	check(sites.endsWith("Internet Search Sites") && QDir(sites).exists(),
		"System Folder exposes the read-only Internet Search Sites");
	check(namesIn(vfsPathFor("system-folder")).contains("Internet Search Sites"),
		"and lists it in the System Folder");
	check(vfsOpensAs(vfsPathFor("system-folder")).isEmpty(),
		"a curated folder opens as a virtual window, not a directory");
	check(vfsList(vfsPathFor("home")).empty(),
		"a folder standing for a directory has no virtual children");

	/* ---- renames and labels persist ----------------------------------- */
	check(vfsRename(appPath, "Web Browser"), "an application can be renamed");
	check(vfsName(appPath) == "Web Browser", "the new name is used");
	check(vfsSetLabel(appPath, 2), "a label can be set on it");
	check(vfsLabel(appPath) == 2, "and read back");
	check(!vfsRename(appPath, "   "), "an empty name is refused");

	/* A rename doesn't move the item: its id, and so its icon's place
	 * and its window, stay as they were. */
	check(vfsNode(appPath) != nullptr, "the renamed item keeps its id");

	/* Reload from the registry file, as a fresh Finder would. */
	vfsRefresh();
	check(vfsName(appPath) == "Web Browser", "the rename outlasts a reload");
	check(vfsLabel(appPath) == 2, "the label outlasts a reload");
	check(QFile::exists(vfsRegistryPath()), "the registry was written");
	check(vfsRegistryPath().startsWith(root),
		"the registry is in the user's own data directory");

	/* Renaming to a name a sibling already has is refused by the Finder. */
	writeEntry(appsDir, "twin.desktop", entry("Twin"));
	settle();
	check(vfsNameTaken(appFolder("browser.desktop"), "Twin"),
		"a sibling's name is reported as taken");
	check(!vfsNameTaken(appFolder("browser.desktop"), "Nothing Called This"),
		"an unused name is free");

	/* ---- uninstalling -------------------------------------------------- */
	QFile::remove(appsDir + "/calculator.desktop");
	settle();
	apps = namesIn(vfsPathFor("applications"));
	check(!apps.contains("Calculator"), "an uninstalled application goes away");
	check(!namesIn(vfsPathFor("applications/utilities")).contains("Calculator"),
		"and out of Utilities");
	check(apps.contains("Web Browser") && apps.contains("SimpleText Override"),
		"and the others stay");
	check(vfsNode(appFolder("calculator.desktop")) == nullptr &&
		vfsNode(vfsPathFor("applications/utilities/calculator.desktop")) == nullptr,
		"its node goes with it");
	check(vfsName(appPath) == "Web Browser" && apps.contains("Web Browser"),
		"a rename persists across the uninstall of another application");

	/* A rename kept for an application that has gone is harmless. */
	QFile::remove(appsDir + "/browser.desktop");
	settle();
	check(vfsNode(appPath) == nullptr, "a removed application's node goes too");
	vfsRefresh();
	check(true, "a rename left over for a removed application does no harm");

	/* ---- the power-user view of Debian --------------------------------- */
	check(!vfsUnixVolumeShown(), "the real filesystem is not shown by default");
	vfsSetUnixVolumeShown(true);
	check(vfsUnixVolumeShown(), "it can be turned on");
	vfsRefresh();
	check(vfsUnixVolumeShown(), "and that outlasts a reload");
	check(namesIn(vfsRoot()) == expectedStartupItems,
		"turning it on does not put Unix directories on the startup disk");
	vfsSetUnixVolumeShown(false);
	check(!vfsUnixVolumeShown(), "and off again");

	/* ---- the registry is configurable ---------------------------------- */
	QFile reg(vfsRegistryPath());
	check(reg.open(QIODevice::ReadOnly), "the registry can be read");
	QJsonObject registry = QJsonDocument::fromJson(reg.readAll()).object();
	reg.close();
	check(registry.value("version").toInt() >= 1, "it records its version");
	check(registry.value("nodes").toArray().size() >= 8, "it lists the mapping");
	/* Rename the disk and the Utilities folder, as a user editing it
	 * would. */
	QJsonObject volumeObj;
	volumeObj.insert("name", "Work HD");
	registry.insert("volume", volumeObj);
	QJsonArray nodes = registry.value("nodes").toArray();
	for (int i = 0; i < nodes.size(); i++) {
		QJsonObject node = nodes[i].toObject();
		if (node.value("id").toString() == "applications/utilities") {
			node.insert("name", "My Tools");
			nodes[i] = node;
		}
	}
	registry.insert("nodes", nodes);
	if (reg.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		reg.write(QJsonDocument(registry).toJson());
		reg.close();
	}
	vfsRefresh();
	check(vfsVolumeName() == "Work HD", "the disk can be renamed in the registry");
	volume = namesIn(vfsRoot());
	check(!volume.contains("Utilities"), "Utilities is not on the startup disk");
	check(vfsName(vfsPathFor("applications/utilities")) == "My Tools" &&
		namesIn(vfsPathFor("applications")).contains("My Tools"),
		"the Utilities folder can be renamed in the registry");

	/* Utilities holds the tools the user installed as utilities, not
	 * everything with a category to its name. */
	writeEntry(appsDir, "wrench.desktop",
		entry("Wrench", "/bin/true", "Categories=Utility;\n"));
	writeEntry(appsDir, "game.desktop",
		entry("Game", "/bin/true", "Categories=Game;\n"));
	settle();
	QStringList tools = namesIn(vfsPathFor("applications/utilities"));
	check(tools.contains("Wrench"), "a Utility-category application is in Utilities");
	check(!tools.contains("Game"), "one in another category is not");

	/* Version 21 moves the System Folder's Utilities back into
	 * Applications, keeping a custom folder name and its launchers'
	 * overrides; the old optional root Utilities folder goes. */
	registry.insert("version", 20);
	nodes = registry.value("nodes").toArray();
	for (int i = 0; i < nodes.size(); ++i) {
		QJsonObject node = nodes[i].toObject();
		if (node.value("id").toString() == "applications/utilities") {
			node.insert("id", "system-folder/utilities");
			nodes[i] = node;
		}
	}
	nodes.append(QJsonObject{ { "id", "utilities" }, { "name", "Utilities" },
		{ "kind", "apps" }, { "visible", true } });
	registry.insert("nodes", nodes);
	QJsonObject oldOverrides = registry.value("overrides").toObject();
	oldOverrides.insert("system-folder/utilities/wrench.desktop",
		QJsonObject{ { "name", "Spanner" }, { "label", 4 } });
	oldOverrides.insert("utilities", QJsonObject{ { "name", "Old Utilities" } });
	registry.insert("overrides", oldOverrides);
	if (reg.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		reg.write(QJsonDocument(registry).toJson());
		reg.close();
	}
	vfsRefresh();
	check(vfsName(vfsPathFor("applications/utilities")) == "My Tools" &&
		!namesIn(vfsPathFor("system-folder")).contains("My Tools") &&
		!namesIn(vfsRoot()).contains("Old Utilities"),
		"version 21 moves the Utilities node while preserving a custom folder name");
	check(vfsName(vfsPathFor("applications/utilities/wrench.desktop")) == "Spanner" &&
		vfsLabel(vfsPathFor("applications/utilities/wrench.desktop")) == 4,
		"migrated Utilities launchers retain their renamed title and label");

	/* ---- migration ----------------------------------------------------- */
	/* An older registry keeps the user's own nodes and gains ours. */
	QJsonObject old;
	old.insert("version", 0);
	QJsonArray oldNodes;
	QJsonObject mine;
	mine.insert("id", "my-folder");
	mine.insert("name", "My Folder");
	mine.insert("kind", "folder");
	oldNodes.append(mine);
	old.insert("nodes", oldNodes);
	if (reg.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		reg.write(QJsonDocument(old).toJson());
		reg.close();
	}
	vfsRefresh();
	volume = namesIn(vfsRoot());
	check(volume.contains("My Folder"), "migration keeps a node the user added");
	check(volume.contains("System Folder") && volume.contains("Applications") &&
		volume.contains("Home"), "and adds the ones this version expects");

	/* Version 16: an older Applications and Home get their icons; one the
	 * user chose stays. */
	{
		QJsonObject v15;
		v15.insert("version", 15);
		QJsonObject apps{ { "id", "applications" }, { "name", "Applications" }, { "kind", "apps" }, { "order", 1 } };
		QJsonObject home{ { "id", "home" }, { "name", "Home" }, { "kind", "backed" }, { "backing", "$HOME" },
			{ "order", 2 }, { "icon", "document" } };
		v15.insert("nodes", QJsonArray{ apps, home });
		if (reg.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			reg.write(QJsonDocument(v15).toJson());
			reg.close();
		}
		vfsRefresh();
		const VNode *a = vfsNode(vfsPathFor("applications"));
		const VNode *h = vfsNode(vfsPathFor("home"));
		check(a && a->icon == PL_ICON_APPLICATIONS_FOLDER, "migration gives Applications its bone");
		check(h && h->icon == PL_ICON_DOCUMENT, "and keeps an icon the user gave Home");
	}
	if (reg.open(QIODevice::ReadOnly)) {
		check(QJsonDocument::fromJson(reg.readAll()).object().value("version").toInt() >= 1,
			"and writes the new version back");
		reg.close();
	}

	/* Version 18 restores the Extensions Manager's name unless the user
	 * chose one of their own. */
	{
		QJsonObject v17;
		v17.insert("version", 17);
		QJsonObject manager{ { "id", "system-folder/extensions-manager" },
			{ "name", "Tricks Manager" }, { "kind", "launcher" }, { "action", "extensions-manager" } };
		v17.insert("nodes", QJsonArray{ manager });
		if (reg.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			reg.write(QJsonDocument(v17).toJson());
			reg.close();
		}
		vfsRefresh();
		check(vfsName(vfsPathFor("system-folder/extensions-manager")) == "Extensions Manager",
			"migration restores the Extensions Manager's Mac OS 9 name");
		QJsonObject custom = manager;
		custom.insert("name", "My Extension Tool");
		v17.insert("nodes", QJsonArray{ custom });
		if (reg.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			reg.write(QJsonDocument(v17).toJson());
			reg.close();
		}
		vfsRefresh();
		check(vfsName(vfsPathFor("system-folder/extensions-manager")) == "My Extension Tool",
			"and keeps a name the user chose");
	}

	/* Version 6's Wallpaper node moves without losing user overrides. */
	old.insert("version", 6);
	QJsonObject oldWallpaper;
	oldWallpaper.insert("id", "system-folder/wallpaper");
	oldWallpaper.insert("name", "My Wallpapers");
	oldWallpaper.insert("kind", "backed");
	oldWallpaper.insert("backing", root + "/custom-wallpapers");
	oldNodes.append(oldWallpaper);
	old.insert("nodes", oldNodes);
	if (reg.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		reg.write(QJsonDocument(old).toJson());
		reg.close();
	}
	vfsRefresh();
	check(vfsName(vfsPathFor("system-folder/appearance/wallpaper")) == "My Wallpapers" &&
		vfsOpensAs(vfsPathFor("system-folder/appearance/wallpaper")) == root + "/custom-wallpapers",
		"Wallpaper migration preserves the user's name and backing override");
	check(!namesIn(vfsPathFor("system-folder")).contains("My Wallpapers"),
		"the migrated Wallpaper node no longer appears directly under System Folder");

	/* ---- folders of the user's own ------------------------------------- */
	const QString userFolder = vfsNewFolder();
	check(!userFolder.isEmpty() && vfsIsUserFolder(userFolder) && namesIn(vfsRoot()).contains("untitled folder"),
		"New Folder on the startup disk makes a folder of the user's own");
	const QString userFolder2 = vfsNewFolder();
	check(namesIn(vfsRoot()).contains("untitled folder 2") && userFolder2 != userFolder, "the next one is told apart");
	check(vfsAcceptsDrops(userFolder) && vfsOpensAs(userFolder).startsWith(root) && QDir(vfsOpensAs(userFolder)).exists(),
		"it takes files, in a real directory inside the user's own");
	check(vfsRename(userFolder, "Projects") && namesIn(vfsRoot()).contains("Projects"), "and can be renamed");
	vfsRefresh();
	check(namesIn(vfsRoot()).contains("Projects"), "and it outlasts a reload");
	QFile keep(vfsOpensAs(userFolder) + "/a.txt");
	keep.open(QIODevice::WriteOnly);
	keep.close();
	check(!vfsDeleteUserFolder(userFolder) && namesIn(vfsRoot()).contains("Projects"),
		"a folder holding files isn't thrown away");
	keep.remove();
	check(vfsDeleteUserFolder(userFolder) && !namesIn(vfsRoot()).contains("Projects"), "an empty one is");
	check(!vfsDeleteUserFolder(vfsPathFor("home")), "Home is not one of them");
	vfsDeleteUserFolder(userFolder2);

	/* ---- Mac disk image recognition ----------------------------------- */
	for (const QString &suffix : QStringList{ "dmg", "sparseimage" }) {
		QFile image(root + "/disk." + suffix);
		image.open(QIODevice::WriteOnly);
		image.write("image");
		image.close();
		check(isMacDiskImage(image.fileName()) && iconKindFor(image.fileName()) == PL_ICON_DISK_IMAGE,
			"Mac container images have a mountable disk-image icon");
	}
	const QString bundle = root + "/disk.sparsebundle";
	QDir().mkpath(bundle);
	QFile bundleInfo(bundle + "/Info.plist");
	bundleInfo.open(QIODevice::WriteOnly);
	bundleInfo.write("plist");
	bundleInfo.close();
	check(isMacDiskImage(bundle) && iconKindFor(bundle) == PL_ICON_DISK_IMAGE,
		"a sparse bundle is a disk image, not an ordinary folder");
	for (const QByteArray &signature : { QByteArray("NXSB"), QByteArray("EFI PART") }) {
		QByteArray data(400 * 1024, '\0');
		data.replace(signature == "NXSB" ? 32 : 512, signature.size(), signature);
		QFile image(root + "/disk.img");
		image.open(QIODevice::WriteOnly);
		image.write(data);
		image.close();
		check(isMacDiskImage(image.fileName()), "APFS and GPT raw images are recognized");
	}
	{
		const QString compressed = root + "/Compressed Disk.img";
		const QByteArray data(16 * 1024, '\0');
		QByteArray bcem(128, '\0');
		bcem[1] = 11;
		check(writeBytes(compressed, data) &&
			!isMacDiskImage(compressed) && iconKindFor(compressed) == PL_ICON_DOCUMENT,
			"a compressed Disk Copy image without its resource map stays a document");
		check(writeBytes(root + "/._Compressed Disk.img", appleDouble(resourceFork({
			MacResource{ "bcem", 128, bcem },
		}))), "a Disk Copy 6 image gets its AppleDouble resource map");
		check(isMacDiskImage(compressed) && iconKindFor(compressed) == PL_ICON_DISK_IMAGE,
			"a Disk Copy 6 compressed image is recognized even when smaller than 400K");
	}

	/* ---- generic disk image recognition ------------------------------- */
	{
		const auto writeImage = [&](const QString &name, const QByteArray &data) {
			QFile image(root + "/" + name);
			image.open(QIODevice::WriteOnly);
			image.write(data);
			image.close();
			return image.fileName();
		};
		QByteArray iso(40 * 1024, '\0');
		iso.replace(32769, 5, "CD001");
		const QString isoPath = writeImage("disc.iso", iso);
		check(isDiskImage(isoPath) && iconKindFor(isoPath) == PL_ICON_DISK_IMAGE,
			"an ISO 9660 image is mountable");
		QByteArray udf(40 * 1024, '\0');
		udf.replace(32768, 5, "BEA01");
		const QString udfPath = writeImage("video.iso", udf);
		check(isDiskImage(udfPath) && iconKindFor(udfPath) == PL_ICON_DISK_IMAGE,
			"a UDF-only DVD image is mountable without CD001");
		QByteArray floppy(1440 * 1024, '\0');
		floppy[0] = '\xEB';
		floppy.replace(54, 8, "FAT12   ");
		floppy[510] = '\x55';
		floppy[511] = '\xAA';
		const QString floppyPath = writeImage("floppy.img", floppy);
		check(isDiskImage(floppyPath) && iconKindFor(floppyPath) == PL_ICON_DISK_IMAGE,
			"a FAT12 floppy image is mountable");
		QByteArray ext(4 * 1024, '\0');
		ext.replace(1080, 2, QByteArray("\x53\xEF", 2));
		const QString extPath = writeImage("linux.img", ext);
		check(isDiskImage(extPath) && iconKindFor(extPath) == PL_ICON_DISK_IMAGE,
			"an ext image is mountable");
		QByteArray ntfs(1024, '\0');
		ntfs.replace(3, 8, "NTFS    ");
		const QString ntfsPath = writeImage("windows.img", ntfs);
		check(isDiskImage(ntfsPath) && iconKindFor(ntfsPath) == PL_ICON_DISK_IMAGE,
			"an NTFS image is mountable");
		QByteArray mbr(1024, '\0');
		mbr[450] = '\x83';
		mbr[510] = '\x55';
		mbr[511] = '\xAA';
		const QString mbrPath = writeImage("partitioned.img", mbr);
		check(isDiskImage(mbrPath) && iconKindFor(mbrPath) == PL_ICON_DISK_IMAGE,
			"an MBR-partitioned image is mountable");
		const QString notImage = writeImage("notes.img", QByteArray(2048, '\x5A'));
		check(!isDiskImage(notImage) && iconKindFor(notImage) == PL_ICON_DOCUMENT,
			"a .img file with no image signature stays a document");
		const QString text = writeImage("fake.txt", iso);
		check(!isDiskImage(text) && iconKindFor(text) == PL_ICON_DOCUMENT,
			"a non-image suffix is not treated as an image");
	}

	/* ---- CUE/BIN data images ------------------------------------------ */
	{
		const QString bin = root + "/track.bin";
		QFile binFile(bin);
		binFile.open(QIODevice::WriteOnly);
		binFile.write(QByteArray(2048, '\0'));
		binFile.close();
		const auto writeCue = [&](const QString &name, const QByteArray &body) {
			QFile cue(root + "/" + name);
			cue.open(QIODevice::WriteOnly);
			cue.write(body);
			cue.close();
			return cue.fileName();
		};
		const QString dataCue = writeCue("disc.cue",
			"FILE \"track.bin\" BINARY\n"
			"  TRACK 01 MODE1/2048\n"
			"    INDEX 01 00:00:00\n");
		const CueImage data = cueImageInfo(dataCue);
		check(data.hasTracks && data.data && !data.audio && data.tracks == 1 &&
			!data.binPath.isEmpty() && data.error.isEmpty(),
			"a single data track CUE names its track file");
		check(isDiskImage(dataCue) && iconKindFor(dataCue) == PL_ICON_DISK_IMAGE,
			"a data CUE sheet is a mountable disk image");
		const QString audioCue = writeCue("audio.cue",
			"FILE \"track.bin\" BINARY\n"
			"  TRACK 01 AUDIO\n"
			"    INDEX 01 00:00:00\n");
		const CueImage audio = cueImageInfo(audioCue);
		check(audio.hasTracks && audio.audio && !audio.data,
			"an audio CUE sheet is recognized as audio");
		check(isDiskImage(audioCue) && iconKindFor(audioCue) == PL_ICON_DISK_IMAGE,
			"an audio CUE sheet is still a disk-image item so opening can explain");
		const QString multiCue = writeCue("multi.cue",
			"FILE \"track.bin\" BINARY\n"
			"  TRACK 01 MODE1/2048\n"
			"  TRACK 02 AUDIO\n");
		const CueImage multi = cueImageInfo(multiCue);
		check(multi.tracks == 2 && multi.data && multi.audio,
			"a multi-track CUE is recognized as unsupported");
		const QString missingCue = writeCue("missing.cue",
			"FILE \"missing.bin\" BINARY\n"
			"  TRACK 01 MODE1/2048\n");
		check(!cueImageInfo(missingCue).error.isEmpty(),
			"a CUE whose track file is missing is refused");
		const QString escapeCue = writeCue("escape.cue",
			"FILE \"../outside.bin\" BINARY\n"
			"  TRACK 01 MODE1/2048\n");
		check(!cueImageInfo(escapeCue).error.isEmpty(),
			"a CUE cannot name a track outside its folder");
	}

	/* ---- console ROM recognition --------------------------------------- */
	{
		const auto make = [&](const QString &name, const QByteArray &bytes = QByteArray()) {
			QFile f(root + "/" + name);
			f.open(QIODevice::WriteOnly);
			f.write(bytes);
			f.close();
			return f.fileName();
		};
		check(romIconKind(make("game.nes", QByteArray("NES\x1A", 4))) == PL_ICON_ROM_NES &&
			iconKindFor(root + "/game.nes") == PL_ICON_ROM_NES,
			"a NES ROM gets its own icon");
		check(romIconKind(make("not.nes", "x")) == PL_ICON_DOCUMENT,
			"a .nes without the header is an ordinary document");
		check(romIconKind(make("game.sfc")) == PL_ICON_ROM_SNES &&
			romIconKind(make("game.smc")) == PL_ICON_ROM_SNES, "Super NES ROMs are recognized");
		check(romIconKind(make("game.n64")) == PL_ICON_ROM_N64 &&
			romIconKind(make("game.z64")) == PL_ICON_ROM_N64 &&
			romIconKind(make("game.v64")) == PL_ICON_ROM_N64, "Nintendo 64 ROMs are recognized");
		check(romIconKind(make("game.gen")) == PL_ICON_ROM_SEGA &&
			romIconKind(make("game.smd")) == PL_ICON_ROM_SEGA &&
			romIconKind(make("game.sms")) == PL_ICON_ROM_SEGA, "Sega ROMs are recognized");
		check(romIconKind(make("readme.md", "a small markdown file")) == PL_ICON_DOCUMENT,
			"a .md document is not a Sega cartridge");
		{
			QByteArray rom(128 * 1024, '\0');
			rom.replace(0x100, 4, "SEGA");
			check(romIconKind(make("sonic.md", rom)) == PL_ICON_ROM_SEGA,
				"a .md with the Genesis header is a Sega cartridge");
		}
		check(romIconKind(make("game.gb")) == PL_ICON_ROM_GAMEBOY &&
			romIconKind(make("game.gbc")) == PL_ICON_ROM_GAMEBOY &&
			romIconKind(make("game.gba")) == PL_ICON_ROM_GAMEBOY, "Game Boy games are recognized");
		check(romIconKind(make("game.cue")) == PL_ICON_ROM_PS1 &&
			iconKindFor(root + "/game.cue") == PL_ICON_ROM_PS1, "a PlayStation cue sheet is a disc");
		check(romIconKind(make("game.bin")) == PL_ICON_ROM_PS1,
			"a disc track beside its cue sheet is a PlayStation disc");
		check(romIconKind(make("alone.bin")) == PL_ICON_DOCUMENT,
			"a bare .bin with no cue sheet is an ordinary document");
		QDir().mkpath(root + "/Games");
		const auto makeGame = [&](const QString &name) {
			QFile f(root + "/Games/" + name);
			f.open(QIODevice::WriteOnly);
			f.close();
			return f.fileName();
		};
		check(romIconKind(makeGame("game.iso")) == PL_ICON_ROM_PS2 &&
			romIconKind(makeGame("game.mdf")) == PL_ICON_ROM_PS2 &&
			iconKindFor(root + "/Games/game.iso") == PL_ICON_ROM_PS2,
			"a PlayStation 2 disc image in the Games folder gets its own icon");
		check(romIconKind(make("outside.iso")) == PL_ICON_DOCUMENT,
			"an .iso outside the Games folder is not a game");

		/* A bin/cue game in Games shows as its .bin; the cue is hidden. */
		const auto writeEmpty = [](const QString &path) {
			QFile f(path);
			f.open(QIODevice::WriteOnly);
			f.close();
		};
		/* A PlayStation 3 game is a folder: a disc dump or an installed
		 * PSN game gets the PS3 icon and opens as one package. */
		const auto makePs3 = [&](const QString &name, bool installed) {
			const QString dir = root + "/Games/" + name;
			const QString game = installed ? dir : dir + "/PS3_GAME";
			QDir().mkpath(game + "/USRDIR");
			writeEmpty(game + "/PARAM.SFO");
			writeEmpty(game + "/USRDIR/EBOOT.BIN");
			return dir;
		};
		const QString ps3Disc = makePs3("PS3 Disc", false);
		check(isPs3GameFolder(ps3Disc) && iconKindFor(ps3Disc) == PL_ICON_ROM_PS3,
			"a PS3 disc folder gets the PS3 icon");
		{
			auto item = makeItem(QFileInfo(ps3Disc));
			check(item->kind == PL_ICON_ROM_PS3 && item->isDir &&
				item->kindName() == "PlayStation 3 game",
				"a PS3 folder is a game package, not an ordinary folder");
		}
		const QString ps3Installed = makePs3("PS3 Installed", true);
		check(isPs3GameFolder(ps3Installed) && iconKindFor(ps3Installed) == PL_ICON_ROM_PS3,
			"an installed PS3 game gets the PS3 icon");
		const QString plainFolder = root + "/Games/Not A Game";
		QDir().mkpath(plainFolder);
		check(!isPs3GameFolder(plainFolder) && iconKindFor(plainFolder) == PL_ICON_FOLDER,
			"a folder without PS3 game files stays a folder");
		const auto namesInFolder = [](const QString &path) {
			QStringList names;
			for (const auto &item : listFolder(path)) {
				names << item->name;
			}
			return names;
		};
		const QString disc = root + "/Games/Final Fantasy IX";
		QDir().mkpath(disc);
		writeEmpty(disc + "/game.cue");
		writeEmpty(disc + "/game.bin");
		const QStringList discNames = namesInFolder(disc);
		check(!discNames.contains("game.cue") && discNames.contains("game.bin"),
			"a bin/cue game inside Games shows only its .bin");
		{
			auto trackItem = makeItem(QFileInfo(disc + "/game.bin"));
			check(trackItem->visibleName() == "game" && trackItem->hiddenCue,
				"the visible track shows without .bin and remembers its cue");
			check(siblingCuePath(disc + "/game.bin") == disc + "/game.cue",
				"the track finds its cue sheet");
		}
		const QString pair = root + "/Games/Paired";
		QDir().mkpath(pair);
		writeEmpty(pair + "/track.cue");
		writeEmpty(pair + "/track.bin");
		QString renameError;
		check(renameGameTrack(pair + "/track.bin", "renamed.bin", &renameError),
			"renaming a track renames its cue too");
		check(QFileInfo::exists(pair + "/renamed.bin") &&
			QFileInfo::exists(pair + "/renamed.cue") &&
			!QFileInfo::exists(pair + "/track.bin") &&
			!QFileInfo::exists(pair + "/track.cue"),
			"both halves of the pair get the new name");
		const QStringList pairNames = namesInFolder(pair);
		check(pairNames.contains("renamed.bin") && !pairNames.contains("renamed.cue"),
			"the renamed cue is still hidden");
		writeEmpty(pair + "/taken.bin");
		writeEmpty(pair + "/taken.cue");
		check(!renameGameTrack(pair + "/renamed.bin", "taken.bin", &renameError) &&
			renameError == "taken",
			"a pair rename refuses a name already used");
		check(QFileInfo::exists(pair + "/renamed.bin") &&
			QFileInfo::exists(pair + "/renamed.cue"),
			"the pair is left alone when the name is taken");
		writeEmpty(root + "/Games/lone.cue");
		check(namesInFolder(root + "/Games").contains("lone.cue"),
			"a cue with no .bin beside it stays visible");
		writeEmpty(root + "/loose.cue");
		writeEmpty(root + "/loose.bin");
		check(namesInFolder(root).contains("loose.cue"),
			"a bin/cue game outside Games keeps its cue visible");
	}

	/* ---- unprivileged -------------------------------------------------- */
	check(!namesIn(vfsRoot()).isEmpty(), "browsing needs no privileges");
	/* Every directory the Finder may write into through this hierarchy
	 * belongs to the user, so no ordinary action needs root and none can
	 * reach into a system location. */
	bool allInHome = true;
	for (const QString id : { "home", "system-folder/preferences", "system-folder/appearance" }) {
		const QString real = vfsOpensAs(vfsPathFor(id));
		allInHome = allInHome && !real.isEmpty() && real.startsWith(root);
	}
	check(allInHome, "every writable folder is inside the user's own directories");
	check(vfsIsFonts(vfsPathFor("system-folder/fonts")) &&
		vfsAcceptsDrops(vfsPathFor("system-folder/fonts")) &&
		vfsOpensAs(vfsPathFor("system-folder/fonts")).isEmpty() &&
		vfsRealCounterpart(vfsPathFor("system-folder/fonts")).startsWith(root),
		"Fonts is a writable catalog with a user-owned file-chooser counterpart");
	check(vfsOpensAs(vfsPathFor("applications")).isEmpty() &&
		vfsOpensAs(vfsPathFor("system-folder/control-panels")).isEmpty(),
		"the generated folders are not backed by any directory to write to");

	/* Source monitoring starts at existing ancestors, then re-arms both
	 * directory and file watches after creation, edits, replacement, and
	 * directory recreation. */
	int changes = 0;
	const int watchToken = vfsOnChange([&] { ++changes; });
	const QString autostart = root + "/config/autostart";
	const QString desktopFile = autostart + "/watch.desktop";
	int previous = changes;
	QDir().mkpath(autostart);
	writeEntry(autostart, "watch.desktop", entry("Watch Created"));
	check(waitFor([&] { return changes > previous; }),
		"an initially absent autostart directory is detected when created");
	previous = changes;
	writeEntry(autostart, "watch.desktop", entry("Watch Edited"));
	check(waitFor([&] { return changes > previous; }),
		"in-place desktop-file edits notify resource watchers");
	previous = changes;
	QSaveFile replacement(desktopFile);
	check(replacement.open(QIODevice::WriteOnly) &&
		replacement.write(entry("Watch Replaced").toUtf8()) > 0 && replacement.commit(),
		"desktop-file atomic replacement succeeds");
	check(waitFor([&] { return changes > previous; }),
		"atomic desktop-file replacement notifies and rearms the watcher");
	previous = changes;
	check(QDir(autostart).removeRecursively(), "watched source directory is removed");
	check(waitFor([&] { return changes > previous; }),
		"directory removal notifies the watcher");
	previous = changes;
	QDir().mkpath(autostart);
	writeEntry(autostart, "watch.desktop", entry("Watch Recreated"));
	check(waitFor([&] { return changes > previous; }),
		"recreated source directories are detected after watcher rearming");
	vfsOffChange(watchToken);

	bool nestedRefresh = false;
	const int refreshToken = vfsOnChange([&] {
		if (!nestedRefresh) {
			nestedRefresh = true;
			vfsRefresh();
		}
	});
	vfsRefresh();
	check(nestedRefresh, "reentrant refresh requests are suppressed safely");
	vfsOffChange(refreshToken);

	/* ---- folder paths (⌘-click on a title, ⌘-↑) -------------------------- */
	{
		const QString ext = vfsPathFor("system-folder/extensions");
		check(folderChain(ext) == QStringList({ ext, vfsPathFor("system-folder"), vfsRoot() }),
			"a folder in the Macintosh view goes up through it to the startup disk");
		check(folderTitle(vfsRoot()) == vfsVolumeName() && enclosingFolder(vfsRoot()).isEmpty(),
			"the startup disk is the top, by its own name");
		const QString home = QDir::homePath();
		QDir().mkpath(home + "/Desktop/Stuff");
		check(vfsPathBacking(home) == vfsPathFor("home"), "Home stands for the home folder");
		check(folderChain(home + "/Desktop/Stuff") == QStringList({ home + "/Desktop/Stuff",
				home + "/Desktop", vfsPathFor("home"), vfsRoot() }),
			"a real folder goes up through real folders, then Home, then the startup disk");
		check(enclosingFolder(home) == vfsRoot(), "the home folder's enclosing folder is the startup disk");
		check(folderTitle(home + "/Desktop/Stuff") == "Stuff", "a real folder shows its name");
		check(enclosingFolder("/").isEmpty(), "and Unix (/) is a disk's top");
	}

	/* ---- mounted ZacOS 9 disks ------------------------------------------ */
	{
		const QString external = root + "/external-hd";
		QDir().mkpath(external + "/usr/share/applications");
		QDir().mkpath(external + "/usr/lib");
		QDir().mkpath(external + "/usr/bin");
		QDir().mkpath(external + "/usr/share/fonts");
		QDir().mkpath(external + "/etc/xdg/autostart");
		QDir().mkpath(external + "/home/alice/Documents");
		vfsSetZacosVolumes({ { external, "External HD", "0.1.70" } });
		const QString disk = vfsZacosVolumeRoot(external);
		check(!disk.isEmpty() && vfsIsZacosVolumeRoot(disk),
			"a mounted ZacOS 9 disk has its own Macintosh root");
		check(displayName(disk) == "External HD" && folderTitle(disk) == "External HD",
			"the disk is named from its own disk-name");
		check(namesIn(disk) == QStringList({ "System Folder", "Applications", "Home" }),
			"the disk root shows Applications, System Folder and Home, not Unix");
		check(!vfsCanRename(disk) && !vfsAcceptsDrops(disk) && !vfsSetLabel(disk, 2),
			"the mounted disk's view is read-only");
		const QString system = pathNamed(disk, "System Folder");
		const QString extensions = pathNamed(system, "Extensions");
		check(!system.isEmpty() && !extensions.isEmpty() &&
			vfsOpensAs(extensions) == external + "/usr/lib",
			"its System Folder maps Extensions onto that disk");
		check(vfsOpensAs(pathNamed(disk, "Applications")) == external + "/usr/share/applications" &&
			vfsOpensAs(pathNamed(disk, "Home")) == external + "/home/alice",
			"Applications and Home open real folders on that disk");
		check(enclosingFolder(disk).isEmpty() &&
			folderChain(extensions) == QStringList({ extensions, system, disk }),
			"the mounted disk is the top of its own folder chain");
		check(vfsPathBacking(external + "/usr/lib") == extensions,
			"a real folder on the disk goes back up through its Macintosh view");
		QStringList info;
		QString kind, location, source, access;
		check(vfsResourceDetails(disk, &info, &kind, &location, &source, &access) &&
			kind.contains("disk") && location == "Desktop" &&
			info.join('\n').contains("Version: 0.1.70"),
			"Get Info presents the mounted ZacOS disk and its version");
		vfsSetZacosVolumes({});
		check(vfsZacosVolumeRoot(external).isEmpty() && !vfsNode(disk),
			"unmounting removes the disk's Macintosh view");
	}

	QTextStream(stdout) << (fails ? QString("%1 failed\n").arg(fails)
		: QStringLiteral("all passed\n"));
	return fails ? 1 : 0;
}
