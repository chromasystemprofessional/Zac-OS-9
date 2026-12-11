#pragma once

#include <QString>
#include <QStringList>
#include <vector>

/* One face on the disc, and where its installable file is. `file` is a
 * cached .ttf/.otf/.pfb (or a file on a plain folder source); `source` is
 * the Mac path or file it came from, for the window's detail line. */
struct CatalogFont {
	QString family, style, fullName, file, source, format;
	int index = 0;
	qint64 bytes = 0;
};

/* The faces read from one disc or folder, grouped the way the window
 * shows them. */
struct Catalog {
	QString volume, image, error;
	int totalFiles = 0, fontCount = 0, familyCount = 0, bitmapCount = 0, unreadable = 0;
	int readErrors = 0; /* bad sectors the reader had to skip */
	QStringList unreadableList;
	std::vector<CatalogFont> fonts;
	QStringList families;

	void rebuild();
	/* The font rows of a family, in style order. */
	std::vector<int> styles(const QString &family) const;
	const CatalogFont *fontAt(int familyRow, int styleRow) const;
	/* This family's installable files, once each (a collection is one). */
	QStringList familyFiles(int familyRow) const;
};

/* Read the manifest tools/mac-fonts.py wrote into cacheDir. */
bool catalogLoadManifest(const QString &manifestPath, Catalog *catalog, QString *error);
/* Read a plain folder of font files (a Windows or ISO disc, or a folder
 * on this computer) with Fontconfig's own reader. */
bool catalogScanFolder(const QString &path, Catalog *catalog, QString *error);
/* Where a source's scan is cached: <cache>/zacos9/font-case/<key>. */
QString catalogCacheDir(const QString &source, const QString &name);
/* Copy files into the user Fonts folder, never overwriting a different
 * font: a name already taken gets "-2". Completes with what it copied
 * and what it left alone because the same file was already there. */
bool catalogInstall(const QStringList &files, QStringList *installed,
	QStringList *skipped, QString *error);
