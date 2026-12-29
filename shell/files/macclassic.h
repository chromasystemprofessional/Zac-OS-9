#pragma once

#include <QString>
#include <QStringList>
#include <vector>

/*
 * Mac Classic Apps: 68K classic Mac applications installed into
 * ~/Classic/Applications and shown as launchers in Applications.
 * A small desktop entry per application runs it through Executor 2000;
 * the entries are macclassic-*.desktop in XDG_DATA_HOME/applications and
 * carry the X-ZacOS9-MacClassicApp category.
 */

struct MacClassicApp {
	QString name;
	QString path;
};

/* ~/Classic, or $ZACOS9_EXECUTOR_DIR / $ZACOS9_CLASSIC_DIR. */
QString macClassicRoot();
/* Where installed classic 68K apps live: <root>/Applications. */
QString macClassicAppsDirectory();
/* Where the generated desktop entries live. */
QString macClassicEntriesDirectory();

/* 68K APPL applications (CODE resource 0) under <root>/Applications. */
std::vector<MacClassicApp> macClassicApps();
/* Whether a classic application's name marks it as an installer ("Install",
 * "Installer" or "Setup"). */
bool looksLikeMacInstaller(const QString &path);

/* Rebuild the desktop entries for the applications currently in
 * ~/Classic/Applications, removing entries for apps that are gone.
 * True if any entry was added, changed or removed. */
bool syncMacClassicApps();

/* Stage a 68K installer so its host volume root is a temporary Macintosh
 * volume holding the installer and an empty Applications folder. Returns
 * false with a reason when the file isn't a 68K classic application. */
bool prepareMacInstallStaging(const QString &installer, QString *staging, QString *error);

/* Move the 68K applications the installer put in the staging volume into
 * ~/Classic/Applications, register them, and remove the staging volume.
 * Returns the application names that were installed (empty when none). */
QStringList collectMacInstalledApps(const QString &staging, const QString &installerName,
	QString *error);

/* For a file inside a read-only Mac disk image mounted by zacos9-mac-mount:
 * the backing HFS/HFS+ image and the slash-separated path inside it. */
bool macVolumeImageForPath(const QString &path, QString *image, QString *entry);

/* For the mount point itself of a read-only Mac disk image mounted by
 * zacos9-mac-mount: the backing HFS/HFS+ image and the volume's label. */
bool macVolumeImageForMount(const QString &mountPath, QString *image,
	QString *label = nullptr);

/* Install the classic applications found on a Mac disk image: 68K
 * applications move into Classic/Applications (returned by name in
 * `installed`); installers and PowerPC apps are placed for the Mac Classic
 * App Installer and their paths returned in `handoff`. */
bool installMacVolumeApplications(const QString &image, const QString &volumeLabel,
	QStringList *installed, QStringList *handoff, QString *error = nullptr);

/* Extract one entry from a Mac disk image into destination, keeping its
 * .finf Finder info and .rsrc resource fork beside it. Used for files the
 * kernel's HFS mount exposes without a resource fork. */
bool extractMacVolumeEntry(const QString &image, const QString &entry,
	const QString &destination, QString *error = nullptr,
	bool includeSiblings = false, bool volumeSupport = false);

/* Move a classic app extracted to a staging directory into Mac Classic
 * Apps (~/Classic/Applications for 68K apps) or ~/Classic for installers
 * and PowerPC apps, moving its .finf/.rsrc sidecars too. Returns the final
 * path, or empty on failure. */
QString placeExtractedClassicApp(const QString &extracted, bool asInstaller,
	QString *error = nullptr);
