#pragma once

/*
 * What the Software window needs: the shipped catalog, and running
 * zacos9-appstore-helper (as root, through pkexec, for install and
 * remove; directly for installed, which needs no privilege).
 */

#include <QProcess>
#include <QString>
#include <QStringList>
#include <vector>

/* One thing the Software window offers. Its identity is `id` (ours, not
 * a package name: an item may stand for more than one package). */
struct StoreItem {
	QString id, name, category, blurb;
	QStringList packages;
	bool featured = false;
	QString source = "debian";
	QString iconPath;
	/* An optional look-and-feel preset for it (zacos9-appstyle): the
	 * button's label to switch it on (`styleLabel`) and off (`styleReset`),
	 * and what it does. Empty `styleId` means none. */
	QString styleId, styleLabel, styleReset, styleBlurb;
	/* A ZacOS extra (source "extra"): its id, the GitHub repository its
	 * releases come from (empty means the official ZacOS-Extras one),
	 * the tag prefix before each release's version, and the program to
	 * start once it's installed, so it runs without logging out. Empty
	 * `extraStart` means an ordinary application: its package installs
	 * a desktop entry, and nothing starts it in the background.
	 * `extraAliasName` and `extraAliasApp` are an optional Desktop alias
	 * to make after installing it, pointing at that desktop entry. */
	QString extra, extraStart, extraRepo, extraTag, extraAliasName, extraAliasApp;
};

/* The shipped catalog (pl_data_dir()/store/catalog.json, or
 * ZACOS9_STORE_CATALOG for tests): its categories in the order the
 * file lists them, "Featured" first, and its items. Empty on any
 * problem reading or parsing it (the window says so rather than crash). */
QStringList storeCategories();
std::vector<StoreItem> storeItems();
/* Items in `category`; "Featured" collects every item marked so, from
 * any category. */
std::vector<const StoreItem *> storeItemsIn(const QStringList &category,
	const std::vector<StoreItem> &items);

/* The extras catalog maintained in the ZacOS Extras repository
 * (extrasCatalogUrl(), cached at extrasCatalogCacheFile()), so an extra
 * can be added without a ZacOS release. Its rows use the shipped
 * catalog's item schema, but only extras are accepted and they are put
 * in Extras, never Featured. A malformed row is skipped; a reply that
 * isn't a catalog at all is an error and changes nothing. */
bool parseExtrasCatalog(const QByteArray &json, std::vector<StoreItem> *items, QString *error);
QString extrasCatalogUrl();
QString extrasCatalogCacheFile();
QByteArray readExtrasCatalogCache();
bool writeExtrasCatalogCache(const QByteArray &json);

/* The helper, as root: through pkexec, or directly if we are root.
 * ZACOS9_APPSTORE_HELPER points at another one, for tests. */
void appstoreHelperCommand(QProcess *p, const QStringList &args);

/* Runs the helper to the end, keeping the windows drawn meanwhile (apt
 * can take a while, and pkexec may be asking for a password). *ok says
 * whether it worked; *err gets its last line of complaint. */
QString runAppstoreHelper(const QStringList &args, bool *ok, QString *err = nullptr);

/* zacos9-appstyle, as the user (no privilege): "apply", "reset" or
 * "status" for a preset. Keeps the windows drawn meanwhile, like
 * runAppstoreHelper; *err gets its last line of complaint. */
QString runStyleHelper(const QStringList &args, bool *ok, QString *err = nullptr);
bool styleIsOn(const QString &styleId);

/* Is every package in `packages` installed? Runs the helper's
 * "installed" command directly: no privilege is needed to ask, so it
 * is never run through pkexec. */
bool packagesInstalled(const QStringList &packages, bool *ok = nullptr, QString *err = nullptr);
QString runFlatpak(const QStringList &args, bool *ok, QString *err = nullptr);
bool flathubEnabled(bool *ok, QString *err);
bool flatpakInstalled(const QString &id, bool *ok, QString *err);
QString softwareCatalogHelper();

/* ZacOS Extras: add-ons released on GitHub with a PACKAGE_VERSION_ARCH.deb.
 * The official ones are chromasystemprofessional/ZacOS-Extras, tagged
 * EXTRA-vVERSION; an extra may name its own repository and tag prefix in
 * the catalog instead. `repo` is "owner/name"; empty means the official
 * repository. ZACOS9_EXTRAS_URL replaces the official URL (tests serve
 * a file) and never a third-party extra's. */
QString extrasReleasesUrl(const QString &repo = QString());
/* The same releases without GitHub's API (which limits a whole network's
 * address to 60 requests an hour, and which some networks refuse):
 * https://github.com/<repo>/releases.atom. Used when the API answers with
 * an error; an extra's .deb can be named from its tag, so the feed is
 * enough to install and update one. */
QString extrasAtomUrl(const QString &repo = QString());
struct ExtraRelease {
	QString version, debUrl, sha256; /* sha256: GitHub's digest, hex; may be empty */
	bool valid = false;
};
/* The newest release of an extra in a GitHub releases list (which GitHub
 * gives newest first), skipping drafts and pre-releases. `tagPrefix` is
 * what comes before the version in a tag (`hue-v` in `hue-v0.1.0`, `v` in
 * `v1.0.0`). Its package must be `package` for `arch`, served over https
 * (or file:, if `allowFile`). */
ExtraRelease parseExtraReleases(const QByteArray &json, const QString &tagPrefix, const QString &package,
	const QString &arch, bool allowFile = false);
/* The same from the release Atom feed: it names tags but not assets, so
 * the package URL is built from the tag (every extra's package is
 * PACKAGE_VERSION_ARCH.deb). No checksum: the install still checks that
 * the package is the catalog's and the right version. */
ExtraRelease parseExtraReleasesAtom(const QByteArray &xml, const QString &repo, const QString &tagPrefix,
	const QString &package, const QString &arch);
/* Why a GitHub request failed, in words for the window. Qt's own message
 * ends at "server replied: " because HTTP/2 has no reason phrase; this
 * adds the status, and names a rate limit as one. Empty when `status` is
 * 0 (no HTTP answer: use the reply's own message). */
QString githubProblem(int status, const QByteArray &reasonPhrase, const QByteArray &rateRemaining);
/* Finds the extra's newest release, downloads its .deb, checks its digest
 * and that it is the catalog's package, and installs it through the
 * helper's install-deb. Keeps the windows drawn meanwhile. */
bool installExtra(const StoreItem &item, QString *err);
/* The desktop entry an extra's catalog alias points at, or empty. */
QString extraDesktopFile(const StoreItem &item);
/* Makes the extra's catalog alias on the Desktop, if it has one, pointing
 * at its installed desktop entry. It does nothing when the alias is
 * already there. `desktopDir` and `targetFile` are for tests. */
bool createExtraDesktopAlias(const StoreItem &item, QString *err = nullptr,
	const QString &desktopDir = QString(), const QString &targetFile = QString());
/* Takes that alias away again when the extra is removed, but only if it is
 * the symbolic link Software made: same name, same target. */
void removeExtraDesktopAlias(const StoreItem &item, const QString &targetFile,
	const QString &desktopDir = QString());
bool parseSoftwareCatalog(const QByteArray &json, const QString &source,
	std::vector<StoreItem> *items, QString *error);
