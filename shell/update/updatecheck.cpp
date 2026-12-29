#include "updatecheck.h"
#include "process.h"
#include "tr.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>
#include <QXmlStreamReader>

#include <cstring>

static const char DEFAULT_REPO[] = "chromasystemprofessional/Zac-OS-9";

QString updateRepo() {
	const QString env = qEnvironmentVariable("ZACOS9_UPDATE_REPO");
	return env.isEmpty() ? QString::fromLatin1(DEFAULT_REPO) : env;
}

QString updateReleaseUrl() {
	const QString env = qEnvironmentVariable("ZACOS9_UPDATE_URL");
	return env.isEmpty() ? "https://api.github.com/repos/" + updateRepo() + "/releases/latest" : env;
}

QString updateAtomUrl() {
	return "https://github.com/" + updateRepo() + "/releases.atom";
}

QString updateAssetsUrl(const QString &tag) {
	return "https://github.com/" + updateRepo() + "/releases/expanded_assets/" + tag;
}

QString updateSumsUrl(const QString &tag) {
	return "https://github.com/" + updateRepo() + "/releases/download/" + tag + "/SHA256SUMS";
}

Release parseRelease(const QByteArray &json, const QString &arch) {
	Release r;
	const QJsonObject o = QJsonDocument::fromJson(json).object();
	QString tag = o.value("tag_name").toString();
	if (tag.startsWith('v') || tag.startsWith('V')) {
		tag.remove(0, 1);
	}
	/* Only what Debian can call a version reaches dpkg and the window. */
	static const QRegularExpression versionRe("^[0-9][A-Za-z0-9.+~-]*$");
	if (!versionRe.match(tag).hasMatch()) {
		return r;
	}
	r.version = tag;
	r.tag = o.value("tag_name").toString();
	r.name = o.value("name").toString();
	if (r.name.isEmpty()) {
		r.name = o.value("tag_name").toString();
	}
	r.notes = o.value("body").toString();
	const QString suffix = "_" + arch + ".deb";
	/* The metapackage first, then the packages it needs, then the
	 * optional Executor 2000 and Claris Emailer packages. A release
	 * before the 1.18.28 split has only the first; older sprints before
	 * Executor 2000 have no executor package. */
	static const char *const prefixes[] = { "zacos9_", "zacos9-session_",
		"zacos9-greeter_", "zacos9-executor_", "zacos9-claris-emailer_" };
	bool have_main = false;
	for (const char *prefix : prefixes) {
		for (const QJsonValue &v : o.value("assets").toArray()) {
			const QJsonObject a = v.toObject();
			const QString name = a.value("name").toString();
			/* The release also carries a stable alias for the Claris
			 * Emailer setup download; the updater wants the versioned
			 * package, not that alias. */
			const QString stable = QString::fromLatin1(prefix) + arch + ".deb";
			if (!name.startsWith(prefix) || !name.endsWith(suffix) ||
					name == stable) {
				continue;
			}
			const QString url = a.value("browser_download_url").toString();
			if (!url.startsWith("https://")) {
				continue;
			}
			ReleasePackage package;
			package.name = name;
			package.package = QString::fromLatin1(prefix);
			package.package.chop(1); /* trailing underscore */
			package.url = url;
			const QString digest = a.value("digest").toString();
			if (digest.startsWith("sha256:")) {
				package.sha256 = digest.mid(7).toLower();
			}
			r.packages.push_back(package);
			if (strcmp(prefix, "zacos9_") == 0) {
				have_main = true;
			}
			break;
		}
	}
	if (have_main) {
		r.valid = true;
	}
	return r;
}

/* The Atom feed carries a release's notes as HTML; What's New draws plain
 * text. Only the tags the feed actually uses need handling. */
static QString htmlToText(QString html) {
	/* GitHub hard-wraps its notes with <br> and a newline: one line break,
	 * not two. List items are one per line, as the API's Markdown has them;
	 * paragraphs keep their blank line. */
	html.replace(QRegularExpression("<br\\s*/?>\\r?\\n", QRegularExpression::CaseInsensitiveOption), "\n");
	html.replace(QRegularExpression("</li>\\r?\\n", QRegularExpression::CaseInsensitiveOption), "</li>");
	html.replace(QRegularExpression("<br\\s*/?>", QRegularExpression::CaseInsensitiveOption), "\n");
	html.replace(QRegularExpression("</(?:p|div|li|h[1-6])>", QRegularExpression::CaseInsensitiveOption), "\n");
	html.replace(QRegularExpression("<li[^>]*>", QRegularExpression::CaseInsensitiveOption), "• ");
	html.remove(QRegularExpression("<[^>]*>"));
	html.replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"")
		.replace("&#39;", "'").replace("&apos;", "'").replace("&amp;", "&");
	/* Numeric entities (typographic quotes, say) that XML left alone. */
	static const QRegularExpression entity("&#(x?)([0-9a-fA-F]+);");
	QString out;
	int pos = 0;
	auto entities = entity.globalMatch(html);
	while (entities.hasNext()) {
		const auto m = entities.next();
		out += html.mid(pos, m.capturedStart() - pos);
		bool ok = false;
		char32_t code = m.captured(2).toUInt(&ok, m.captured(1).isEmpty() ? 10 : 16);
		out += ok && code <= 0x10FFFF ? QString::fromUcs4(&code, 1) : m.captured(0);
		pos = m.capturedEnd();
	}
	out += html.mid(pos);
	while (out.contains("\n\n\n")) {
		out.replace("\n\n\n", "\n\n");
	}
	return out.trimmed();
}

Release parseReleaseAtom(const QByteArray &xml) {
	QXmlStreamReader x(xml);
	QString link, content, title;
	bool inEntry = false;
	while (!x.atEnd()) {
		const QXmlStreamReader::TokenType token = x.readNext();
		if (token == QXmlStreamReader::StartElement) {
			if (x.name() == QLatin1String("entry")) {
				inEntry = true;
			} else if (inEntry && x.name() == QLatin1String("link") &&
					x.attributes().value("rel") == QLatin1String("alternate")) {
				link = x.attributes().value("href").toString();
			} else if (inEntry && x.name() == QLatin1String("title") && title.isEmpty()) {
				title = x.readElementText();
			} else if (inEntry && x.name() == QLatin1String("content") && content.isEmpty()) {
				content = x.readElementText();
			}
		} else if (token == QXmlStreamReader::EndElement && x.name() == QLatin1String("entry")) {
			break; /* the feed is newest first: only the first entry matters */
		}
	}
	Release r;
	const int at = link.indexOf(QLatin1String("/releases/tag/"));
	if (x.hasError() || at < 0) {
		return r;
	}
	r.tag = link.mid(at + int(sizeof("/releases/tag/") - 1));
	/* A tag with "+" (a fork's 1.18.46+ja1) is percent-encoded in the
	 * link; URLs want it that way, dpkg wants the version decoded. */
	QString version = QUrl::fromPercentEncoding(r.tag.toUtf8());
	if (version.startsWith('v') || version.startsWith('V')) {
		version.remove(0, 1);
	}
	static const QRegularExpression versionRe("^[0-9][A-Za-z0-9.+~-]*$");
	if (!versionRe.match(version).hasMatch()) {
		return r;
	}
	r.version = version;
	r.name = title.isEmpty() ? r.tag : title;
	r.notes = htmlToText(content);
	r.valid = true;
	return r;
}

std::vector<ReleasePackage> parseReleaseAssets(const QByteArray &html, const QString &arch) {
	/* The page links every asset as /OWNER/REPO/releases/download/TAG/NAME.
	 * Turning those into the API's shape lets parseRelease() do the
	 * filtering and ordering, so both sources agree on a release. */
	static const QRegularExpression linkRe(
		"href=\"(/[^\"]*?/releases/download/[^\"/]+/([^\"/]+))\"");

	QJsonArray assets;
	auto links = linkRe.globalMatch(QString::fromUtf8(html));
	while (links.hasNext()) {
		const auto m = links.next();
		QJsonObject asset;
		asset.insert("name", m.captured(2));
		asset.insert("browser_download_url", "https://github.com" + m.captured(1));
		assets.append(asset);
	}
	QJsonObject root;
	root.insert("tag_name", "v0.0.0"); /* parseRelease checks its shape, not this */
	root.insert("assets", assets);
	const Release release = parseRelease(QJsonDocument(root).toJson(), arch);
	return release.valid ? release.packages : std::vector<ReleasePackage>{};
}

QString releaseSha256(const QByteArray &sums, const QString &name) {
	for (const QByteArray &line : sums.split('\n')) {
		const QString text = QString::fromLatin1(line).trimmed();
		const int space = text.indexOf(QRegularExpression("\\s"));
		if (space <= 0) {
			continue;
		}
		QString listed = text.mid(space).trimmed();
		if (listed.startsWith('*')) {
			listed.remove(0, 1); /* sha256sum -b marks binary mode */
		}
		if (listed == name) {
			return text.left(space).toLower();
		}
	}
	return QString();
}

const ReleasePackage *findReleasePackage(const Release &release, const QString &package) {
	for (const ReleasePackage &candidate : release.packages) {
		if (candidate.package == package) {
			return &candidate;
		}
	}
	return nullptr;
}

std::vector<ReleasePackage> missingReleasePackages(const Release &release,
		const QString &installedZacos, const QString &installedExecutor) {
	std::vector<ReleasePackage> missing;
	if (release.version != installedZacos || !installedExecutor.isEmpty()) {
		return missing;
	}
	if (const ReleasePackage *executor =
			findReleasePackage(release, QStringLiteral("zacos9-executor"))) {
		missing.push_back(*executor);
	}
	return missing;
}

std::vector<DebianUpdate> parseAptSimulation(const QString &out) {
	/* "Inst libfoo1 [1.2-1] (1.2-2 Debian-Security:13/stable-security [amd64])"
	 * "Inst linux-image-6.12.9-amd64 (6.12.9-1 Debian:13.1/stable [amd64])" */
	static const QRegularExpression inst(R"(^Inst (\S+)(?: \[([^\]]+)\])? \((\S+))");
	std::vector<DebianUpdate> updates;
	for (const QString &line : out.split('\n')) {
		const auto m = inst.match(line);
		if (m.hasMatch()) {
			updates.push_back({ m.captured(1), m.captured(2), m.captured(3) });
		}
	}
	return updates;
}

/* A short local command (dpkg's own), run to the end while the event loop
 * keeps going: never QProcess::waitForFinished(), which has deadlocked in
 * this desktop's Qt/Wayland programs (see CLAUDE.md). */
static QString runQuiet(const QString &program, const QStringList &args, int *code = nullptr) {
	const ProcessResult r = runProcess(program, args);
	if (code) {
		*code = r.started && !r.crashed ? r.exitCode : -1;
	}
	return QString::fromUtf8(r.out).trimmed();
}

bool versionNewer(const QString &a, const QString &b) {
	if (a.isEmpty()) {
		return false;
	}
	if (b.isEmpty()) {
		return true;
	}
	int code = -1;
	runQuiet("dpkg", { "--compare-versions", a, "gt", b }, &code);
	return code == 0;
}

QString debianCheckProblem(int refreshCode, int simulateCode, const QString &error) {
	if (simulateCode != 0) {
		return tr9("Couldn’t look for Debian updates: %1.").arg(
			error.isEmpty() ? tr9("apt didn’t finish") : error);
	}
	if (refreshCode != 0) {
		/* Not an administrator, offline, or a mirror down: the lists are
		 * the last ones fetched, and may miss updates since. */
		return tr9("Debian’s list of updates couldn’t be fetched, so this is as of the last time it was.");
	}
	return QString();
}

std::vector<InstalledExtra> parseInstalledExtras(const QString &dpkgQuery) {
	static const QString prefix = QStringLiteral("zacos9-extra-");
	std::vector<InstalledExtra> out;
	for (const QString &line : dpkgQuery.split('\n')) {
		const QStringList fields = line.split('\t');
		if (fields.size() < 3 || fields[1] != "install ok installed" ||
				!fields[0].startsWith(prefix) || fields[0].size() == prefix.size()) {
			continue;
		}
		out.push_back({ fields[0], fields[0].mid(prefix.size()), fields[2] });
	}
	return out;
}

std::vector<InstalledExtra> installedExtras() {
	return parseInstalledExtras(runQuiet("dpkg-query",
		{ "-W", "-f=${Package}\\t${Status}\\t${Version}\\n", "zacos9-extra-*" }));
}

QString installedVersion(const QString &package) {
	int code = -1;
	const QString out = runQuiet("dpkg-query", { "-W", "-f=${Status}\t${Version}", package }, &code);
	if (code != 0 || !out.startsWith("install ok installed\t")) {
		return {};
	}
	return out.section('\t', 1);
}

QString whatsnewNotesDir() {
	const QString env = qEnvironmentVariable("ZACOS9_WHATSNEW_DIR");
	return env.isEmpty() ? QStringLiteral("/usr/share/zacos9/whatsnew") : env;
}

QString whatsnewNotesFile(const QString &version) {
	return whatsnewNotesDir() + "/" + version + ".txt";
}

QString whatsnewSeenFile() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
		"/zacos9/whatsnew-seen";
}

bool whatsnewShouldShow(const QString &installed, const QString &seen) {
	if (installed.isEmpty()) {
		return false;
	}
	if (seen.isEmpty()) {
		return true;
	}
	return versionNewer(installed, seen);
}

bool zacosSessionAllowed(const QByteArray &desktop) {
	return desktop.split(':').contains(QByteArrayLiteral("ZacOS9"));
}

QString debArchitecture() {
	const QString arch = runQuiet("dpkg", { "--print-architecture" });
	return arch.isEmpty() ? QStringLiteral("amd64") : arch;
}
