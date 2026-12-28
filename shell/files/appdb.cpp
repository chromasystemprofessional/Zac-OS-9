/* Before anything of Qt's: Qt defines `signals` as a keyword macro, and
 * GIO's D-Bus headers have a struct field of that name. */
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>

#include "appdb.h"
#include "process.h"
#include "appfilter.h"
#include "electronlaunch.h"
#include "icons.h"
#include "macclassic.h"
#include "platinumshell.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDebug>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QPixmap>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <cstring>

namespace {

std::vector<AppEntry> g_apps;
bool g_loaded = false;
bool g_loading = false;
/* appList() was called while a load was running: rebuild whatever drew
 * from the previous list once the new one is complete. */
bool g_waiting = false;
std::vector<std::function<void()>> g_callbacks;

QString fromUtf8(const char *s) {
	return s ? QString::fromUtf8(s) : QString();
}

/* Finder names can't hold '/'; desktop entries occasionally do. */
QString finderName(const QString &name) {
	QString out = name;
	out.replace('/', '-');
	return out.trimmed();
}

void readActions(GDesktopAppInfo *desktop, AppEntry *entry) {
	const char *const *ids = g_desktop_app_info_list_actions(desktop);
	for (int i = 0; ids && ids[i]; i++) {
		char *name = g_desktop_app_info_get_action_name(desktop, ids[i]);
		entry->actions.push_back({ fromUtf8(ids[i]),
			finderName(name ? fromUtf8(name) : fromUtf8(ids[i])) });
		g_free(name);
	}
}

/* ---- icons --------------------------------------------------------------- */

/* QIcon::fromTheme resolves nothing until it is told where to look: the
 * platform theme plugin usually does that from the desktop's own
 * settings, but nothing here assumes one is running. "hicolor" is the
 * spec's always-present fallback theme, and almost every icon not in a
 * desktop's own theme is installed there directly. */
void ensureIconTheme() {
	QStringList search = QIcon::themeSearchPaths();
	for (const QString &base :
			QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
		const QString icons = base + "/icons";
		if (QDir(icons).exists() && !search.contains(icons)) {
			search << icons;
		}
	}
	QIcon::setThemeSearchPaths(search);
	if (QIcon::themeName().isEmpty()) {
		QIcon::setThemeName("hicolor");
	}
}

/* `size` pixels of straight-alpha ARGB from `pixmap`, scaled if it came
 * back a different size (an SVG rasterized at a nearby size, say). */
std::vector<uint32_t> toArgb(const QPixmap &pixmap, int size) {
	if (pixmap.isNull()) {
		return {};
	}
	QImage img = pixmap.toImage().convertToFormat(QImage::Format_ARGB32);
	if (img.width() != size || img.height() != size) {
		img = img.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	}
	std::vector<uint32_t> out(static_cast<size_t>(size) * size);
	for (int y = 0; y < size; y++) {
		memcpy(out.data() + static_cast<size_t>(y) * size, img.constScanLine(y),
			static_cast<size_t>(size) * sizeof(uint32_t));
	}
	return out;
}

/* Candidate icon names in GIO's own preference order (the application's
 * icon, then its symbolic fallback), tried against the icon theme until
 * one resolves. Nothing is guessed beyond what the desktop entry named. */
void resolveIcon(GAppInfo *info, AppEntry *entry) {
	/* QPixmap needs a QPA platform (even the offscreen one): skip rather
	 * than risk the abort a headless QCoreApplication-only process
	 * would get from allocating one. Real Finder processes are always a
	 * QApplication, so this only affects a tool with no GUI at all. */
	if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
		return;
	}
	GIcon *icon = g_app_info_get_icon(info);
	if (!icon) {
		return;
	}
	/* Icon= a file path (AppImages and unpacked programs the App
	 * Installer set up, for one): load the file itself. */
	if (G_IS_FILE_ICON(icon)) {
		char *path = g_file_get_path(g_file_icon_get_file(G_FILE_ICON(icon)));
		const QIcon qicon(fromUtf8(path));
		g_free(path);
		if (!qicon.isNull()) {
			entry->icon32 = toArgb(qicon.pixmap(32, 32), 32);
			entry->icon16 = toArgb(qicon.pixmap(16, 16), 16);
		}
		return;
	}
	QStringList names;
	if (G_IS_THEMED_ICON(icon)) {
		const char *const *themed = g_themed_icon_get_names(G_THEMED_ICON(icon));
		for (int i = 0; themed && themed[i]; i++) {
			names << fromUtf8(themed[i]);
		}
	}
	for (const QString &name : names) {
		QIcon qicon = QIcon::fromTheme(name);
		if (qicon.isNull()) {
			continue;
		}
		entry->icon32 = toArgb(qicon.pixmap(32, 32), 32);
		entry->icon16 = toArgb(qicon.pixmap(16, 16), 16);
		if (!entry->icon32.empty()) {
			return;
		}
	}
}

/* ZacOS 9's own programs name no Icon=: theirs is in the built-in set,
 * the same art the Zac menu and Control Panels draw. Only a themed icon
 * already found takes precedence. */
void resolveBuiltinIcon(AppEntry *entry) {
	if (!entry->icon32.empty()) {
		return;
	}
	const pl_icon_kind kind = pl_icon_for_program(entry->id.toUtf8().constData());
	if (kind == PL_ICON_APPLICATION) {
		return;
	}
	const uint32_t *large = pl_icon(kind, PL_ICON_LARGE);
	const uint32_t *small = pl_icon(kind, PL_ICON_SMALL);
	if (!large || !small) {
		return;
	}
	entry->icon32.assign(large, large + PL_ICON_LARGE * PL_ICON_LARGE);
	entry->icon16.assign(small, small + PL_ICON_SMALL * PL_ICON_SMALL);
}

/* ---- where an application came from --------------------------------- */

/* Cache package ownership until dpkg's database changes. */
struct PackageInfo {
	QString name, version, source;
};

/* The source package a binary package was built from. dpkg leaves Source=
 * empty for a native package, whose source is the binary itself; a
 * versioned Source= ("libreoffice (4:25.2.3-2)") names the source only. */
QString sourcePackage(const QString &source, const QString &package) {
	QString name = source.trimmed();
	const int version = name.indexOf(QLatin1String(" ("));
	if (version > 0) {
		name.truncate(version);
	}
	return name.isEmpty() ? package.section(':', 0, 0) : name;
}

QHash<QString, PackageInfo> &packageCache() {
	static QHash<QString, PackageInfo> cache;
	return cache;
}

/* dpkg's file database names canonical paths (a merged /usr has
 * /usr/bin/x, not the /bin/x an Exec= line usually writes), so both what
 * is asked and what is answered are keyed the same way. */
QString packagePathKey(const QString &path) {
	const QFileInfo info(path);
	const QString canonical = info.canonicalFilePath();
	return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

/* The program a desktop entry's Exec= starts, for the package lookup
 * that catches a hand-written entry no package owns: the path itself,
 * or the program found on $PATH, made canonical like dpkg's own. */
QString applicationExecutable(GAppInfo *info) {
	const char *executable = g_app_info_get_executable(info);
	if (!executable) {
		return {};
	}
	QString exePath = fromUtf8(executable);
	if (!exePath.startsWith('/')) {
		exePath = QStandardPaths::findExecutable(exePath);
	}
	if (exePath.isEmpty()) {
		return {};
	}
	return packagePathKey(exePath);
}

/* One dpkg-query for every path, not one process per application: the
 * Finder used to start dpkg -S for each desktop entry and each of their
 * Exec= programs, which on a slow disk put the first folder behind
 * minutes of process starts. False only when dpkg didn't answer; a path
 * no package owns is an answer (exit status 1), not a failure. */
bool queryPackageOwners(const QStringList &paths, QHash<QString, PackageInfo> *found) {
	bool answered = true;
	/* Keep well under ARG_MAX even for an unusually large application
	 * list; a normal desktop asks in one go. */
	for (int from = 0; from < paths.size(); from += 200) {
		QProcess query;
		query.start("dpkg-query", QStringList{ "-S" } +
			paths.mid(from, 200));
		if (!waitForProcess(&query, 15000)) {
			qWarning() << "Package query timed out for" << paths.size() << "paths";
			answered = false;
			continue;
		}
		if (query.error() == QProcess::FailedToStart ||
				query.exitStatus() != QProcess::NormalExit) {
			qWarning() << "Package query failed:" << query.errorString();
			answered = false;
			continue;
		}
		if (query.exitCode() != 0 && query.exitCode() != 1) {
			qWarning().noquote() << "Could not query application package ownership:"
				<< query.readAllStandardError();
			answered = false;
			continue;
		}
		for (const QString &line : QString::fromUtf8(query.readAllStandardOutput()).split('\n')) {
			const int colon = line.indexOf(": ");
			if (colon <= 0) {
				continue;
			}
			/* "pkg1, pkg2: /path": the first packager is the one Get Info
			 * names. A package name can carry :architecture; keep it, as
			 * the automatic-install marks do. */
			const QString owner = line.left(colon).section(',', 0, 0).trimmed();
			const QString key = packagePathKey(line.mid(colon + 2));
			if (!owner.isEmpty() && !key.isEmpty()) {
				(*found)[key].name = owner;
			}
		}
	}
	return answered;
}

/* The installed versions and source packages, one query for every package
 * the batch found. */
void queryPackageVersions(const QSet<QString> &names) {
	if (names.isEmpty()) {
		return;
	}
	QStringList packages;
	for (const QString &name : names) {
		packages << name;
	}
	QProcess query;
	query.start("dpkg-query", QStringList{ "-W",
		"-f=${Package}\t${Version}\t${Source}\n" } + packages);
	if (!waitForProcess(&query, 15000)) {
		qWarning() << "Package version query timed out";
		return;
	}
	if (query.error() == QProcess::FailedToStart ||
			query.exitStatus() != QProcess::NormalExit) {
		qWarning() << "Package version query failed:" << query.errorString();
		return;
	}
	struct PackageDetail {
		QString version, source;
	};
	QHash<QString, PackageDetail> details;
	for (const QString &line : QString::fromUtf8(query.readAllStandardOutput()).split('\n')) {
		const QStringList fields = line.split('\t');
		if (fields.isEmpty() || fields.first().isEmpty()) {
			continue;
		}
		PackageDetail detail;
		if (fields.size() > 1) {
			detail.version = fields[1].trimmed();
		}
		detail.source = sourcePackage(fields.size() > 2 ? fields[2] : QString(),
			fields.first());
		details.insert(fields.first().trimmed(), detail);
	}
	if (details.isEmpty()) {
		return;
	}
	auto &cache = packageCache();
	for (auto it = cache.begin(); it != cache.end(); ++it) {
		/* -S may name pkg:arch; dpkg-query -W answers to pkg. */
		const QString bare = it->name.section(':', 0, 0);
		const auto detail = details.constFind(bare);
		if (detail != details.constEnd()) {
			it->version = detail->version;
			it->source = detail->source;
		}
	}
}

/* Ask dpkg once about every path not answered before. */
void ensurePackages(const QStringList &paths) {
	auto &cache = packageCache();
	QStringList missing;
	QSet<QString> seen;
	for (const QString &path : paths) {
		const QString key = packagePathKey(path);
		if (key.isEmpty() || seen.contains(key) || cache.contains(key)) {
			continue;
		}
		seen.insert(key);
		missing << key;
	}
	if (!missing.isEmpty()) {
		QHash<QString, PackageInfo> found;
		if (!queryPackageOwners(missing, &found)) {
			return; /* no answer: don't remember "no package" */
		}
		for (auto it = found.begin(); it != found.end(); ++it) {
			cache.insert(it.key(), it.value());
		}
		/* Any path still unanswered belongs to no package; remember that
		 * so a later refresh doesn't ask dpkg about it again. */
		for (const QString &key : missing) {
			if (!cache.contains(key)) {
				cache.insert(key, PackageInfo());
			}
		}
	}
	/* Details a timed-out query left empty are tried again; with nothing
	 * to do this is one empty call. */
	QSet<QString> names;
	for (auto it = cache.begin(); it != cache.end(); ++it) {
		if (!it->name.isEmpty() && (it->version.isEmpty() || it->source.isEmpty())) {
			names.insert(it->name.section(':', 0, 0));
		}
	}
	queryPackageVersions(names);
}

PackageInfo packageForPath(const QString &path) {
	const auto &cache = packageCache();
	const auto it = cache.constFind(packagePathKey(path));
	return it == cache.constEnd() ? PackageInfo() : it.value();
}

QString aptStatePath() {
	const QByteArray path = qgetenv("ZACOS9_APT_STATE");
	return path.isEmpty() ? QStringLiteral("/var/lib/apt/extended_states") : QString::fromUtf8(path);
}

QSet<QString> automaticPackages() {
	QSet<QString> packages;
	QFile file(aptStatePath());
	if (!file.open(QIODevice::ReadOnly)) {
		if (file.exists()) {
			qWarning().noquote() << "Could not read automatic package marks:" << file.errorString();
		}
		return packages;
	}
	QString package, architecture;
	bool automatic = false;
	const auto record = [&] {
		if (automatic && !package.isEmpty()) {
			packages.insert(package + ":" + architecture);
		}
		package.clear();
		architecture.clear();
		automatic = false;
	};
	while (!file.atEnd()) {
		const QString line = QString::fromUtf8(file.readLine()).trimmed();
		if (line.isEmpty()) {
			record();
		} else if (line.startsWith("Package: ")) {
			package = line.mid(9);
		} else if (line.startsWith("Architecture: ")) {
			architecture = line.mid(14);
		} else if (line == "Auto-Installed: 1") {
			automatic = true;
		}
	}
	record();
	return packages;
}

bool isAutomaticPackage(const PackageInfo &package, const QSet<QString> &automatic) {
	if (package.name.contains(':')) {
		return automatic.contains(package.name) || automatic.contains(package.name.section(':', 0, 0) + ":");
	}
	for (const QString &name : automatic) {
		if (name.startsWith(package.name + ":")) {
			return true;
		}
	}
	return false;
}

struct InstalledPackage {
	QString name, source;
};

/* Every installed binary package and its source package, in one query, kept
 * until dpkg's database changes. Only needed when an application's own
 * package is automatic: see manuallyInstalledSources(). */
const std::vector<InstalledPackage> &installedPackages() {
	static std::vector<InstalledPackage> packages;
	static qint64 statusTime = -1, statusSize = -1;
	const QFileInfo status(QStringLiteral("/var/lib/dpkg/status"));
	const qint64 time = status.lastModified().toMSecsSinceEpoch();
	if (time == statusTime && status.size() == statusSize) {
		return packages;
	}
	packages.clear();
	QProcess query;
	query.start("dpkg-query", QStringList{ "-W",
		"-f=${Package}\t${Source}\t${Status}\n" });
	if (!waitForProcess(&query, 15000)) {
		qWarning() << "Installed package query timed out";
		return packages;
	}
	if (query.error() == QProcess::FailedToStart ||
			query.exitStatus() != QProcess::NormalExit) {
		qWarning() << "Installed package query failed:" << query.errorString();
		return packages;
	}
	std::vector<InstalledPackage> found;
	for (const QString &line : QString::fromUtf8(query.readAllStandardOutput()).split('\n')) {
		const QStringList fields = line.split('\t');
		/* "hold ok installed" is installed too; "… config-files" is not. */
		if (fields.size() < 3 ||
				!fields[2].trimmed().endsWith(QLatin1String(" installed"))) {
			continue;
		}
		const QString name = fields[0].trimmed();
		if (name.isEmpty()) {
			continue;
		}
		found.push_back({ name, sourcePackage(fields[1], name) });
	}
	packages = std::move(found);
	statusTime = time;
	statusSize = status.size();
	return packages;
}

/* The source packages with a manually installed binary package. Installing a
 * metapackage or a transitional package marks only that package manual, while
 * the desktop entry lives in an automatic binary from the same source
 * ("libreoffice" leaves "libreoffice-common" automatic; "keepassxc" leaves
 * "keepassxc-full" automatic). The application is still one the user chose,
 * so its entries stay in Applications. */
QSet<QString> manuallyInstalledSources(const QSet<QString> &automatic) {
	QSet<QString> automaticNames;
	for (const QString &name : automatic) {
		automaticNames.insert(name.section(':', 0, 0));
	}
	QSet<QString> sources;
	for (const InstalledPackage &package : installedPackages()) {
		if (!automaticNames.contains(package.name.section(':', 0, 0))) {
			sources.insert(package.source);
		}
	}
	return sources;
}

/* The application's origin, for Get Info: never guessed, and never
 * attributed to a package that merely runs it. A Flatpak export's
 * "Exec=flatpak run ..." would otherwise be read as belonging to the
 * "flatpak" package itself, which is wrong, so that case is read from
 * the desktop entry's own X-Flatpak key instead of dpkg. */
void resolveOrigin(GDesktopAppInfo *desktop, AppEntry *entry) {
	char *flatpakId = g_desktop_app_info_get_string(G_DESKTOP_APP_INFO(desktop), "X-Flatpak");
	if (flatpakId) {
		entry->origin = "flatpak:" + fromUtf8(flatpakId);
		g_free(flatpakId);
		return;
	}
	const PackageInfo owner = packageForPath(entry->file);
	if (!owner.name.isEmpty()) {
		entry->origin = "dpkg:" + owner.name.section(':', 0, 0);
		entry->version = owner.version;
		return;
	}
	const QString exePath = applicationExecutable(G_APP_INFO(desktop));
	if (exePath.isEmpty()) {
		return;
	}
	/* "Exec=env ...", "Exec=systemctl start ...": a program that only
	 * starts the application, from a package (coreutils, systemd) that
	 * has nothing to do with it. Both the name Exec= gave (wine is a
	 * symlink to wine64) and the canonical one are checked. */
	static const QStringList launchers = { "env", "sh", "dash", "bash", "systemctl",
		"systemd-run", "gio", "xdg-open", "flatpak", "snap", "nice", "ionice", "taskset",
		"pkexec", "sudo", "python3", "perl", "java", "wine", "mono" };
	const char *named = g_app_info_get_executable(G_APP_INFO(desktop));
	if ((named && launchers.contains(QFileInfo(fromUtf8(named)).fileName())) ||
			launchers.contains(QFileInfo(exePath).fileName())) {
		return;
	}
	const PackageInfo pkg = packageForPath(exePath);
	if (!pkg.name.isEmpty()) {
		entry->origin = "dpkg:" + pkg.name.section(':', 0, 0);
		entry->version = pkg.version;
	}
}

/* The desktop entry specification's main application categories, other
 * than Utility. A program that names one of these is a development tool, a
 * game, an office application and so on, not a utility, however many
 * categories it lists: ChatGPT ships "Utility;Development;". Settings and
 * System describe the system tools that belong in Utilities, and additional
 * categories ("TextEditor", "FileTools", ...) say what kind of utility it
 * is, so neither counts. */
bool namesAnotherApplicationCategory(const QStringList &categories) {
	static const QStringList main = { "AudioVideo", "Development", "Education",
		"Game", "Graphics", "Network", "Office", "Science" };
	for (const QString &category : categories) {
		if (main.contains(category, Qt::CaseInsensitive)) {
			return true;
		}
	}
	return false;
}

/* Append " (stem)" to the names that more than one entry shares, so each
 * application folder has a name of its own. */
void disambiguate(std::vector<AppEntry> &apps) {
	QHash<QString, int> count;
	/* Only entries the Finder shows count: an app in Utilities does not
	 * share a folder with one in Applications, and a baseline or
	 * automatic entry is in neither. */
	const auto shown = [](const AppEntry &app) {
		return app.inUtilities || app.userInstalled;
	};
	const auto key = [](const AppEntry &app) {
		return (app.inUtilities ? "utilities:" : "applications:") + app.name.toCaseFolded();
	};
	for (const AppEntry &a : apps) {
		if (shown(a)) {
			count[key(a)]++;
		}
	}
	for (AppEntry &a : apps) {
		if (shown(a) && count.value(key(a)) > 1) {
			QString stem = a.id;
			if (stem.endsWith(".desktop")) {
				stem.chop(8);
			}
			a.folderName = finderName(a.name + " (" + stem + ")");
		} else {
			a.folderName = a.name;
		}
	}
}

/* The desktop entries the system came with, listed when the ISO is built
 * (iso/config/hooks/normal/9000-zacos9.hook.chroot) as
 * <data dir>/zacos9/base-applications. Applications holds only what was
 * installed since: from the Software window, apt, or a Windows installer
 * run through Wine. */
const QSet<QString> &baseApplications() {
	static QSet<QString> ids;
	static bool read = false;
	if (!read) {
		read = true;
		for (const QString &path : QStandardPaths::locateAll(
				QStandardPaths::GenericDataLocation, QStringLiteral("zacos9/base-applications"))) {
			QFile f(path);
			if (f.open(QIODevice::ReadOnly)) {
				for (const QByteArray &line : f.readAll().split('\n')) {
					if (!line.trimmed().isEmpty()) {
						ids.insert(QString::fromUtf8(line.trimmed()));
					}
				}
			}
		}
	}
	return ids;
}

void load() {
	if (g_loading) {
		return;
	}
	g_loading = true;
	g_waiting = false;
	/* Mac Classic Apps are discovered from ~/Classic/Applications; keep
	 * their launchers in step before building the application list. */
	syncMacClassicApps();
	static qint64 packageTime = -1, packageSize = -1;
	const QFileInfo status(QStringLiteral("/var/lib/dpkg/status"));
	const qint64 time = status.lastModified().toMSecsSinceEpoch();
	if (time != packageTime || status.size() != packageSize) {
		packageCache().clear();
		packageTime = time;
		packageSize = status.size();
	}
	const QSet<QString> automatic = automaticPackages();
	if (qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
		ensureIconTheme();
	}
	/* g_app_info_get_all() applies XDG data directory precedence and
	 * drops entries that are Hidden or whose TryExec is missing. */
	GList *all = g_app_info_get_all();
	/* One dpkg-query for all of them, before the list is built: asking
	 * per entry was minutes of process starts on a slow disk. The Exec=
	 * programs are only needed for entries no package owns, so they are
	 * asked about in a second, usually empty, batch. */
	QStringList packagePaths;
	for (GList *l = all; l; l = l->next) {
		auto *info = static_cast<GAppInfo *>(l->data);
		if (G_IS_DESKTOP_APP_INFO(info)) {
			packagePaths << fromUtf8(g_desktop_app_info_get_filename(
				G_DESKTOP_APP_INFO(info)));
		}
	}
	ensurePackages(packagePaths);
	QStringList fallbackPaths;
	for (GList *l = all; l; l = l->next) {
		auto *info = static_cast<GAppInfo *>(l->data);
		if (!G_IS_DESKTOP_APP_INFO(info)) {
			continue;
		}
		const QString file = fromUtf8(g_desktop_app_info_get_filename(
			G_DESKTOP_APP_INFO(info)));
		if (packageForPath(file).name.isEmpty()) {
			fallbackPaths << applicationExecutable(info);
		}
	}
	ensurePackages(fallbackPaths);

	std::vector<AppEntry> apps;
	/* Read only when an automatic package is met: most systems have at
	 * least one, but a Finder with none does no extra dpkg query. */
	QSet<QString> manualSources;
	bool manualSourcesRead = false;
	for (GList *l = all; l; l = l->next) {
		auto *info = static_cast<GAppInfo *>(l->data);
		/* NoDisplay, and OnlyShowIn/NotShowIn for this desktop. */
		if (!g_app_info_should_show(info)) {
			continue;
		}
		/* A Limited account sees only its programs. */
		if (G_IS_DESKTOP_APP_INFO(info) && !pl_app_allowed(G_DESKTOP_APP_INFO(info))) {
			continue;
		}
		const QString id = fromUtf8(g_app_info_get_id(info));
		const QString name = finderName(fromUtf8(g_app_info_get_name(info)));
		if (id.isEmpty() || name.isEmpty()) {
			continue;
		}
		/* ZacOS 9's own programs are reached from the Zac menu and
		 * Control Panels, except the ones it files in Utilities (Disk
		 * Setup). */
		if (id.startsWith(QLatin1String("zacos9-"))) {
			const char *cats = G_IS_DESKTOP_APP_INFO(info)
				? g_desktop_app_info_get_categories(G_DESKTOP_APP_INFO(info)) : nullptr;
			if (!fromUtf8(cats).split(';').contains(QLatin1String("X-ZacOS9-Utility"))) {
				continue;
			}
		}
		/* Wine files a Windows program's Start-menu shortcuts as desktop
		 * entries (~/.local/share/applications/wine/Programs/..., ids
		 * "wine-Programs-..."), uninstallers among them. */
		if (id.startsWith(QLatin1String("wine-")) &&
				name.startsWith(QLatin1String("Uninstall"), Qt::CaseInsensitive)) {
			continue;
		}
		AppEntry entry;
		entry.id = id;
		entry.name = name;
		entry.comment = fromUtf8(g_app_info_get_description(info));
		entry.commandLine = fromUtf8(g_app_info_get_commandline(info));
		if (G_IS_DESKTOP_APP_INFO(info)) {
			auto *desktop = G_DESKTOP_APP_INFO(info);
			entry.file = fromUtf8(g_desktop_app_info_get_filename(desktop));
			entry.terminal = g_desktop_app_info_get_boolean(desktop, "Terminal");
			const QString cats = fromUtf8(g_desktop_app_info_get_categories(desktop));
			entry.categories = cats.split(';', Qt::SkipEmptyParts);
			for (const QString category : { "System", "Settings", "FileManager", "X-ZacOS9-Utility" }) {
				entry.systemUtility |= entry.categories.contains(category, Qt::CaseInsensitive);
			}
			const bool baseline = baseApplications().contains(id);
			entry.userInstalled = !baseline;
			const QString local = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
			const bool userEntry = QFileInfo(entry.file).absoluteFilePath().startsWith(local + "/");
			char *flatpak = g_desktop_app_info_get_string(desktop, "X-Flatpak");
			if (userEntry || flatpak) {
				entry.userInstalled = true;
			} else {
				const PackageInfo package = packageForPath(entry.file);
				if (!package.name.isEmpty() && isAutomaticPackage(package, automatic)) {
					/* A package only automatic because it is one
					 * component of a metapackage or transitional
					 * package the user installed still counts. */
					if (baseline) {
						entry.userInstalled = false;
					} else {
						if (!manualSourcesRead) {
							manualSources = manuallyInstalledSources(automatic);
							manualSourcesRead = true;
						}
						entry.userInstalled = manualSources.contains(package.source);
					}
				}
			}
			g_free(flatpak);
			/* Utilities: the tools ZacOS 9 ships, and the utilities
			 * and system tools installed since the system. A system
			 * tool on the installation image stays out, and so does
			 * an application that also calls itself a development
			 * tool, a game or the like. An automatic system tool is
			 * still one the user can run (a desktop environment's
			 * terminal, for one), so automatic status does not hide
			 * it here. */
			entry.inUtilities =
				entry.categories.contains(QLatin1String("X-ZacOS9-Utility"), Qt::CaseInsensitive) ||
				(!baseline &&
					(entry.systemUtility ||
						entry.categories.contains(QLatin1String("Utility"), Qt::CaseInsensitive)) &&
					!namesAnotherApplicationCategory(entry.categories));
			readActions(desktop, &entry);
			resolveOrigin(desktop, &entry);
		}
		resolveIcon(info, &entry);
		resolveBuiltinIcon(&entry);
		apps.push_back(std::move(entry));
	}
	g_list_free_full(all, g_object_unref);

	std::sort(apps.begin(), apps.end(), [](const AppEntry &a, const AppEntry &b) {
		const int c = a.name.compare(b.name, Qt::CaseInsensitive);
		return c != 0 ? c < 0 : a.id < b.id;
	});
	disambiguate(apps);
	/* The old list stays whole until the new one is: events are served
	 * while dpkg runs, and a caller that asks during the load must never
	 * see entries whose folderName has not been worked out yet. */
	g_apps = std::move(apps);
	g_loaded = true;
	g_loading = false;
	if (g_waiting) {
		g_waiting = false;
		const auto callbacks = g_callbacks;
		for (const auto &f : callbacks) {
			f();
		}
	}
}

/* Every directory desktop entries can come from, in XDG order. */
QStringList applicationDirs() {
	QStringList dirs;
	for (const QString &base : QStandardPaths::standardLocations(
			QStandardPaths::GenericDataLocation)) {
		dirs << base + "/applications";
	}
	dirs.removeDuplicates();
	return dirs;
}

/* Installing a package writes many files, and GIO only drops its own
 * cached list once its file monitors have been served. Both mean a
 * change is read a moment after it is noticed, not during it. */
constexpr int SETTLE_MS = 400;

/* Watch the application directories, and the folders Wine files Windows
 * programs' shortcuts in (applications/wine/Programs/<program>/): a
 * watcher sees only one level, so a shortcut made three folders down was
 * noticed only when something else changed. Watch an existing ancestor too:
 * the first Flatpak installation can create the entire export tree. Run
 * again after each change, as new folders appear. */
void watchDirs(QFileSystemWatcher *w) {
	const QString marks = aptStatePath();
	if (QFile::exists(marks) && !w->files().contains(marks) && !w->addPath(marks)) {
		qWarning().noquote() << "Unable to watch automatic package marks:" << marks;
	}
	const QString marksDir = QFileInfo(marks).absolutePath();
	if (QDir(marksDir).exists() && !w->directories().contains(marksDir) && !w->addPath(marksDir)) {
		qWarning().noquote() << "Unable to watch package marks directory:" << marksDir;
	}
	for (const QString &dir : applicationDirs()) {
		QStringList want;
		QString parent = QFileInfo(dir).absolutePath();
		while (!QDir(parent).exists()) {
			const QString next = QFileInfo(parent).absolutePath();
			if (next == parent) {
				break;
			}
			parent = next;
		}
		want << parent;
		if (QDir(dir).exists()) {
			want << dir;
			QDirIterator it(dir + "/wine", QDir::Dirs | QDir::NoDotAndDotDot,
				QDirIterator::Subdirectories);
			if (QDir(dir + "/wine").exists()) {
				want << dir + "/wine";
			}
			while (it.hasNext()) {
				want << it.next();
			}
		}
		for (const QString &d : want) {
			if (!w->directories().contains(d) && !w->addPath(d)) {
				qWarning().noquote() << "Unable to watch application directory:" << d;
			}
		}
	}
	/* Classic apps installed into ~/Classic/Applications rewrite the
	 * macclassic- launchers in the user's applications directory. Watch
	 * the Classic folder (or its nearest existing ancestor) so the new
	 * app appears in Mac Classic Apps without a manual refresh. */
	const QString classic = macClassicAppsDirectory();
	QString classicWatch = classic;
	while (!QDir(classicWatch).exists()) {
		const QString next = QFileInfo(classicWatch).absolutePath();
		if (next == classicWatch) {
			break;
		}
		classicWatch = next;
	}
	if (!classicWatch.isEmpty() && QDir(classicWatch).exists() &&
			!w->directories().contains(classicWatch) && !w->addPath(classicWatch)) {
		qWarning().noquote() << "Unable to watch Classic applications directory:" << classicWatch;
	}
}

QFileSystemWatcher *watcher() {
	static QFileSystemWatcher *w = nullptr;
	if (!w) {
		w = new QFileSystemWatcher;
		auto *settle = new QTimer;
		settle->setSingleShot(true);
		settle->setInterval(SETTLE_MS);
		QObject::connect(settle, &QTimer::timeout, [settle] {
			if (g_loading) {
				settle->start();
				return;
			}
			/* A change before anything has asked for the list: the
			 * callbacks still need to run (icons, file types), but
			 * building the list now would make dpkg queries compete
			 * with the program that is starting. It reads the current
			 * state when it first asks for appList(). */
			if (g_loaded) {
				appRefresh();
			}
			const auto callbacks = g_callbacks;
			for (const auto &f : callbacks) {
				f();
			}
		});
		QObject::connect(w, &QFileSystemWatcher::directoryChanged,
			[settle](const QString &) {
				watchDirs(w);
				settle->start();
			});
		QObject::connect(w, &QFileSystemWatcher::fileChanged,
			[settle](const QString &) {
				watchDirs(w);
				settle->start();
			});
		static GAppInfoMonitor *monitor = g_app_info_monitor_get();
		g_signal_connect(monitor, "changed", G_CALLBACK(+[](GAppInfoMonitor *, gpointer data) {
			auto *timer = static_cast<QTimer *>(data);
			watchDirs(watcher());
			timer->start();
		}), settle);
	}
	return w;
}

} // namespace

const std::vector<AppEntry> &appList() {
	if (!g_loaded) {
		if (g_loading) {
			/* A load is serving its waits' events and something asked
			 * for the list meanwhile. Answer from the previous whole
			 * list, and have the new one rebuild its callers when it
			 * is done. */
			g_waiting = true;
		} else {
			load();
		}
	}
	return g_apps;
}

const AppEntry *appById(const QString &id) {
	for (const AppEntry &a : appList()) {
		if (a.id == id) {
			return &a;
		}
	}
	return nullptr;
}

void appRefresh() {
	/* Serve whatever GIO's file monitors have waiting, so a refresh
	 * asked for by hand sees what is installed now rather than what was
	 * installed when GIO last looked. */
	for (int i = 0; i < 1000 && g_main_context_iteration(nullptr, FALSE); i++) {
	}
	load();
}

void appOnChange(std::function<void()> f) {
	g_callbacks.push_back(std::move(f));
	QFileSystemWatcher *w = watcher();
	watchDirs(w);
}

const AppEntry *appByFile(const QString &desktopFile) {
	const QString want = QFileInfo(desktopFile).canonicalFilePath();
	if (want.isEmpty()) {
		return nullptr;
	}
	for (const AppEntry &a : appList()) {
		if (QFileInfo(a.file).canonicalFilePath() == want) {
			return &a;
		}
	}
	return nullptr;
}

static GAppLaunchContext *launchContext(GAppInfo *info, uint32_t &cookie) {
	const char *wmClass = G_IS_DESKTOP_APP_INFO(info)
		? g_desktop_app_info_get_startup_wm_class(G_DESKTOP_APP_INFO(info)) : nullptr;
	cookie = platinumBeginLaunch(fromUtf8(wmClass ? wmClass :
		g_app_info_get_id(info)));
	GAppLaunchContext *context = g_app_launch_context_new();
	g_signal_connect(context, "launched", G_CALLBACK(+[](GAppLaunchContext *,
			GAppInfo *, GVariant *data, gpointer user) {
		gint32 pid = 0;
		if (g_variant_lookup(data, "pid", "i", &pid) && pid > 0) {
			platinumUpdateLaunch(GPOINTER_TO_UINT(user), static_cast<uint32_t>(pid));
		}
	}), GUINT_TO_POINTER(cookie));
	return context;
}

static std::function<void(const QString &)> g_refused;

void appOnRefused(std::function<void(const QString &)> f) {
	g_refused = std::move(f);
}

static bool launchInfo(GAppInfo *info, GList *files, const QString &actionId = {}) {
	if (G_IS_DESKTOP_APP_INFO(info) && !pl_app_allowed(G_DESKTOP_APP_INFO(info))) {
		/* Handled: the person is told, rather than offered other programs. */
		const QString name = fromUtf8(g_app_info_get_name(info));
		if (g_refused) {
			g_refused(name);
		} else {
			qWarning() << "Not allowed to use" << name;
		}
		return true;
	}
	uint32_t cookie;
	GAppLaunchContext *context = launchContext(info, cookie);
	GAppInfo *run = electronLaunchInfo(info);
	bool ok = true;
	if (actionId.isEmpty()) {
		GError *error = nullptr;
		ok = g_app_info_launch(run, files, context, &error);
		if (!ok) {
			platinumCancelLaunch(cookie);
			qWarning() << "Could not launch" << fromUtf8(g_app_info_get_name(info)) << ":" <<
				(error ? error->message : "unknown launch error");
		}
		if (error) {
			g_error_free(error);
		}
	} else {
		/* Desktop Actions have no failure report of their own. */
		g_desktop_app_info_launch_action(G_DESKTOP_APP_INFO(run),
			actionId.toUtf8().constData(), context);
	}
	g_object_unref(run);
	g_object_unref(context);
	return ok;
}

bool appLaunchFile(const QString &desktopFile) {
	const QString real = QFileInfo(desktopFile).canonicalFilePath();
	GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(real.toUtf8().constData());
	if (!info) {
		return false;
	}
	const bool ok = launchInfo(G_APP_INFO(info), nullptr);
	g_object_unref(info);
	return ok;
}

bool appLaunch(const QString &id, const QString &actionId) {
	/* Looked up by ID so the entry is re-read: the application may have
	 * been upgraded, or replaced by one earlier in the XDG search path. */
	GDesktopAppInfo *info = g_desktop_app_info_new(id.toUtf8().constData());
	if (!info) {
		return false;
	}
	const bool ok = launchInfo(G_APP_INFO(info), nullptr, actionId);
	g_object_unref(info);
	return ok;
}

/* Opened from the Finder: on the freedesktop recently-used list (the Zac
 * menu's Recent Documents), under the application that opened it, as
 * GTK programs record their own. */
static void rememberRecentDocument(GFile *file, GAppInfo *info) {
	char *xbel = g_build_filename(g_get_user_data_dir(), "recently-used.xbel", nullptr);
	GBookmarkFile *bookmarks = g_bookmark_file_new();
	g_bookmark_file_load_from_file(bookmarks, xbel, nullptr); /* none yet is fine */
	char *uri = g_file_get_uri(file);
	char *path = g_file_get_path(file);
	char *type = path ? g_content_type_guess(path, nullptr, 0, nullptr) : nullptr;
	char *mime = type ? g_content_type_get_mime_type(type) : nullptr;
	if (mime) {
		g_bookmark_file_set_mime_type(bookmarks, uri, mime);
	}
	const char *program = g_app_info_get_executable(info);
	char *exec = g_strdup_printf("%s %%u", program ? program : "xdg-open");
	g_bookmark_file_add_application(bookmarks, uri, g_app_info_get_name(info), exec);
	GError *error = nullptr;
	if (!g_bookmark_file_to_file(bookmarks, xbel, &error)) {
		qWarning() << "Could not add to recent documents:" << (error ? error->message : "");
		g_clear_error(&error);
	}
	g_free(exec);
	g_free(mime);
	g_free(type);
	g_free(path);
	g_free(uri);
	g_bookmark_file_free(bookmarks);
	g_free(xbel);
}

bool appOpenUrl(const QString &url) {
	const QByteArray uri = url.toUtf8();
	char *scheme = g_uri_parse_scheme(uri.constData());
	GAppInfo *info = scheme ? g_app_info_get_default_for_uri_scheme(scheme) : nullptr;
	g_free(scheme);
	if (!info) {
		qWarning() << "No application for" << url;
		return false;
	}
	GFile *file = g_file_new_for_uri(uri.constData());
	GList files = { file, nullptr, nullptr };
	const bool ok = launchInfo(info, &files);
	g_object_unref(info);
	g_object_unref(file);
	return ok;
}

bool appOpenFile(const QString &path) {
	GFile *file = g_file_new_for_path(path.toUtf8().constData());
	GError *error = nullptr;
	GAppInfo *info = g_file_query_default_handler(file, nullptr, &error);
	if (!info) {
		qWarning() << "Could not find an application for" << path << ":" <<
			(error ? error->message : "no default application");
		if (error) {
			g_error_free(error);
		}
		g_object_unref(file);
		return false;
	}
	GList files = { file, nullptr, nullptr };
	const bool ok = launchInfo(info, &files);
	if (ok) {
		rememberRecentDocument(file, info);
	}
	g_object_unref(info);
	g_object_unref(file);
	return ok;
}
