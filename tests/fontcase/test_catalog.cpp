/* Font Case's model: reading a scan's manifest, grouping its faces, and
 * installing them without overwriting a different font of the same name. */

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>

#include "catalog.h"
#include "fonts.h"

static int failures = 0;

static void check(bool ok, const char *message) {
	QTextStream(stdout) << (ok ? "ok    " : "FAIL  ") << message << '\n';
	failures += !ok;
}

static void writeFile(const QString &path, const QByteArray &data) {
	QFile file(path);
	check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "write fixture");
}

int main(int argc, char **argv) {
	QTemporaryDir root;
	if (!root.isValid()) {
		QTextStream(stderr) << "no temporary folder\n";
		return 1;
	}
	/* userFontsPath() follows XDG_DATA_HOME; set it before Qt looks. */
	qputenv("XDG_DATA_HOME", (root.path() + "/data").toUtf8());
	qputenv("HOME", (root.path() + "/home").toUtf8());
	QCoreApplication app(argc, argv);

	const QString cache = root.path() + "/cache";
	QDir().mkpath(cache + "/fonts");
	writeFile(cache + "/fonts/alpha-regular.pfb", "regular");
	writeFile(cache + "/fonts/alpha-bold.pfb", "bold");
	writeFile(cache + "/fonts/beta.pfb", "beta");

	QJsonObject fontAlphaRegular {
		{ "family", "Alpha" }, { "style", "Regular" }, { "fullname", "Alpha Regular" },
		{ "source", "A/Alpha" }, { "format", "Type 1" }, { "file", "alpha-regular.pfb" },
	};
	QJsonObject fontAlphaBold {
		{ "family", "Alpha" }, { "style", "Bold" }, { "fullname", "Alpha Bold" },
		{ "source", "A/AlphaBold" }, { "format", "Type 1" }, { "file", "alpha-bold.pfb" },
	};
	QJsonObject fontBeta {
		{ "family", "Beta" }, { "style", "Regular" }, { "fullname", "Beta Regular" },
		{ "source", "B/Beta" }, { "format", "Type 1" }, { "file", "beta.pfb" },
	};
	QJsonObject manifest {
		{ "version", 1 }, { "volume", "Test Disc" }, { "image", "/dev/null" },
		{ "total_files", 3 }, { "font_count", 3 }, { "family_count", 2 },
		{ "bitmap_count", 0 }, { "unreadable_count", 0 },
		{ "fonts", QJsonArray { fontAlphaRegular, fontAlphaBold, fontBeta } },
	};
	QFile out(cache + "/manifest.json");
	check(out.open(QIODevice::WriteOnly), "write the manifest");
	out.write(QJsonDocument(manifest).toJson());
	out.close();

	Catalog catalog;
	QString error;
	check(catalogLoadManifest(cache + "/manifest.json", &catalog, &error), "read a manifest");
	check(catalog.fontCount == 3 && catalog.familyCount == 2, "the counts are the manifest's");
	check(catalog.families == QStringList({ "Alpha", "Beta" }), "families are grouped and sorted");
	check(catalog.fontAt(0, 0) && catalog.fontAt(0, 0)->style == "Regular",
		"Regular is the first style");
	check(catalog.fontAt(0, 1) && catalog.fontAt(0, 1)->style == "Bold",
		"Bold follows Regular");
	check(catalog.fontAt(1, 0) && catalog.fontAt(1, 0)->family == "Beta",
		"the second family's row is found");
	check(catalog.fontAt(0, 2) == nullptr, "a row past the styles is empty");
	check(catalog.familyFiles(0).size() == 2, "a family offers each of its files");
	check(catalog.fontAt(0, 0)->file.endsWith("/fonts/alpha-regular.pfb"),
		"a relative file is resolved beside the manifest");

	/* Installing copies; the same bytes are skipped, a different font of
	 * the same name gets its own file rather than replacing the first. */
	const QString source = root.path() + "/source";
	QDir().mkpath(source);
	writeFile(source + "/Alpha.pfb", "one");
	QStringList installed, skipped;
	const QString fonts = userFontsPath();
	check(fonts.startsWith(root.path()), "the test Fonts folder is under its own home");
	if (!fonts.startsWith(root.path())) {
		return 1; /* never write into the person's real Fonts folder */
	}
	check(catalogInstall({ source + "/Alpha.pfb" }, &installed, &skipped, &error),
		"install a font");
	check(QFileInfo::exists(fonts + "/Alpha.pfb"), "the font lands in the Fonts folder");
	installed.clear();
	skipped.clear();
	check(catalogInstall({ source + "/Alpha.pfb" }, &installed, &skipped, &error) &&
		installed.isEmpty() && skipped.size() == 1,
		"installing the same font again is a no-op");
	QDir().mkpath(root.path() + "/other");
	writeFile(root.path() + "/other/Alpha.pfb", "two");
	installed.clear();
	skipped.clear();
	check(catalogInstall({ root.path() + "/other/Alpha.pfb" }, &installed, &skipped, &error),
		"a same-named different font installs too");
	check(QFileInfo::exists(fonts + "/Alpha-2.pfb"), "it gets a distinct name");
	QFile kept(fonts + "/Alpha.pfb");
	check(kept.open(QIODevice::ReadOnly) && kept.readAll() == "one",
		"the first font is not overwritten");

	return failures ? 1 : 0;
}
