#pragma once

/*
 * What Software Update needs to know, kept apart from its window so it
 * can be tested: ZacOS 9's newest release on GitHub, the Debian updates
 * apt would install, and Debian version order.
 */

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <vector>

/* The GitHub repository releases come from ("owner/name");
 * ZACOS9_UPDATE_REPO overrides it, for tests and forks. */
QString updateRepo();
/* https://api.github.com/repos/<repo>/releases/latest; ZACOS9_UPDATE_URL
 * overrides the whole URL (tests serve a file). */
QString updateReleaseUrl();

struct ReleasePackage {
	QString name;   /* zacos9_0.2.0_amd64.deb */
	QString url;
	QString sha256; /* the asset's digest from GitHub, hex; empty if none given */
};

struct Release {
	QString version;   /* the tag without a leading "v": "0.1.0" */
	QString name;      /* the release's title, or the tag */
	QString notes;     /* its description (Markdown, as written) */
	/* The release's packages for this machine's architecture: zacos9
	 * first, then zacos9-session and zacos9-greeter when the release has
	 * them (1.18.28 and later; older releases have only zacos9). */
	std::vector<ReleasePackage> packages;
	bool valid = false;
};

/* A "releases/latest" reply. `arch` is dpkg's ("amd64"). Not valid if
 * the JSON is wrong, or there is no zacos9_*_<arch>.deb among its assets. */
Release parseRelease(const QByteArray &json, const QString &arch);

struct DebianUpdate {
	QString package, from, to;
};

/* A ZacOS Extra installed on this computer, from dpkg's record. */
struct InstalledExtra {
	QString package; /* zacos9-extra-steam */
	QString extra;   /* steam */
	QString version; /* what dpkg says is installed */
};

/* `apt-get -s upgrade` output: its "Inst" lines (new packages it would
 * add have no "from"). */
std::vector<DebianUpdate> parseAptSimulation(const QString &out);

/* What the Debian half of a check says beside its updates: empty if
 * both `apt-get update` (refreshCode) and the simulation (simulateCode,
 * failing with `error` from apt) worked; otherwise why "no updates"
 * can't be believed. -1 is "didn't start" or "was killed". */
QString debianCheckProblem(int refreshCode, int simulateCode, const QString &error);

/* `dpkg-query -W -f='${Package}\t${Status}\t${Version}\n'` output: the
 * ZacOS extras that are installed, not those removed with config files
 * left, with their versions. */
std::vector<InstalledExtra> parseInstalledExtras(const QString &dpkgQuery);
/* The same, asked of dpkg. */
std::vector<InstalledExtra> installedExtras();

/* Debian version order, by dpkg itself: true if a is newer than b. */
bool versionNewer(const QString &a, const QString &b);
/* The installed version of a package, or empty. */
QString installedVersion(const QString &package);
/* dpkg's architecture name ("amd64"). */
QString debArchitecture();

/* Post-restart What's New: shown once per version, from
 * <notes dir>/<installed version>.txt. ZACOS9_WHATSNEW_DIR overrides the
 * notes directory, for tests. */
QString whatsnewNotesDir();
QString whatsnewNotesFile(const QString &version);
QString whatsnewSeenFile();
/* True when `installed` is newer than `seen` (empty `seen` counts as
 * older; empty `installed` never shows). */
bool whatsnewShouldShow(const QString &installed, const QString &seen);

/* Whether this is a ZacOS 9 session. The autostart entries and the daily
 * check's user timer are installed for every desktop, and some sessions
 * ignore OnlyShowIn; the LXQt or IceWM login must not get ZacOS's What's
 * New window or its Software Update window. */
bool zacosSessionAllowed(const QByteArray &desktop);
