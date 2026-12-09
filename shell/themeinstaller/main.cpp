/* zacos9-themeinstaller: build a ZacOS theme from a Mac OS 9 install.
 *
 * Runs tools/extract-macos9-theme.py over the user's own Mac OS 9 tree
 * (default ~/Classic, where Old Dog keeps it) and installs the resulting
 * theme bundle into ~/.config/zacos9/themes/, then makes it the appearance
 * theme. Nothing from Apple ships: it only reads the user's own copy.
 */

#include <QApplication>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QInputDialog>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QSaveFile>
#include <QTextStream>
#include <algorithm>
#include <cstdio>

#include "programs.h"
#include "settings.h"
#include "theme.h"
#include "items.h"
#include "tr.h"

static QString extractorPath() {
	/* From a build tree, the source tree's copy; installed, under data dir. */
	return themeExtractorPath();
}

static QString outputDir(const QString &name) {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
		"/zacos9/themes/" + name;
}

/* Whether the extraction produced a theme at all (menu icon written only
 * when the source's resource forks actually held icon resources). */
static bool bundleHasTheme(const QString &name) {
	return QFileInfo::exists(outputDir(name) + "/menu-icon.png");
}

/* A resource fork, not a System file's data fork: the Apple menu icon and
 * every other theme asset live in the fork. */
static bool isResourceFork(const QString &path) {
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}
	const QByteArray head = file.read(4);
	return head == QByteArray("\x00\x00\x01\x00", 4) ||
		head == QByteArray("\x00\x05\x16\x07", 4);
}

/* A named file's resource fork in any copy layout: raw, Netatalk `.rsrc`,
 * AppleDouble, or the kernel HFS/Old Dog Unix volume's NAME/rsrc. A
 * data-only copy is incomplete and needs its forks. */
static bool hasNamedFork(const QString &dir, const QString &name) {
	return isResourceFork(dir + "/" + name) ||
		QFileInfo(dir + "/.rsrc/" + name).isFile() ||
		QFileInfo(dir + "/._" + name).isFile() ||
		QFileInfo(dir + "/" + name + "/rsrc").isFile();
}

static bool hasSystemFile(const QString &dir) {
	return hasNamedFork(dir, "System");
}

/* System Resources holds the icon suites Mac OS 9 draws, including the
 * desktop's hard disk. A data-only copy is no use: the drive would fall
 * back to the Finder's low-depth icon, so ask for the resource fork. */
static bool hasSystemResources(const QString &dir) {
	return isResourceFork(dir + "/System Resources") ||
		isResourceFork(dir + "/.rsrc/System Resources") ||
		isResourceFork(dir + "/._System Resources") ||
		isResourceFork(dir + "/System Resources/rsrc");
}

/* Where a copied Mac OS 9 System Folder may live. Old Dog shares the home
 * folder as the Mac's "Unix" volume, so a copy dragged onto it lands at
 * ~/System Folder; the launcher keeps its Mac files in ~/Classic, and older
 * installs used ~/Classic/System. */
static QStringList macSystemFolderCandidates() {
	const QString home = QDir::homePath();
	const QString classic = qEnvironmentVariable("ZACOS9_CLASSIC_DIR");
	QStringList candidates { home + "/Classic/System Folder" };
	if (!classic.isEmpty()) {
		candidates << classic + "/System Folder";
	}
	candidates << home + "/System Folder" << home + "/Classic/System";
	/* A System file copied straight into Classic, or kept as its
	 * AppleDouble companion, is found as well. */
	candidates << home + "/Classic";
	if (!classic.isEmpty() && classic != home + "/Classic") {
		candidates << classic;
	}
	candidates.removeDuplicates();
	return candidates;
}

/* The folder holding the System file's artwork companions (Fonts, Desktop
 * Pictures, Sound Sets). An older install can keep a bare System file in
 * ~/Classic/System while those folders live in ~/Classic/System Folder; the
 * theme should still get its fonts and pictures from the full folder. */
static QString macSystemAssetsFolder(const QString &systemFolder) {
	auto full = [](const QString &dir) {
		return QDir(dir + "/Fonts").exists() || QDir(dir + "/Appearance").exists();
	};
	if (full(systemFolder)) {
		return systemFolder;
	}
	for (const QString &dir : macSystemFolderCandidates()) {
		if (dir != systemFolder && full(dir)) {
			return dir;
		}
	}
	return systemFolder;
}

/* Whether the extractor can find System Resources anywhere it searches:
 * beside the chosen System file or in the usual Classic folders. */
static bool systemResourcesAvailable(const QString &systemFolder) {
	if (hasSystemResources(systemFolder)) {
		return true;
	}
	for (const QString &dir : macSystemFolderCandidates()) {
		if (hasSystemResources(dir)) {
			return true;
		}
	}
	return false;
}

static QString macSystemFolder() {
	for (const QString &dir : macSystemFolderCandidates()) {
		if (hasSystemFile(dir)) {
			return dir;
		}
	}
	return QString();
}

/* zacos9-mac-disks: the Finder's read-only Mac volume mounter (installed
 * in bindir, or its copy in the tree this program was built from). */
static QString macDisksTool() {
	const QString installed = QStandardPaths::findExecutable("zacos9-mac-disks");
	if (!installed.isEmpty()) {
		return installed;
	}
	for (const QString &candidate : { sourceTreePath("shell/finder/zacos9-mac-disks"),
			buildTreePath("shell/finder/zacos9-mac-disks") }) {
		if (!candidate.isEmpty() && QFileInfo(candidate).isExecutable()) {
			return candidate;
		}
	}
	return QString();
}

/* Run a program to completion with processEvents() (never waitForFinished). */
static bool runTool(const QString &program, const QStringList &arguments,
		QByteArray *output, QString *error) {
	QProcess process;
	process.setProgram(program);
	process.setArguments(arguments);
	process.start();
	QEventLoop loop;
	QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
	QObject::connect(&process, &QProcess::errorOccurred, [&](QProcess::ProcessError e) {
		if (e == QProcess::FailedToStart) {
			*error = tr9("Couldn't start %1.").arg(QFileInfo(program).fileName());
			loop.quit();
		}
	});
	loop.exec();
	if (output) {
		*output = process.readAllStandardOutput();
	}
	if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
		const QString why = QString::fromUtf8(process.readAllStandardError()).trimmed();
		if (error->isEmpty()) {
			*error = why.isEmpty() ? tr9("The Mac disk tool failed.") : why;
		}
		return false;
	}
	return true;
}

/* Old Dog's startup disk: classic.conf's startup-disk entry, else the
 * first Mac HFS/HFS+ image in the Classic folder. */
static QString oldDogImage() {
	const QString conf = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
		"/zacos9/classic.conf";
	QFile file(conf);
	if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
		QTextStream in(&file);
		QString line;
		while (in.readLineInto(&line)) {
			if (line.startsWith("startup-disk=")) {
				const QString path = line.mid(13).trimmed();
				if (QFileInfo(path).isFile()) {
					return path;
				}
			}
		}
	}
	QString dir = qEnvironmentVariable("ZACOS9_CLASSIC_DIR");
	if (dir.isEmpty()) {
		dir = QDir::homePath() + "/Classic";
	}
	QDirIterator it(dir, QDir::Files, QDirIterator::Subdirectories);
	for (int seen = 0; it.hasNext() && seen < 200; seen++) {
		const QString path = it.next();
		QFile image(path);
		if (!image.open(QIODevice::ReadOnly)) {
			continue;
		}
		const QByteArray head = image.read(1026);
		if (head.size() < 1026) {
			continue;
		}
		/* HFS at 1024 ('BD'), HFS+ ('H+'), HFSX ('HX'), or a partition
		 * map's driver descriptor ('ER' in block zero). */
		const QByteArray signature = head.mid(1024, 2);
		if (signature == "BD" || signature == "H+" || signature == "HX" ||
				head.left(2) == "ER") {
			return path;
		}
	}
	return QString();
}

/* Copy a Mac folder tree, keeping each file's resource fork as the
 * .rsrc/NAME companion the extractor reads. The kernel's hfs driver puts
 * a file's fork at NAME/rsrc; a SheepShaver extfs copy keeps .rsrc/. */
static bool copyMacTree(const QString &source, const QString &destination, QString *error) {
	if (!QDir().mkpath(destination)) {
		*error = tr9("Couldn't create %1.").arg(destination);
		return false;
	}
	const QFileInfoList entries = QDir(source).entryInfoList(
		QDir::Files | QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
		QDir::Name);
	for (const QFileInfo &entry : entries) {
		const QString name = entry.fileName();
		if (name == ".rsrc" || name == ".finf" || name == ".DS_Store") {
			continue;
		}
		const QString target = destination + "/" + name;
		if (entry.isDir()) {
			if (!copyMacTree(entry.filePath(), target, error)) {
				return false;
			}
			continue;
		}
		QFile::remove(target);
		if (!QFile::copy(entry.filePath(), target)) {
			*error = tr9("Couldn't copy %1 out of the Mac disk.").arg(name);
			return false;
		}
	}
	/* Resource forks beside the data fork (the kernel's hfs driver). */
	const QFileInfoList files = QDir(source).entryInfoList(
		QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
	for (const QFileInfo &file : files) {
		const QString fork = file.filePath() + "/rsrc";
		if (!QFileInfo(fork).isFile()) {
			continue;
		}
		QDir().mkpath(destination + "/.rsrc");
		const QString target = destination + "/.rsrc/" + file.fileName();
		QFile::remove(target);
		if (!QFile::copy(fork, target)) {
			*error = tr9("Couldn't copy %1's resource fork.").arg(file.fileName());
			return false;
		}
	}
	/* Or in a .rsrc folder (a copy made through Old Dog's Unix volume). */
	const QDir forks(source + "/.rsrc");
	if (forks.exists()) {
		QDir().mkpath(destination + "/.rsrc");
		for (const QFileInfo &fork : forks.entryInfoList(QDir::Files | QDir::Hidden, QDir::Name)) {
			const QString target = destination + "/.rsrc/" + fork.fileName();
			QFile::remove(target);
			if (!QFile::copy(fork.filePath(), target)) {
				*error = tr9("Couldn't copy %1's resource fork.").arg(fork.fileName());
				return false;
			}
		}
	}
	return true;
}

/* Copy Old Dog's System Folder into ~/Classic, where the Theme Installer
 * looks for it. The image is read directly first, because the kernel's HFS
 * driver drops resource forks and the System file's Apple menu icon lives
 * only in its resource fork. A mounted copy is the fallback for images the
 * small reader cannot handle. */
static bool importSystemFolder(QString *copiedTo, QString *error, bool replaceExisting = true) {
	const QString destination = QDir::homePath() + "/Classic/System Folder";
	const QString image = oldDogImage();
	if (image.isEmpty()) {
		*error = tr9("Old Dog's startup disk wasn't found. Choose it in the "
			"Startup Disk control panel first.");
		return false;
	}
	QByteArray ignored;
	if (QFileInfo::exists(destination)) {
		/* An older copy has data forks only: add or repair every resource
		 * fork in place, keeping the user's data. */
		QString repairError;
		if (runTool("python3", { macHfsToolPath(), "--image", image,
				"--source", "System Folder", "--destination", destination,
				"--merge" }, &ignored, &repairError)) {
			*copiedTo = destination;
			return true;
		}
		if (!replaceExisting) {
			*error = tr9("%1 already exists but has no readable System file; leaving it alone.").arg(destination);
			return false;
		}
	}
	/* Build the new copy beside the old one, so a failure cannot leave a
	 * half-copied System Folder where ZacOS will read it. */
	const QString staging = destination + ".new";
	QDir(staging).removeRecursively();
	QString readerError;
	if (runTool("python3", { macHfsToolPath(), "--image", image,
			"--source", "System Folder", "--destination", staging },
			&ignored, &readerError)) {
		QDir(destination).removeRecursively();
		if (QDir().rename(staging, destination)) {
			*copiedTo = destination;
			return true;
		}
		*error = tr9("Couldn't move the copied System Folder into place.");
		QDir(staging).removeRecursively();
		return false;
	}
	QDir(staging).removeRecursively();

	const QString tool = macDisksTool();
	if (tool.isEmpty()) {
		*error = tr9("The Mac disk tool (zacos9-mac-disks) isn't installed.");
		return false;
	}
	QByteArray output;
	if (!runTool(tool, { "mount", image }, &output, error)) {
		return false;
	}
	const QJsonObject mounted = QJsonDocument::fromJson(output).object();
	const QJsonArray paths = mounted.value("paths").toArray();
	const QJsonArray devices = mounted.value("devices").toArray();
	const auto release = [&] {
		for (const QJsonValue &device : devices) {
			QByteArray ignored;
			QString why;
			runTool(tool, { "unmount", device.toString() }, &ignored, &why);
		}
	};
	QString folder;
	for (const QJsonValue &path : paths) {
		const QFileInfoList entries = QDir(path.toString()).entryInfoList(
			QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
		for (const QFileInfo &entry : entries) {
			if (entry.fileName().compare("System Folder", Qt::CaseInsensitive) == 0) {
				folder = entry.filePath();
				break;
			}
		}
		if (!folder.isEmpty()) {
			break;
		}
	}
	if (folder.isEmpty()) {
		*error = tr9("The Mac disk has no System Folder on it.");
		release();
		return false;
	}
	bool ok = copyMacTree(folder, staging, error);
	if (ok) {
		QDir(destination).removeRecursively();
		ok = QDir().rename(staging, destination);
		if (!ok) {
			*error = tr9("Couldn't move the copied System Folder into place.");
		}
	}
	if (!ok) {
		QDir(staging).removeRecursively();
	}
	release();
	if (ok) {
		*copiedTo = destination;
	}
	return ok;
}

/* Run the extractor and wait with processEvents() (never waitForFinished). */
static bool runExtractor(const QString &file, const QString &name, const QString &systemFile,
		const QString &systemFolder, QString *error) {
	const QString tool = extractorPath();
	if (!QFileInfo(tool).isFile()) {
		*error = tr9("The theme extractor couldn't be found.");
		return false;
	}
	QProcess process;
	process.setProgram("python3");
	QStringList args { tool, "--file", file, "--output", outputDir(name), "--name", name,
		"--auto-colours" };
	if (!systemFile.isEmpty()) {
		args << "--system" << systemFile;
	}
	if (!systemFolder.isEmpty()) {
		/* Everything the theme takes from the user's own Mac OS 9
		 * install: the Apple menu icon, the busy pointers, the alert
		 * sounds, the desktop pictures and the fonts. The System file
		 * and those folders can be split across two copies (a bare
		 * ~/Classic/System and the full ~/Classic/System Folder). */
		const QString assets = macSystemAssetsFolder(systemFolder);
		const QString pictures = assets + "/Appearance/Desktop Pictures";
		if (QDir(pictures).exists()) {
			args << "--pictures" << pictures;
		}
		const QString fonts = assets + "/Fonts";
		if (QDir(fonts).exists()) {
			args << "--fonts" << fonts;
		}
	}
	process.setArguments(args);
	process.start();
	/* Qt/Wayland deadlocks on waitForFinished(): pump events until it exits. */
	QEventLoop loop;
	QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
	QObject::connect(&process, &QProcess::errorOccurred, [&](QProcess::ProcessError e) {
		if (e == QProcess::FailedToStart) {
			*error = tr9("Couldn't start python3.");
			loop.quit();
		}
	});
	loop.exec();
	if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
		*error = QString::fromUtf8(process.readAllStandardError()).trimmed();
		if (error->isEmpty()) {
			*error = tr9("The theme extractor failed.");
		}
		return false;
	}
	return true;
}

/* Build the Platinum-from-System-Folder bundle: no theme file, just the
 * user's own icons, Apple menu icon, pointers and alert sounds, with
 * ZacOS's built-in Platinum chrome and the Pewter desktop. */
static bool runPlatinumExtractor(const QString &systemFile, const QString &name,
		QString *error) {
	const QString tool = extractorPath();
	if (!QFileInfo(tool).isFile()) {
		*error = tr9("The theme extractor couldn't be found.");
		return false;
	}
	QProcess process;
	process.setProgram("python3");
	QStringList args { tool, "--platinum", "--system", systemFile,
		"--output", outputDir(name), "--name", name, "--pattern", "pewter" };
	process.setArguments(args);
	process.start();
	QEventLoop loop;
	QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
	QObject::connect(&process, &QProcess::errorOccurred, [&](QProcess::ProcessError e) {
		if (e == QProcess::FailedToStart) {
			*error = tr9("Couldn't start python3.");
			loop.quit();
		}
	});
	loop.exec();
	if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
		*error = QString::fromUtf8(process.readAllStandardError()).trimmed();
		if (error->isEmpty()) {
			*error = tr9("The theme extractor failed.");
		}
		return false;
	}
	return true;
}

/* The resource fork for a theme file: the file itself when it is one, else
 * the AppleDouble companion (._NAME) or the Netatalk .rsrc/NAME. */
static QString resolveResourceFork(const QString &file) {
	if (QFileInfo(file).size() >= 16) {
		QFile f(file);
		if (f.open(QIODevice::ReadOnly)) {
			const QByteArray head = f.read(4);
			if (head == QByteArray("\x00\x00\x01\x00", 4) ||
					head == QByteArray("\x00\x05\x16\x07", 4)) {
				return file;
			}
		}
	}
	const QFileInfo info(file);
	const QString dir = info.absolutePath();
	const QString base = info.fileName();
	for (const QString &candidate : {
			dir + "/._" + base,
			dir + "/.rsrc/" + base,
			dir + "/" + base + "/rsrc",
			QDir::homePath() + "/.rsrc/" + base,
			QDir::homePath() + "/._" + base }) {
		if (QFileInfo::exists(candidate)) {
			return candidate;
		}
	}
	return file;
}

/* The theme name from a file: the basename without AppleDouble prefix,
 * known file extension, or " copy" (preserving version numbers like 1.0.2). */
static QString nameFromFile(const QString &file) {
	QString base = QFileInfo(file).fileName();
	if (base.startsWith("._")) {
		base = base.mid(2);
	}
	base.replace(QRegularExpression("\\.(rsrc|bin|theme)$",
		QRegularExpression::CaseInsensitiveOption), "");
	base.replace(QRegularExpression(" copy$", QRegularExpression::CaseInsensitiveOption), "");
	return base.trimmed();
}

/* The Appearance control panel lists JSON presets from this folder. */
static QString appearanceThemesFolder() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
		"/zacos9/appearance/Theme Files";
}

/* Read a key=value from the extracted theme.conf ("" when unset). */
static QString themeConfValue(const QString &name, const QString &key) {
	QFile f(outputDir(name) + "/theme.conf");
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
		return QString();
	}
	QString value;
	QTextStream in(&f);
	QString line;
	while (in.readLineInto(&line)) {
		const int eq = line.indexOf('=');
		if (eq > 0 && line.left(eq).trimmed() == key) {
			value = line.mid(eq + 1).trimmed();
		}
	}
	return value;
}

/* Write the appearance preset JSON that the Appearance panel's Themes list
 * shows, so the extracted theme appears there and applies its settings.
 * It lives beside the source file when that sits in Theme Files (each
 * theme keeps its paperwork in its own folder); a file picked from
 * elsewhere lands its preset in Theme Files itself. */
static QString writeAppearancePreset(const QString &file, const QString &name, const QString &wallpaper,
		const QString &pattern, const QString &alert, const QString &fontFamily,
		const QString &soundTheme, QString *error) {
	QString folder = QFileInfo(file).absolutePath();
	if (!folder.startsWith(appearanceThemesFolder())) {
		folder = appearanceThemesFolder();
	}
	if (!QDir().mkpath(folder)) {
		*error = tr9("Couldn't create the appearance Theme Files folder.");
		return QString();
	}
	const QString filename = QString::fromLatin1(QCryptographicHash::hash(
		name.toUtf8(), QCryptographicHash::Sha256).toHex().left(24)) + ".json";
	const QString path = folder + "/" + filename;
	QJsonObject settings;
	auto put = [&](const char *key, const QString &value) {
		if (!value.isEmpty()) {
			settings.insert(key, value);
		}
	};
	put("accent", themeConfValue(name, "accent"));
	put("highlight", themeConfValue(name, "highlight"));
	/* Always, even empty: applying the preset has to drop a previous
	 * theme's wallpaper and pattern instead of leaving them underneath. */
	settings.insert("pattern", pattern);
	settings.insert("wallpaper", wallpaper);
	settings.insert("background", !wallpaper.isEmpty() ? "wallpaper" : "pattern");
	settings.insert("alert-sound", alert);
	put("font-family", fontFamily);
	put("sound-theme", soundTheme);
	put("theme-bundle", name);
	QSaveFile output(path);
	const QByteArray bytes = QJsonDocument(QJsonObject{
		{ "version", 1 }, { "name", name }, { "settings", settings } }).toJson();
	if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit()) {
		*error = output.errorString();
		return QString();
	}
	/* The id the Appearance panel lists it under: the path relative to
	 * Theme Files, so same-named presets in different folders stay
	 * distinct (a root preset's id is unchanged). */
	const QString rel = QDir(appearanceThemesFolder()).relativeFilePath(path);
	return "theme:" + QString::fromLatin1(QCryptographicHash::hash(
		rel.toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
}

/* Copy the decoded TrueType faces into the user's fonts and register
 * them, returning the theme's preferred program font: its system font
 * when decoded, else its views font (""). */
static QString installThemeFonts(const QString &name) {
	const QString src = outputDir(name) + "/fonts";
	const QFileInfoList files = QDir(src).entryInfoList({ "*.ttf", "*.TTF" }, QDir::Files, QDir::Name);
	if (files.isEmpty()) {
		return QString();
	}
	const QString dest = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
		"/fonts/zacos9";
	QDir().mkpath(dest);
	for (const QFileInfo &file : files) {
		QFile::remove(dest + "/" + file.fileName());
		QFile::copy(file.filePath(), dest + "/" + file.fileName());
	}
	/* Never waitForFinished(): pump events until fc-cache exits. */
	QProcess process;
	process.setProgram("fc-cache");
	process.setArguments({ "-f", dest });
	process.start();
	QEventLoop loop;
	QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
	QObject::connect(&process, &QProcess::errorOccurred, [&](QProcess::ProcessError e) {
		if (e == QProcess::FailedToStart) {
			loop.quit();
		}
	});
	loop.exec();
	const QStringList families = themeConfValue(name, "font-families").split(',', Qt::SkipEmptyParts);
	const QString system = themeConfValue(name, "system-font").trimmed();
	if (!system.isEmpty() && families.contains(system)) {
		return system;
	}
	const QString views = themeConfValue(name, "views-font").trimmed();
	if (!views.isEmpty() && families.contains(views)) {
		return views;
	}
	return QString();
}

/* The id the Appearance panel gives a PNG in the Desktop Patterns (user) or
 * Wallpaper folder: the prefix, the SHA-256 of the file name, then "image"
 * (see shell/panels/zacos9-patterns). */
static QString catalogId(const char *prefix, const QString &fileName) {
	const QByteArray digest = QCryptographicHash::hash(fileName.toUtf8(), QCryptographicHash::Sha256);
	return QString::fromLatin1(prefix) + ":" + QString::fromLatin1(digest.toHex()) + ":image";
}

/* Copy the decoded wallpapers, pattern tiles and sounds into the Appearance
 * folders, and return the first of each by id ("" when none). */
static void installThemeAssets(const QString &name, QString *wallpaper,
		QString *pattern, QString *alert) {
	const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/zacos9";
	const struct { const char *sub; const char *dest; } folders[] = {
		{ "wallpapers", "appearance/Wallpaper" },
		{ "patterns", "appearance/Desktop Patterns" },
		{ "sounds", "sounds" },
	};
	QString prefix = name;
	prefix.replace(QRegularExpression("[^A-Za-z0-9_-]"), "_");
	prefix = prefix.left(24);
	for (const auto &f : folders) {
		const QString src = outputDir(name) + "/" + f.sub;
		const QString dest = base + "/" + f.dest;
		QDir().mkpath(dest);
		QFileInfoList all = QDir(src).entryInfoList(QDir::Files, QDir::Name);
		/* Only the decoded assets install: the bundle keeps the raw
		 * resource dumps (*.bin) alongside for reference, and a preset
		 * pointing at one fails to apply ("pattern is missing"). A
		 * desktop picture stays whatever the extractor wrote: a PICT is
		 * decoded to PNG, while a JPEG data fork is copied as it is. */
		const QStringList keptExt = (f.sub == QStringLiteral("sounds"))
			? QStringList{ "wav" }
			: (f.sub == QStringLiteral("wallpapers"))
			? QStringList{ "png", "jpg", "jpeg", "gif", "tif", "tiff", "bmp" }
			: QStringList{ "png" };
		QFileInfoList files;
		for (const QFileInfo &file : all) {
			if (keptExt.contains(file.suffix(), Qt::CaseInsensitive)) {
				files << file;
			}
		}
		if (f.sub == QStringLiteral("patterns")) {
			// Only the desktop pattern (scen patt) and mono PAT tiles are
			// desktop art; the colour-pattern files are widget skins.
			QFileInfoList kept;
			for (const QFileInfo &file : files) {
				if (file.fileName() == "desktop-pattern.png" ||
						file.fileName().startsWith("pattern-")) {
					kept << file;
				}
			}
			files = kept;
			// Prefer the theme's own desktop pattern.
			std::sort(files.begin(), files.end(), [](const QFileInfo &a, const QFileInfo &b) {
				const bool ad = a.fileName() == "desktop-pattern.png";
				const bool bd = b.fileName() == "desktop-pattern.png";
				return ad != bd ? ad : a.fileName() < b.fileName();
			});
		}
		if (f.sub == QStringLiteral("wallpapers")) {
			// Prefer the dpnm desktop wallpaper over stray pictures.
			std::sort(files.begin(), files.end(), [](const QFileInfo &a, const QFileInfo &b) {
				const bool ad = a.fileName().startsWith("desktop-wallpaper.");
				const bool bd = b.fileName().startsWith("desktop-wallpaper.");
				return ad != bd ? ad : a.fileName() < b.fileName();
			});
		}
		QStringList installed;
		for (const QFileInfo &file : files) {
			const QString id = prefix + "-" + file.completeBaseName();
			QString name = id + "." + file.suffix();
			bool converted = false;
			if (f.sub == QStringLiteral("wallpapers") &&
					file.suffix().compare("png", Qt::CaseInsensitive) != 0) {
				/* The desktop loads a wallpaper as PNG (cairo): convert
				 * whatever Mac OS 9 held (JPEG, GIF, TIFF, BMP) with
				 * Qt, so a picture is not skipped for its format. */
				QImage image(file.filePath());
				if (!image.isNull()) {
					const QString png = id + ".png";
					QFile::remove(dest + "/" + png);
					if (image.save(dest + "/" + png, "PNG")) {
						name = png;
						converted = true;
					}
				}
			}
			if (!converted) {
				QFile::remove(dest + "/" + name);
				QFile::copy(file.filePath(), dest + "/" + name);
			}
			/* A previous import may have left the same picture under
			 * another extension. */
			for (const char *other : { "png", "jpg", "jpeg", "gif", "tif", "tiff", "bmp" }) {
				const QString candidate = id + "." + other;
				if (candidate != name) {
					QFile::remove(dest + "/" + candidate);
				}
			}
			installed << name;
		}
		if (f.sub == QStringLiteral("sounds")) {
			/* Older ZacOS installs copied a theme's Sound Set here too.
			 * It belongs to Sound Sets only now; drop the alert files
			 * this import no longer supplies, keeping the theme's real
			 * alert sounds (and the user's own). */
			const QStringList previous = QDir(dest).entryList(
				{ prefix + "-sound-*.wav" }, QDir::Files);
			for (const QString &old : previous) {
				if (!installed.contains(old)) {
					QFile::remove(dest + "/" + old);
				}
			}
		}
		/* The System's own alert sounds are offered, never chosen as the theme's. */
		for (int i = 0; i < files.size(); i++) {
			if (f.sub == QStringLiteral("sounds") &&
					files[i].fileName().startsWith("system-")) {
				continue;
			}
			const QString copied = installed[i];
			const QString id = QFileInfo(copied).completeBaseName();
			if (f.sub == QStringLiteral("wallpapers")) *wallpaper = catalogId("wallpaper", copied);
			else if (f.sub == QStringLiteral("patterns")) *pattern = catalogId("user", copied);
			else *alert = id;
			break;
		}
	}
}

static QString soundThemeId(const QString &soundThemes, const QString &setName) {
	if (setName.isEmpty()) {
		return QString();
	}
	const QDir base(soundThemes);
	for (const QFileInfo &top : base.entryInfoList(
			QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name)) {
		if (top.fileName() == ".DS_Store") {
			continue;
		}
		if (top.isDir()) {
			if (QFileInfo::exists(top.filePath() + "/theme.json")) {
				if (top.fileName() == setName) {
					return "user:" + QString::fromLatin1(QCryptographicHash::hash(
						top.fileName().toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
				}
				continue;
			}
			for (const QFileInfo &child : QDir(top.filePath()).entryInfoList(QDir::Files, QDir::Name)) {
				QString leaf = child.fileName();
				if (leaf.startsWith("._")) {
					leaf = leaf.mid(2);
				}
				if (leaf != setName) {
					continue;
				}
				const QString identity = top.fileName() + "/" + leaf;
				return "user:" + QString::fromLatin1(QCryptographicHash::hash(
					identity.toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
			}
			continue;
		}
		QString leaf = top.fileName();
		if (leaf.startsWith("._")) {
			leaf = leaf.mid(2);
		}
		if (leaf != setName) {
			continue;
		}
		return "user:" + QString::fromLatin1(QCryptographicHash::hash(
			leaf.toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
	}
	return QString();
}

static void setThemeConfValue(const QString &name, const char *key, const QString &value) {
	const QString path = outputDir(name) + "/theme.conf";
	QFile f(path);
	QStringList lines;
	if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
		QTextStream in(&f);
		QString line;
		while (in.readLineInto(&line)) {
			if (!line.startsWith(QString::fromLatin1(key) + "=")) {
				lines << line;
			}
		}
		f.close();
	}
	if (!value.isEmpty()) {
		lines << QString::fromLatin1(key) + "=" + value;
	}
	if (f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
		QTextStream out(&f);
		for (const QString &l : lines) {
			out << l << "\n";
		}
	}
}

static bool copyTree(const QString &src, const QString &dst) {
	if (!QDir().mkpath(dst)) {
		return false;
	}
	bool ok = true;
	const QFileInfoList entries = QDir(src).entryInfoList(
		QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::System, QDir::Name);
	for (const QFileInfo &e : entries) {
		if (e.fileName() == ".DS_Store") {
			continue;
		}
		const QString target = dst + "/" + e.fileName();
		if (e.isDir()) {
			ok = copyTree(e.filePath(), target) && ok;
		} else {
			QFile::remove(target);
			ok = QFile::copy(e.filePath(), target) && ok;
		}
	}
	return ok;
}

/* Copy one Mac sound set as a file the sound-theme catalog can decode.
 * A set's sounds live in its resource fork. The System Folder copy keeps
 * each fork in .rsrc/NAME (or NAME/rsrc on the kernel's HFS mount), so
 * copying the data fork alone left every set silent. A raw fork and an
 * AppleDouble stream are both readable from one file by the catalog, so
 * the resolved fork becomes the set file itself. */
static bool copySoundSetFile(const QString &src, const QString &target) {
	const QString fork = resolveResourceFork(src);
	QFile::remove(target);
	if (fork != src && QFileInfo(fork).isFile()) {
		return QFile::copy(fork, target);
	}
	return QFile::copy(src, target);
}

static int copyMacSoundSets(const QString &src, const QString &dst) {
	int count = 0;
	const QFileInfoList entries = QDir(src).entryInfoList(
		QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::System, QDir::Name);
	for (const QFileInfo &e : entries) {
		const QString name = e.fileName();
		if (name == ".DS_Store" || name == ".rsrc" || name == ".finf") {
			continue;
		}
		if (name.startsWith("._")) {
			/* A resource-only Mac file (StuffIt often leaves just the
			 * AppleDouble companion): adopt it unless its data fork is
			 * also present and will be handled above. */
			const QString leaf = name.mid(2);
			if (leaf.isEmpty() || QFileInfo::exists(src + "/" + leaf)) {
				continue;
			}
			QDir().mkpath(dst);
			if (copySoundSetFile(e.filePath(), dst + "/" + leaf)) {
				count++;
			}
			continue;
		}
		bool ok;
		if (e.isDir()) {
			/* On the kernel's HFS mount a file's fork is NAME/rsrc, so a
			 * set can look like a folder holding only that fork. */
			const QStringList contents = QDir(e.filePath()).entryList(
				QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
			const QString fork = e.filePath() + "/rsrc";
			if (contents == QStringList{ "rsrc" } && QFileInfo(fork).isFile()) {
				QDir().mkpath(dst);
				ok = copySoundSetFile(fork, dst + "/" + name);
			} else {
				ok = copyTree(e.filePath(), dst + "/" + name);
			}
		} else {
			QDir().mkpath(dst);
			ok = copySoundSetFile(e.filePath(), dst + "/" + name);
		}
		if (ok) {
			count++;
		}
	}
	return count;
}

static bool installThemeSoundSet(const QString &name, const QString &soundThemes) {
	/* A Kaleidoscope scheme, or a theme that carries a full set, has its
	 * event sounds beside its artwork in the extractor's bundle. A folder
	 * with theme.json is the catalog's folder-set format, so its events
	 * arrive already named instead of being guessed from resource IDs.
	 * It is offered in Sound Sets but not selected: a scheme's set may
	 * carry only the WindowShade pair, and selecting it would silence the
	 * current set's other events. */
	const QString src = outputDir(name) + "/soundset";
	if (!QFileInfo::exists(src + "/theme.json")) {
		return false;
	}
	QString folder = name + " Sounds";
	folder.replace(QRegularExpression("[^A-Za-z0-9 _.-]"), "_");
	folder = folder.trimmed().left(120);
	if (folder.isEmpty()) {
		return false;
	}
	const QString dest = soundThemes + "/" + folder;
	if (QFileInfo(dest).isSymLink() || QFileInfo(dest).isFile()) {
		/* A classic set or a link already uses this name; never replace
		 * it with the scheme's smaller set. */
		return false;
	}
	QDir(dest).removeRecursively();
	return copyTree(src, dest);
}

static void stampThemeFileIcon(const QString &file, const QString &name) {
	const QImage fileIcon(outputDir(name) + "/file-icon.png");
	QImage folderIcon = fileIcon;
	/* Not every Mac OS 9 theme carried a Finder icon (Aqua, Gizmo,
	 * Hi-Tech and Liquid do not). Give their folder the theme's own
	 * folder art, then the Apple menu icon, so it is not a plain folder. */
	for (const char *fallback : { "/icons/folder-32.png", "/menu-icon.png",
			"/apple-menu.png" }) {
		if (!folderIcon.isNull()) {
			break;
		}
		folderIcon = QImage(outputDir(name) + fallback);
	}
	if (folderIcon.isNull()) {
		return;
	}
	QString target = file;
	const QString base = QFileInfo(file).fileName();
	if (base.startsWith("._")) {
		const QString sibling = QFileInfo(file).absolutePath() + "/" + base.mid(2);
		if (QFileInfo::exists(sibling)) {
			target = sibling;
		}
	}
	if (!fileIcon.isNull() && !writeCustomIconImage(target, fileIcon)) {
		qWarning() << "Could not stamp the theme file's icon onto" << target;
	}
	/* The folder the theme was filed into wears the same icon, so the
	 * theme is recognisable before its file is opened. */
	const QString folder = QFileInfo(target).absolutePath();
	if (folder.startsWith(appearanceThemesFolder() + "/") &&
			!writeCustomIconImage(folder, folderIcon)) {
		qWarning() << "Could not stamp the theme's icon onto" << folder;
	}
}
/* The System file's path in any copy layout the extractor accepts. A file
 * copied through Netatalk or Old Dog's Unix volume has its data fork as
 * `System` and its resource fork as `.rsrc/System`; the data fork has no
 * icons, Apple menu icon or fonts, so the resource fork must win. */
static QString systemFileIn(const QString &folder) {
	const QStringList candidates { folder + "/.rsrc/System", folder + "/._System",
		folder + "/System/rsrc", folder + "/System" };
	for (const QString &candidate : candidates) {
		if (QFileInfo(candidate).isFile() && isResourceFork(candidate)) {
			return candidate;
		}
	}
	for (const QString &candidate : candidates) {
		if (QFileInfo(candidate).isFile()) {
			return candidate;
		}
	}
	return QString();
}

/* "Apple Platinum": the built-in Platinum chrome with the user's own Mac
 * OS 9 System Folder assets. There is no Apple Platinum theme file to
 * import (the one in Theme Files is a stub), so this builds the theme from
 * the System Folder alone. */
static int platinumTheme(bool batch, const QString &systemArg) {
	auto fail = [&](const QString &why) {
		if (batch) {
			fprintf(stderr, "zacos9-themeinstaller: %s\n", qPrintable(why));
		} else {
			QMessageBox::warning(nullptr, tr9("Apple Platinum"), why);
		}
		return 2;
	};
	QString systemFolder;
	if (systemArg.isEmpty()) {
		systemFolder = macSystemFolder();
	} else {
		systemFolder = QFileInfo(systemArg).isDir() ? systemArg : QFileInfo(systemArg).absolutePath();
	}
	if (systemFolder.isEmpty()) {
		bool want = batch;
		if (!batch) {
			want = QMessageBox::question(nullptr, tr9("Apple Platinum"),
				tr9("Old Dog's Mac OS 9 System Folder wasn't found.\n\n"
					"Copy it from Old Dog's disk now? Apple Platinum uses its Apple\n"
					"menu icon, desktop icons and alert sounds; the disk is mounted\n"
					"read-only and may ask for an administrator's password."),
				QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) == QMessageBox::Yes;
		}
		if (want) {
			QString copied, why;
			if (importSystemFolder(&copied, &why, true)) {
				systemFolder = macSystemFolder();
			} else {
				return fail(why);
			}
		}
	}
	if (systemFolder.isEmpty()) {
		return fail(tr9("A Mac OS 9 System Folder is needed. Put one in ~/Classic, "
			"or set Old Dog's startup disk first."));
	}
	/* System Resources holds the icon suites the desktop draws, including
	 * the hard disk. An older copy can have the System file but not this
	 * fork; merge it out of Old Dog's disk before building, so the drive
	 * is the Mac OS 9 icon rather than the Finder's low-depth fallback. */
	const QString assets = macSystemAssetsFolder(systemFolder);
	QString resourcesWhy;
	if (!hasSystemResources(assets)) {
		QString copied, why;
		if (!importSystemFolder(&copied, &why, false)) {
			resourcesWhy = why;
		}
	}
	const bool missingResources = !systemResourcesAvailable(systemFolder);
	if (missingResources && resourcesWhy.isEmpty()) {
		resourcesWhy = tr9("System Resources was not found on Old Dog's startup disk.");
	}
	const QString system = systemFileIn(systemFolder);
	if (system.isEmpty()) {
		return fail(tr9("That folder has no usable System file: its resource fork is "
			"missing. Copy it out of Old Dog's disk first."));
	}
	const QString name = "Apple Platinum";
	QString error;
	if (!runPlatinumExtractor(system, name, &error)) {
		return fail(error);
	}
	if (!QFileInfo::exists(outputDir(name) + "/theme.conf")) {
		return fail(tr9("The System Folder supplied no usable Mac OS 9 artwork."));
	}
	/* The System's own sounds and patterns are offered in Appearance, but
	 * Apple Platinum keeps Mac OS 9's Pewter desktop and no wallpaper. */
	QString wallpaper, pattern, alert;
	installThemeAssets(name, &wallpaper, &pattern, &alert);
	/* The Mac OS 9 faces are installed for programs and the extracted
	 * .pfonts for the interface; the preset carries the program family. */
	const QString fontFamily = installThemeFonts(name);
	const QString presetId = writeAppearancePreset(system, name, "", "pewter", "", fontFamily, "none", &error);
	if (presetId.isEmpty()) {
		return fail(error);
	}
	pl_setting_set("appearance-theme", presetId.toUtf8().constData());
	pl_setting_set("theme-bundle", name.toUtf8().constData());
	pl_setting_set("pattern", "pewter");
	pl_setting_set("wallpaper", nullptr);
	pl_setting_set("background", "pattern");
	pl_setting_set("alert-sound", nullptr);
	pl_setting_set("sound-theme", "none");
	pl_setting_set("accent", nullptr);
	pl_setting_set("highlight", nullptr);
	if (!fontFamily.isEmpty()) {
		pl_setting_set("font-family", fontFamily.toUtf8().constData());
	}
	zac_theme_apply();
	if (missingResources && batch) {
		fprintf(stderr, "zacos9-themeinstaller: Apple Platinum was built without "
			"System Resources, so the desktop hard disk keeps the Finder's older "
			"drive icon. %s\n", qPrintable(resourcesWhy));
	}
	if (batch) {
		printf("installed %s\n", qPrintable(outputDir(name)));
		return 0;
	}
	if (missingResources) {
		QMessageBox box(QMessageBox::Warning, tr9("Apple Platinum"),
			tr9("Apple Platinum was built, but your Mac OS 9 System Resources file "
				"was not found, so the desktop hard disk keeps the Finder's older "
				"drive icon.\n\n"
				"To get the Mac OS 9 drive:\n"
				"1. Open Startup Disk and choose your Old Dog startup disk, or copy "
				"the complete System Folder from it.\n"
				"2. Choose Apple Platinum in Appearance again.\n\n"
				"ZacOS could not copy it automatically: %1").arg(resourcesWhy),
			QMessageBox::NoButton);
		QPushButton *startup = box.addButton(tr9("Open Startup Disk..."),
			QMessageBox::ActionRole);
		box.addButton(QMessageBox::Close);
		box.exec();
		if (box.clickedButton() == startup) {
			QProcess::startDetached(siblingProgram("zacos9-controlpanel"),
				{ "startupdisk" });
		}
		return 0;
	}
	QMessageBox::information(nullptr, tr9("Apple Platinum"),
		tr9("Apple Platinum was built from your Mac OS 9 System Folder.\n\n"
			"It uses Silver Coat's Platinum window chrome and the Pewter\n"
			"desktop, with your own Apple menu icon, desktop icons, alert\n"
			"sounds and fonts.\n\n"
			"The Apple menu icon and interface fonts appear after you log\n"
			"out and back in."));
	return 0;
}

int main(int argc, char *argv[]) {
	qputenv("QT_WAYLAND_DISABLE_WINDOWDECORATION", "1");
	QApplication app(argc, argv);
	zacos9_i18n_init();
	/* Its window is interface: labels are translated as they are drawn. */
	zacos9_i18n_labels(1);
	QApplication::setApplicationName(tr9("Theme Installer"));
	QGuiApplication::setDesktopFileName("zacos9-themeinstaller");

	/* Non-interactive (and testable): --file PATH [--name NAME].
	 * --no-apply rebuilds an installed theme's bundle without making it
	 * the current theme: the Appearance catalogue uses it when an update
	 * gives the extractor more to decode, so a batch rebuild does not
	 * cycle the desktop through every installed theme. */
	QString file, name, system;
	bool batch = false;
	bool copyFolder = false;
	bool platinum = false;
	bool noApply = false;
	for (int i = 1; i < argc; i++) {
		const QString a = QString::fromLocal8Bit(argv[i]);
		if (a == "--file" && i + 1 < argc) { file = QString::fromLocal8Bit(argv[++i]); batch = true; }
		else if (a == "--name" && i + 1 < argc) { name = QString::fromLocal8Bit(argv[++i]); batch = true; }
		else if (a == "--system" && i + 1 < argc) { system = QString::fromLocal8Bit(argv[++i]); }
		else if (a == "--copy-system-folder") { copyFolder = true; batch = true; }
		else if (a == "--platinum") { platinum = true; }
		else if (a == "--no-apply") { noApply = true; batch = true; }
		else if (a == "--batch") { batch = true; }
		else if (!a.startsWith("--")) { file = a; }
	}

	/* Copy Old Dog's System Folder and stop: no theme file needed. */
	if (copyFolder && file.isEmpty()) {
		QString copied, why;
		if (!importSystemFolder(&copied, &why)) {
			fprintf(stderr, "zacos9-themeinstaller: %s\n", qPrintable(why));
			return 2;
		}
		printf("%s\n", qPrintable(copied));
		return 0;
	}

	/* A theme from the System Folder alone: the built-in Platinum chrome
	 * plus the user's own assets. */
	if (platinum) {
		return platinumTheme(batch, system);
	}

	if (file.isEmpty()) {
		QMessageBox::information(nullptr, tr9("Theme Installer"),
			tr9("Choose the Mac OS 9 theme file you copied out of Mac OS 9.\n\n"
			"In Old Dog, copy the theme from Appearance ▸ Theme Files to your\n"
			"home folder, then pick it here. The theme's name comes from the file."));
		file = QFileDialog::getOpenFileName(nullptr, tr9("Choose the Mac OS 9 theme file"),
			QDir::homePath());
		if (file.isEmpty()) {
			return 0;
		}
	}
	if (!QFileInfo::exists(file)) {
		if (batch) {
			fprintf(stderr, "zacos9-themeinstaller: no such theme file: %s\n", qPrintable(file));
			return 2;
		}
		QMessageBox::critical(nullptr, tr9("Theme Installer"),
			tr9("That file doesn't exist. Copy the theme out of Mac OS 9 first."));
		return 1;
	}

	if (name.isEmpty()) {
		name = nameFromFile(file);
	}
	name = name.trimmed();
	/* Apple Platinum is the appearance built into Mac OS 9, not a theme:
	 * the file in Appearance ▸ Theme Files is a stub with no artwork. An
	 * import would only rebuild the default look, which reads as "nothing
	 * happened" (issue #295). Say that instead, and point at Silver Coat,
	 * which is ZacOS's Platinum. */
	if (nameFromFile(file).compare(QStringLiteral("Apple Platinum"), Qt::CaseInsensitive) == 0) {
		const QString message =
			tr9("Apple Platinum is not a theme file.\n\n"
				"It is the appearance built into Mac OS 9; the Apple Platinum file\n"
				"in Appearance ▸ Theme Files is a stub with no artwork.\n"
				"ZacOS's own Platinum is the built-in Silver Coat theme in\n"
				"Appearance ▸ Themes. For the Mac OS 9 desktop too, choose the\n"
				"Pewter pattern in Appearance ▸ Desktop.\n\n"
				"A third-party Appearance theme or Kaleidoscope scheme (Hi-Tech,\n"
				"Gizmo, DSG) has its own artwork and imports from its theme file.");
		if (batch) {
			fprintf(stderr, "zacos9-themeinstaller: %s\n", qPrintable(message));
			return 0;
		}
		QMessageBox::information(nullptr, tr9("Theme Installer"), message);
		return 0;
	}
	const QString fork = resolveResourceFork(file);
	/* The user's own Mac OS 9 System Folder supplies the Apple menu icon,
	 * the busy pointers, the alert sounds, the desktop pictures and the
	 * fonts. Old Dog keeps it at ~/Classic/System Folder; a copy dragged
	 * onto the Mac's Unix volume (the home folder) lands at
	 * ~/System Folder. --system names a System file directly. */
	QString systemFolder;
	if (system.isEmpty()) {
		systemFolder = macSystemFolder();
		if (systemFolder.isEmpty()) {
			/* Copy it out of Old Dog's disk, which is the only lossless
			 * source of the resource forks themes need. The desktop's
			 * drop import is a batch run, so it must do this without a
			 * question; otherwise themes such as Apple Platinum silently
			 * lose their Apple menu icon. A terminal batch import behaves
			 * the same as the interactive installer. */
			bool want = copyFolder || batch;
			if (!batch) {
				want = QMessageBox::question(nullptr, tr9("Theme Installer"),
					tr9("Old Dog's Mac OS 9 System Folder wasn't found.\n\n"
					"Copy it from Old Dog's disk into your Classic folder? The theme\n"
					"uses its Apple menu icon, desktop pictures, sounds and fonts.\n"
					"The disk is mounted read-only; you may be asked for an\n"
					"administrator's password."),
					QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) ==
					QMessageBox::Yes;
			}
			if (want) {
				QString copied, why;
				/* A batch import must not replace a partial System Folder
				 * the user may be filling in; only an explicit copy or the
				 * interactive Yes may do that. */
				if (importSystemFolder(&copied, &why, copyFolder || !batch)) {
					systemFolder = macSystemFolder();
				} else if (batch) {
					fprintf(stderr, "zacos9-themeinstaller: %s\n", qPrintable(why));
				} else {
					QMessageBox::warning(nullptr, tr9("Theme Installer"),
						tr9("The System Folder couldn't be copied:\n\n%1\n\nThe theme installs without its "
							"Apple menu icon, pictures, sounds and fonts.").arg(why));
				}
			}
		}
		if (!systemFolder.isEmpty()) {
			system = systemFileIn(systemFolder);
		}
	} else {
		systemFolder = QFileInfo(system).absolutePath();
	}
	const QString systemFork = system.isEmpty() ? QString() : resolveResourceFork(system);
	QString error;
	if (!runExtractor(fork, name, systemFork, systemFolder, &error)) {
		if (batch) {
			fprintf(stderr, "zacos9-themeinstaller: %s\n", qPrintable(error));
			return 2;
		}
		QMessageBox::critical(nullptr, tr9("Theme Installer"), error);
		return 2;
	}
	if (!bundleHasTheme(name)) {
		/* The file held no resource fork — it was the empty data fork. Tell
		 * the user to copy the theme out of Mac OS 9 properly. */
		const QString message =
			tr9("ZacOS found no Mac OS 9 artwork in that file.\n\n"
			"The file must be the theme's resource fork. Copy the theme from\n"
			"Appearance ▸ Theme Files in Mac OS 9 (Old Dog) to your home folder,\n"
			"which materialises its resource fork as a .rsrc/.finf companion.\n"
			"Then choose the file again.");
		if (batch) {
			fprintf(stderr, "zacos9-themeinstaller: no Mac OS 9 artwork in %s\n", qPrintable(file));
			return 2;
		}
		QMessageBox::warning(nullptr, tr9("Theme Installer"), message);
		return 1;
	}
	QString wallpaper, pattern, alert;
	installThemeAssets(name, &wallpaper, &pattern, &alert);
	const QString soundThemes = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
		"/zacos9/appearance/Sound Sets";
	QString soundSetFolder = macSystemAssetsFolder(systemFolder) + "/Appearance/Sound Sets";
	if (!QDir(soundSetFolder).exists()) {
		soundSetFolder = QDir::homePath() + "/Classic/Appearance add-ons/Sound Sets";
	}
	int soundSets = copyMacSoundSets(soundSetFolder, soundThemes);
	const QString soundId = soundThemeId(soundThemes, themeConfValue(name, "sound-set"));
	/* A scheme's own sounds are not a named Sound Sets file; install them
	 * as a folder set so they appear in the Sound Sets window too. They
	 * are not selected: the set may hold only the WindowShade pair, and
	 * choosing it would silence the current set's other events. */
	if (installThemeSoundSet(name, soundThemes)) {
		soundSets++;
	}
	const QString fontFamily = installThemeFonts(name);
	const QString presetId = writeAppearancePreset(file, name, wallpaper, pattern, alert, fontFamily, soundId, &error);
	if (presetId.isEmpty()) {
		if (batch) {
			fprintf(stderr, "zacos9-themeinstaller: %s\n", qPrintable(error));
			return 2;
		}
		QMessageBox::critical(nullptr, tr9("Theme Installer"), error);
		return 2;
	}
	// The preset named the desktop art; apply it now, not just when the user
	// re-clicks the theme in Appearance. Wallpaper wins over pattern.
	setThemeConfValue(name, "pattern", pattern);
	setThemeConfValue(name, "wallpaper", wallpaper);
	setThemeConfValue(name, "background", !wallpaper.isEmpty() ? "wallpaper" :
		!pattern.isEmpty() ? "pattern" : "");
	setThemeConfValue(name, "alert-sound", alert);
	setThemeConfValue(name, "sound-theme", soundId);
	/* Drop whatever the previous theme put here when this one supplies
	 * nothing, so a theme with no desktop picture does not keep the last
	 * one's wallpaper and pattern underneath its chrome. */
	const QByteArray patternBytes = pattern.toUtf8();
	const QByteArray wallpaperBytes = wallpaper.toUtf8();
	const QByteArray alertBytes = alert.toUtf8();
	/* A theme's own sound set is applied when it names one; without one,
	 * the interface sound set the user chose stays. */
	if (!noApply) {
		if (!soundId.isEmpty()) {
			pl_setting_set("sound-theme", soundId.toUtf8().constData());
		}
		pl_setting_set("pattern", patternBytes.isEmpty() ? nullptr : patternBytes.constData());
		pl_setting_set("wallpaper", wallpaperBytes.isEmpty() ? nullptr : wallpaperBytes.constData());
		pl_setting_set("background", !wallpaper.isEmpty() ? "wallpaper" : "pattern");
		pl_setting_set("alert-sound", alertBytes.isEmpty() ? nullptr : alertBytes.constData());
		pl_setting_set("appearance-theme", presetId.toUtf8().constData());
		pl_setting_set("theme-bundle", name.toUtf8().constData());
		if (!fontFamily.isEmpty()) {
			pl_setting_set("font-family", fontFamily.toUtf8().constData());
		}
	}
	stampThemeFileIcon(file, name);
	/* The desktop background and alert sound live in the preset, not
	 * theme.conf: apply them here so installing a theme repaints the
	 * desktop, not just its window chrome. */
	/* What the theme asked for but the user's Mac OS 9 install did not
	 * supply, so a partial import says so instead of looking broken. */
	QStringList missing;
	if (!QFileInfo::exists(outputDir(name) + "/apple-menu.png")) {
		missing << tr9("Apple menu icon");
	}
	if (wallpaper.isEmpty()) {
		missing << tr9("desktop picture");
	}
	if (!QFileInfo::exists(outputDir(name) + "/icons/disk-32.png")) {
		missing << "hard disk icon";
	}
	if (QDir(outputDir(name) + "/fonts").entryList({ "*.ttf" }, QDir::Files).isEmpty()) {
		missing << "fonts";
	}
	if (!noApply) {
		zac_theme_apply();
	}
	if (batch) {
		printf("%s %s (%d sound sets", noApply ? "rebuilt" : "installed",
			qPrintable(outputDir(name)), soundSets);
		if (!missing.isEmpty()) {
			printf("; not found: %s", qPrintable(missing.join(", ")));
		}
		printf(")\n");
		return 0;
	}
	QString message = tr9("Theme “%1” was installed from your Mac OS 9 folder.").arg(name);
	if (!missing.isEmpty()) {
		message += tr9("\n\nYour Mac OS 9 System Folder did not supply its %1; the theme keeps ZacOS's own.")
			.arg(missing.join(tr9(", ")));
	}
	QMessageBox::information(nullptr, tr9("Theme Installer"), message);
	return 0;
}
