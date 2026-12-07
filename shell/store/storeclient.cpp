#include "storeclient.h"
#include "process.h"
#include "programs.h"
#include "tr.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QXmlStreamReader>
#include <functional>
#include <unistd.h>

#include "alias.h"
#include "settings.h"

static QString catalogFile() {
	const QString env = qEnvironmentVariable("ZACOS9_STORE_CATALOG");
	if (!env.isEmpty()) {
		return env;
	}
	return QString::fromUtf8(pl_data_dir()) + "/store/catalog.json";
}

static QJsonObject readCatalog() {
	QFile f(catalogFile());
	if (!f.open(QIODevice::ReadOnly)) {
		return {};
	}
	return QJsonDocument::fromJson(f.readAll()).object();
}

QStringList storeCategories() {
	QStringList out;
	for (const QJsonValue &v : readCatalog().value("categories").toArray()) {
		out << v.toString();
	}
	return out;
}

/* One catalog row. False leaves it out rather than showing it broken; an
 * extra whose id or start program isn't a plain name is left out too,
 * because both become parts of URLs, tags and a command line. */
static bool parseStoreItem(const QJsonObject &o, StoreItem *out) {
	StoreItem item;
	item.id = o.value("id").toString();
	item.name = o.value("name").toString();
	item.category = o.value("category").toString();
	item.blurb = o.value("blurb").toString();
	item.featured = o.value("featured").toBool(false);
	for (const QJsonValue &p : o.value("packages").toArray()) {
		item.packages << p.toString();
	}
	const QJsonObject style = o.value("style").toObject();
	item.styleId = style.value("id").toString();
	item.styleLabel = style.value("label").toString();
	item.styleReset = style.value("reset").toString();
	item.styleBlurb = style.value("blurb").toString();
	if (item.styleLabel.isEmpty() || item.styleReset.isEmpty()) {
		item.styleId.clear(); /* an incomplete preset is no preset */
	}
	const QJsonObject extra = o.value("extra").toObject();
	if (!extra.isEmpty()) {
		item.source = "extra";
		item.extra = extra.value("id").toString();
		item.extraStart = extra.value("start").toString();
		item.extraRepo = extra.value("repo").toString();
		/* The version follows the prefix in a release's tag. */
		item.extraTag = extra.value("tag").toString();
		if (item.extraTag.isEmpty()) {
			item.extraTag = item.extra + "-v";
		}
		/* These become parts of URLs, tags and a command line. A
		 * repository is two non-empty path pieces, each starting with
		 * a letter or digit so "..", a scheme or a query can't appear. */
		static const QRegularExpression name("\\A[a-z0-9][a-z0-9.-]*\\z");
		static const QRegularExpression repo(
			"\\A[A-Za-z0-9][A-Za-z0-9_.-]*/[A-Za-z0-9][A-Za-z0-9_.-]*\\z");
		static const QRegularExpression tag("\\A[A-Za-z0-9._-]+\\z");
		if (!name.match(item.extra).hasMatch() || item.packages.size() != 1 ||
				(!item.extraStart.isEmpty() && !name.match(item.extraStart).hasMatch()) ||
				(!item.extraRepo.isEmpty() && !repo.match(item.extraRepo).hasMatch()) ||
				!tag.match(item.extraTag).hasMatch()) {
			return false;
		}
		/* A bad alias must not hide an otherwise good extra. */
		const QJsonObject alias = extra.value("alias").toObject();
		if (!alias.isEmpty()) {
			item.extraAliasName = alias.value("name").toString().trimmed();
			item.extraAliasApp = alias.value("app").toString();
			static const QRegularExpression aliasName("\\A[^/[:cntrl:]]+\\z");
			static const QRegularExpression appId(
				"\\A[A-Za-z0-9][A-Za-z0-9_.-]*\\.desktop\\z");
			if (item.extraAliasName == "." || item.extraAliasName == ".." ||
					!aliasName.match(item.extraAliasName).hasMatch() ||
					!appId.match(item.extraAliasApp).hasMatch()) {
				item.extraAliasName.clear();
				item.extraAliasApp.clear();
			}
		}
	}
	if (item.id.isEmpty() || item.name.isEmpty() || item.packages.isEmpty()) {
		return false;
	}
	*out = std::move(item);
	return true;
}

std::vector<StoreItem> storeItems() {
	std::vector<StoreItem> out;
	for (const QJsonValue &v : readCatalog().value("items").toArray()) {
		StoreItem item;
		if (parseStoreItem(v.toObject(), &item)) {
			out.push_back(std::move(item));
		}
	}
	return out;
}

std::vector<const StoreItem *> storeItemsIn(const QStringList &category,
		const std::vector<StoreItem> &items) {
	std::vector<const StoreItem *> out;
	const bool featured = !category.isEmpty() && category.first() == "Featured";
	for (const StoreItem &item : items) {
		if (featured ? item.featured : !category.isEmpty() && item.category == category.first()) {
			out.push_back(&item);
		}
	}
	return out;
}

/* The extras catalog, maintained in the extras repository itself, so a
 * new extra appears without a ZacOS release. It holds only extras (rows
 * with an "extra" object); each is put in Extras and never Featured,
 * whatever the file says. Bad rows are left out one by one, as in the
 * shipped catalog, so one mistake doesn't hide every extra. */
bool parseExtrasCatalog(const QByteArray &json, std::vector<StoreItem> *items, QString *error) {
	static constexpr int MAX_BYTES = 256 * 1024;
	static constexpr int MAX_ITEMS = 200;
	if (json.size() > MAX_BYTES) {
		if (error) {
			*error = "The extras catalog is too large.";
		}
		return false;
	}
	QJsonParseError parseError;
	const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
	if (!doc.isObject() || !doc.object().value("items").isArray()) {
		if (error) {
			*error = "Invalid extras catalog: " + parseError.errorString();
		}
		return false;
	}
	std::vector<StoreItem> next;
	QSet<QString> ids, extras, packages;
	/* The package becomes a file name and then reaches dpkg. */
	static const QRegularExpression packageName("\\A[a-zA-Z0-9][a-zA-Z0-9.+-]*\\z");
	for (const QJsonValue &value : doc.object().value("items").toArray()) {
		StoreItem item;
		if (!parseStoreItem(value.toObject(), &item) || item.source != "extra" ||
				!packageName.match(item.packages.first()).hasMatch()) {
			continue;
		}
		/* A remote row can only be an extra, and only once by each name. */
		item.category = "Extras";
		item.featured = false;
		if (ids.contains(item.id) || extras.contains(item.extra) ||
				packages.contains(item.packages.first())) {
			continue;
		}
		if (next.size() >= MAX_ITEMS) {
			break;
		}
		ids.insert(item.id);
		extras.insert(item.extra);
		packages.insert(item.packages.first());
		next.push_back(std::move(item));
	}
	*items = std::move(next);
	if (error) {
		error->clear();
	}
	return true;
}

QString extrasCatalogUrl() {
	const QString env = qEnvironmentVariable("ZACOS9_EXTRAS_CATALOG_URL");
	return env.isEmpty() ? QStringLiteral("https://raw.githubusercontent.com/"
		"chromasystemprofessional/ZacOS-Extras/main/extras.json") : env;
}

QString extrasCatalogCacheFile() {
	const QString env = qEnvironmentVariable("ZACOS9_EXTRAS_CATALOG_CACHE");
	if (!env.isEmpty()) {
		return env;
	}
	QString base = qEnvironmentVariable("XDG_CACHE_HOME");
	if (base.isEmpty()) {
		base = QDir::homePath() + "/.cache";
	}
	return base + "/zacos9/store/extras.json";
}

QByteArray readExtrasCatalogCache() {
	QFile f(extrasCatalogCacheFile());
	if (!f.open(QIODevice::ReadOnly)) {
		return {};
	}
	return f.readAll();
}

bool writeExtrasCatalogCache(const QByteArray &json) {
	const QString path = extrasCatalogCacheFile();
	if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
		return false;
	}
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly) || f.write(json) != json.size()) {
		return false;
	}
	return f.commit();
}

/* zacos9-appstore-helper: rootHelperPath() in process.h. */
static QString helperPath() {
	return rootHelperPath("appstore", "appstore");
}

void appstoreHelperCommand(QProcess *p, const QStringList &args) {
	if (geteuid() == 0) {
		p->start(helperPath(), args);
	} else {
		p->start("pkexec", QStringList{ helperPath() } + args);
	}
}

/* Starts a process through `start`, waits for it keeping the windows
 * drawn (process.h), and reports
 * as runAppstoreHelper does. */
static QString runWatched(const std::function<void(QProcess *)> &start, bool *ok, QString *err) {
	QProcess p;
	start(&p);
	p.closeWriteChannel();
	waitForProcess(&p);
	const bool started = p.error() != QProcess::FailedToStart;
	*ok = started && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
	if (err) {
		*err = QString::fromUtf8(p.readAllStandardError()).trimmed().section('\n', -1);
		if (!*ok && err->isEmpty()) {
			*err = started && p.exitStatus() == QProcess::NormalExit
				? tr9("The software helper stopped with status %1.").arg(p.exitCode())
				: tr9("The software helper couldn’t be run (%1).").arg(p.errorString());
		}
	}
	return QString::fromUtf8(p.readAllStandardOutput());
}

QString runAppstoreHelper(const QStringList &args, bool *ok, QString *err) {
	return runHelper("appstore", "appstore", "software", args, ok, err);
}

static QString styleHelperPath() {
	const QString env = qEnvironmentVariable("ZACOS9_APPSTYLE_HELPER");
	if (!env.isEmpty()) {
		return env;
	}
	const QString dir = QCoreApplication::applicationDirPath();
	for (const QString &candidate : { dir + "/../libexec/zacos9/zacos9-appstyle",
			sourceTreePath("system/appstore/zacos9-appstyle") }) {
		if (QFileInfo(candidate).isExecutable()) {
			return QFileInfo(candidate).canonicalFilePath();
		}
	}
	return "/usr/libexec/zacos9/zacos9-appstyle";
}

QString runStyleHelper(const QStringList &args, bool *ok, QString *err) {
	return runWatched([&](QProcess *p) { p->start(styleHelperPath(), args); }, ok, err);
}

bool styleIsOn(const QString &styleId) {
	bool ok = false;
	const QString out = runStyleHelper({ "status", styleId }, &ok);
	return ok && out.trimmed() == "on";
}

bool packagesInstalled(const QStringList &packages, bool *success, QString *err) {
	if (packages.isEmpty()) {
		if (success) {
			*success = false;
		}
		if (err) {
			*err = "No package was selected.";
		}
		qWarning() << "No package was selected.";
		return false;
	}
	bool ok = false;
	QString error;
	const QString out = runWatched([&](QProcess *p) {
		p->start(helperPath(), QStringList{ "installed" } + packages);
	}, &ok, &error);
	if (success) {
		*success = ok;
	}
	if (err) {
		*err = error;
	}
	if (!ok) {
		qWarning().noquote() << error;
		return false;
	}
	int found = 0;
	for (const QString &line : out.split('\n', Qt::SkipEmptyParts)) {
		if (line.endsWith("\tyes")) {
			found++;
		}
	}
	return found == packages.size();
}

QString runFlatpak(const QStringList &args, bool *ok, QString *err) {
	return runWatched([&](QProcess *p) { p->start("flatpak", QStringList{ "--user" } + args); }, ok, err);
}

bool flathubEnabled(bool *ok, QString *err) {
	const QString output = runFlatpak({ "remote-list", "--show-disabled", "--columns=name,url,options" }, ok, err);
	for (const QString &line : output.split('\n', Qt::SkipEmptyParts)) {
		const QStringList fields = line.split('\t');
		if (fields.first() == "flathub") {
			if ((fields.size() != 2 && fields.size() != 3) || (fields[1] != "https://dl.flathub.org/repo/" &&
					fields[1] != "https://dl.flathub.org/repo")) {
				*ok = false;
				*err = "The existing flathub remote is not the official Flathub source.";
				return false;
			}
			return !fields.value(2).split(',').contains("disabled");
		}
	}
	return false;
}

bool flatpakInstalled(const QString &id, bool *ok, QString *err) {
	const QString output = runFlatpak({ "list", "--app", "--columns=application" }, ok, err);
	return *ok && output.split('\n', Qt::SkipEmptyParts).contains(id);
}

QString softwareCatalogHelper() {
	const QString override = qEnvironmentVariable("ZACOS9_SOFTWARE_CATALOG_HELPER");
	if (!override.isEmpty()) {
		return override;
	}
	const QString dir = QCoreApplication::applicationDirPath();
	for (const QString &path : { dir + "/../libexec/zacos9/zacos9-software-catalog",
			sourceTreePath("system/appstore/zacos9-software-catalog") }) {
		if (QFileInfo(path).isExecutable()) {
			return path;
		}
	}
	return "/usr/libexec/zacos9/zacos9-software-catalog";
}

bool parseSoftwareCatalog(const QByteArray &json, const QString &source,
		std::vector<StoreItem> *items, QString *error) {
	QJsonParseError parseError;
	const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
	if (!doc.isObject() || !doc.object().value("items").isArray()) {
		*error = tr9("Invalid software catalog: %1").arg(parseError.errorString());
		return false;
	}
	const QRegularExpression package("\\A[a-z0-9][a-z0-9+.-]+\\z");
	const QRegularExpression appId("\\A[A-Za-z0-9_-]+(?:\\.[A-Za-z0-9_-]+){2,}\\z");
	std::vector<StoreItem> next;
	for (const QJsonValue &value : doc.object().value("items").toArray()) {
		const QJsonObject obj = value.toObject();
		StoreItem item;
		item.source = source;
		item.id = obj.value("id").toString();
		item.name = obj.value("name").toString();
		item.blurb = obj.value("blurb").toString();
		item.category = obj.value("category").toString();
		item.iconPath = obj.value("icon").toString();
		const QStringList categories = { "Internet", "Graphics", "Productivity",
			"Multimedia", "Games", "Utilities" };
		if (!item.category.isEmpty() && !categories.contains(item.category)) {
			*error = "Invalid category in software catalog.";
			return false;
		}
		if (!item.iconPath.isEmpty() && !QFileInfo(item.iconPath).isAbsolute()) {
			*error = "Invalid icon path in software catalog.";
			return false;
		}
		for (const QJsonValue &p : obj.value("packages").toArray()) {
			const QString name = p.toString();
			if (!(source == "flathub" ? appId : package).match(name).hasMatch()) {
				*error = "Invalid application identifier in software catalog.";
				return false;
			}
			item.packages << name;
		}
		if (item.id.isEmpty() || item.name.isEmpty() || item.packages.isEmpty() ||
				obj.value("source").toString() != source ||
				(source == "flathub" && item.packages.size() != 1)) {
			*error = "Incomplete application in software catalog.";
			return false;
		}
		next.push_back(std::move(item));
	}
	*items = std::move(next);
	return true;
}

static const char OFFICIAL_EXTRAS_REPO[] = "chromasystemprofessional/ZacOS-Extras";

QString extrasReleasesUrl(const QString &repo) {
	const bool official = repo.isEmpty() ||
		repo.compare(QLatin1String(OFFICIAL_EXTRAS_REPO), Qt::CaseInsensitive) == 0;
	if (official) {
		const QString env = qEnvironmentVariable("ZACOS9_EXTRAS_URL");
		if (!env.isEmpty()) {
			return env;
		}
	}
	const QString name = official ? QString::fromLatin1(OFFICIAL_EXTRAS_REPO) : repo;
	return QStringLiteral("https://api.github.com/repos/") + name +
		QStringLiteral("/releases?per_page=100");
}

QString extrasAtomUrl(const QString &repo) {
	const bool official = repo.isEmpty() ||
		repo.compare(QLatin1String(OFFICIAL_EXTRAS_REPO), Qt::CaseInsensitive) == 0;
	const QString name = official ? QString::fromLatin1(OFFICIAL_EXTRAS_REPO) : repo;
	return QStringLiteral("https://github.com/") + name + QStringLiteral("/releases.atom");
}

QString githubProblem(int status, const QByteArray &reasonPhrase, const QByteArray &rateRemaining) {
	if (status == 0) {
		return QString();
	}
	if (status == 403 || status == 429) {
		if (rateRemaining == "0") {
			return tr9("GitHub is limiting this computer’s requests (HTTP %1); try again later")
				.arg(status);
		}
		return tr9("GitHub refused the request (HTTP %1); try again later").arg(status);
	}
	QString why = tr9("GitHub answered HTTP %1").arg(status);
	if (!reasonPhrase.isEmpty()) {
		why += " " + QString::fromLatin1(reasonPhrase);
	}
	return why;
}

ExtraRelease parseExtraReleases(const QByteArray &json, const QString &tagPrefix,
		const QString &package, const QString &arch, bool allowFile) {
	static const QRegularExpression versionRe("^[0-9][A-Za-z0-9.+~]*$");
	const QString &prefix = tagPrefix;
	for (const QJsonValue &v : QJsonDocument::fromJson(json).array()) {
		const QJsonObject o = v.toObject();
		const QString tag = o.value("tag_name").toString();
		const QString version = tag.mid(prefix.size());
		if (!tag.startsWith(prefix) || !versionRe.match(version).hasMatch() ||
				o.value("draft").toBool() || o.value("prerelease").toBool()) {
			continue;
		}
		const QString wanted = package + "_" + version + "_" + arch + ".deb";
		for (const QJsonValue &a : o.value("assets").toArray()) {
			const QJsonObject asset = a.toObject();
			const QString url = asset.value("browser_download_url").toString();
			if (asset.value("name").toString() != wanted ||
					!(url.startsWith("https://") || (allowFile && url.startsWith("file:")))) {
				continue;
			}
			ExtraRelease r;
			r.version = version;
			r.debUrl = url;
			const QString digest = asset.value("digest").toString();
			if (digest.startsWith("sha256:")) {
				r.sha256 = digest.mid(7).toLower();
			}
			r.valid = true;
			return r;
		}
	}
	return {};
}

ExtraRelease parseExtraReleasesAtom(const QByteArray &xml, const QString &repo, const QString &tagPrefix,
		const QString &package, const QString &arch) {
	QXmlStreamReader x(xml);
	QStringList tags;
	while (!x.atEnd()) {
		x.readNext();
		if (!x.isStartElement() || x.name() != QLatin1String("link") ||
				x.attributes().value("rel") != QLatin1String("alternate")) {
			continue;
		}
		const QString href = x.attributes().value("href").toString();
		const int at = href.indexOf(QLatin1String("/releases/tag/"));
		if (at >= 0) {
			tags << href.mid(at + int(sizeof("/releases/tag/") - 1));
		}
	}
	if (x.hasError()) {
		return {};
	}
	const bool official = repo.isEmpty() ||
		repo.compare(QLatin1String(OFFICIAL_EXTRAS_REPO), Qt::CaseInsensitive) == 0;
	const QString name = official ? QString::fromLatin1(OFFICIAL_EXTRAS_REPO) : repo;
	static const QRegularExpression versionRe("^[0-9][A-Za-z0-9.+~]*$");
	for (const QString &tag : tags) {
		const QString version = QUrl::fromPercentEncoding(tag.mid(tagPrefix.size()).toUtf8());
		if (!tag.startsWith(tagPrefix) || !versionRe.match(version).hasMatch()) {
			continue;
		}
		ExtraRelease r;
		r.version = version;
		r.debUrl = QStringLiteral("https://github.com/") + name + "/releases/download/" + tag +
			"/" + package + "_" + version + "_" + arch + ".deb";
		r.valid = true;
		return r;
	}
	return {};
}

/* One GET, run to the end while the windows stay drawn. */
static QByteArray fetch(QNetworkAccessManager *net, const QString &url, QString *err) {
	QNetworkRequest req{ QUrl(url) };
	req.setRawHeader("Accept", "application/vnd.github+json");
	/* GitHub's API rejects a request without one. */
	req.setRawHeader("User-Agent", "zacos9-store");
	req.setTransferTimeout(60000);
	QNetworkReply *reply = net->get(req);
	waitUntil([reply] { return reply->isFinished(); }, -1);
	QByteArray data;
	if (reply->error() == QNetworkReply::NoError) {
		data = reply->readAll();
	} else {
		const QString problem = githubProblem(
			reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
			reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toByteArray(),
			reply->rawHeader("X-RateLimit-Remaining"));
		if (err) {
			*err = tr9("ZacOS Extras couldn’t be reached: %1")
				.arg(problem.isEmpty() ? reply->errorString() : problem);
		}
	}
	reply->deleteLater();
	return data;
}

bool installExtra(const StoreItem &item, QString *err) {
	if (item.source != "extra" || item.packages.size() != 1) {
		*err = "That isn’t a ZacOS extra.";
		return false;
	}
	const QString package = item.packages.first();
	const bool testing = !qEnvironmentVariableIsEmpty("ZACOS9_EXTRAS_URL");
	bool ok = false;
	const QString arch = runWatched([](QProcess *p) { p->start("dpkg", { "--print-architecture" }); }, &ok, err)
		.trimmed();
	if (!ok) {
		return false;
	}
	QNetworkAccessManager net;
	QString apiError;
	const QByteArray list = fetch(&net, extrasReleasesUrl(item.extraRepo), &apiError);
	ExtraRelease release;
	if (!list.isEmpty()) {
		release = parseExtraReleases(list, item.extraTag, package, arch, testing);
	} else if (!testing) {
		/* GitHub's API answered with an error (its hour's limit for the
		 * whole address, or a network that refuses it): the release feed
		 * on github.com names the same tags, so try that. A test's own
		 * URL is never replaced by github.com. */
		QString atomError;
		const QByteArray atom = fetch(&net, extrasAtomUrl(item.extraRepo), &atomError);
		if (!atom.isEmpty()) {
			release = parseExtraReleasesAtom(atom, item.extraRepo, item.extraTag, package, arch);
		} else if (err) {
			*err = atomError.isEmpty() || atomError == apiError ? apiError :
				tr9("%1. %2").arg(apiError, atomError);
		}
	} else if (err) {
		*err = apiError;
	}
	if (!release.valid) {
		if (err && err->isEmpty()) {
			*err = tr9("%1 hasn’t been released for this computer yet.").arg(item.name);
		}
		return false;
	}
	const QByteArray deb = fetch(&net, release.debUrl, err);
	if (deb.isEmpty()) {
		return false;
	}
	if (!release.sha256.isEmpty() &&
			QCryptographicHash::hash(deb, QCryptographicHash::Sha256).toHex() != release.sha256.toLatin1()) {
		*err = tr9("The download of %1 was damaged. Try again.").arg(item.name);
		return false;
	}
	QTemporaryDir dir;
	const QString path = dir.filePath(package + ".deb");
	QFile file(path);
	if (!dir.isValid() || !file.open(QIODevice::WriteOnly) || file.write(deb) != deb.size()) {
		*err = tr9("The download of %1 couldn’t be saved.").arg(item.name);
		return false;
	}
	file.close();
	/* The catalog says which package this is; the download must agree. */
	const QString fields = runWatched([&](QProcess *p) { p->start("dpkg-deb", { "-f", path, "Package" }); },
		&ok, err);
	if (!ok || fields.trimmed() != package) {
		*err = tr9("The download of %1 isn’t the package it should be.").arg(item.name);
		return false;
	}
	runAppstoreHelper({ "install-deb", path }, &ok, err);
	return ok;
}

QString extraDesktopFile(const StoreItem &item) {
	if (item.extraAliasApp.isEmpty()) {
		return {};
	}
	return QStandardPaths::locate(QStandardPaths::ApplicationsLocation, item.extraAliasApp);
}

static QString aliasDesktopDir(const QString &given) {
	return given.isEmpty()
		? QStandardPaths::writableLocation(QStandardPaths::DesktopLocation) : given;
}

bool createExtraDesktopAlias(const StoreItem &item, QString *err, const QString &desktopDir,
		const QString &targetFile) {
	if (item.extraAliasName.isEmpty() || item.extraAliasApp.isEmpty()) {
		return true;
	}
	QString problem;
	const QString target = targetFile.isEmpty() ? extraDesktopFile(item) : targetFile;
	if (target.isEmpty() || !QFileInfo(target).isFile()) {
		problem = tr9("“%1” wasn’t added to the Desktop because %2’s application entry wasn’t found.")
			.arg(item.extraAliasName, item.name);
	} else {
		const QString dir = aliasDesktopDir(desktopDir);
		if (dir.isEmpty() || !QDir().mkpath(dir)) {
			problem = tr9("“%1” couldn’t be added to the Desktop.").arg(item.extraAliasName);
		} else {
			const QString path = QDir(dir).filePath(item.extraAliasName);
			const QFileInfo existing(path);
			if (existing.isSymLink()) {
				QString current = existing.symLinkTarget();
				if (QFileInfo(current).isRelative()) {
					current = QDir(dir).filePath(current);
				}
				/* Already the alias we would make: leave it alone. */
				if (QFileInfo(current).canonicalFilePath() == QFileInfo(target).canonicalFilePath()) {
					return true;
				}
			}
			if (existing.exists() || existing.isSymLink()) {
				problem = tr9("There is already a “%1” item on the Desktop.").arg(item.extraAliasName);
			} else {
				AliasCreateProblem why = AliasCreateProblem::None;
				const QString made = aliasCreate(target, dir, item.extraAliasName, QString(), &why);
				if (!made.isEmpty()) {
					return true;
				}
				problem = why == AliasCreateProblem::RecordFailed
					? tr9("“%1” was linked, but its alias information couldn’t be saved.").arg(item.extraAliasName)
					: tr9("“%1” couldn’t be added to the Desktop.").arg(item.extraAliasName);
			}
		}
	}
	if (err) {
		*err = problem;
	}
	return false;
}

void removeExtraDesktopAlias(const StoreItem &item, const QString &targetFile,
		const QString &desktopDir) {
	if (item.extraAliasName.isEmpty() || targetFile.isEmpty()) {
		return;
	}
	const QString dir = aliasDesktopDir(desktopDir);
	if (dir.isEmpty()) {
		return;
	}
	const QString path = QDir(dir).filePath(item.extraAliasName);
	const QFileInfo link(path);
	if (!link.isSymLink()) {
		return;
	}
	QString current = link.symLinkTarget();
	if (QFileInfo(current).isRelative()) {
		current = QDir(dir).filePath(current);
	}
	/* Compare paths, not canonical paths: the package has just been
	 * removed, so its desktop entry no longer exists to resolve. */
	if (QFileInfo(current).absoluteFilePath() != QFileInfo(targetFile).absoluteFilePath()) {
		return;
	}
	QFile::remove(path);
	aliasRemoveRecord(path);
}
