#include "macclassic.h"

#include "items.h"
#include "macicons.h"
#include "programs.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <algorithm>
#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>

static constexpr int MAX_SCAN_DEPTH = 4;

QString macClassicRoot() {
	QString root = qEnvironmentVariable("ZACOS9_EXECUTOR_DIR");
	if (root.isEmpty()) {
		root = qEnvironmentVariable("ZACOS9_CLASSIC_DIR");
	}
	if (root.isEmpty()) {
		root = QDir::homePath() + "/Classic";
	}
	return QDir::cleanPath(root);
}

QString macClassicAppsDirectory() {
	return macClassicRoot() + "/Applications";
}

QString macClassicEntriesDirectory() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/applications";
}

static bool isHiddenName(const QString &name) {
	return name.startsWith('.');
}

static void scanClassicApps(const QString &directory, int depth, std::vector<MacClassicApp> *apps) {
	if (depth > MAX_SCAN_DEPTH) {
		return;
	}
	const QFileInfoList entries = QDir(directory).entryInfoList(
		QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks,
		QDir::Name | QDir::IgnoreCase);
	for (const QFileInfo &entry : entries) {
		if (isHiddenName(entry.fileName())) {
			continue;
		}
		if (entry.isDir()) {
			scanClassicApps(entry.absoluteFilePath(), depth + 1, apps);
		} else if (entry.isFile() && isClassicApplication68k(entry.absoluteFilePath())) {
			apps->push_back({ entry.fileName(), entry.absoluteFilePath() });
		}
	}
}

std::vector<MacClassicApp> macClassicApps() {
	std::vector<MacClassicApp> apps;
	const QString directory = macClassicAppsDirectory();
	if (QDir(directory).exists()) {
		scanClassicApps(directory, 0, &apps);
	}
	std::sort(apps.begin(), apps.end(), [](const MacClassicApp &a, const MacClassicApp &b) {
		const int c = a.name.compare(b.name, Qt::CaseInsensitive);
		return c != 0 ? c < 0 : a.path < b.path;
	});
	apps.erase(std::unique(apps.begin(), apps.end(), [](const MacClassicApp &a, const MacClassicApp &b) {
		return a.path == b.path;
	}), apps.end());
	return apps;
}

static QString escapeEntryText(QString text) {
	text.replace('\\', "\\\\");
	text.replace('\n', "\\n");
	text.replace('\r', QString());
	return text;
}

static QString quoteExec(const QString &arg) {
	QString out;
	for (const QChar ch : arg) {
		if (ch == '\\' || ch == '"' || ch == '`' || ch == '$') {
			out += '\\';
		}
		out += ch;
	}
	out.replace('%', "%%");
	return "\"" + out + "\"";
}

/* Each app gets its own icon cache file; extract it once from the
 * application's resource fork. */
static QString iconFor(const QString &appPath, const QString &id) {
	QString cache = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
	if (cache.isEmpty()) {
		cache = QDir::homePath() + "/.cache";
	}
	const QString dir = cache + "/zacos9/mac-classic-apps";
	const QString iconPath = dir + "/" + id + ".png";
	const QFileInfo cached(iconPath);
	if (cached.isFile() && cached.size() > 0) {
		return iconPath;
	}
	const QImage icon = macResourceIconImage(appPath);
	if (icon.isNull() || !QDir().mkpath(dir) || !icon.save(iconPath, "PNG")) {
		return QString();
	}
	return iconPath;
}

bool looksLikeMacInstaller(const QString &path) {
	const QString name = QFileInfo(path).fileName().toCaseFolded();
	return name.contains("install") || name.contains("setup");
}

bool syncMacClassicApps() {
	const QString entriesDir = macClassicEntriesDirectory();
	QHash<QString, QByteArray> wanted;
	for (const MacClassicApp &app : macClassicApps()) {
		const QString path = QFileInfo(app.path).absoluteFilePath();
		const QString hash = QString::fromLatin1(QCryptographicHash::hash(
			path.toUtf8(), QCryptographicHash::Sha1).toHex().left(12));
		const QString id = "macclassic-" + hash;
		const QString file = id + ".desktop";
		/* The desktop files share the user's applications directory with
		 * other launchers; sync only ever removes the macclassic- ones. */
		QString body = "[Desktop Entry]\n"
			"Type=Application\n"
			"Name=" + escapeEntryText(app.name) + "\n"
			"Comment=Classic 68K Mac application for Executor 2000\n"
			"Exec=zacos9-executor --open " + quoteExec(path) + "\n"
			"Categories=X-ZacOS9-MacClassicApp;\n"
			"Terminal=false\n"
			"X-ZacOS9-MacClassicPath=" + escapeEntryText(path) + "\n";
		const QString icon = iconFor(path, id);
		if (!icon.isEmpty()) {
			body += "Icon=" + escapeEntryText(icon) + "\n";
		}
		wanted.insert(file, body.toUtf8());
	}
	bool changed = false;
	if (QDir().mkpath(entriesDir)) {
		const QFileInfoList existing = QDir(entriesDir).entryInfoList(
			{ "macclassic-*.desktop" }, QDir::Files);
		for (const QFileInfo &entry : existing) {
			if (!wanted.contains(entry.fileName())) {
				if (QFile::remove(entry.absoluteFilePath())) {
					changed = true;
				}
			}
		}
	}
	for (auto it = wanted.begin(); it != wanted.end(); ++it) {
		const QString file = entriesDir + "/" + it.key();
		QFile current(file);
		if (current.open(QIODevice::ReadOnly) && current.readAll() == it.value()) {
			continue;
		}
		QSaveFile out(file);
		if (out.open(QIODevice::WriteOnly) && out.write(it.value()) == it.value().size() &&
				out.commit()) {
			changed = true;
		}
	}
	return changed;
}

static bool containsClassic68k(const QString &path, int depth = 0) {
	if (depth > MAX_SCAN_DEPTH) {
		return false;
	}
	const QFileInfo info(path);
	if (info.isFile()) {
		return isClassicApplication68k(path);
	}
	if (!info.isDir()) {
		return false;
	}
	const QFileInfoList entries = QDir(path).entryInfoList(
		QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks,
		QDir::Name | QDir::IgnoreCase);
	for (const QFileInfo &entry : entries) {
		if (isHiddenName(entry.fileName())) {
			continue;
		}
		if (containsClassic68k(entry.absoluteFilePath(), depth + 1)) {
			return true;
		}
	}
	return false;
}

static void collectAppNames(const QString &path, QStringList *names, int depth = 0) {
	if (depth > MAX_SCAN_DEPTH) {
		return;
	}
	const QFileInfo info(path);
	if (info.isFile()) {
		if (isClassicApplication68k(path)) {
			*names << info.fileName();
		}
		return;
	}
	if (!info.isDir()) {
		return;
	}
	const QFileInfoList entries = QDir(path).entryInfoList(
		QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks,
		QDir::Name | QDir::IgnoreCase);
	for (const QFileInfo &entry : entries) {
		if (!isHiddenName(entry.fileName())) {
			collectAppNames(entry.absoluteFilePath(), names, depth + 1);
		}
	}
}

static bool copySidecar(const QString &sourceParent, const QString &destParent,
		const QString &name, const QString &destName, const QString &metadata) {
	const QString source = sourceParent + "/" + metadata + "/" + name;
	if (!QFileInfo(source).isFile()) {
		return true;
	}
	if (!QDir().mkpath(destParent + "/" + metadata)) {
		return false;
	}
	const QString dest = destParent + "/" + metadata + "/" + destName;
	QFile::remove(dest);
	return QFile::copy(source, dest);
}

static bool moveSidecar(const QString &sourceParent, const QString &destParent,
		const QString &name, const QString &destName, const QString &metadata) {
	const QString source = sourceParent + "/" + metadata + "/" + name;
	if (!QFileInfo(source).isFile()) {
		return true;
	}
	if (!QDir().mkpath(destParent + "/" + metadata)) {
		return false;
	}
	const QString dest = destParent + "/" + metadata + "/" + destName;
	QFile::remove(dest);
	if (QFile::rename(source, dest)) {
		return true;
	}
	return QFile::copy(source, dest) && QFile::remove(source);
}

static bool copyDirectory(const QString &source, const QString &dest) {
	if (!QDir().mkpath(dest)) {
		return false;
	}
	const QDir from(source);
	const QFileInfoList entries = from.entryInfoList(
		QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks);
	for (const QFileInfo &entry : entries) {
		const QString to = dest + "/" + entry.fileName();
		if (entry.isDir()) {
			if (!copyDirectory(entry.absoluteFilePath(), to)) {
				return false;
			}
		} else if (!QFile::copy(entry.absoluteFilePath(), to)) {
			return false;
		}
	}
	return true;
}

static bool moveClassicPath(const QString &source, const QString &dest) {
	if (QDir().rename(source, dest)) {
		return true;
	}
	const QFileInfo info(source);
	if (info.isDir()) {
		if (!copyDirectory(source, dest)) {
			return false;
		}
		return QDir(source).removeRecursively();
	}
	if (!QFile::copy(source, dest)) {
		return false;
	}
	return QFile::remove(source);
}

static QString uniqueDestination(const QString &directory, const QString &name) {
	QString candidate = name;
	const QFileInfo input(name);
	const QString base = input.completeBaseName().isEmpty() ? name : input.completeBaseName();
	const QString suffix = input.suffix();
	for (int n = 2; QFileInfo::exists(directory + "/" + candidate); n++) {
		candidate = base + " " + QString::number(n) + (suffix.isEmpty() ? QString() : "." + suffix);
	}
	return candidate;
}

bool prepareMacInstallStaging(const QString &installer, QString *staging, QString *error) {
	if (staging) {
		staging->clear();
	}
	if (error) {
		error->clear();
	}
	const QFileInfo info(installer);
	if (!info.isFile() || !isClassicApplication(installer)) {
		if (error) {
			*error = "That isn't a classic Mac application.";
		}
		return false;
	}
	if (!isClassicApplication68k(installer)) {
		if (error) {
			*error = "This is a PowerPC classic Mac application; Old Dog can run it in Mac OS.";
		}
		return false;
	}
	const QString base = macClassicRoot() + "/.installing";
	if (!QDir().mkpath(base)) {
		if (error) {
			*error = "The installer's staging folder couldn't be created.";
		}
		return false;
	}
	QTemporaryDir temp(base + "/install-XXXXXX");
	if (!temp.isValid()) {
		if (error) {
			*error = "The installer's staging folder couldn't be created.";
		}
		return false;
	}
	temp.setAutoRemove(false);
	const QString dir = temp.path();
	if (!QDir().mkpath(dir + "/Applications")) {
		QDir(dir).removeRecursively();
		if (error) {
			*error = "The installer's Applications folder couldn't be created.";
		}
		return false;
	}
	const QString name = info.fileName();
	const QString parent = info.absolutePath();
	const QString copied = dir + "/" + name;
	if (!QFile::copy(installer, copied) ||
			!copySidecar(parent, dir, name, name, ".finf") ||
			!copySidecar(parent, dir, name, name, ".rsrc")) {
		QDir(dir).removeRecursively();
		if (error) {
			*error = "The installer couldn't be prepared for running.";
		}
		return false;
	}
	QFile::setPermissions(copied, QFile::permissions(copied) | QFile::ReadOwner | QFile::WriteOwner);
	if (staging) {
		const QString canonical = QFileInfo(dir).canonicalFilePath();
		*staging = canonical.isEmpty() ? dir : canonical;
	}
	return true;
}

static QString loopBackingForDevice(const QString &device) {
	const QString kernel = QFileInfo(device).fileName();
	if (!kernel.startsWith(QLatin1String("loop"))) {
		return QString();
	}
	auto readBacking = [](const QString &name) {
		QFile file("/sys/class/block/" + name + "/loop/backing_file");
		if (!file.open(QIODevice::ReadOnly)) {
			return QString();
		}
		return QString::fromUtf8(file.read(4096)).trimmed();
	};
	QString backing = readBacking(kernel);
	if (backing.isEmpty()) {
		const int partition = kernel.indexOf('p', 4);
		if (partition > 4 && partition + 1 < kernel.size()) {
			backing = readBacking(kernel.left(partition));
		}
	}
	return backing;
}

static bool macVolumeImageLookup(const QString &path, bool allowRoot, QString *image,
		QString *entry, QString *label) {
	if (image) {
		image->clear();
	}
	if (entry) {
		entry->clear();
	}
	if (label) {
		label->clear();
	}
	if (path.isEmpty()) {
		return false;
	}
	const QString clean = QDir::cleanPath(path);
	QString records = qEnvironmentVariable("ZACOS9_MAC_MOUNT_RECORDS");
	if (records.isEmpty()) {
		records = "/run/media/zacos9-mac/" + QString::number(getuid());
	}
	QString bestImage, bestEntry, bestLabel;
	int bestLength = -1;
	for (const QFileInfo &recordInfo : QDir(records).entryInfoList(
			{ "*.json" }, QDir::Files | QDir::NoSymLinks)) {
		QFile record(recordInfo.absoluteFilePath());
		if (!record.open(QIODevice::ReadOnly) || record.size() > 65536) {
			continue;
		}
		const QJsonObject info = QJsonDocument::fromJson(record.readAll()).object();
		QString backing = info.value("backingImage").toString();
		if (backing.isEmpty()) {
			backing = loopBackingForDevice(info.value("device").toString());
		}
		if (!backing.isEmpty() && !backing.startsWith('/')) {
			backing.prepend('/');
		}
		if (backing.isEmpty() || !QFileInfo(backing).isFile()) {
			continue;
		}
		QStringList roots;
		for (const QJsonValue &value : info.value("paths").toArray()) {
			roots << value.toString();
		}
		if (roots.isEmpty()) {
			roots << info.value("path").toString();
		}
		for (const QString &rootValue : roots) {
			const QString root = QDir::cleanPath(rootValue);
			if (root.isEmpty() || root == "/" || (!clean.startsWith(root + "/") &&
					clean != root)) {
				continue;
			}
			if (clean == root && !allowRoot) {
				continue;
			}
			if (root.size() <= bestLength) {
				continue;
			}
			bestLength = root.size();
			bestImage = QFileInfo(backing).absoluteFilePath();
			bestEntry = clean == root ? QString() : clean.mid(root.size() + 1);
			bestLabel = info.value("name").toString();
		}
	}
	if (bestLength < 0 || (bestEntry.isEmpty() && !allowRoot)) {
		return false;
	}
	if (image) {
		*image = bestImage;
	}
	if (entry) {
		*entry = bestEntry;
	}
	if (label) {
		*label = bestLabel;
	}
	return true;
}

bool macVolumeImageForPath(const QString &path, QString *image, QString *entry) {
	if (path.isEmpty() || !QFileInfo(path).isFile()) {
		if (image) {
			image->clear();
		}
		if (entry) {
			entry->clear();
		}
		return false;
	}
	QString cleanEntry;
	if (!macVolumeImageLookup(path, false, image, &cleanEntry, nullptr)) {
		if (image) {
			image->clear();
		}
		if (entry) {
			entry->clear();
		}
		return false;
	}
	if (cleanEntry.isEmpty()) {
		return false;
	}
	if (entry) {
		*entry = cleanEntry;
	}
	return true;
}

bool macVolumeImageForMount(const QString &mountPath, QString *image, QString *label) {
	if (mountPath.isEmpty() || !QFileInfo(mountPath).isDir()) {
		if (image) {
			image->clear();
		}
		if (label) {
			label->clear();
		}
		return false;
	}
	QString cleanEntry, foundLabel;
	if (!macVolumeImageLookup(mountPath, true, image, &cleanEntry, &foundLabel) ||
			!cleanEntry.isEmpty()) {
		if (image) {
			image->clear();
		}
		if (label) {
			label->clear();
		}
		return false;
	}
	if (label) {
		*label = foundLabel.isEmpty() ? QFileInfo(mountPath).fileName() : foundLabel;
	}
	return true;
}

/* Run tools/mac-hfs.py and capture its output (stdout and stderr share one
 * pipe, which is read before waiting so the child cannot block on it). */
static bool runMacHfsTool(const QStringList &arguments, QByteArray *output, QString *error) {
	if (output) {
		output->clear();
	}
	if (error) {
		error->clear();
	}
	std::vector<QByteArray> storage;
	storage.push_back("python3");
	storage.push_back(QFile::encodeName(macHfsToolPath()));
	for (const QString &argument : arguments) {
		storage.push_back(QFile::encodeName(argument));
	}
	std::vector<char *> argv;
	argv.reserve(storage.size() + 1);
	for (QByteArray &argument : storage) {
		argv.push_back(argument.data());
	}
	argv.push_back(nullptr);
	int pipefd[2];
	if (pipe(pipefd) != 0) {
		if (error) {
			*error = "The Mac disk reader could not be started.";
		}
		return false;
	}
	const pid_t pid = fork();
	if (pid < 0) {
		close(pipefd[0]);
		close(pipefd[1]);
		if (error) {
			*error = "The Mac disk reader could not be started.";
		}
		return false;
	}
	if (pid == 0) {
		close(pipefd[0]);
		dup2(pipefd[1], STDOUT_FILENO);
		dup2(pipefd[1], STDERR_FILENO);
		if (pipefd[1] != STDOUT_FILENO && pipefd[1] != STDERR_FILENO) {
			close(pipefd[1]);
		}
		execvp("python3", argv.data());
		_exit(127);
	}
	close(pipefd[1]);
	QByteArray captured;
	char buffer[4096];
	for (;;) {
		const ssize_t n = read(pipefd[0], buffer, sizeof buffer);
		if (n > 0) {
			if (captured.size() < 4 * 1024 * 1024) {
				captured.append(buffer, int(std::min<ssize_t>(n, 4 * 1024 * 1024 - captured.size())));
			}
		} else if (n == 0) {
			break;
		} else if (errno != EINTR) {
			break;
		}
	}
	close(pipefd[0]);
	int status = 0;
	pid_t waited;
	do {
		waited = waitpid(pid, &status, 0);
	} while (waited < 0 && errno == EINTR);
	if (waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
		if (output) {
			*output = captured;
		}
		return true;
	}
	if (error) {
		QString why = QString::fromUtf8(captured).trimmed();
		if (why.startsWith(QLatin1String("mac-hfs: "))) {
			why.remove(0, 9);
		}
		*error = why.isEmpty() ? "The Mac disk reader stopped." : why;
	}
	return false;
}

static QStringList appNameTokens(const QString &name) {
	QStringList tokens;
	QString current;
	for (const QChar ch : name.toCaseFolded()) {
		if (ch.isLetterOrNumber()) {
			current += ch;
		} else if (!current.isEmpty()) {
			tokens << current;
			current.clear();
		}
	}
	if (!current.isEmpty()) {
		tokens << current;
	}
	return tokens;
}

static int appNameMatchScore(const QString &volumeLabel, const QString &entryName) {
	const QStringList wanted = appNameTokens(volumeLabel);
	const QStringList have = appNameTokens(QFileInfo(entryName).fileName());
	int score = 0;
	for (const QString &w : wanted) {
		for (const QString &h : have) {
			if (w == h) {
				score += 2;
				break;
			}
			if (w.size() >= 4 && h.size() >= 4 &&
					(w.startsWith(h) || h.startsWith(w))) {
				score += 1;
				break;
			}
		}
	}
	return score;
}

static QStringList classicVolumeApplicationEntries(const QString &image, QString *error) {
	QByteArray output;
	QString why;
	if (!runMacHfsTool({ "--image", image, "--list-apps" }, &output, &why)) {
		if (error) {
			*error = why;
		}
		return {};
	}
	const QJsonDocument document = QJsonDocument::fromJson(output);
	if (!document.isArray()) {
		if (error) {
			*error = "The disk image's application list could not be read.";
		}
		return {};
	}
	QStringList entries;
	for (const QJsonValue &value : document.array()) {
		const QString path = value.toObject().value("path").toString();
		if (!path.isEmpty()) {
			entries << path;
		}
	}
	return entries;
}

bool installMacVolumeApplications(const QString &image, const QString &volumeLabel,
		QStringList *installed, QStringList *handoff, QString *error) {
	if (installed) {
		installed->clear();
	}
	if (handoff) {
		handoff->clear();
	}
	if (error) {
		error->clear();
	}
	if (image.isEmpty() || !QFileInfo(image).isFile()) {
		if (error) {
			*error = "The disk image is no longer available.";
		}
		return false;
	}
	QString listError;
	const QStringList entries = classicVolumeApplicationEntries(image, &listError);
	if (entries.isEmpty()) {
		if (error) {
			*error = listError.isEmpty()
				? "No classic Mac applications were found on the disk image."
				: listError;
		}
		return false;
	}
	QStringList nonInstallers, installers;
	for (const QString &entry : entries) {
		(looksLikeMacInstaller(entry) ? installers : nonInstallers) << entry;
	}
	QStringList selected;
	int bestScore = 0;
	for (const QString &entry : nonInstallers) {
		const int score = appNameMatchScore(volumeLabel, entry);
		if (score > bestScore) {
			bestScore = score;
			selected = { entry };
		} else if (score > 0 && score == bestScore) {
			selected << entry;
		}
	}
	if (selected.isEmpty() && !nonInstallers.isEmpty()) {
		QStringList rootApps;
		for (const QString &entry : nonInstallers) {
			if (!entry.contains('/')) {
				rootApps << entry;
			}
		}
		selected = rootApps.isEmpty() ? nonInstallers : rootApps;
	}
	if (selected.isEmpty()) {
		QStringList rootInstallers;
		for (const QString &entry : installers) {
			if (!entry.contains('/')) {
				rootInstallers << entry;
			}
		}
		selected = rootInstallers.isEmpty() ? installers : rootInstallers;
	}
	if (selected.isEmpty()) {
		if (error) {
			*error = "No classic Mac applications were found on the disk image.";
		}
		return false;
	}

	QString cache = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
	if (cache.isEmpty()) {
		cache = QDir::homePath() + "/.cache";
	}
	const QString importRoot = cache + "/zacos9/mac-volume-imports";
	if (!QDir().mkpath(importRoot)) {
		if (error) {
			*error = "The applications couldn't be read from the disk image.";
		}
		return false;
	}
	QString firstError;
	for (const QString &entry : selected) {
		QTemporaryDir temp(importRoot + "/install-XXXXXX");
		QString why;
		if (!temp.isValid()) {
			if (firstError.isEmpty()) {
				firstError = "The applications couldn't be read from the disk image.";
			}
			continue;
		}
		const bool installerEntry = looksLikeMacInstaller(entry);
		if (!extractMacVolumeEntry(image, entry, temp.path(), &why,
				!installerEntry, !installerEntry)) {
			if (firstError.isEmpty()) {
				firstError = why.isEmpty() ? "The application couldn't be read from the disk image."
					: why;
			}
			continue;
		}
		const QString extracted = temp.path() + "/" + QFileInfo(entry).fileName();
		if (!QFileInfo(extracted).isFile() || !isClassicApplication(extracted)) {
			if (firstError.isEmpty()) {
				firstError = "The disk image's application couldn't be read.";
			}
			continue;
		}
		const bool installer = installerEntry || looksLikeMacInstaller(extracted);
		const bool direct = isClassicApplication68k(extracted) && !installer;
		const QString destination = placeExtractedClassicApp(extracted, installer, &why);
		if (destination.isEmpty()) {
			if (firstError.isEmpty()) {
				firstError = why.isEmpty() ? "The application couldn't be installed." : why;
			}
			continue;
		}
		if (direct) {
			if (installed) {
				installed->append(QFileInfo(destination).fileName());
			}
		} else if (handoff) {
			handoff->append(destination);
		}
	}
	const bool any = (installed && !installed->isEmpty()) || (handoff && !handoff->isEmpty());
	if (!any) {
		if (error) {
			*error = firstError.isEmpty()
				? "No classic Mac applications were found on the disk image." : firstError;
		}
		return false;
	}
	return true;
}

bool extractMacVolumeEntry(const QString &image, const QString &entry,
	const QString &destination, QString *error, bool includeSiblings,
	bool volumeSupport) {
	if (error) {
		error->clear();
	}
	if (image.isEmpty() || entry.isEmpty() || destination.isEmpty() ||
			!QDir().mkpath(destination)) {
		if (error) {
			*error = "The disk image could not be read.";
		}
		return false;
	}
	const QByteArray tool = QFile::encodeName(macHfsToolPath());
	const QByteArray imageArg = QFile::encodeName(image);
	const QByteArray entryArg = QFile::encodeName(entry);
	const QByteArray destinationArg = QFile::encodeName(destination);
	int pipefd[2];
	if (pipe(pipefd) != 0) {
		if (error) {
			*error = "The Mac disk reader could not be started.";
		}
		return false;
	}
	const pid_t pid = fork();
	if (pid < 0) {
		close(pipefd[0]);
		close(pipefd[1]);
		if (error) {
			*error = "The Mac disk reader could not be started.";
		}
		return false;
	}
	if (pid == 0) {
		close(pipefd[0]);
		dup2(pipefd[1], STDERR_FILENO);
		if (pipefd[1] != STDERR_FILENO) {
			close(pipefd[1]);
		}
		if (includeSiblings && volumeSupport) {
			execlp("python3", "python3", tool.constData(), "--image", imageArg.constData(),
				"--entry", entryArg.constData(), "--siblings", "--volume-support",
				"--destination", destinationArg.constData(), (char *)nullptr);
		} else if (includeSiblings) {
			execlp("python3", "python3", tool.constData(), "--image", imageArg.constData(),
				"--entry", entryArg.constData(), "--siblings",
				"--destination", destinationArg.constData(), (char *)nullptr);
		} else {
			execlp("python3", "python3", tool.constData(), "--image", imageArg.constData(),
				"--entry", entryArg.constData(), "--destination", destinationArg.constData(),
				(char *)nullptr);
		}
		_exit(127);
	}
	close(pipefd[1]);
	QByteArray stderrData;
	char buffer[512];
	for (;;) {
		const ssize_t n = read(pipefd[0], buffer, sizeof buffer);
		if (n > 0) {
			if (stderrData.size() < 4096) {
				stderrData.append(buffer, int(std::min<ssize_t>(n, 4096 - stderrData.size())));
			}
		} else if (n == 0) {
			break;
		} else if (errno != EINTR) {
			break;
		}
	}
	close(pipefd[0]);
	int status = 0;
	pid_t waited;
	do {
		waited = waitpid(pid, &status, 0);
	} while (waited < 0 && errno == EINTR);
	if (waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
		return true;
	}
	if (error) {
		const QString why = QString::fromUtf8(stderrData).trimmed();
		*error = why.isEmpty() ? "The Mac disk reader stopped." : why;
	}
	return false;
}

static bool moveSiblingEntry(const QString &source, const QString &dest) {
	if (!QFileInfo::exists(dest)) {
		return moveClassicPath(source, dest);
	}
	const QFileInfo from(source);
	const QFileInfo to(dest);
	if (!from.isDir() || !to.isDir()) {
		return true; /* keep the copy already in place */
	}
	QDir fromDir(source);
	const QFileInfoList entries = fromDir.entryInfoList(
		QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks);
	for (const QFileInfo &entry : entries) {
		if (!moveSiblingEntry(entry.absoluteFilePath(), dest + "/" + entry.fileName())) {
			return false;
		}
	}
	return true;
}

QString placeExtractedClassicApp(const QString &extracted, bool asInstaller, QString *error) {
	if (error) {
		error->clear();
	}
	const QFileInfo info(extracted);
	if (!info.isFile() || !isClassicApplication(extracted)) {
		if (error) {
			*error = "The extracted item isn't a classic Mac application.";
		}
		return QString();
	}
	const bool is68k = isClassicApplication68k(extracted);
	const QString destinationDir = (asInstaller || !is68k)
		? macClassicRoot() : macClassicAppsDirectory();
	if (!QDir().mkpath(destinationDir)) {
		if (error) {
			*error = "The Mac Classic Apps folder couldn't be created.";
		}
		return QString();
	}
	const QString name = info.fileName();
	const QString destName = uniqueDestination(destinationDir, name);
	const QString destination = destinationDir + "/" + destName;
	const QString parent = info.absolutePath();
	if (!moveClassicPath(extracted, destination)) {
		if (error) {
			*error = "The application couldn't be moved into place.";
		}
		return QString();
	}
	if (!moveSidecar(parent, destinationDir, name, destName, ".finf") ||
			!moveSidecar(parent, destinationDir, name, destName, ".rsrc")) {
		if (error) {
			*error = "The application's Mac metadata couldn't be moved.";
		}
		return QString();
	}
	/* An old app keeps its data files beside it (The Print Shop's PS Fonts,
	 * PS Graphics and PS Borders, for instance). Move those too, with their
	 * Finder metadata, so the app finds them in its folder. */
	if (parent != destinationDir) {
		const QFileInfoList siblings = QDir(parent).entryInfoList(
			QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks,
			QDir::Name);
		for (const QFileInfo &sibling : siblings) {
			const QString siblingName = sibling.fileName();
			if (isHiddenName(siblingName)) {
				continue;
			}
			if (!moveSiblingEntry(sibling.absoluteFilePath(),
					destinationDir + "/" + siblingName)) {
				if (error) {
					*error = "The application's support files couldn't be moved.";
				}
				return QString();
			}
			moveSidecar(parent, destinationDir, siblingName, siblingName, ".finf");
			moveSidecar(parent, destinationDir, siblingName, siblingName, ".rsrc");
		}
	}
	syncMacClassicApps();
	return destination;
}

QStringList collectMacInstalledApps(const QString &staging, const QString &installerName,
		QString *error) {
	if (error) {
		error->clear();
	}
	QStringList names;
	QStringList candidates;
	const QDir stagingDir(staging);
	QDir appsDir(staging + "/Applications");
	for (const QFileInfo &entry : appsDir.entryInfoList(
			QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks,
			QDir::Name | QDir::IgnoreCase)) {
		if (!isHiddenName(entry.fileName())) {
			candidates << entry.absoluteFilePath();
		}
	}
	for (const QFileInfo &entry : stagingDir.entryInfoList(
			QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks,
			QDir::Name | QDir::IgnoreCase)) {
		const QString name = entry.fileName();
		if (isHiddenName(name) || name == "Applications" || name == installerName) {
			continue;
		}
		candidates << entry.absoluteFilePath();
	}

	const QString finalDir = macClassicAppsDirectory();
	if (!QDir().mkpath(finalDir)) {
		if (error) {
			*error = "The Mac Classic Apps folder couldn't be created.";
		}
		QDir(staging).removeRecursively();
		return {};
	}
	for (const QString &candidate : candidates) {
		if (!containsClassic68k(candidate)) {
			continue;
		}
		const QFileInfo info(candidate);
		const bool wasFile = info.isFile();
		const QString parent = info.absolutePath();
		const QString sourceName = info.fileName();
		const QString destName = uniqueDestination(finalDir, sourceName);
		const QString dest = finalDir + "/" + destName;
		if (!moveClassicPath(candidate, dest)) {
			if (error) {
				*error = "An installed application couldn't be moved into Mac Classic Apps.";
			}
			continue;
		}
		if (wasFile) {
			if (!moveSidecar(parent, finalDir, sourceName, destName, ".finf") ||
					!moveSidecar(parent, finalDir, sourceName, destName, ".rsrc")) {
				if (error) {
					*error = "An installed application's Mac metadata couldn't be moved.";
				}
			}
		}
		collectAppNames(dest, &names);
	}
	QDir(staging).removeRecursively();
	syncMacClassicApps();
	names.removeDuplicates();
	names.sort(Qt::CaseInsensitive);
	return names;
}
