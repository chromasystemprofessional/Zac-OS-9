#include "alias.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QDirIterator>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>
#include "tr.h"

namespace {

struct Identity {
	quint64 dev = 0, ino = 0;
	QByteArray filesystem;
	/* When the item was made ("sec.nsec"), where the filesystem keeps it:
	 * a deleted file's inode number is soon given to a new one, but not its
	 * birth time. Empty in old records and on filesystems without it. */
	QByteArray birth;
	QString name, parent;
	bool valid = false;
};

constexpr int kMaxHops = 32;
constexpr int kMaxVisited = 4000;
constexpr int kMaxDepth = 3;
constexpr const char *VFS_LINK_PREFIX = "zacos9-vfs:";

QString recordPath(const QString &aliasPath) {
	const QFileInfo info(aliasPath);
	return info.absolutePath() + "/.alias/" + info.fileName();
}

bool statOf(const QString &path, struct stat *st, bool follow) {
	return (follow ? stat(QFile::encodeName(path).constData(), st)
		: lstat(QFile::encodeName(path).constData(), st)) == 0;
}

QByteArray birthOf(const QString &path, bool follow) {
	struct statx stx;
	if (statx(AT_FDCWD, QFile::encodeName(path).constData(), follow ? 0 : AT_SYMLINK_NOFOLLOW,
			STATX_BTIME, &stx) != 0 || !(stx.stx_mask & STATX_BTIME)) {
		return {};
	}
	return QByteArray::number(qint64(stx.stx_btime.tv_sec)) + "." + QByteArray::number(stx.stx_btime.tv_nsec);
}

QByteArray filesystemOf(const QString &path) {
	struct statfs st;
	if (statfs(QFile::encodeName(path).constData(), &st) != 0 ||
			(st.f_fsid.__val[0] == 0 && st.f_fsid.__val[1] == 0)) {
		return {};
	}
	return QByteArray::number(quint64(st.f_type), 16) + ":" +
		QByteArray::number(quint32(st.f_fsid.__val[0]), 16) + ":" +
		QByteArray::number(quint32(st.f_fsid.__val[1]), 16);
}

bool sameFilesystem(const QString &path, const struct stat &st, const Identity &id) {
	return id.filesystem.isEmpty() ? quint64(st.st_dev) == id.dev :
		filesystemOf(path) == id.filesystem;
}

Identity identityOf(const QString &path) {
	Identity id;
	struct stat st;
	const QString intended = QFileInfo(path).canonicalFilePath();
	if (!intended.isEmpty() && statOf(intended, &st, true)) {
		id.dev = st.st_dev;
		id.ino = st.st_ino;
		id.filesystem = filesystemOf(intended);
		id.birth = birthOf(intended, true);
		id.name = QFileInfo(intended).fileName();
		id.parent = QFileInfo(intended).absolutePath();
		id.valid = true;
	}
	return id;
}

Identity readRecord(const QString &aliasPath) {
	Identity id;
	QFile f(recordPath(aliasPath));
	if (!f.open(QIODevice::ReadOnly) || f.size() > 8192) {
		return id;
	}
	for (const QByteArray &line : f.readAll().split('\n')) {
		const int eq = line.indexOf('=');
		const QByteArray key = line.left(eq), value = line.mid(eq + 1);
		if (key == "dev") {
			id.dev = value.toULongLong();
		} else if (key == "ino") {
			id.ino = value.toULongLong();
		} else if (key == "filesystem") {
			id.filesystem = value;
		} else if (key == "birth") {
			id.birth = value;
		} else if (key == "name") {
			id.name = QString::fromUtf8(value);
		} else if (key == "parent") {
			id.parent = QString::fromUtf8(value);
		}
	}
	id.valid = id.ino != 0;
	return id;
}

bool writeRecord(const QString &aliasPath, const Identity &id) {
	if (!QDir().mkpath(QFileInfo(recordPath(aliasPath)).absolutePath())) {
		return false;
	}
	QSaveFile f(recordPath(aliasPath));
	if (!f.open(QIODevice::WriteOnly)) {
		return false;
	}
	const QByteArray data = "dev=" + QByteArray::number(id.dev) + "\nino=" +
		QByteArray::number(id.ino) + "\nname=" + id.name.toUtf8() + "\nparent=" +
		id.parent.toUtf8() + "\nfilesystem=" + id.filesystem + "\nbirth=" + id.birth + "\n";
	return f.write(data) == data.size() && f.commit();
}

/* An inode number alone isn't enough: after a package upgrade or a save
 * that replaces a file, its old number is soon reused for something else
 * nearby (the MIME database, once, for three desktop aliases). The birth
 * time tells them apart; an old record without one only matches an item
 * that kept the recorded name. */
bool sameBirth(const QString &path, const Identity &id, bool follow) {
	if (id.birth.isEmpty()) {
		return QFileInfo(path).fileName() == id.name;
	}
	const QByteArray birth = birthOf(path, follow);
	return birth.isEmpty() || birth == id.birth;
}

bool sameIdentity(const QString &path, const Identity &id) {
	struct stat st;
	if (!statOf(path, &st, true) || quint64(st.st_ino) != id.ino || !sameBirth(path, id, true)) {
		return false;
	}
	if (sameFilesystem(path, st, id)) {
		return true;
	}
	/* Old records have only a transient device number. Migrate only an
	 * unchanged inode at the recorded canonical path, never a nearby match. */
	return id.filesystem.isEmpty() &&
		QFileInfo(path).canonicalFilePath() == QDir(id.parent).filePath(id.name);
}

/* Follows the link chain by hand: Loop on a repeat or too many hops,
 * Missing at a dangling end, else Ok with the final item. */
AliasState chase(const QString &aliasPath, QString *final) {
	QSet<QString> seen;
	QString current = aliasPath;
	for (int hop = 0; hop < kMaxHops; hop++) {
		const QFileInfo info(current);
		if (!info.isSymLink()) {
			*final = current;
			return info.exists() ? AliasState::Ok : AliasState::Missing;
		}
		if (seen.contains(current)) {
			return AliasState::Loop;
		}
		seen << current;
		QString next = info.symLinkTarget();
		if (next.isEmpty()) {
			return AliasState::Missing;
		}
		current = next;
	}
	return AliasState::Loop;
}

/* Bounded breadth-first look for the recorded inode: a few nearby folders,
 * same disk only, no symlinks followed, at most kMaxVisited entries. */
QString search(const Identity &id, const QString &aliasPath) {
	QStringList roots = { id.parent, QFileInfo(aliasPath).absolutePath(),
		QFileInfo(id.parent).absolutePath(),
		QStandardPaths::writableLocation(QStandardPaths::HomeLocation) + "/Desktop",
		QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/Trash/files" };
	QSet<QString> queued;
	int visited = 0;
	struct Level { QString dir; int depth; quint64 dev; };
	QList<Level> queue;
	for (const QString &r : roots) {
		struct stat st;
		if (!r.isEmpty() && !queued.contains(r) && statOf(r, &st, false) &&
				S_ISDIR(st.st_mode) && sameFilesystem(r, st, id)) {
			queued << r;
			queue.append({ r, 0, quint64(st.st_dev) });
		}
	}
	for (int i = 0; i < queue.size() && visited < kMaxVisited; i++) {
		const Level level = queue.at(i);
		QDirIterator entries(level.dir, QDir::AllEntries | QDir::NoDotAndDotDot |
			QDir::System | QDir::Hidden);
		while (entries.hasNext() && visited < kMaxVisited) {
			const QString path = entries.next();
			++visited;
			struct stat st;
			if (!statOf(path, &st, false)) {
				continue;
			}
			if (quint64(st.st_dev) == level.dev && quint64(st.st_ino) == id.ino && sameBirth(path, id, false)) {
				return path;
			}
			if (S_ISDIR(st.st_mode) && quint64(st.st_dev) == level.dev && level.depth < kMaxDepth &&
					QFileInfo(path).fileName() != ".alias" && !queued.contains(path)) {
				queued << path;
				queue.append({ path, level.depth + 1, level.dev });
			}
		}
	}
	return {};
}

bool repoint(const QString &aliasPath, const QString &target) {
	const QFileInfo info(aliasPath);
	const QString temp = info.absolutePath() + "/." + info.fileName() + ".new" +
		QString::number(getpid());
	QFile::remove(temp);
	if (symlink(QFile::encodeName(target).constData(), QFile::encodeName(temp).constData()) != 0) {
		return false;
	}
	if (rename(QFile::encodeName(temp).constData(), QFile::encodeName(aliasPath).constData()) != 0) {
		QFile::remove(temp);
		return false;
	}
	return true;
}

} // namespace

QString aliasCreate(const QString &target, const QString &destDir, const QString &name,
		const QString &suffix, AliasCreateProblem *problem) {
	if (problem) {
		*problem = AliasCreateProblem::None;
	}
	const QFileInfo original(target);
	if (!original.exists() || name.isEmpty() || name.contains('/') || name == "." || name == ".." ||
			!QFileInfo(destDir).isDir()) {
		if (problem) {
			*problem = AliasCreateProblem::Unavailable;
		}
		return {};
	}
	QDir destination(destDir);
	QString candidate = name + suffix;
	for (int i = 2; QFileInfo(destination.filePath(candidate)).exists() ||
			QFileInfo(destination.filePath(candidate)).isSymLink(); i++) {
		candidate = name + suffix + " " + QString::number(i);
	}
	if (!QFile::link(original.absoluteFilePath(), destination.filePath(candidate))) {
		if (problem) {
			*problem = AliasCreateProblem::LinkFailed;
		}
		return {};
	}
	if (!aliasRecord(destination.filePath(candidate), original.absoluteFilePath())) {
		QFile::remove(destination.filePath(candidate));
		if (problem) {
			*problem = AliasCreateProblem::RecordFailed;
		}
		return {};
	}
	return candidate;
}

bool aliasRecord(const QString &aliasPath, const QString &target) {
	const Identity id = identityOf(target);
	return id.valid && writeRecord(aliasPath, id);
}

QString aliasVirtualLinkTarget(const QString &vfsPath) {
	if (vfsPath.isEmpty()) {
		return {};
	}
	return QString::fromLatin1(VFS_LINK_PREFIX) + vfsPath;
}

bool aliasVirtualTarget(const QString &aliasPath, QString *target) {
	QByteArray buffer(4096, '\0');
	const ssize_t length = readlink(QFile::encodeName(aliasPath).constData(),
		buffer.data(), buffer.size() - 1);
	if (length <= 0) {
		return false;
	}
	buffer.resize(static_cast<int>(length));
	const QByteArray prefix(VFS_LINK_PREFIX);
	if (!buffer.startsWith(prefix)) {
		return false;
	}
	if (target) {
		*target = QString::fromUtf8(buffer.mid(prefix.size()));
	}
	return true;
}

AliasResolution aliasResolve(const QString &aliasPath, bool reconnect) {
	AliasResolution out;
	if (!QFileInfo(aliasPath).isSymLink()) {
		return out;
	}
	/* A virtual alias names a node rather than a file. There is no
	 * identity to search for; the caller checks the node when it opens. */
	QString virtualTarget;
	if (aliasVirtualTarget(aliasPath, &virtualTarget)) {
		out.state = AliasState::Ok;
		out.target = virtualTarget;
		return out;
	}
	QString final;
	const AliasState chained = chase(aliasPath, &final);
	if (chained == AliasState::Loop) {
		out.state = AliasState::Loop;
		return out;
	}
	const Identity id = readRecord(aliasPath);
	if (chained == AliasState::Ok) {
		if (!id.valid) {
			/* A plain symbolic link: adopt it so it can reconnect later. */
			if (!aliasRecord(aliasPath, final)) {
				out.error = tr9("The alias identity record could not be saved.");
			}
		} else if (!sameIdentity(final, id)) {
			/* As Mac OS 9 did: the original by its identity first, if it
			 * has moved; else a file at its path now, which is the same
			 * document or program replaced (a save, an upgrade). A folder
			 * isn't replaced like that, so a new one there is asked about. */
			const QString moved = reconnect ? search(id, aliasPath) : QString();
			if (!moved.isEmpty()) {
				if (!aliasRecord(aliasPath, moved)) {
					out.state = AliasState::Missing;
					out.error = tr9("The original was found, but its alias identity record could not be updated.");
					return out;
				}
				if (!repoint(aliasPath, moved)) {
					out.state = AliasState::Missing;
					out.error = tr9("The original was found, but the alias link could not be repaired.");
					return out;
				}
				out.state = AliasState::Reconnected;
				out.target = moved;
				return out;
			}
			if (QFileInfo(final).canonicalFilePath() == QDir(id.parent).filePath(id.name) &&
					!id.filesystem.isEmpty() && filesystemOf(final) == id.filesystem && !QFileInfo(final).isDir()) {
				if (!aliasRecord(aliasPath, final)) {
					out.error = tr9("The alias identity record could not be saved.");
				}
				out.state = AliasState::Ok;
				out.target = final;
				return out;
			}
			out.state = AliasState::Changed;
			out.target = final;
			return out;
		} else if (id.filesystem.isEmpty()) {
			if (!aliasRecord(aliasPath, final)) {
				out.error = tr9("The alias identity record could not be saved.");
			}
		}
		out.state = AliasState::Ok;
		out.target = final;
		return out;
	}
	out.state = AliasState::Missing;
	if (id.valid && reconnect) {
		const QString found = search(id, aliasPath);
		if (!found.isEmpty()) {
			if (!aliasRecord(aliasPath, found)) {
				out.error = tr9("The original was found, but its alias identity record could not be updated.");
			} else if (!repoint(aliasPath, found)) {
				out.error = tr9("The original was found, but the alias link could not be repaired.");
			} else {
				out.state = AliasState::Reconnected;
				out.target = found;
			}
		}
	}
	return out;
}

bool aliasReconnect(const QString &aliasPath, const QString &newTarget, QString *error) {
	auto fail = [&](const QString &why) {
		if (error) {
			*error = why;
		}
		return false;
	};
	const QFileInfo target(newTarget);
	if (!QFileInfo(aliasPath).isSymLink()) {
		return fail(tr9("This is not an alias."));
	}
	if (!target.exists()) {
		return fail(tr9("The chosen item does not exist."));
	}
	const QString absolute = target.absoluteFilePath();
	QString final;
	if (absolute == QFileInfo(aliasPath).absoluteFilePath() ||
			(target.isSymLink() && chase(absolute, &final) != AliasState::Ok) ||
			(target.isSymLink() && final == QFileInfo(aliasPath).absoluteFilePath())) {
		return fail(tr9("An alias cannot point to itself."));
	}
	const QString oldTarget = QFileInfo(aliasPath).symLinkTarget();
	if (!repoint(aliasPath, absolute)) {
		return fail(tr9("The alias could not be updated. Check folder permissions."));
	}
	if (!aliasRecord(aliasPath, absolute)) {
		repoint(aliasPath, oldTarget);
		return fail(tr9("The alias record could not be saved. The previous target was restored."));
	}
	return true;
}

bool aliasMoveRecord(const QString &from, const QString &to, bool copy) {
	const QString src = recordPath(from);
	if (!QFileInfo(src).isFile()) {
		return true;
	}
	const QString dest = recordPath(to);
	if (src == dest) {
		return true;
	}
	if (!QDir().mkpath(QFileInfo(dest).absolutePath())) {
		return false;
	}
	QFile input(src);
	if (!input.open(QIODevice::ReadOnly) || input.size() > 8192) {
		return false;
	}
	const QByteArray contents = input.readAll();
	if (input.error() != QFileDevice::NoError) {
		return false;
	}
	QSaveFile output(dest);
	if (!output.open(QIODevice::WriteOnly) || output.write(contents) != contents.size() ||
			!output.commit()) {
		return false;
	}
	return copy || QFile::remove(src);
}

bool aliasRemoveRecord(const QString &aliasPath) {
	const QString path = recordPath(aliasPath);
	return !QFileInfo::exists(path) || QFile::remove(path);
}

QString aliasProblemText(AliasState state) {
	switch (state) {
	case AliasState::Loop:
		return tr9("The alias points to itself through a chain of aliases.");
	case AliasState::Changed:
		return tr9("The original has been replaced by a different item.");
	case AliasState::Missing:
		return tr9("The original could not be found. It may have been deleted or its disk disconnected.");
	default:
		return {};
	}
}
