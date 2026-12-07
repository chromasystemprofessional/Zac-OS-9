/*
 * The Software window's catalog: reading it, filtering by category and
 * Featured, and the helper's own package-name validation (the one
 * thing standing between a catalog entry and a shell command run as
 * root, so it gets exercised directly, not just trusted).
 */
#include <QCoreApplication>
#include <QDir>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTextStream>

#include "alias.h"
#include "storeclient.h"
#include "programs.h"

static int fails;

static void check(bool ok, const QString &what) {
	QTextStream(stdout) << (ok ? "ok    " : "FAIL  ") << what << "\n";
	fails += !ok;
}

static void writeCatalog(const QString &path, const QByteArray &json) {
	QFile f(path);
	f.open(QIODevice::WriteOnly | QIODevice::Truncate);
	f.write(json);
}

/* The real helper script, run directly (never through pkexec): its
 * "installed" command needs no privilege, and neither does rejecting a
 * malformed package name before "install"/"remove" even look at who is
 * calling. */
static QString helperScript() {
	const QString env = qEnvironmentVariable("ZACOS9_APPSTORE_HELPER");
	if (!env.isEmpty()) {
		return env;
	}
	return sourceTreePath("system/appstore/zacos9-appstore-helper");
}

static int runHelper(const QStringList &args, QString *out = nullptr) {
	QProcess p;
	p.start(helperScript(), args);
	p.waitForFinished(10000);
	if (out) {
		*out = QString::fromUtf8(p.readAllStandardOutput());
	}
	return p.exitCode();
}

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);

	QTemporaryFile catalog;
	catalog.open();
	const QString path = catalog.fileName();
	catalog.close();
	qputenv("ZACOS9_STORE_CATALOG", path.toUtf8());

	writeCatalog(path, R"JSON({
		"version": 1,
		"categories": ["Featured", "Internet", "Games"],
		"items": [
			{ "id": "a", "name": "App A", "category": "Internet", "featured": true,
			  "blurb": "Does a thing.", "packages": ["pkg-a"] },
			{ "id": "b", "name": "App B", "category": "Internet",
			  "blurb": "Does another thing.", "packages": ["pkg-b"] },
			{ "id": "c", "name": "App C", "category": "Games", "featured": true,
			  "blurb": "A game.", "packages": ["pkg-c1", "pkg-c2"] },
			{ "id": "skip", "name": "", "category": "Games", "packages": ["x"] },
			{ "id": "skip2", "name": "No Packages", "category": "Games", "packages": [] }
		]
	})JSON");

	const QStringList categories = storeCategories();
	check(categories == QStringList({ "Featured", "Internet", "Games" }),
		"categories are read in the file's own order");

	const std::vector<StoreItem> items = storeItems();
	check(items.size() == 3, "an item with no name or no packages is left out, not shown broken");

	const auto internet = storeItemsIn({ "Internet" }, items);
	check(internet.size() == 2, "a category lists its own items");
	check(internet[0]->name == "App A" && internet[1]->name == "App B",
		"in the catalog's own order");

	const auto games = storeItemsIn({ "Games" }, items);
	check(games.size() == 1 && games[0]->name == "App C",
		"the broken entries don't leak into a real category either");
	check(games[0]->packages.size() == 2, "an item can name more than one package");

	const auto featured = storeItemsIn({ "Featured" }, items);
	check(featured.size() == 2, "Featured collects every item marked so");
	bool hasA = false, hasC = false;
	for (const StoreItem *item : featured) {
		hasA = hasA || item->name == "App A";
		hasC = hasC || item->name == "App C";
	}
	check(hasA && hasC, "from any category, not just the first");

	check(storeItemsIn({ "Nonexistent" }, items).empty(),
		"an unknown category is simply empty, not an error");

	/* A missing or unreadable catalog: the window says so, it doesn't crash. */
	qputenv("ZACOS9_STORE_CATALOG", "/nonexistent/path/catalog.json");
	check(storeCategories().isEmpty(), "a missing catalog file reads as empty categories");
	check(storeItems().empty(), "and empty items");
	qputenv("ZACOS9_STORE_CATALOG", path.toUtf8());

	/* ---- ZacOS extras ---- */
	writeCatalog(path, R"JSON({ "categories": ["Extras"], "items": [
		{ "id": "x1", "name": "Lights", "category": "Extras", "packages": ["zacos9-extra-hue"],
		  "extra": { "id": "hue", "start": "zacos9-collar-hue" } },
		{ "id": "x2", "name": "Bad Name", "category": "Extras", "packages": ["p"], "extra": { "id": "../hue" } },
		{ "id": "x3", "name": "Bad Start", "category": "Extras", "packages": ["p"],
		  "extra": { "id": "ok", "start": "sh -c reboot" } },
		{ "id": "x4", "name": "Two", "category": "Extras", "packages": ["p", "q"], "extra": { "id": "two" } },
		{ "id": "x5", "name": "Browser", "category": "Extras", "packages": ["zacos9-extra-netzac"],
		  "extra": { "id": "netzac", "repo": "guimaraeslucas/netzac", "tag": "v",
		             "alias": { "name": "Browse the Web", "app": "netzac.desktop" } } },
		{ "id": "x6", "name": "Bad Repo", "category": "Extras", "packages": ["p"],
		  "extra": { "id": "ok", "repo": "../netzac" } },
		{ "id": "x7", "name": "Bad Tag", "category": "Extras", "packages": ["p"],
		  "extra": { "id": "ok", "tag": "v 1" } },
		{ "id": "x8", "name": "Bad Alias Name", "category": "Extras", "packages": ["p"],
		  "extra": { "id": "ok", "alias": { "name": "Browse/the Web", "app": "netzac.desktop" } } },
		{ "id": "x9", "name": "Bad Alias App", "category": "Extras", "packages": ["p"],
		  "extra": { "id": "ok", "alias": { "name": "Browse the Web", "app": "netzac" } } }
	] })JSON");
	const std::vector<StoreItem> extras = storeItems();
	check(extras.size() == 4 && extras[0].source == "extra" && extras[0].extra == "hue" &&
		extras[0].extraStart == "zacos9-collar-hue" && extras[0].extraTag == "hue-v",
		"an extra is read with its id, program and official tag prefix");
	check(extras.size() == 4 && extras[1].extra == "netzac" &&
		extras[1].extraRepo == "guimaraeslucas/netzac" && extras[1].extraTag == "v" &&
		extras[1].extraStart.isEmpty() && extras[1].extraAliasName == "Browse the Web" &&
		extras[1].extraAliasApp == "netzac.desktop",
		"an extra can name its own repository, tag prefix and Desktop alias, and install as an application");
	check(extras.size() == 4 && extras[2].extraAliasName.isEmpty() && extras[3].extraAliasName.isEmpty(),
		"a bad alias name or app is dropped without hiding the extra");
	check(extras.size() == 4, "an extra with a bad id, program, repository or tag, or two packages, is left out");
	check(!qEnvironmentVariableIsSet("ZACOS9_EXTRAS_URL") &&
		extrasReleasesUrl() == "https://api.github.com/repos/chromasystemprofessional/ZacOS-Extras/releases?per_page=100",
		"official extras come from the ZacOS-Extras repository");
	check(extrasReleasesUrl("guimaraeslucas/netzac") ==
		"https://api.github.com/repos/guimaraeslucas/netzac/releases?per_page=100",
		"a third-party extra's own repository is asked for its releases");

	const QByteArray releases = R"JSON([
		{ "tag_name": "other-v9.0", "assets": [ { "name": "zacos9-extra-other_9.0_amd64.deb",
			"browser_download_url": "https://example.com/other.deb" } ] },
		{ "tag_name": "hue-v0.3.0", "draft": true, "assets": [ { "name": "zacos9-extra-hue_0.3.0_amd64.deb",
			"browser_download_url": "https://example.com/draft.deb" } ] },
		{ "tag_name": "hue-v0.2.0~rc1", "prerelease": true, "assets": [ { "name": "zacos9-extra-hue_0.2.0~rc1_amd64.deb",
			"browser_download_url": "https://example.com/rc.deb" } ] },
		{ "tag_name": "hue-v0.1.1", "assets": [
			{ "name": "zacos9-extra-hue_0.1.1_arm64.deb", "browser_download_url": "https://example.com/arm.deb" },
			{ "name": "zacos9-extra-hue_0.1.1_amd64.deb", "browser_download_url": "https://example.com/hue.deb",
			  "digest": "sha256:ABCDEF" } ] },
		{ "tag_name": "hue-v0.1.0", "assets": [ { "name": "zacos9-extra-hue_0.1.0_amd64.deb",
			"browser_download_url": "https://example.com/old.deb" } ] }
	])JSON";
	const ExtraRelease hue = parseExtraReleases(releases, "hue-v", "zacos9-extra-hue", "amd64");
	check(hue.valid && hue.version == "0.1.1" && hue.debUrl == "https://example.com/hue.deb",
		"the newest release with the extra's tag, skipping drafts, pre-releases and other extras");
	check(hue.sha256 == "abcdef", "with GitHub's digest");
	check(!parseExtraReleases(releases, "hue-v", "zacos9-extra-hue", "riscv64").valid,
		"no package for this architecture is no release");
	check(!parseExtraReleases(releases, "hue-v", "zacos9-extra-lights", "amd64").valid,
		"nor is a package with another name");
	const QByteArray netzac = R"JSON([ { "tag_name": "v1.0.0.1", "assets": [
		{ "name": "zacos9-extra-netzac_1.0.0.1_amd64.deb",
		  "browser_download_url": "https://example.com/netzac.deb" } ] } ])JSON";
	const ExtraRelease browser = parseExtraReleases(netzac, "v", "zacos9-extra-netzac", "amd64");
	check(browser.valid && browser.version == "1.0.0.1" && browser.debUrl == "https://example.com/netzac.deb",
		"an extra's own tag prefix finds its release");
	const QByteArray plain = R"JSON([ { "tag_name": "hue-v1.0", "assets": [
		{ "name": "zacos9-extra-hue_1.0_amd64.deb", "browser_download_url": "http://example.com/hue.deb" },
		{ "name": "zacos9-extra-hue_1.0_amd64.deb", "browser_download_url": "file:///tmp/hue.deb" } ] } ])JSON";
	check(!parseExtraReleases(plain, "hue-v", "zacos9-extra-hue", "amd64").valid,
		"a package not served over https is refused");
	check(parseExtraReleases(plain, "hue-v", "zacos9-extra-hue", "amd64", true).debUrl == "file:///tmp/hue.deb",
		"file: is only for tests");
	check(!parseExtraReleases("not json", "hue-v", "zacos9-extra-hue", "amd64").valid, "a bad reply is no release");

	/* ---- the same releases through github.com (no API quota) ---- */
	check(extrasAtomUrl() ==
		"https://github.com/chromasystemprofessional/ZacOS-Extras/releases.atom",
		"the official extras' fallback feed is the repository's on github.com");
	check(extrasAtomUrl("guimaraeslucas/netzac") ==
		"https://github.com/guimaraeslucas/netzac/releases.atom",
		"a third-party extra falls back to its own repository's feed");
	const QByteArray feed = R"XML(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <link rel="alternate" type="text/html" href="https://github.com/o/extras/releases"/>
  <entry>
    <link rel="alternate" href="https://github.com/o/extras/releases/tag/hue-v0.2.0"/>
    <title>Hue 0.2.0</title>
  </entry>
  <entry>
    <link rel="alternate" href="https://github.com/o/extras/releases/tag/hue-v0.1.1"/>
    <title>Hue 0.1.1</title>
  </entry>
</feed>)XML";
	const ExtraRelease hueFeed =
		parseExtraReleasesAtom(feed, "o/extras", "hue-v", "zacos9-extra-hue", "amd64");
	check(hueFeed.valid && hueFeed.version == "0.2.0" && hueFeed.debUrl ==
		"https://github.com/o/extras/releases/download/hue-v0.2.0/"
		"zacos9-extra-hue_0.2.0_amd64.deb",
		"the feed's newest tag names the extra's package on github.com");
	check(!parseExtraReleasesAtom(feed, "o/extras", "steam-v", "zacos9-extra-steam", "amd64").valid,
		"another extra's tags are not its release");
	check(parseExtraReleasesAtom(feed, "", "hue-v", "zacos9-extra-hue", "amd64").debUrl ==
		"https://github.com/chromasystemprofessional/ZacOS-Extras/releases/download/"
		"hue-v0.2.0/zacos9-extra-hue_0.2.0_amd64.deb",
		"an empty repository means the official extras' own download URL");
	check(!parseExtraReleasesAtom("not xml", "o/extras", "hue-v", "zacos9-extra-hue", "amd64").valid,
		"a broken feed is no release");
	const QByteArray plusFeed = R"(<feed><entry><link rel="alternate")"
		R"( href="https://github.com/o/extras/releases/tag/hue-v0.3.0%2B1"/></entry></feed>)";
	const ExtraRelease plus =
		parseExtraReleasesAtom(plusFeed, "o/extras", "hue-v", "zacos9-extra-hue", "amd64");
	check(plus.valid && plus.version == "0.3.0+1" && plus.debUrl.endsWith(
			"hue-v0.3.0%2B1/zacos9-extra-hue_0.3.0+1_amd64.deb"),
		"a +tag stays encoded for its URL and decoded for the version");

	/* Qt's message stops at "server replied: " for HTTP/2: say what
	 * happened, and name a rate limit as one. */
	check(githubProblem(0, "", "").isEmpty(), "no HTTP answer: the reply's own message is used");
	check(githubProblem(403, "", "").contains("refused") &&
		githubProblem(403, "", "").contains("403"), "a refusal names its status");
	check(githubProblem(403, "", "0").contains("limiting"), "GitHub's hourly limit is named as one");
	check(githubProblem(429, "", "0").contains("limiting"), "and so is a 429");
	check(githubProblem(502, "Bad Gateway", "").contains("502") &&
		githubProblem(502, "Bad Gateway", "").contains("Bad Gateway"),
		"another HTTP error keeps its reason phrase when there is one");

	/* ---- the remote extras catalog ---- */
	check(!qEnvironmentVariableIsSet("ZACOS9_EXTRAS_CATALOG_URL") &&
		extrasCatalogUrl() == "https://raw.githubusercontent.com/"
			"chromasystemprofessional/ZacOS-Extras/main/extras.json",
		"the extras catalog comes from the ZacOS Extras repository");
	const QByteArray remoteJson = R"JSON({
		"version": 1,
		"categories": ["Featured", "Internet"],
		"items": [
			{ "id": "extra-x", "name": "X", "category": "Featured", "featured": true,
			  "blurb": "Does x.", "packages": ["zacos9-extra-x"], "extra": { "id": "x" } },
			{ "id": "not-an-extra", "name": "Nope", "category": "Internet", "packages": ["p"] },
			{ "id": "extra-bad", "name": "Bad", "category": "Extras", "packages": ["p"],
			  "extra": { "id": "../x" } },
			{ "id": "extra-two", "name": "Two", "category": "Extras", "packages": ["p", "q"],
			  "extra": { "id": "two" } },
			{ "id": "extra-path", "name": "Path", "category": "Extras",
			  "packages": ["../x"], "extra": { "id": "path" } },
			{ "id": "extra-x", "name": "Duplicate", "category": "Extras",
			  "packages": ["zacos9-extra-other"], "extra": { "id": "other" } },
			{ "id": "extra-y", "name": "Y", "category": "Extras",
			  "packages": ["zacos9-extra-y"], "extra": { "id": "y", "start": "zacos9-y" } }
		]
	})JSON";
	std::vector<StoreItem> remote;
	QString remoteError;
	check(parseExtrasCatalog(remoteJson, &remote, &remoteError) && remote.size() == 2,
		"the extras catalog keeps extras and leaves out the rest, duplicate ids included");
	check(remote[0].category == "Extras" && !remote[0].featured &&
		remote[0].extra == "x" && remote[0].source == "extra",
		"a remote extra is always in Extras, never Featured");
	check(remote[1].extraStart == "zacos9-y", "and keeps its start program");
	check(!parseExtrasCatalog("not json", &remote, &remoteError) && !remoteError.isEmpty(),
		"a broken reply is an error, not an empty catalog");
	check(!parseExtrasCatalog("[]", &remote, &remoteError) && !remoteError.isEmpty(),
		"a reply that isn't a catalog object is an error too");

	QTemporaryDir extraCacheDir;
	check(extraCacheDir.isValid(), "a directory for the extras cache");
	const QString extraCacheFile = extraCacheDir.path() + "/store/extras.json";
	qputenv("ZACOS9_EXTRAS_CATALOG_CACHE", extraCacheFile.toUtf8());
	check(extrasCatalogCacheFile() == extraCacheFile, "the cache file can be pointed elsewhere for tests");
	check(writeExtrasCatalogCache(remoteJson) && readExtrasCatalogCache() == remoteJson,
		"the extras catalog is cached, making its directory when it is missing");
	qunsetenv("ZACOS9_EXTRAS_CATALOG_CACHE");

	/* Classic Applications installs the Illustrator 9 workspace itself;
	 * it must not also be offered as an Extras option. */
	qputenv("ZACOS9_STORE_CATALOG", (sourceTreePath("assets") + "/store/catalog.json").toUtf8());
	bool hasIllustrator = false;
	for (const StoreItem &item : storeItems()) {
		hasIllustrator = hasIllustrator || item.id == "extra-illustrator9";
	}
	check(!hasIllustrator, "Illustrator 9 is not offered in Extras; Classic installs its workspace");

	/* ---- the catalog's Desktop alias, made and taken away as the app is --- */
	QTemporaryDir aliasRoot;
	QDir().mkpath(aliasRoot.path() + "/Desktop");
	const QString desktop = aliasRoot.path() + "/Desktop";
	const QString target = aliasRoot.path() + "/netzac.desktop";
	QFile targetFile(target);
	check(targetFile.open(QIODevice::WriteOnly) &&
		targetFile.write("[Desktop Entry]\nType=Application\nName=Netzac\nExec=true\n") > 0,
		"a stand-in desktop entry for the alias to point at");
	targetFile.close();
	StoreItem aliasItem;
	aliasItem.name = "Netzac";
	aliasItem.extraAliasName = "Browse the Web";
	aliasItem.extraAliasApp = "netzac.desktop";
	QString aliasError;
	check(createExtraDesktopAlias(aliasItem, &aliasError, desktop, target),
		"an extra's catalog alias is made on the Desktop");
	const QString aliasPath = desktop + "/Browse the Web";
	check(QFileInfo(aliasPath).isSymLink() && aliasResolve(aliasPath).state == AliasState::Ok,
		"and it is a Finder alias that resolves");
	check(createExtraDesktopAlias(aliasItem, &aliasError, desktop, target) &&
		!QFileInfo(desktop + "/Browse the Web 2").exists(),
		"making it again leaves the one alias alone");
	QFile blocker(desktop + "/Browse the Web 3");
	blocker.open(QIODevice::WriteOnly);
	blocker.close();
	aliasItem.extraAliasName = "Browse the Web 3";
	check(!createExtraDesktopAlias(aliasItem, &aliasError, desktop, target) &&
		QFileInfo(desktop + "/Browse the Web 3").isFile() &&
		!QFileInfo(desktop + "/Browse the Web 3").isSymLink(),
		"an item already on the Desktop is never overwritten");
	aliasItem.extraAliasName = "Browse the Web";
	QFile::remove(target); /* the package is removed before its alias is */
	removeExtraDesktopAlias(aliasItem, target, desktop);
	check(!QFileInfo(aliasPath).isSymLink() && !QFileInfo(aliasPath).exists(),
		"removing the extra takes its alias away");

	/* ---- the helper's own validation, run directly, never through pkexec --- */
	QString out;
	check(runHelper({ "installed", "bash" }, &out) == 0 && out.contains("bash\tyes"),
		"\"installed\" finds a package that really is (bash, always present)");
	check(runHelper({ "installed", "no-such-package-xyz" }, &out) == 0 &&
		out.contains("no-such-package-xyz\tno"),
		"and says no for one that isn't, rather than failing");

	check(runHelper({ "install" }) != 0, "install with no package named is refused");
	check(runHelper({ "install", "--reinstall" }) != 0,
		"a package name starting with '-' is refused (it would be read as an apt option)");
	check(runHelper({ "install", "pkg; rm -rf /" }) != 0,
		"a package name with shell metacharacters is refused");
	check(runHelper({ "install", "pkg a" }) != 0, "a package name with a space is refused");
	check(runHelper({ "remove", "-y" }) != 0, "the same validation guards remove, not just install");
	/* A validly-named package that doesn't exist: validation lets it
	 * through, and it fails for apt's own reason (no such package, or,
	 * running as root, no privilege check to even get that far) rather
	 * than ours. Picked never to collide with a real package, so this
	 * can't accidentally install or remove anything real even if this
	 * test is ever run as root. */
	check(runHelper({ "install", "zzz-not-a-real-debian-package-zzz" }) != 0,
		"a validly-named package reaches apt, which is where it then fails");

	QTextStream(stdout) << (fails ? QString("%1 failed\n").arg(fails) : QStringLiteral("all passed\n"));
	return fails ? 1 : 0;
}
