#include "fileops.h"

#include "clippings.h"
#include "desktopprinter.h"
#include "alias.h"
#include "collarmodules.h"
#include "platinumshell.h"
#include "programs.h"
#include "settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QProcess>
#include <QDrag>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QPixmap>
#include <QStorageInfo>
#include <QStandardPaths>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <QWidget>
#include <QThread>
#include <QTimer>
#include <QScopedValueRollback>
#include <QSet>
#include <QTemporaryDir>
#include <algorithm>
#include <memory>
#include <mutex>
#include <sys/stat.h>
#include <unistd.h>

#include "alert.h"
#include "tr.h"
#include "finder.h"
#include "vfs.h"
#include "items.h"
#include "apptrash.h"
#include "appdb.h"
#include "controlpanels.h"
#include "extensioncatalog.h"
#include "modules.h"
#include "resources.h"
#include "autostart.h"
#include "fileassoc.h"
#include "localvolumes.h"
#include "transferdialog.h"
#include "customthemes.h"
#include "fonts.h"
#include "macicons.h"
#include "macclassic.h"

static bool sameDisk(const QString &a, const QString &b) {
	return QStorageInfo(a).device() == QStorageInfo(b).device();
}

void refreshUserFontCache(const QString &directory) {
	if (!fontUserDirectory(directory)) {
		return;
	}
	static QSet<QString> running, dirty;
	if (running.contains(directory)) {
		dirty.insert(directory);
		return;
	}
	running.insert(directory);
	QTimer::singleShot(0, QCoreApplication::instance(), [directory] {
		auto *process = new QProcess(QCoreApplication::instance());
		auto *timeout = new QTimer(process);
		const auto finished = [directory] {
			running.remove(directory);
			vfsFontsChanged();
			if (dirty.remove(directory)) {
				refreshUserFontCache(directory);
			}
		};
		timeout->setSingleShot(true);
		QObject::connect(timeout, &QTimer::timeout, process, [process] {
			process->setProperty("font-cache-timeout", true);
			process->kill();
		});
		QObject::connect(process, &QProcess::finished, process,
			[process, timeout, directory, finished](int code, QProcess::ExitStatus status) {
				timeout->stop();
				if (status != QProcess::NormalExit || code != 0) {
					const QString reason = process->property("font-cache-timeout").toBool() ?
						tr9("The refresh timed out.") : QString::fromUtf8(process->readAllStandardError());
					Alert::ask(tr9("The font files changed, but the font cache could not be updated for %1. %2")
						.arg(directory, reason), "OK", QString());
				}
				finished();
				process->deleteLater();
			});
		QObject::connect(process, &QProcess::errorOccurred, process,
			[process, timeout, finished](QProcess::ProcessError error) {
				if (error == QProcess::FailedToStart) {
					timeout->stop();
					Alert::ask(tr9("The font files changed, but fc-cache could not be started."), "OK", QString());
					finished();
					process->deleteLater();
				}
			});
		process->start("fc-cache", QDir(directory).exists() ?
			QStringList{ "-f", directory } : QStringList{ "-f" });
		timeout->start(30000);
	});
}

static bool fontRemovalAllowed(const QStringList &files, bool confirm) {
	bool collection = false;
	for (const QString &file : files) {
		if (!fontCanRemove(file)) {
			Alert::ask(tr9("This font cannot be removed: %1. Only your own installed fonts can be "
				"moved out or put in Trash. Option-drag to export a copy instead.").arg(file),
				"OK", QString());
			return false;
		}
		QString error;
		const auto faces = fontInspect(file, &error);
		if (faces.empty()) {
			Alert::ask(error, "OK", QString());
			return false;
		}
		collection |= faces.size() > 1;
	}
	return !confirm || !collection || Alert::ask(
		tr9("Moving a font collection removes every font face in that file. Continue?"),
		"Continue", "Cancel");
}

static bool fontTransferAllowed(const QStringList &files, const QString &destination, bool copy) {
	QStringList moving;
	for (const QString &file : files) {
		if (!copy && sameDisk(file, destination)) {
			moving << file;
		}
	}
	return fontRemovalAllowed(moving, true);
}

bool trashFontFiles(const QStringList &files) {
	QStringList unique = files;
	unique.removeDuplicates();
	if (!fontRemovalAllowed(unique, true)) {
		return false;
	}
	bool removed = true;
	for (const QString &file : unique) {
		if (!fontCanRemove(file) || !QFile::moveToTrash(file)) {
			Alert::ask(tr9("The font could not be moved to Trash: %1").arg(file), "OK", QString());
			removed = false;
			continue;
		}
		Finder::instance().folderChanged(QFileInfo(file).absolutePath());
	}
	Finder::instance().folderChanged(trashFilesPath());
	return removed;
}

struct TransferState {
	std::atomic_bool stopped{false};
	std::mutex mutex;
	QString operation = "Copying", file;
	quint64 completed = 0, total = 0;
	bool preparing = true;
	QStringList errors, changed, made;

	void current(const QString &path, const QString &action) {
		std::lock_guard<std::mutex> lock(mutex);
		file = QFileInfo(path).fileName();
		operation = action;
	}
	void advance(quint64 amount) {
		std::lock_guard<std::mutex> lock(mutex);
		completed += amount;
	}
};

static bool countTransfer(const QString &path, TransferState &state, quint64 &units) {
	if (state.stopped.load()) {
		return false;
	}
	QFileInfo info(path);
	state.current(path, "Copying");
	if (info.isSymLink()) {
		units++;
		return true;
	}
	if (info.isFile()) {
		units += static_cast<quint64>(info.size()) + 1;
		return true;
	}
	if (!info.isDir() || !info.isReadable()) {
		state.errors << tr9("“%1” cannot be read or is not an ordinary file or folder.").arg(info.fileName());
		return false;
	}
	units++;
	const QDir dir(path);
	for (const auto &entry : dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot |
			QDir::Hidden | QDir::System)) {
		if (!countTransfer(dir.filePath(entry), state, units)) {
			return false;
		}
	}
	return true;
}

/* Roll back only paths this copy created; never traverse directory links. */
static bool removeCopy(const QString &path) {
	const QFileInfo info(path);
	if (info.isSymLink() || !info.isDir()) {
		return QFile::remove(path);
	}
	if (!QFile::setPermissions(path, info.permissions() |
			QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
		return false;
	}
	const QDir dir(path);
	bool removed = true;
	for (const auto &entry : dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot |
			QDir::Hidden | QDir::System)) {
		removed = removeCopy(dir.filePath(entry)) && removed;
	}
	return QDir().rmdir(path) && removed;
}

static bool copyRecursively(const QString &src, const QString &dst, TransferState &state) {
	if (state.stopped.load()) {
		return false;
	}
	state.current(src, "Copying");
	const QFileInfo info(src);
	bool created = false, ok = false;
	if (info.isSymLink()) {
		QByteArray link(4096, '\0');
		const ssize_t length = readlink(QFile::encodeName(src).constData(), link.data(), link.size() - 1);
		if (length < 0 || length == link.size() - 1) {
			return false;
		}
		link.resize(length);
		ok = symlink(link.constData(), QFile::encodeName(dst).constData()) == 0;
		if (ok) {
			state.advance(1);
		}
		return ok;
	}
	if (info.isDir()) {
		created = QDir().mkdir(dst);
		if (!created) {
			return false;
		}
		ok = true;
		state.advance(1);
		const QDir dir(src);
		for (const auto &entry : dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot |
				QDir::Hidden | QDir::System)) {
			if (!copyRecursively(dir.filePath(entry), dst + "/" + entry, state)) {
				ok = false;
				break;
			}
		}
	} else if (info.isFile()) {
		QFile input(src), output(dst);
		if (!input.open(QIODevice::ReadOnly) ||
				!output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
			return false;
		}
		created = true;
		ok = true;
		QByteArray buffer(256 * 1024, '\0');
		while (!input.atEnd()) {
			if (state.stopped.load()) {
				ok = false;
				break;
			}
			const qint64 bytes = input.read(buffer.data(), buffer.size());
			if (bytes <= 0) {
				ok = bytes == 0 && input.error() == QFileDevice::NoError;
				break;
			}
			qint64 written = 0;
			while (written < bytes) {
				const qint64 part = output.write(buffer.constData() + written, bytes - written);
				if (part <= 0) {
					ok = false;
					break;
				}
				written += part;
			}
			if (!ok) {
				break;
			}
			state.advance(bytes);
		}
		ok = output.flush() && ok;
		output.close();
		if (ok) {
			state.advance(1);
		}
	}
	ok = ok && !state.stopped.load();
	if (!ok && created && !removeCopy(dst)) {
		state.errors << tr9("An incomplete copy could not be removed: %1. The source is unchanged.").arg(dst);
		state.changed << QFileInfo(dst).absolutePath();
	}
	if (ok && !QFile::setPermissions(dst, info.permissions())) {
		state.errors << tr9("The copy was saved, but its permissions could not be preserved: %1").arg(dst);
	}
	return ok;
}

struct TransferTask {
	QString src, target, resource, resourceTarget;
	bool copy, resourceFork;
	QString macImage, macEntry;
	quint64 units = 0;
};

/* A file on a kernel-mounted HFS volume has no readable resource fork; copy
 * it out of the backing image with Finder info and both forks. */
static bool transferMountedMacFile(const TransferTask &task, TransferState &state,
		const QString &destAbs) {
	state.current(task.src, "Copying");
	QTemporaryDir staging;
	if (!staging.isValid()) {
		state.errors << tr9("“%1” could not be copied: no temporary folder is available.")
			.arg(QFileInfo(task.src).fileName());
		return false;
	}
	QString error;
	if (!extractMacVolumeEntry(task.macImage, task.macEntry, staging.path(), &error)) {
		state.errors << tr9("“%1” could not be read from the disk image. %2")
			.arg(QFileInfo(task.src).fileName(),
				error.isEmpty() ? tr9("The Mac disk reader stopped.") : error);
		return false;
	}
	const QString leaf = QFileInfo(task.macEntry).fileName();
	const QString extracted = staging.path() + "/" + leaf;
	const QFileInfo extractedInfo(extracted);
	if (!extractedInfo.isFile() && !extractedInfo.isDir()) {
		state.errors << tr9("“%1” could not be read from the disk image.")
			.arg(QFileInfo(task.src).fileName());
		return false;
	}
	std::function<bool(const QString &, const QString &)> moveEntry =
		[&moveEntry](const QString &from, const QString &to) -> bool {
		if (QFileInfo::exists(to)) {
			return false;
		}
		if (QDir().rename(from, to)) {
			return true;
		}
		const QFileInfo info(from);
		if (!info.isDir()) {
			if (!QFile::copy(from, to)) {
				return false;
			}
			return QFile::remove(from);
		}
		if (!QDir().mkpath(to)) {
			return false;
		}
		const QDir fromDir(from);
		for (const QFileInfo &entry : fromDir.entryInfoList(
				QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
			if (!moveEntry(entry.absoluteFilePath(), to + "/" + entry.fileName())) {
				return false;
			}
		}
		return QDir(from).removeRecursively();
	};
	if (extractedInfo.isFile()) {
		if (!moveEntry(extracted, task.target)) {
			state.errors << tr9("“%1” could not be moved into place.")
				.arg(QFileInfo(task.target).fileName());
			return false;
		}
		const QString destName = QFileInfo(task.target).fileName();
		for (const QString &metadata : { QStringLiteral(".finf"), QStringLiteral(".rsrc") }) {
			const QString from = staging.path() + "/" + metadata + "/" + leaf;
			if (!QFileInfo(from).isFile()) {
				continue;
			}
			const QString metadataDir = destAbs + "/" + metadata;
			if (!QDir().mkpath(metadataDir)) {
				QFile::remove(task.target);
				state.errors << tr9("The Mac metadata for “%1” couldn't be saved.").arg(destName);
				return false;
			}
			const QString to = metadataDir + "/" + destName;
			if (QFileInfo::exists(to)) {
				QFile::remove(to);
			}
			if (!moveEntry(from, to)) {
				QFile::remove(task.target);
				state.errors << tr9("The Mac metadata for “%1” couldn't be saved.").arg(destName);
				return false;
			}
		}
	} else if (!moveEntry(extracted, task.target)) {
		removeCopy(task.target);
		state.errors << tr9("“%1” could not be moved into place.")
			.arg(QFileInfo(task.target).fileName());
		return false;
	}
	state.advance(task.units);
	return true;
}

QString createAlias(const QString &target, const QString &destDir, const QString &name,
		const QString &suffix) {
	AliasCreateProblem problem = AliasCreateProblem::None;
	const QString candidate = aliasCreate(target, destDir, name, suffix, &problem);
	if (!candidate.isEmpty() || problem == AliasCreateProblem::None) {
		return candidate;
	}
	switch (problem) {
	case AliasCreateProblem::Unavailable:
		Alert::ask(tr9("The alias cannot be made because its original or destination is unavailable."),
			"OK", QString());
		break;
	case AliasCreateProblem::LinkFailed:
		Alert::ask(tr9("The alias could not be created in %1. Check folder permissions.").arg(destDir),
			"OK", QString());
		break;
	case AliasCreateProblem::RecordFailed:
		Alert::ask(tr9("The alias was not created because its identity record could not be saved."),
			"OK", QString());
		break;
	case AliasCreateProblem::None:
		break;
	}
	return {};
}

QString createVirtualAlias(const QString &vfsPath, const QString &destDir, const QString &name,
		const QString &suffix) {
	if (!vfsNode(vfsPath) || name.isEmpty() || name.contains('/') || name == "." || name == ".." ||
			!QFileInfo(destDir).isDir()) {
		Alert::ask(tr9("The alias cannot be made because its original or destination is unavailable."),
			"OK", QString());
		return {};
	}
	QDir destination(destDir);
	QString candidate = name + suffix;
	for (int i = 2; QFileInfo(destination.filePath(candidate)).exists() ||
			QFileInfo(destination.filePath(candidate)).isSymLink(); i++) {
		candidate = name + suffix + " " + QString::number(i);
	}
	if (!QFile::link(aliasVirtualLinkTarget(vfsPath), destination.filePath(candidate))) {
		Alert::ask(tr9("The alias could not be created in %1. Check folder permissions.").arg(destDir),
			"OK", QString());
		return {};
	}
	return candidate;
}

/* "Report copy", "Report copy 2", ... (Mac OS 8 naming). */
static QString copyName(const QDir &dir, const QString &name, const QSet<QString> &reserved) {
	/* "Report copy" in English; each language words it its own way. */
	QString base = tr9("%1 copy").arg(name);
	if (!dir.exists(base) && !QFileInfo(dir.filePath(base)).isSymLink() &&
			!reserved.contains(dir.filePath(base))) {
		return base;
	}
	for (int i = 2;; i++) {
		QString candidate = base + " " + QString::number(i);
		if (!dir.exists(candidate) && !QFileInfo(dir.filePath(candidate)).isSymLink() &&
				!reserved.contains(dir.filePath(candidate))) {
			return candidate;
		}
	}
}

QStringList transferItems(const QStringList &paths, const QString &destDir, bool forceCopy,
		bool *finished, QStringList *made) {
	if (finished) {
		*finished = false;
	}
	static bool transferring = false;
	if (transferring) {
		Alert::ask(tr9("Another file transfer is in progress. Finish or stop it first."), "OK", QString());
		return {};
	}
	QScopedValueRollback<bool> guard(transferring, true);
	std::vector<TransferTask> tasks;
	bool skipped = false;
	QSet<QString> reserved;
	const QDir dest(destDir);
	const QString destAbs = dest.absolutePath();
	const QString realDest = QFileInfo(destAbs).canonicalFilePath();
	if (realDest.isEmpty() || !QFileInfo(destAbs).isDir()) {
		Alert::ask(tr9("The destination folder is unavailable. Nothing was transferred."), "OK", QString());
		return {};
	}
	if (fontUserDirectory(realDest)) {
		for (const QString &src : paths) {
			QString error;
			if (!fontCanInstall(src, &error)) {
				Alert::ask(error, "OK", QString());
				return {};
			}
		}
	}
	for (const QString &src : paths) {
		if (appTrashMarker(src)) {
			Alert::ask(tr9("Queued applications cannot be copied or moved as files. "
				"Use Put Away or drag back to Applications to cancel removal."), "OK", QString());
			return {};
		}
		QFileInfo info(src);
		const QString srcAbs = info.absoluteFilePath();
		QString macImage, macEntry;
		const bool fromMacImage = info.isFile() && !info.isSymLink() &&
			macVolumeImageForPath(srcAbs, &macImage, &macEntry);
		/* A folder can't go inside itself. */
		const QString realSrc = info.canonicalFilePath();
		if (!info.isSymLink() && info.isDir() &&
				(realSrc == "/" || realDest == realSrc || realDest.startsWith(realSrc + "/"))) {
			Alert::ask(tr9("A folder cannot be transferred into itself, including through an alias."),
				"OK", QString());
			skipped = true;
			continue;
		}
		const bool sameFolder = QFileInfo(info.absolutePath()).canonicalFilePath() == realDest;
		const bool copy = forceCopy || fromMacImage || !sameDisk(srcAbs, destAbs);
		if (sameFolder && (!copy || fontUserDirectory(realDest))) {
			continue; /* dropped where it already is */
		}
		QString name = info.fileName();
		if (sameFolder) {
			name = copyName(dest, name, reserved);
		} else if (dest.exists(name) || QFileInfo(dest.filePath(name)).isSymLink()) {
			Alert::ask(tr9("“%1” already exists in the destination and was not replaced.").arg(name),
				"OK", QString());
			skipped = true;
			continue;
		}
		const QString target = dest.filePath(name);
		QString resource = info.absolutePath() + "/._" + info.fileName();
		if (!QFileInfo::exists(resource)) {
			/* SheepShaver's shared folders keep the fork in .rsrc/<name>
			 * (with .finf/<name> beside it), not in an AppleDouble file:
			 * carry it along as ._<name> at the destination. */
			const QString rsrc = info.absolutePath() + "/.rsrc/" + info.fileName();
			if (QFileInfo::exists(rsrc)) {
				resource = rsrc;
			}
		}
		const QString resourceTarget = dest.filePath("._" + name);
		if (reserved.contains(target)) {
			Alert::ask(tr9("More than one selected item has the same destination name: “%1”. "
				"The duplicate was not transferred.").arg(name), "OK", QString());
			skipped = true;
			continue;
		}
		const bool resourceFork = !fromMacImage && info.isFile() && !info.isSymLink() &&
			!info.fileName().startsWith("._") && QFileInfo::exists(resource);
		if (resourceFork && (QFileInfo(resource).isSymLink() || !QFileInfo(resource).isFile() ||
				QFileInfo::exists(resourceTarget))) {
			Alert::ask(tr9("The resource fork for “%1” cannot be transferred safely; "
				"the file has not been moved.").arg(info.fileName()), "OK", QString());
			skipped = true;
			continue;
		}
		tasks.push_back({srcAbs, target, resource, resourceTarget, copy, resourceFork,
			macImage, macEntry});
		reserved.insert(target);
	}
	if (tasks.empty()) {
		if (finished) {
			*finished = !skipped;
		}
		return {};
	}
	TransferState state;
	state.operation = std::all_of(tasks.begin(), tasks.end(),
		[](const TransferTask &task) { return !task.copy; }) ? "Moving" : "Copying";
	TransferDialog dialog(state.stopped);
	QTimer refresh;
	auto update = [&] {
		std::lock_guard<std::mutex> lock(state.mutex);
		dialog.setProgress(state.operation, state.file, destAbs,
			state.completed, state.total, state.preparing);
	};
	QObject::connect(&refresh, &QTimer::timeout, &dialog, update);
	refresh.start(40);
	update();
	auto *worker = QThread::create([&] {
		for (auto &task : tasks) {
			if (state.stopped.load()) {
				return;
			}
			if (task.copy) {
				if (!countTransfer(task.src, state, task.units) ||
						(task.resourceFork && !countTransfer(task.resource, state, task.units))) {
					return;
				}
			} else {
				task.units = task.resourceFork ? 2 : 1;
			}
			std::lock_guard<std::mutex> lock(state.mutex);
			state.total += task.units;
		}
		{
			std::lock_guard<std::mutex> lock(state.mutex);
			state.preparing = false;
		}
		for (const auto &task : tasks) {
			if (state.stopped.load()) {
				break;
			}
			state.current(task.src, task.copy ? "Copying" : "Moving");
			bool ok;
			if (task.copy && !task.macImage.isEmpty()) {
				ok = transferMountedMacFile(task, state, destAbs);
			} else if (task.copy && fontUserDirectory(realDest)) {
				QTemporaryDir staging(realDest + "/.zacos-font-XXXXXX");
				ok = staging.isValid() &&
					copyRecursively(task.src, staging.filePath("pending"), state) &&
					QDir().rename(staging.filePath("pending"), task.target);
			} else {
				ok = task.copy ? copyRecursively(task.src, task.target, state) :
					QDir().rename(task.src, task.target);
			}
			if (ok) {
				if (!aliasMoveRecord(task.src, task.target, task.copy)) {
					state.errors << tr9("The item was transferred, but its alias identity record could "
						"not be preserved: %1").arg(task.target);
				}
			}
			if (ok && task.resourceFork) {
				ok = task.copy ? copyRecursively(task.resource, task.resourceTarget, state) :
					QDir().rename(task.resource, task.resourceTarget);
				if (!ok) {
					const bool restored = task.copy ? removeCopy(task.target) :
						QDir().rename(task.target, task.src);
					if (!restored) {
						state.errors << tr9("The resource fork transfer failed and the file could not be restored. "
							"Check %1 and %2").arg(task.src, task.target);
						state.changed << destAbs << QFileInfo(task.src).absolutePath();
					}
				}
			}
			if (ok) {
				state.changed << destAbs;
				state.made << QFileInfo(task.target).fileName();
				if (!task.copy) {
					state.advance(task.units);
					state.changed << QFileInfo(task.src).absolutePath();
				}
			} else if (!state.stopped.load()) {
				if (task.macImage.isEmpty()) {
					state.errors << tr9("“%1” could not be transferred. Check the source and destination folders.")
						.arg(QFileInfo(task.src).fileName());
				}
				break;
			}
		}
	});
	QObject::connect(worker, &QThread::finished, &dialog, [&] {
		update();
		dialog.done(QDialog::Accepted);
	});
	worker->start();
	dialog.exec();
	worker->wait();
	delete worker;
	state.changed.removeDuplicates();
	if (finished) {
		*finished = !skipped && !state.stopped.load() && state.errors.isEmpty();
	}
	if (made) {
		*made = state.made;
	}
	for (const auto &error : state.errors) {
		Alert::ask(error, "OK", QString());
	}
	return state.changed;
}

QStringList draggedPaths(const QMimeData *mime) {
	QStringList paths;
	for (const QUrl &url : mime->urls()) {
		if (url.isLocalFile()) {
			paths << url.toLocalFile();
		}
	}
	return paths;
}

/* A file that belongs in Theme Files: an Appearance theme (thme/pltn),
 * a Kaleidoscope scheme (wnd#/cicn), or its frame layout. A classic Sound
 * Sets file is a resource fork too, but it has snd/snd#/sdid and belongs in
 * Sound Sets; dropping one in Appearance must not send it to Theme Files. */
static bool isMacThemeFile(const QString &path) {
	const QStringList types = macResourceTypes(path);
	if (types.contains("thme") || types.contains("pltn") || types.contains("wnd#")) {
		return true;
	}
	if (types.contains("snd ") || types.contains("snd#") || types.contains("sdid")) {
		return false;
	}
	return types.contains("cicn") || types.contains("layo") || types.contains("frme");
}

static QString appearanceBaseFolder() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
		"/zacos9/appearance";
}

static bool isInsideAppearanceFolder(const QString &realPath) {
	if (realPath.isEmpty()) {
		return false;
	}
	const QString base = QDir(appearanceBaseFolder()).absolutePath();
	const QString abs = QDir(realPath).absolutePath();
	return abs == base || abs.startsWith(base + "/");
}

static bool isThemeFilesFolderReal(const QString &realPath) {
	if (realPath.isEmpty()) {
		return false;
	}
	return QDir(realPath).absolutePath() ==
		QDir(appearanceThemesFolder()).absolutePath();
}

/* Gray dotted outline of an icon's silhouette and its label box. */
static void outlineItem(pl_canvas *c, Item *item, int ox, int oy) {
	const uint32_t *px = pl_icon(item->iconKind(), PL_ICON_LARGE);
	auto opaque = [&](int x, int y) {
		return x >= 0 && y >= 0 && x < PL_ICON_LARGE && y < PL_ICON_LARGE &&
			(px[y * PL_ICON_LARGE + x] >> 24);
	};
	for (int y = 0; y < PL_ICON_LARGE; y++) {
		for (int x = 0; x < PL_ICON_LARGE; x++) {
			bool edge = opaque(x, y) &&
				(!opaque(x - 1, y) || !opaque(x + 1, y) || !opaque(x, y - 1) || !opaque(x, y + 1));
			if (edge && (x + y) % 2 == 0) {
				pl_put(c, ox + x, oy + y, GRAY(0x5));
			}
		}
	}
}

QMimeData *itemDragMime(const std::vector<Item *> &items) {
	const bool anyVirtual = std::any_of(items.begin(), items.end(),
		[](const Item *item) { return item->isVirtual; });
	auto *mime = new QMimeData;
	const bool allFonts = !items.empty() && std::all_of(items.begin(), items.end(),
		[](const Item *item) { return !item->fontFile.isEmpty(); });
	if (allFonts) {
		QList<QUrl> urls;
		QJsonArray files;
		QSet<QString> seen;
		for (const Item *item : items) {
			if (!seen.contains(item->fontFile)) {
				seen.insert(item->fontFile);
				urls << QUrl::fromLocalFile(item->fontFile);
				files.append(item->fontFile);
			}
		}
		mime->setUrls(urls);
		mime->setData(FONT_ITEMS_MIME, QJsonDocument(files).toJson(QJsonDocument::Compact));
		return mime;
	}
	if (anyVirtual) {
		mime->setData(ICON_MOVE_MIME, QByteArray());
		QJsonArray applications;
		for (const Item *item : items) {
			if (!item->isVirtual || !vfsIsAppFolder(item->path)) {
				applications = {};
				break;
			}
			applications.append(vfsNode(item->path)->appId);
		}
		QJsonArray startup;
		QJsonArray panels;
		for (const Item *item : items) {
			const QString id = item->isVirtual ? vfsStartupItemId(item->path) : QString();
			if (id.isEmpty()) {
				startup = {};
				break;
			}
			startup.append(id);
		}
		if (!startup.isEmpty()) {
			mime->setData(STARTUP_ITEMS_MIME, QJsonDocument(startup).toJson(QJsonDocument::Compact));
		}
		for (const Item *item : items) {
			const QString id = item->isVirtual ? vfsPanelId(item->path) : QString();
			if (id.isEmpty()) {
				panels = {};
				break;
			}
			panels.append(id);
		}
		if (!panels.isEmpty()) {
			mime->setData(PANEL_ITEMS_MIME, QJsonDocument(panels).toJson(QJsonDocument::Compact));
		}
		QJsonArray collarModules;
		for (const Item *item : items) {
			const QString id = item->isVirtual ? vfsCollarModuleId(item->path) : QString();
			if (id.isEmpty()) {
				collarModules = {};
				break;
			}
			collarModules.append(id);
		}
		if (!collarModules.isEmpty()) {
			mime->setData(COLLAR_MODULE_ITEMS_MIME, QJsonDocument(collarModules).toJson(QJsonDocument::Compact));
		}
		QJsonArray modules;
		for (const Item *item : items) {
			const QString key = item->isVirtual ? vfsModuleKey(item->path) : QString();
			if (key.isEmpty()) {
				modules = {};
				break;
			}
			modules.append(key);
		}
		if (!modules.isEmpty()) {
			mime->setData(MODULE_ITEMS_MIME, QJsonDocument(modules).toJson(QJsonDocument::Compact));
		}
		if (!applications.isEmpty()) {
			mime->setData(APPLICATION_ITEMS_MIME,
				QJsonDocument(applications).toJson(QJsonDocument::Compact));
		}
		QJsonArray aliases;
		for (const Item *item : items) {
			const QString target = item->isVirtual ? vfsRealCounterpart(item->path) : item->path;
			if (!target.isEmpty()) {
				aliases.append(QJsonObject{{"name", item->name}, {"target", target}});
			} else if (item->isVirtual && item->path != vfsRoot() && vfsNode(item->path)) {
				/* One of the Finder's own items: its alias names the
				 * virtual path, not a file. The startup disk stays fixed. */
				aliases.append(QJsonObject{{"name", item->name}, {"vfs", item->path}});
			} else {
				aliases = {};
				break;
			}
		}
		if (!aliases.isEmpty()) {
			mime->setData(ALIAS_ITEMS_MIME, QJsonDocument(aliases).toJson(QJsonDocument::Compact));
		}
	} else {
		QList<QUrl> urls;
		for (Item *item : items) {
			urls << QUrl::fromLocalFile(item->path);
		}
		mime->setUrls(urls);
		/* A clipping dragged into a document puts back what it holds. */
		if (items.size() == 1) {
			addClippingContent(mime, items.front()->path);
		}
	}
	return mime;
}

void startItemDrag(QWidget *source, const std::vector<Item *> &items,
		const std::vector<QPoint> &itemOrigins, QPoint pointer, bool placeOnly) {
	if (items.empty()) {
		return;
	}
	const bool anyVirtual = std::any_of(items.begin(), items.end(),
		[](const Item *item) { return item->isVirtual && item->fontFile.isEmpty(); });
	const bool fonts = std::all_of(items.begin(), items.end(),
		[](const Item *item) { return !item->fontFile.isEmpty(); });
	const bool protectedFonts = fonts && std::any_of(items.begin(), items.end(),
		[](const Item *item) { return !fontCanRemove(item->fontFile); });
	QRect bounds;
	for (const QPoint &o : itemOrigins) {
		bounds = bounds.united(QRect(o, QSize(PL_ICON_LARGE, PL_ICON_LARGE)));
	}
	Pixels img(bounds.width(), bounds.height());
	for (size_t i = 0; i < items.size(); i++) {
		outlineItem(&img.c, items[i], itemOrigins[i].x() - bounds.x(),
			itemOrigins[i].y() - bounds.y());
	}
	const qreal dpr = source->devicePixelRatioF();
	QPixmap pixmap = QPixmap::fromImage(img.img.scaled(
		qRound(bounds.width() * dpr), qRound(bounds.height() * dpr)));
	pixmap.setDevicePixelRatio(dpr);

	auto *drag = new QDrag(source);
	if (placeOnly) {
		auto *mime = new QMimeData;
		mime->setData(PLACE_ONLY_MIME, QByteArray());
		/* A mounted Mac disk image can also be dropped on Applications
		 * to install its classic application; the desktop itself still
		 * only moves it, or ejects it when dropped on the Trash. It
		 * carries URLs but not ICON_MOVE_MIME, so folder windows can
		 * take it while the desktop keeps its place-only behavior. */
		QList<QUrl> urls;
		for (const Item *item : items) {
			if (item->isLocalVolume && !item->path.isEmpty() &&
					macVolumeImageForMount(item->path, nullptr)) {
				urls << QUrl::fromLocalFile(item->path);
			}
		}
		const bool hasUrls = !urls.isEmpty();
		if (hasUrls) {
			mime->setUrls(urls);
		} else {
			mime->setData(ICON_MOVE_MIME, QByteArray());
		}
		drag->setMimeData(mime);
		drag->setPixmap(pixmap);
		drag->setHotSpot(pointer - bounds.topLeft());
		drag->exec(hasUrls ? Qt::MoveAction | Qt::CopyAction : Qt::MoveAction,
			Qt::MoveAction);
		return;
	}
	drag->setMimeData(itemDragMime(items));
	drag->setPixmap(pixmap);
	drag->setHotSpot(pointer - bounds.topLeft());
	const Qt::DropAction done = drag->exec(protectedFonts ? Qt::CopyAction :
		fonts ? Qt::MoveAction | Qt::CopyAction :
		anyVirtual ? Qt::MoveAction | Qt::LinkAction :
			Qt::MoveAction | Qt::CopyAction | Qt::LinkAction,
		protectedFonts ? Qt::CopyAction : Qt::MoveAction);

	/* Their own window always takes such a drag back; anywhere else
	 * leaves it nowhere to go, so say why rather than do nothing. */
	if (anyVirtual && done == Qt::IgnoreAction) {
		const Item *first = *std::find_if(items.begin(), items.end(),
			[](const Item *item) { return item->isVirtual; });
		if (vfsIsAppFolder(first->path)) {
			Alert::ask(tr9("“%1” stays in the Applications folder. To remove an application, "
				"select it and choose Move To Trash.").arg(first->name), "OK", QString());
		} else if (!vfsStartupItemId(first->path).isEmpty()) {
			Alert::ask(tr9("To stop “%1” opening at login, drag it to the Trash.").arg(first->name),
				"OK", QString());
		} else {
			Alert::ask(tr9("“%1” is part of this computer and can't be moved out of its window.")
				.arg(first->name), "OK", QString());
		}
	}
}

static bool isRawMacVolumeImage(const QString &path) {
	const QFileInfo info(path);
	if (!info.isFile() || info.size() < 1026) {
		return false;
	}
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}
	const QByteArray head = file.read(1026);
	if (head.size() != 1026) {
		return false;
	}
	const QByteArray signature = head.mid(1024, 2);
	return signature == "BD" || signature == "H+" || signature == "HX" ||
		head.startsWith("ER");
}

/* Files dropped onto Applications: install them rather than move them.
 * Mounted Mac volumes (or their raw HFS/HFS+ images) have their classic
 * applications extracted and installed directly; Windows ones go to the
 * Windows Installer, classic Mac ones to the Mac Classic App Installer,
 * and the rest to the App Installer, which also says why it can't install
 * any that aren't installers (an alert of the Finder's own, opened from a
 * drag that began on the desktop, gets no input - see PROJECT_STATUS.md). */
static void installIntoApplications(const QStringList &paths) {
	QStringList rest, handoffs, errors, installedClassic;
	for (const QString &p : paths) {
		QString image, label;
		const bool mountedVolume = macVolumeImageForMount(p, &image, &label);
		const bool imageFile = !mountedVolume && isRawMacVolumeImage(p);
		if (mountedVolume || imageFile) {
			if (!mountedVolume) {
				image = QFileInfo(p).absoluteFilePath();
				label = QFileInfo(p).completeBaseName();
			}
			QStringList installed, handoff;
			QString error;
			if (installMacVolumeApplications(image, label, &installed, &handoff, &error)) {
				installedClassic << installed;
				handoffs << handoff;
			} else if (!error.isEmpty()) {
				errors << error;
			}
			continue;
		}
		const QString name = QFileInfo(p).fileName().toLower();
		if (name.endsWith(".exe") || name.endsWith(".msi")) {
			platinumStartApplication(siblingProgram("zacos9-wininstall"), { p });
		} else if (isClassicApplication(p)) {
			if (programExists("zacos9-macinstall")) {
				platinumStartApplication(siblingProgram("zacos9-macinstall"), { p });
			} else {
				Alert::ask(tr9("The Mac Classic App Installer isn't available in this session."),
					"OK", QString());
			}
		} else {
			rest << p;
		}
	}
	QStringList messages;
	if (!installedClassic.isEmpty()) {
		installedClassic.removeDuplicates();
		installedClassic.sort(Qt::CaseInsensitive);
		QTimer::singleShot(0, QCoreApplication::instance(), [] {
			vfsRefresh();
			Finder::instance().folderChanged(macClassicAppsDirectory());
		});
		QStringList quoted;
		for (const QString &name : installedClassic) {
			quoted << QString::fromUtf8("“") + name + QString::fromUtf8("”");
		}
		if (quoted.size() == 1) {
			messages << tr9("%1 was installed successfully.\nYou’ll find it in Applications ▸ Mac Classic Apps.")
				.arg(quoted.first());
		} else {
			messages << tr9("Installed successfully: %1.\nYou’ll find them in Applications ▸ Mac Classic Apps.")
				.arg(quoted.join(tr9(", ")));
		}
	}
	for (const QString &path : handoffs) {
		if (programExists("zacos9-macinstall")) {
			platinumStartApplication(siblingProgram("zacos9-macinstall"), { path });
		} else {
			errors << tr9("The Mac Classic App Installer isn't available in this session.");
		}
	}
	messages << errors;
	if (!messages.isEmpty()) {
		const QString message = messages.join(QStringLiteral("\n\n"));
		QTimer::singleShot(0, QCoreApplication::instance(), [message] {
			Alert::ask(message, "OK", QString());
		});
	}
	if (!rest.isEmpty()) {
		if (programExists("zacos9-appinstall")) {
			platinumStartApplication(siblingProgram("zacos9-appinstall"), rest);
		} else {
			Alert::ask(tr9("Installing applications isn't available in this session."),
				"OK", QString());
		}
	}
}

/* Startup Items: the desktop entry each dropped item stands for. An
 * application from Applications, an alias to one, or a .desktop file. */
static QList<QPair<QString, QString>> droppedStartupApps(const QMimeData *mime,
		QStringList *rejected) {
	QList<QPair<QString, QString>> apps;
	auto addFile = [&](QString path, const QString &name) {
		const AliasResolution alias = aliasResolve(path);
		if (alias.state == AliasState::Ok || alias.state == AliasState::Reconnected) {
			path = alias.target;
		} else if (alias.state != AliasState::NotAlias) {
			*rejected << name;
			return;
		}
		if (const AppEntry *app = appByFile(QFileInfo(path).absoluteFilePath())) {
			apps << qMakePair(app->id, app->file);
		} else if (path.endsWith(".desktop") && QFileInfo(path).isFile()) {
			apps << qMakePair(QFileInfo(path).fileName(), path);
		} else {
			*rejected << name;
		}
	};
	if (mime->hasFormat(APPLICATION_ITEMS_MIME)) {
		const auto document = QJsonDocument::fromJson(mime->data(APPLICATION_ITEMS_MIME));
		for (const auto &value : document.array()) {
			const AppEntry *app = appById(value.toString());
			if (app) {
				apps << qMakePair(app->id, app->file);
			} else {
				*rejected << value.toString();
			}
		}
	} else if (mime->hasFormat(ALIAS_ITEMS_MIME)) {
		const auto document = QJsonDocument::fromJson(mime->data(ALIAS_ITEMS_MIME));
		for (const auto &value : document.array()) {
			const auto item = value.toObject();
			addFile(item["target"].toString(), item["name"].toString());
		}
	} else {
		for (const QString &path : draggedPaths(mime)) {
			addFile(path, nameWithoutExtension(QFileInfo(path).fileName()));
		}
	}
	return apps.size() > 256 ? decltype(apps){} : apps;
}

static void dropIntoStartupItems(QDropEvent *e) {
	QStringList rejected;
	const auto apps = droppedStartupApps(e->mimeData(), &rejected);
	if (apps.isEmpty() && rejected.isEmpty()) {
		e->ignore();
		return;
	}
	// Release the drag grab before any alert is opened.
	QTimer::singleShot(0, QCoreApplication::instance(), [apps, rejected] {
		const QString trash = QDir(trashFilesPath()).absolutePath();
		bool trashChanged = false;
		for (const auto &app : apps) {
			QString error;
			if (!autostartAddApplication(autostartDefaultContext(), app.first, app.second, &error)) {
				Alert::ask(error, "OK", QString());
			} else if (QFileInfo(app.second).absolutePath() == trash) {
				/* A startup item dragged back out of the Trash moves, as on the Mac. */
				const QString name = QFileInfo(app.second).fileName();
				if (QFile::remove(app.second)) {
					QFile::remove(QFileInfo(trash).absolutePath() + "/info/" + name + ".trashinfo");
					trashChanged = true;
				}
			}
		}
		if (trashChanged) {
			Finder::instance().folderChanged(trashFilesPath());
		}
		if (!rejected.isEmpty()) {
			Alert::ask(tr9("“%1” isn't an application. Only applications can be startup items.")
				.arg(rejected.first()), "OK", QString());
		}
		vfsRefresh();
	});
	/* Link: the application stays where it was. */
	e->setDropAction(Qt::LinkAction);
	e->accept();
}

/* A control panel dragged into Control Panels (Disabled): the entry it
 * stands for is turned off there, as the Mac's Extensions Manager did, and
 * the panel leaves Control Panels. The entries are the drag's own ids, so
 * nothing outside the two folders can be turned off this way. */
static void setPanelsEnabled(QDropEvent *e, bool enabled) {
	const auto document = QJsonDocument::fromJson(e->mimeData()->data(PANEL_ITEMS_MIME));
	QStringList ids;
	bool valid = document.isArray() && !document.array().isEmpty() &&
		document.array().size() <= 256;
	for (const auto &value : document.array()) {
		const QString id = value.toString();
		if (valid && value.isString() && !id.isEmpty()) {
			ids << id;
		} else {
			valid = false;
		}
	}
	if (!valid) {
		Alert::ask(tr9("The dragged control panel information is invalid."), "OK", QString());
		e->ignore();
		return;
	}
	QStringList refused;
	for (const QString &id : ids) {
		if (!pl_control_panel_set_enabled(id.toUtf8().constData(), enabled)) {
			refused << id;
		}
	}
	/* Accepted first, so the drag ends and the windows can be reloaded
	 * while it does. */
	e->setDropAction(Qt::MoveAction);
	e->accept();
	QTimer::singleShot(0, QCoreApplication::instance(), [enabled, refused] {
		vfsRefresh();
		Finder::instance().folderChanged(vfsPathFor("system-folder/control-panels"));
		Finder::instance().folderChanged(vfsPathFor("system-folder/control-panels-disabled"));
		if (!refused.isEmpty()) {
			Alert::ask(enabled ? tr9("That control panel could not be turned back on.") :
				tr9("That control panel could not be turned off."), "OK", QString());
		}
	});
}

static void setCollarModulesEnabled(QDropEvent *e, bool enabled) {
	const auto document = QJsonDocument::fromJson(e->mimeData()->data(COLLAR_MODULE_ITEMS_MIME));
	QStringList ids;
	bool valid = document.isArray() && !document.array().isEmpty() &&
		document.array().size() <= 256;
	for (const auto &value : document.array()) {
		const QString id = value.toString();
		if (valid && value.isString() && !id.isEmpty()) {
			ids << id;
		} else {
			valid = false;
		}
	}
	if (!valid) {
		Alert::ask(tr9("The dragged module information is invalid."), "OK", QString());
		e->ignore();
		return;
	}
	QStringList refused;
	for (const QString &id : ids) {
		if (!pl_collar_module_set_enabled(id.toUtf8().constData(), enabled)) {
			refused << id;
		}
	}
	e->setDropAction(Qt::MoveAction);
	e->accept();
	QTimer::singleShot(0, QCoreApplication::instance(), [enabled, refused] {
		vfsRefresh();
		Finder::instance().folderChanged(vfsPathFor("system-folder/collar-modules"));
		Finder::instance().folderChanged(vfsPathFor("system-folder/collar-modules-disabled"));
		if (!refused.isEmpty()) {
			Alert::ask(enabled ? tr9("That module could not be turned back on.") :
				tr9("That module could not be turned off."), "OK", QString());
		}
	});
}

/* The helper for each extension, one after another (one authentication,
 * then the next), and the two folders reloaded when the last is done. */
static void runExtensionToggles(const QList<QPair<QString, QStringList>> &work, int index,
		bool enabled, const std::shared_ptr<QString> &failed) {
	if (index >= work.size()) {
		vfsRefresh();
		Finder::instance().folderChanged(vfsPathFor("system-folder/extensions"));
		Finder::instance().folderChanged(vfsPathFor("system-folder/extensions-disabled"));
		if (!failed->isEmpty()) {
			Alert::ask(*failed, "OK", QString());
		}
		return;
	}
	setExtensionEnabledAsync(QCoreApplication::instance(), work[index].first, enabled,
		work[index].second,
		[work, index, enabled, failed](bool ok, const QString &error) {
			if (!ok && failed->isEmpty()) {
				/* What the helper or pkexec said: "Not authorized…", or
				 * that it stopped. A drop that does nothing must say so. */
				*failed = error.isEmpty() ? (enabled ?
					QString(tr9("That extension could not be turned on.")) :
					QString(tr9("That extension could not be turned off."))) : error;
			}
			runExtensionToggles(work, index + 1, enabled, failed);
		});
}

/* An extension dragged into Extensions (Disabled) is turned off for the
 * next startup; dragged back, it is turned on again. Unlike a control
 * panel this is a privileged write, so it finishes after the drag does —
 * and a refused one says why instead of quietly leaving the icon where it
 * was. */
static void setExtensionsEnabled(QDropEvent *e, bool enabled) {
	const auto document = QJsonDocument::fromJson(e->mimeData()->data(MODULE_ITEMS_MIME));
	QStringList keys;
	bool valid = document.isArray() && !document.array().isEmpty() &&
		document.array().size() <= 256;
	for (const auto &value : document.array()) {
		const QString key = value.toString();
		if (valid && value.isString() && !key.isEmpty()) {
			keys << key;
		} else {
			valid = false;
		}
	}
	if (!valid) {
		Alert::ask(tr9("The dragged extension information is invalid."), "OK", QString());
		e->ignore();
		return;
	}
	/* Worked out before the blacklist changes: what the helper must name
	 * is what is on this computer now. */
	const QStringList loaded = loadedModuleNames();
	const QStringList blacklisted = blacklistedModules();
	QList<QPair<QString, QStringList>> work;
	for (const QString &key : keys) {
		const QStringList modules = extensionToggleModules(key, enabled, loaded, blacklisted);
		if (!extensionEntry(key).key.isEmpty()) {
			work.append({ key, modules });
		}
	}
	if (work.isEmpty()) {
		Alert::ask(tr9("That is not an extension the Extensions Manager knows."), "OK", QString());
		e->ignore();
		return;
	}
	e->setDropAction(Qt::MoveAction);
	e->accept();
	const auto failed = std::make_shared<QString>();
	QTimer::singleShot(0, QCoreApplication::instance(), [work, enabled, failed] {
		runExtensionToggles(work, 0, enabled, failed);
	});
}

static void removeStartupItems(QDropEvent *e) {
	const auto document = QJsonDocument::fromJson(e->mimeData()->data(STARTUP_ITEMS_MIME));
	if (!document.isArray() || document.array().isEmpty() || document.array().size() > 256) {
		e->ignore();
		return;
	}
	QStringList ids;
	for (const auto &value : document.array()) {
		ids << value.toString();
	}
	QTimer::singleShot(0, QCoreApplication::instance(), [ids] {
		removeFromStartupItems(ids);
	});
	e->setDropAction(Qt::MoveAction);
	e->accept();
}

void removeFromStartupItems(const QStringList &ids) {
	bool removed = false;
	for (const QString &id : ids) {
		QString error;
		if (autostartRemove(autostartDefaultContext(), id, nullptr, &error)) {
			removed = true;
		} else {
			Alert::ask(error, "OK", QString());
		}
	}
	vfsRefresh();
	Finder::instance().folderChanged(trashFilesPath());
	if (removed) {
		pl_sound_event("trash-move");
	}
}

/* A recording dragged into Sounds (or its User collection) becomes an alert
 * sound, installed the way the Appearance panel's Add Recording does it.
 * Each refusal says why: a drop that quietly did nothing would look like a
 * bug, and the reasons ("already exists", "not a RIFF WAVE recording") are
 * the ones the person needs. */
static void dropAlertSounds(QDropEvent *e, const QStringList &paths) {
	e->setDropAction(Qt::CopyAction);
	e->accept();
	const QString mine = QFileInfo(userAlertSoundsFolder()).canonicalFilePath();
	QStringList errors;
	bool installed = false;
	for (const QString &path : paths) {
		const QFileInfo file(path);
		/* Already here: an icon dragged about inside the folder. */
		if (!mine.isEmpty() && file.canonicalFilePath().section('/', 0, -2) == mine) {
			continue;
		}
		QString id, error;
		if (importAlertSound(path, &id, &error)) {
			installed = true;
		} else {
			errors << file.fileName() + ": " + error;
		}
	}
	if (installed) {
		vfsRefresh();
		Finder::instance().folderChanged(vfsPathFor("system-folder/sounds"));
		Finder::instance().folderChanged(vfsPathFor("system-folder/sounds/user:"));
	}
	if (!errors.isEmpty()) {
		const QString message = errors.join('\n');
		QTimer::singleShot(0, QCoreApplication::instance(), [message] {
			Alert::ask(message, "OK", QString());
		});
	}
}

bool isClippingDrop(const QDropEvent *e) {
	return e->source() == nullptr && canMakeClipping(e->mimeData());
}

QStringList dropClippings(QDropEvent *e, const Item *target, const QString &folder,
		const std::function<void(const QString &into, const QStringList &made)> &placed) {
	const QString into = target && target->kind == PL_ICON_FOLDER ? target->path : folder;
	if (vfsIsVirtual(into) || !QFileInfo(into).isDir()) {
		e->ignore();
		return {};
	}
	QString error;
	const QStringList made = makeClippings(e->mimeData(), into, &error);
	e->setDropAction(Qt::CopyAction);
	e->accept();
	if (placed) {
		placed(into, made);
	}
	Finder::instance().folderChanged(into);
	if (made.isEmpty()) {
		QTimer::singleShot(0, QCoreApplication::instance(), [error] {
			Alert::ask(tr9("The clipping couldn't be made. %1").arg(error), "OK", QString());
		});
	}
	return made;
}

/* Is this the Games folder, or a folder inside it? A physical game disc
 * dropped there is launched, not copied. */
static bool insideGamesFolder(const QString &path) {
	const QString games = QDir::cleanPath(QDir::homePath() + "/Games");
	const QString clean = QDir::cleanPath(path);
	return clean == games || clean.startsWith(games + "/");
}

void dropItems(QDropEvent *e, const Item *target, const QString &folder,
		const std::function<void(const QString &into, const QStringList &made)> &placed) {
	const bool fontDrag = e->mimeData()->hasFormat(FONT_ITEMS_MIME);
	const QString fontDestination = target ? target->path : folder;
	if (fontDrag) {
		const auto document = QJsonDocument::fromJson(e->mimeData()->data(FONT_ITEMS_MIME));
		QStringList declared;
		bool valid = document.isArray();
		if (document.isArray()) {
			for (const auto &entry : document.array()) {
				if (entry.isString() && QDir::isAbsolutePath(entry.toString())) {
					declared << entry.toString();
				} else {
					valid = false;
				}
			}
		}
		const QStringList paths = draggedPaths(e->mimeData());
		if (!valid || declared.isEmpty() || declared.size() > 4096 || declared != paths) {
			Alert::ask(tr9("The dragged font information is invalid."), "OK", QString());
			e->ignore();
			return;
		}
		for (const QString &path : paths) {
			QString error;
			if (fontInspect(path, &error).empty()) {
				Alert::ask(error, "OK", QString());
				e->ignore();
				return;
			}
		}
		if (vfsIsFonts(fontDestination)) {
			e->ignore(); // Already installed; an internal drop only arranges icons.
			return;
		}
	}
	/* Documents dropped on a desktop printer are printed there. */
	if (target && target->kind == PL_ICON_PRINTER) {
		QStringList files;
		for (const QUrl &url : e->mimeData()->urls()) {
			if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile()) {
				files << QFileInfo(url.toLocalFile()).canonicalFilePath();
			}
		}
		e->setDropAction(Qt::CopyAction);
		e->accept();
		const QString queue = desktopPrinterQueue(target->path);
		if (!files.isEmpty()) {
			/* After the drag has finished, so its source isn't kept waiting. */
			QTimer::singleShot(0, [files, queue] { Finder::instance().printDocuments(files, queue); });
		}
		return;
	}
	/* Text, a picture or a link from another program: clippings. */
	if (isClippingDrop(e)) {
		dropClippings(e, target, folder);
		return;
	}
	const bool toTrash = (target &&
		(target->kind == PL_ICON_TRASH_EMPTY || target->kind == PL_ICON_TRASH_FULL)) ||
		(!target && QDir(folder) == QDir(trashFilesPath()));
	/* A read-only virtual folder keeps user aliases in a real overlay: a
	 * dragged alias goes there rather than failing the folder's own
	 * read-only contents. */
	const QString aliasFolder = vfsAliasDirectory(target ? target->path : folder);
	const QStringList droppedPaths = draggedPaths(e->mimeData());
	const bool aliasFiles = !e->mimeData()->hasFormat(ALIAS_ITEMS_MIME) &&
		!droppedPaths.isEmpty() &&
		std::all_of(droppedPaths.begin(), droppedPaths.end(),
			[](const QString &path) { return QFileInfo(path).isSymLink(); });
	if (!aliasFolder.isEmpty() && aliasFiles) {
		QDir().mkpath(aliasFolder);
		const bool copy = (e->modifiers() & Qt::AltModifier) ||
			e->proposedAction() == Qt::CopyAction;
		if (transferItems(droppedPaths, aliasFolder, copy).isEmpty()) {
			e->ignore();
			return;
		}
		vfsAliasesChanged();
		e->setDropAction(copy ? Qt::CopyAction : Qt::MoveAction);
		e->accept();
		return;
	}
	if (vfsIsStartupItems(target ? target->path : folder)) {
		if (e->mimeData()->hasFormat(STARTUP_ITEMS_MIME)) {
			e->ignore(); /* already there */
			return;
		}
		dropIntoStartupItems(e);
		return;
	}
	if (e->mimeData()->hasFormat(STARTUP_ITEMS_MIME)) {
		if (toTrash) {
			removeStartupItems(e);
		} else {
			e->ignore();
		}
		return;
	}
	if (e->mimeData()->hasFormat(PANEL_ITEMS_MIME)) {
		/* Into Control Panels (Disabled) turns a panel off; back into
		 * Control Panels turns it on again. Nowhere else has any use for
		 * one. */
		const QString destination = target ? target->path : folder;
		if (vfsIsControlPanelsDisabled(destination)) {
			setPanelsEnabled(e, false);
		} else if (vfsIsControlPanels(destination)) {
			setPanelsEnabled(e, true);
		} else {
			e->ignore();
		}
		return;
	}
	if (e->mimeData()->hasFormat(COLLAR_MODULE_ITEMS_MIME)) {
		const QString destination = target ? target->path : folder;
		if (vfsIsCollarModulesDisabled(destination)) {
			setCollarModulesEnabled(e, false);
		} else if (vfsIsCollarModules(destination)) {
			setCollarModulesEnabled(e, true);
		} else {
			e->ignore();
		}
		return;
	}
	if (vfsIsControlPanelsDisabled(target ? target->path : folder)) {
		e->ignore(); /* nothing but a control panel goes in there */
		return;
	}
	if (vfsIsCollarModulesDisabled(target ? target->path : folder)) {
		e->ignore();
		return;
	}
	if (e->mimeData()->hasFormat(MODULE_ITEMS_MIME)) {
		/* Into Extensions (Disabled) turns an extension off; back into
		 * Extensions turns it on again. */
		const QString destination = target ? target->path : folder;
		if (vfsIsExtensionsDisabled(destination)) {
			setExtensionsEnabled(e, false);
		} else if (vfsIsExtensions(destination)) {
			setExtensionsEnabled(e, true);
		} else {
			e->ignore();
		}
		return;
	}
	if (vfsIsExtensionsDisabled(target ? target->path : folder)) {
		e->ignore(); /* nothing but an extension goes in there */
		return;
	}
	if (toTrash && e->mimeData()->hasFormat(APPLICATION_ITEMS_MIME)) {
		const auto document = QJsonDocument::fromJson(e->mimeData()->data(APPLICATION_ITEMS_MIME));
		if (!document.isArray() || document.array().isEmpty() || document.array().size() > 256) {
			Alert::ask(tr9("The dragged application information is invalid."), "OK", QString());
			e->ignore();
			return;
		}
		QStringList ids;
		for (const auto &value : document.array()) {
			if (!value.isString() || !appById(value.toString())) {
				Alert::ask(tr9("The dragged application is no longer available."), "OK", QString());
				e->ignore();
				return;
			}
			ids << value.toString();
		}
		// Release the drag grab before any error alert is opened.
		QTimer::singleShot(0, QCoreApplication::instance(), [ids] {
			bool queued = false;
			for (const QString &id : ids) {
				QString error;
				if (appTrashQueue(id, &error)) {
					queued = true;
				} else {
					Alert::ask(error, "OK", QString());
				}
			}
			vfsRefresh();
			Finder::instance().folderChanged(trashFilesPath());
			if (queued) {
				pl_sound_event("trash-move");
			}
		});
		e->setDropAction(Qt::MoveAction);
		e->accept();
		return;
	}
	const bool aliasDrag = e->mimeData()->hasFormat(ALIAS_ITEMS_MIME);
	const bool link = !fontDrag && (aliasDrag || e->proposedAction() == Qt::LinkAction ||
		(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) ==
			(Qt::ControlModifier | Qt::AltModifier));
	if (link) {
		if (!(e->possibleActions() & Qt::LinkAction)) {
			Alert::ask(tr9("This drag source does not support aliases. Use File > Make Alias instead."),
				"OK", QString());
			e->ignore();
			return;
		}
		QString destination = target ? target->path : folder;
		bool inOverlay = false;
		if (vfsIsVirtual(destination)) {
			const QString aliases = vfsAliasDirectory(destination);
			if (!aliases.isEmpty()) {
				destination = aliases;
				inOverlay = true;
			} else {
				destination = vfsOpensAs(destination);
			}
		}
		if (inOverlay) {
			QDir().mkpath(destination);
		}
		if (destination.isEmpty() || !QFileInfo(destination).isDir() ||
				(target && (target->kind == PL_ICON_TRASH_EMPTY || target->kind == PL_ICON_TRASH_FULL))) {
			Alert::ask(tr9("Aliases must be placed in a real folder or on the Desktop."), "OK", QString());
			e->ignore();
			return;
		}
		QJsonArray aliases;
		if (aliasDrag) {
			const auto document = QJsonDocument::fromJson(e->mimeData()->data(ALIAS_ITEMS_MIME));
			if (!document.isArray() || document.array().isEmpty() || document.array().size() > 256) {
				Alert::ask(tr9("The dragged alias information is invalid."), "OK", QString());
				e->ignore();
				return;
			}
			aliases = document.array();
			for (const auto &value : aliases) {
				const auto item = value.toObject();
				const QString target = item["target"].toString();
				const QString vfs = item["vfs"].toString();
				if (!value.isObject() || !item["name"].isString() ||
						(target.isEmpty() ? !vfs.startsWith(QLatin1String("vfs:/"))
							: !QDir::isAbsolutePath(target))) {
					Alert::ask(tr9("The dragged alias information is invalid."), "OK", QString());
					e->ignore();
					return;
				}
			}
		} else {
			for (const auto &path : draggedPaths(e->mimeData())) {
				aliases.append(QJsonObject{{"name", QFileInfo(path).fileName()}, {"target", path}});
			}
		}
		bool made = false;
		QStringList madeNames;
		for (const auto &value : aliases) {
			const auto item = value.toObject();
			const QString target = item["target"].toString();
			const QString name = item["name"].toString();
			const QString created = target.isEmpty()
				? createVirtualAlias(item["vfs"].toString(), destination, name)
				: createAlias(target, destination, name);
			if (!created.isEmpty()) {
				made = true;
				madeNames << created;
			}
		}
		if (made) {
			if (placed) {
				placed(destination, madeNames);
			}
			if (inOverlay) {
				vfsAliasesChanged();
			} else {
				Finder::instance().folderChanged(destination);
			}
			e->setDropAction(Qt::LinkAction);
			e->accept();
		} else {
			e->ignore();
		}
		return;
	}
	const QStringList paths = draggedPaths(e->mimeData());
	if (paths.isEmpty()) {
		return;
	}
	/* A mounted game disc dropped on Games runs from its drive, through
	 * Game Player; nothing is copied into the folder. */
	const QString destination = target ? target->path : folder;
	if (!toTrash && insideGamesFolder(destination)) {
		const auto dragged = [&](const QString &mount) {
			for (const QString &path : paths) {
				if (QDir::cleanPath(path) == QDir::cleanPath(mount)) {
					return true;
				}
			}
			return false;
		};
		std::vector<LocalVolume> discs;
		for (const LocalVolume &volume : localVolumes()) {
			if (volume.mounted && volume.backingImage.isEmpty() &&
					volume.kind == MediaKind::OpticalData &&
					dragged(volume.path)) {
				discs.push_back(volume);
			}
		}
		if (discs.size() > 1) {
			Alert::ask(tr9("Drop one game disc at a time."), "OK", QString());
			e->ignore();
			return;
		}
		if (!discs.empty()) {
			const LocalVolume &disc = discs.front();
			if (disc.device.isEmpty()) {
				Alert::ask(tr9("The disc's drive could not be found."), "OK", QString());
				e->ignore();
				return;
			}
			if (!platinumStartApplication(siblingProgram("zacos9-gameplayer"),
					{ "--play-disc", disc.device, disc.path })) {
				Alert::ask(tr9("The disc could not be opened. Game Player may not be installed."),
					"OK", QString());
				e->ignore();
				return;
			}
			e->setDropAction(Qt::CopyAction);
			e->accept();
			return;
		}
		for (const LocalVolume &volume : localVolumes()) {
			if (volume.mounted && dragged(volume.path) &&
					(volume.kind == MediaKind::OpticalAudio ||
					 volume.kind == MediaKind::OpticalVideo)) {
				Alert::ask(tr9("That disc isn't a game Game Player can play."), "OK", QString());
				e->setDropAction(Qt::CopyAction);
				e->accept();
				return;
			}
		}
	}
	/* A mounted Mac disk image goes only to Applications (install its
	 * classic app) or Games (handled above); copying its mount point
	 * into an ordinary folder would only copy a read-only directory. */
	const bool macVolumeDrag = std::any_of(paths.begin(), paths.end(),
		[](const QString &path) {
			return QFileInfo(path).isDir() && macVolumeImageForMount(path, nullptr);
		});
	if (macVolumeDrag && !vfsIsApplications(destination)) {
		e->ignore();
		return;
	}
	Finder &finder = Finder::instance();
	if (toTrash) {
		if (fontDrag) {
			if (e->source()) {
				e->setDropAction(Qt::MoveAction);
				e->accept();
				QTimer::singleShot(0, QCoreApplication::instance(),
					[paths] { trashFontFiles(paths); });
			} else if (trashFontFiles(paths)) {
				e->setDropAction(Qt::MoveAction);
				e->accept();
			} else {
				e->ignore();
			}
			return;
		}
		QStringList changed;
		for (const QString &p : paths) {
			if (QFile::moveToTrash(p)) {
				changed << QFileInfo(p).absolutePath();
			}
		}
		changed.removeDuplicates();
		if (!changed.isEmpty()) {
			pl_sound_event("trash-move");
		}
		for (const QString &d : changed) {
			finder.folderChanged(d);
		}
		finder.folderChanged(trashFilesPath());
		e->acceptProposedAction();
		return;
	}
	QString dest = target ? target->path : folder;
	if (vfsIsSounds(dest)) {
		dropAlertSounds(e, paths);
		return;
	}
	if (vfsIsFonts(dest)) {
		dest = userFontsPath();
		if (dest.isEmpty() || !QDir().mkpath(dest) || !fontUserDirectory(dest)) {
			Alert::ask(tr9("The user Fonts folder could not be created: %1").arg(dest), "OK", QString());
			e->ignore();
			return;
		}
	}
	if (vfsIsApplications(dest)) {
		QStringList installers;
		bool restored = false;
		for (const QString &path : paths) {
			if (appTrashMarker(path)) {
				QString error;
				if (appTrashRestore(path, &error)) {
					restored = true;
				} else {
					Alert::ask(error, "OK", QString());
				}
			} else {
				installers << path;
			}
		}
		if (restored) {
			vfsRefresh();
			finder.folderChanged(trashFilesPath());
		}
		installIntoApplications(installers);
		/* Copy: the install file stays where it was. */
		e->setDropAction(Qt::CopyAction);
		e->accept();
		return;
	}
	if (vfsIsVirtual(dest)) {
		/* Mac OS 9 theme files dropped anywhere in the System Folder
		 * (or onto the System Folder itself) belong in Appearance >
		 * Theme Files: offer to put them there, as Mac OS 9 did. */
		const QString destVfs = dest;
		const QString destId = vfsIdOf(destVfs);
		const QString destReal = vfsOpensAs(destVfs);
		const bool isThemeFilesVfs = destId == "system-folder/appearance/theme-files";
		const bool isThemeFiles = isThemeFilesVfs || isThemeFilesFolderReal(destReal);
		if (!isThemeFiles) {
			const bool toSystemFolder = vfsIsSystemFolder(destVfs);
			const bool insideSystemVfs = !destId.isEmpty() &&
				(destId == "system-folder" || destId.startsWith("system-folder/"));
			const bool insideAppearance = isInsideAppearanceFolder(destReal);
			if (toSystemFolder || insideSystemVfs || insideAppearance) {
				QStringList themes, rest;
				for (const QString &path : paths) {
					if (isMacThemeFile(path)) {
						themes << path;
					} else {
						rest << path;
					}
				}
				if (!themes.isEmpty()) {
					const QString message = themes.size() == 1
						? "This item needs to be stored in the Theme Files folder "
						  "(in the Appearance folder) in order to be available to "
						  "the computer. Put it there now?"
						: "These items need to be stored in the Theme Files folder "
						  "(in the Appearance folder) in order to be available to "
						  "the computer. Put them there now?";
					const QString themeDest = appearanceThemesFolder();
					QDir().mkpath(themeDest);
					const bool themeOption = (e->modifiers() & Qt::AltModifier) != 0;
					const bool themeCopied = themeOption || std::any_of(themes.begin(), themes.end(),
						[&themeDest](const QString &path) { return !sameDisk(path, themeDest); });
					if (e->source()) {
						/* Release the drag grab before the modal question. */
						e->setDropAction(themeCopied ? Qt::CopyAction : Qt::MoveAction);
						e->accept();
						QTimer::singleShot(0, QCoreApplication::instance(),
							[themes, rest, destReal, message, themeDest, themeOption] {
							if (!Alert::ask(message, "OK", "Cancel")) {
								return;
							}
							const QStringList changed = transferItems(themes, themeDest, themeOption);
							for (const auto &folder : changed) {
								Finder::instance().folderChanged(folder);
							}
							if (!rest.isEmpty() && !destReal.isEmpty()) {
								const QStringList restChanged = transferItems(rest, destReal, themeOption);
								for (const auto &folder : restChanged) {
									Finder::instance().folderChanged(folder);
								}
							}
						});
						return;
					}
					if (!Alert::ask(message, "OK", "Cancel")) {
						e->ignore();
						return;
					}
					const QStringList changed = transferItems(themes, themeDest, themeOption);
					for (const QString &d : changed) {
						finder.folderChanged(d);
					}
					if (!rest.isEmpty()) {
						if (destReal.isEmpty()) {
							Alert::ask(tr9("The other items do not belong in the System Folder itself. "
								"Put each where it belongs, inside one of its folders."),
								"OK", QString());
						} else {
							bool restFinished = false;
							const QStringList restChanged = transferItems(rest, destReal,
								themeOption, &restFinished);
							for (const QString &d : restChanged) {
								finder.folderChanged(d);
							}
						}
					}
					e->setDropAction(themeCopied ? Qt::CopyAction : Qt::MoveAction);
					e->accept();
					return;
				}
				if (toSystemFolder) {
					Alert::ask(tr9("Items in the System Folder belong in one of the folders "
						"inside it (such as Appearance, Extensions or Fonts)."),
						"OK", QString());
					e->ignore();
					return;
				}
			}
		}
		/* Documents and the other folders standing for real directories
		 * take files; the curated ones have nowhere to put them. */
		dest = destReal;
		if (dest.isEmpty()) {
			e->ignore();
			return;
		}
	} else {
		/* A real folder inside Appearance (the open Appearance window or
		 * one of its folders) takes theme files to Theme Files instead,
		 * as dropping them in the wrong folder did on Mac OS 9. */
		if (!isThemeFilesFolderReal(dest) && isInsideAppearanceFolder(dest)) {
			QStringList themes, rest;
			for (const QString &path : paths) {
				if (isMacThemeFile(path)) {
					themes << path;
				} else {
					rest << path;
				}
			}
			if (!themes.isEmpty()) {
				const QString message = themes.size() == 1
					? "This item needs to be stored in the Theme Files folder "
					  "(in the Appearance folder) in order to be available to "
					  "the computer. Put it there now?"
					: "These items need to be stored in the Theme Files folder "
					  "(in the Appearance folder) in order to be available to "
					  "the computer. Put them there now?";
				const QString themeDest = appearanceThemesFolder();
				QDir().mkpath(themeDest);
				const bool themeOption = (e->modifiers() & Qt::AltModifier) != 0;
				const bool themeCopied = themeOption || std::any_of(themes.begin(), themes.end(),
					[&themeDest](const QString &path) { return !sameDisk(path, themeDest); });
				if (e->source()) {
					e->setDropAction(themeCopied ? Qt::CopyAction : Qt::MoveAction);
					e->accept();
					QTimer::singleShot(0, QCoreApplication::instance(),
						[themes, rest, dest, message, themeDest, themeOption] {
						if (!Alert::ask(message, "OK", "Cancel")) {
							return;
						}
						const QStringList changed = transferItems(themes, themeDest, themeOption);
						for (const auto &folder : changed) {
							Finder::instance().folderChanged(folder);
						}
						if (!rest.isEmpty()) {
							const QStringList restChanged = transferItems(rest, dest, themeOption);
							for (const auto &folder : restChanged) {
								Finder::instance().folderChanged(folder);
							}
						}
					});
					return;
				}
				if (!Alert::ask(message, "OK", "Cancel")) {
					e->ignore();
					return;
				}
				const QStringList changed = transferItems(themes, themeDest, themeOption);
				for (const QString &d : changed) {
					finder.folderChanged(d);
				}
				if (!rest.isEmpty()) {
					bool restFinished = false;
					const QStringList restChanged = transferItems(rest, dest,
						themeOption, &restFinished);
					for (const QString &d : restChanged) {
						finder.folderChanged(d);
					}
				}
				e->setDropAction(themeCopied ? Qt::CopyAction : Qt::MoveAction);
				e->accept();
				return;
			}
		}
	}
	const bool option = (e->modifiers() & Qt::AltModifier) ||
		((fontDrag || fontUserDirectory(dest)) && !(e->possibleActions() & Qt::MoveAction));
	const bool copied = option || std::any_of(paths.begin(), paths.end(),
		[&dest](const QString &path) { return !sameDisk(path, dest); });
	if (fontDrag && !e->source() && !fontTransferAllowed(paths, dest, option)) {
		e->ignore();
		return;
	}
	if (e->source()) {
		/* Release Finder's drag grab before opening the modal Stop dialog.
		 * Our drag source never deletes files based on the returned action. */
		QTimer::singleShot(0, QCoreApplication::instance(), [paths, dest, option, fontDrag, placed] {
			if (fontDrag && !fontTransferAllowed(paths, dest, option)) {
				return;
			}
			QStringList made;
			const QStringList changed = transferItems(paths, dest, option, nullptr, &made);
			if (placed && !made.isEmpty()) {
				placed(dest, made);
			}
			for (const auto &folder : changed) {
				Finder::instance().folderChanged(folder);
			}
		});
		e->setDropAction(copied ? Qt::CopyAction : Qt::MoveAction);
		e->accept();
		return;
	}
	bool finished = false;
	QStringList made;
	const QStringList changed = transferItems(paths, dest, option, &finished, &made);
	if (placed && !made.isEmpty()) {
		placed(dest, made);
	}
	for (const QString &d : changed) {
		finder.folderChanged(d);
	}
	if (!finished) {
		e->ignore();
		return;
	}
	e->setDropAction(copied ? Qt::CopyAction : Qt::MoveAction);
	e->accept();
}
