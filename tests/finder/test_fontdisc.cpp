/* Font-disc detection: a folder with a collection, and an unmounted HFS
 * volume whose label is the only clue (Font Folio's Mac suitcases have no
 * data fork to count). */

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>

#include "fontdisc.h"

static int failures = 0;

static void check(bool ok, const char *message) {
	QTextStream(stdout) << (ok ? "ok    " : "FAIL  ") << message << '\n';
	failures += !ok;
}

static void makeFile(const QString &path, const QByteArray &data) {
	QFile file(path);
	check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "write fixture");
}

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	/* Manual probe: test-font-disc [MOUNT] DEVICE */
	if (argc >= 2) {
		const QString mount = argc >= 3 ? QString::fromLocal8Bit(argv[1]) : QString();
		const QString device = QString::fromLocal8Bit(argv[argc - 1]);
		FontDisc disc;
		const bool found = fontDiscLook(mount, device, &disc);
		QTextStream(stdout) << (found ? "font disc: " : "not a font disc: ")
			<< disc.name << " fonts=" << disc.fontCount
			<< " mac=" << (disc.mac ? 1 : 0) << " open=" << disc.openPath() << '\n';
		return found ? 0 : 1;
	}
	QTemporaryDir root;
	if (!root.isValid()) {
		return 1;
	}

	/* A data disc with a font folder. */
	const QString collection = root.path() + "/collection";
	QDir().mkpath(collection + "/Fonts");
	for (int i = 0; i < 12; ++i) {
		makeFile(collection + "/Fonts/Font" + QString::number(i) + ".ttf", "font");
	}
	FontDisc disc;
	check(fontDiscLook(collection, {}, &disc), "a folder of fonts is a font disc");
	check(disc.fontCount == 10, "the look stops after ten fonts");
	check(!disc.mac && disc.openPath() == collection, "a data disc opens as a folder");

	const QString few = root.path() + "/few";
	QDir().mkpath(few);
	makeFile(few + "/One.ttf", "font");
	makeFile(few + "/Two.otf", "font");
	check(!fontDiscLook(few, {}, &disc), "a couple of loose fonts are not a collection");

	/* An unmounted Mac volume: the volume header carries the label. */
	const QString image = root.path() + "/font-disc.img";
	QByteArray hfs(4096, '\0');
	hfs[1024] = 'B';
	hfs[1025] = 'D';
	const QByteArray label = "Font Folio 8.0 [fonts only]";
	hfs.replace(1024 + 36, label.size(), label);
	makeFile(image, hfs);
	check(fontDiscLook({}, image, &disc), "an unmounted font-labelled HFS disc is found");
	check(disc.mac && disc.device == image && disc.openPath() == image,
		"a Mac disc opens through its device");
	check(disc.name == QString::fromLatin1(label), "the HFS volume name is its label");

	const QString plain = root.path() + "/plain.img";
	QByteArray other(4096, '\0');
	other[1024] = 'B';
	other[1025] = 'D';
	makeFile(plain, other);
	check(!fontDiscLook({}, plain, &disc), "an HFS disc with an unrelated label is not a font disc");

	return failures ? 1 : 0;
}
