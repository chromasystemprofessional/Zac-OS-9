/*
 * Font Manager's choices (shell/fontsettings/fontchoice.cpp): the faces
 * installed, by family and style; the defaults before any choice; a face
 * installed later is new and off; one removed is forgotten, so it is new
 * again when it comes back; the required faces; and the Fontconfig file
 * written from the choices. ZacOS 9's own fonts (assets/fonts) and DejaVu
 * Sans Mono (fonts-dejavu-core, a build dependency) in a folder of the
 * test's own stand in for the system's fonts.
 */
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>

#include "fontchoice.h"

static int fails;
static void check(bool ok, const char *what) {
	std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

/* Fontconfig trusts a folder's cache while the folder's time is unchanged,
 * which a file added within the same second doesn't change (apt runs
 * fc-cache after fonts change; the test drops the cache instead). */
static QList<FontFace> facesNow(const QString &cache) {
	QDir(cache).removeRecursively();
	return installedFaces(false);
}

static const FontFace *find(const QList<FontFace> &faces, const QString &key) {
	for (const FontFace &f : faces) {
		if (f.key() == key) {
			return &f;
		}
	}
	return nullptr;
}

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	const QString assets = QString::fromLocal8Bit(argv[1]);
	const QString mono = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf";
	const QString monoBold = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf";
	if (!QFile::exists(mono) || !QFile::exists(monoBold)) {
		std::printf("skip: DejaVu Sans Mono isn't installed\n");
		return 77;
	}
	QTemporaryDir tmp;
	const QString root = tmp.path() + "/fonts";
	QDir().mkpath(root);
	QFile::copy(assets + "/ZacOS9System-Regular.ttf", root + "/ZacOS9System-Regular.ttf");
	QFile::copy(assets + "/ZacOS9Views-Regular.ttf", root + "/ZacOS9Views-Regular.ttf");
	QFile::copy(assets + "/Cloecoal-Regular.ttf", root + "/Cloecoal-Regular.ttf");
	QFile::copy(assets + "/Cloecoal-Italic.ttf", root + "/Cloecoal-Italic.ttf");
	QFile::copy(mono, root + "/DejaVuSansMono.ttf");
	QFile conf(tmp.path() + "/fonts.conf");
	conf.open(QIODevice::WriteOnly);
	conf.write(QString("<?xml version=\"1.0\"?><fontconfig><dir>%1</dir><cachedir>%2/cache</cachedir></fontconfig>")
		.arg(root, tmp.path()).toUtf8());
	conf.close();
	qputenv("ZACOS9_FONTS_CONF", conf.fileName().toUtf8());
	qputenv("ZACOS9_FONTS_ROOT", root.toUtf8());
	qputenv("XDG_CONFIG_HOME", (tmp.path() + "/config").toUtf8());

	QList<FontFace> faces = facesNow(tmp.path() + "/cache");
	check(faces.size() == 5, "each face installed, by family and style");
	const FontFace *system = find(faces, "ZacOS 9 System\tRegular");
	const FontFace *dejavu = find(faces, "DejaVu Sans Mono\tBook");
	const FontFace *cloecoal = find(faces, "Cloecoal\tRegular");
	const FontFace *cloecoalItalic = find(faces, "Cloecoal\tItalic");
	check(system && system->required && !system->mono, "ZacOS 9 System: required, not monospaced");
	check(dejavu && !dejavu->required && dejavu->mono, "DejaVu Sans Mono: optional, monospaced");
	check(cloecoal && cloecoalItalic && cloecoal->required && cloecoalItalic->required &&
		!cloecoal->mono, "Cloecoal Regular and Italic: required, not monospaced");

	/* Before any choice: what ZacOS accepted before, every face seen. */
	FontChoice choice = loadFontChoice(faces);
	check(choice.used.contains("DejaVu Sans Mono\tBook") &&
		choice.used.contains("Cloecoal\tRegular") && choice.used.contains("Cloecoal\tItalic") &&
		choice.seen.size() == 5,
		"the shipped families are used at first, and all is seen");
	QString error;
	check(saveFontChoice(choice, faces, &error), "the choice is saved");
	QFile written(fontChoiceConfPath());
	written.open(QIODevice::ReadOnly);
	const QString xml = QString::fromUtf8(written.readAll());
	check(xml.contains("<patelt name=\"file\"><string>" + root + "/DejaVuSansMono.ttf</string></patelt>"
		"<patelt name=\"index\"><int>0</int></patelt>"),
		"the Fontconfig file accepts each used face by its file and place in it");
	check(!xml.contains("ZacOS 9 System"), "required faces are zacos9-fonts.conf's, not repeated");

	/* A face installed later: new, off. */
	QFile::copy(monoBold, root + "/DejaVuSansMono-Bold.ttf");
	faces = facesNow(tmp.path() + "/cache");
	choice = loadFontChoice(faces);
	check(faces.size() == 6 && !choice.seen.contains("DejaVu Sans Mono\tBold") &&
		!choice.used.contains("DejaVu Sans Mono\tBold"), "a face installed later is new and off");

	/* Turned off, removed, installed again: new again. */
	choice.used.remove("DejaVu Sans Mono\tBook");
	choice.seen.insert("DejaVu Sans Mono\tBold");
	QFile::remove(root + "/DejaVuSansMono.ttf");
	faces = facesNow(tmp.path() + "/cache");
	pruneFontChoice(&choice, faces);
	saveFontChoice(choice, faces, &error);
	check(!choice.seen.contains("DejaVu Sans Mono\tBook"), "a removed face is forgotten");
	QFile::copy(mono, root + "/DejaVuSansMono.ttf");
	faces = facesNow(tmp.path() + "/cache");
	choice = loadFontChoice(faces);
	check(!choice.seen.contains("DejaVu Sans Mono\tBook") && !choice.used.contains("DejaVu Sans Mono\tBook"),
		"installed again, it is new and off");
	check(choice.seen.contains("DejaVu Sans Mono\tBold"), "the rest is remembered");

	check(requiredFace("Noto Sans CJK JP", "Regular") && requiredFace("Noto Sans CJK JP", "Bold") &&
		!requiredFace("Noto Sans CJK JP", "Thin") && requiredFace("DejaVu Sans", "Book") &&
		requiredFace("Noto Sans Arabic", "Regular") && requiredFace("Cloecoal", "Regular") &&
		!requiredFace("Noto Serif CJK JP", "Regular"),
		"the system font's Regular and Bold, DejaVu Sans, Noto Sans Arabic and Cloecoal are required");
	return fails ? 1 : 0;
}
