#include "avcore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <cstring>

#include "settings.h"
#include "tr.h"

bool avDownloadScanOn() {
	char v[8];
	return pl_setting("av-download-scan", v, sizeof(v)) && strcmp(v, "on") == 0;
}

void avSetDownloadScan(bool on) {
	pl_setting_set("av-download-scan", on ? "on" : "off");
}

bool avInstalled() {
	return !QStandardPaths::findExecutable("clamscan").isEmpty();
}

static QString definitionsFolder() {
	const QByteArray env = qgetenv("ZACOS9_CLAMAV_DB");
	return env.isEmpty() ? QStringLiteral("/var/lib/clamav") : QString::fromLocal8Bit(env);
}

/* main and daily, each as .cvd (as downloaded) or .cld (updated in place). */
static bool hasDatabase(const QDir &dir, const char *name) {
	return dir.exists(QString("%1.cvd").arg(name)) || dir.exists(QString("%1.cld").arg(name));
}

bool avDefinitionsReady() {
	const QDir dir(definitionsFolder());
	return hasDatabase(dir, "main") && hasDatabase(dir, "daily");
}

QDateTime avDefinitionsDate() {
	QDateTime newest;
	const QDir dir(definitionsFolder());
	for (const QFileInfo &f : dir.entryInfoList({ "*.cvd", "*.cld" }, QDir::Files)) {
		if (!newest.isValid() || f.lastModified() > newest) {
			newest = f.lastModified();
		}
	}
	return newest;
}

QString avDownloadsFolder() {
	return QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
}

bool avStillDownloading(const QString &fileName) {
	static const char *const partial[] = { ".part", ".crdownload", ".download", ".partial", ".tmp",
		".opdownload", ".!ut", ".aria2" };
	const QString lower = fileName.toLower();
	for (const char *suffix : partial) {
		if (lower.endsWith(QLatin1String(suffix))) {
			return true;
		}
	}
	/* Hidden and editor scratch files, and our own quarantine. */
	return fileName.startsWith('.') || fileName.endsWith('~');
}

AvLine avParseLine(const QString &line) {
	AvLine l;
	/* The path can itself hold ": ", so the verdict is after the last. */
	const int colon = line.lastIndexOf(QLatin1String(": "));
	if (colon <= 0) {
		return l;
	}
	l.path = line.left(colon);
	const QString verdict = line.mid(colon + 2).trimmed();
	if (verdict == QLatin1String("OK")) {
		l.kind = AvLine::Clean;
	} else if (verdict.endsWith(QLatin1String(" FOUND"))) {
		l.kind = AvLine::Found;
		l.virus = verdict.left(verdict.size() - 6).trimmed();
	}
	return l;
}

QString avQuarantineFolder() {
	const QByteArray env = qgetenv("ZACOS9_QUARANTINE");
	if (!env.isEmpty()) {
		return QString::fromLocal8Bit(env);
	}
	return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/zacos9/Quarantine";
}

static bool makeQuarantine(QString *error) {
	const QString dir = avQuarantineFolder();
	if (!QDir().mkpath(dir)) {
		*error = tr9("The quarantine folder couldn’t be made.");
		return false;
	}
	QFile::setPermissions(dir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
	return true;
}

bool avQuarantine(const QString &path, const QString &virus, QString *error) {
	QString ignored;
	error = error ? error : &ignored;
	const QFileInfo info(path);
	if (!info.isFile() || info.isSymLink()) {
		*error = tr9("“%1” is no longer there.").arg(info.fileName());
		return false;
	}
	if (!makeQuarantine(error)) {
		return false;
	}
	const QString id = QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss-") +
		QString::number(QRandomGenerator::global()->bounded(100000, 999999));
	const QString base = avQuarantineFolder() + "/" + id;
	QJsonObject o;
	o["original"] = info.absoluteFilePath();
	o["virus"] = virus;
	o["when"] = QDateTime::currentDateTime().toString(Qt::ISODate);
	o["size"] = info.size();
	QFile json(base + ".json");
	if (!json.open(QIODevice::WriteOnly) || json.write(QJsonDocument(o).toJson()) < 0) {
		*error = tr9("The quarantine folder couldn’t be written to.");
		return false;
	}
	json.close();
	/* rename() first (the same disk: nothing is copied); otherwise a copy,
	 * removed from where it was only once the copy is whole. */
	if (!QFile::rename(path, base + ".data")) {
		if (!QFile::copy(path, base + ".data") || !QFile::remove(path)) {
			QFile::remove(base + ".data");
			QFile::remove(base + ".json");
			*error = tr9("“%1” couldn’t be moved into the quarantine.").arg(info.fileName());
			return false;
		}
	}
	/* Nothing may open or run it there; restoring gives the owner back. */
	QFile::setPermissions(base + ".data", QFileDevice::Permissions());
	return true;
}

QList<AvQuarantined> avQuarantined() {
	QList<AvQuarantined> items;
	const QDir dir(avQuarantineFolder());
	for (const QFileInfo &f : dir.entryInfoList({ "*.json" }, QDir::Files, QDir::Name)) {
		QFile file(f.absoluteFilePath());
		if (!file.open(QIODevice::ReadOnly)) {
			continue;
		}
		const QJsonObject o = QJsonDocument::fromJson(file.readAll()).object();
		const QString id = f.completeBaseName();
		if (o.isEmpty() || !dir.exists(id + ".data")) {
			continue;
		}
		AvQuarantined q;
		q.id = id;
		q.original = o["original"].toString();
		q.virus = o["virus"].toString();
		q.when = QDateTime::fromString(o["when"].toString(), Qt::ISODate);
		q.size = static_cast<qint64>(o["size"].toDouble());
		items.prepend(q); /* newest first */
	}
	return items;
}

static bool validId(const QString &id) {
	return !id.isEmpty() && !id.contains('/') && !id.startsWith('.');
}

bool avRestore(const QString &id, QString *restoredTo, QString *error) {
	QString ignored;
	error = error ? error : &ignored;
	if (!validId(id)) {
		*error = tr9("That file isn’t in the quarantine.");
		return false;
	}
	const QString base = avQuarantineFolder() + "/" + id;
	QFile json(base + ".json");
	if (!json.open(QIODevice::ReadOnly) || !QFile::exists(base + ".data")) {
		*error = tr9("That file isn’t in the quarantine.");
		return false;
	}
	const QString original = QJsonDocument::fromJson(json.readAll()).object()["original"].toString();
	json.close();
	const QFileInfo was(original);
	QDir().mkpath(was.absolutePath());
	QString target = original;
	for (int n = 2; QFileInfo::exists(target); n++) {
		target = was.absolutePath() + "/" + was.completeBaseName() + QString(" %1").arg(n) +
			(was.suffix().isEmpty() ? QString() : "." + was.suffix());
	}
	QFile::setPermissions(base + ".data", QFile::ReadOwner | QFile::WriteOwner);
	if (!QFile::rename(base + ".data", target) &&
			!(QFile::copy(base + ".data", target) && QFile::remove(base + ".data"))) {
		QFile::setPermissions(base + ".data", QFileDevice::Permissions());
		*error = tr9("“%1” couldn’t be put back.").arg(was.fileName());
		return false;
	}
	QFile::remove(base + ".json");
	if (restoredTo) {
		*restoredTo = target;
	}
	return true;
}

bool avDelete(const QString &id) {
	if (!validId(id)) {
		return false;
	}
	const QString base = avQuarantineFolder() + "/" + id;
	QFile::setPermissions(base + ".data", QFile::ReadOwner | QFile::WriteOwner);
	const bool gone = QFile::remove(base + ".data") || !QFile::exists(base + ".data");
	return QFile::remove(base + ".json") && gone;
}
