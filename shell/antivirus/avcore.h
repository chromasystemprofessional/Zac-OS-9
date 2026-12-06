#pragma once

/*
 * The virus check's parts that don't draw anything (zacos9-antivirus):
 * ClamAV's state, reading clamscan's report, and the quarantine. ClamAV
 * itself is installed from the Security control panel the first time the
 * check is turned on (zacos9-av-helper); nothing here needs root.
 */

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

/* desktop.conf av-download-scan=on: the Security panel's checkbox. */
bool avDownloadScanOn();
void avSetDownloadScan(bool on);

/* clamscan is installed. */
bool avInstalled();
/* The virus definitions (main and daily) are on the disk; clamscan
 * refuses to start without them, as it does while freshclam fetches the
 * first ones after installing. ZACOS9_CLAMAV_DB overrides the folder. */
bool avDefinitionsReady();
/* When the newest definition file changed; invalid without any. */
QDateTime avDefinitionsDate();

/* The person's Downloads folder (xdg-user-dirs: "ダウンロード" in Japanese). */
QString avDownloadsFolder();

/* A file a browser is still writing: Firefox's .part, Chromium's
 * .crdownload and the like are scanned once renamed to their real name. */
bool avStillDownloading(const QString &fileName);

/* One line of clamscan --stdout --no-summary: "PATH: OK", "PATH: NAME FOUND",
 * "PATH: Empty file" and so on. */
struct AvLine {
	enum Kind { Other, Clean, Found } kind = Other;
	QString path;
	QString virus; /* with Found */
};
AvLine avParseLine(const QString &line);

/* The quarantine: ~/.local/share/zacos9/Quarantine (ZACOS9_QUARANTINE
 * overrides it), readable only by its owner. Each file is moved in as
 * ID.data, unreadable, beside ID.json saying where it came from. */
struct AvQuarantined {
	QString id;
	QString original; /* the full path it had */
	QString virus;
	QDateTime when;
	qint64 size = 0;
};
QString avQuarantineFolder();
/* Moves the file in; false (and why) if it couldn't. */
bool avQuarantine(const QString &path, const QString &virus, QString *error);
QList<AvQuarantined> avQuarantined();
/* Puts it back where it was, under a new name if that one is taken;
 * where it went in *restoredTo. */
bool avRestore(const QString &id, QString *restoredTo, QString *error);
bool avDelete(const QString &id);
