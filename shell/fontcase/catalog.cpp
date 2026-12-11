#include "catalog.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <algorithm>

#include "fonts.h"

namespace {
/* Regular first, then the usual next styles; the rest alphabetically. */
int styleRank(const QString &style) {
	static const QStringList order = {
		"Regular", "Roman", "Book", "Normal", "Medium", "Italic", "Oblique",
		"Bold", "Bold Italic", "Bold Oblique", "Light", "Light Italic",
		"Semibold", "Semibold Italic", "Black", "Black Italic"
	};
	const int at = order.indexOf(style);
	return at < 0 ? order.size() : at;
}

QString formatFor(const QString &suffix) {
	const QString s = suffix.toLower();
	if (s == "pfb" || s == "pfa") {
		return "Type 1";
	}
	if (s == "otf") {
		return "OpenType";
	}
	if (s == "otc") {
		return "OpenType collection";
	}
	if (s == "ttc") {
		return "TrueType collection";
	}
	return "TrueType";
}

QString uniqueTarget(const QString &directory, const QString &name) {
	QFileInfo info(name);
	const QString stem = info.completeBaseName();
	const QString suffix = info.suffix().isEmpty() ? QString() : "." + info.suffix();
	QString candidate = name;
	for (int number = 2; QFileInfo::exists(directory + "/" + candidate); ++number) {
		candidate = stem + "-" + QString::number(number) + suffix;
	}
	return directory + "/" + candidate;
}

bool sameContents(const QString &a, const QString &b) {
	QFile one(a), two(b);
	if (!one.open(QIODevice::ReadOnly) || !two.open(QIODevice::ReadOnly)) {
		return false;
	}
	if (one.size() != two.size()) {
		return false;
	}
	QCryptographicHash first(QCryptographicHash::Sha256), second(QCryptographicHash::Sha256);
	if (!first.addData(&one) || !second.addData(&two)) {
		return false;
	}
	return first.result() == second.result();
}
}

void Catalog::rebuild() {
	families.clear();
	QSet<QString> seen;
	for (const CatalogFont &font : fonts) {
		if (!seen.contains(font.family)) {
			seen.insert(font.family);
			families << font.family;
		}
	}
	std::sort(families.begin(), families.end(),
		[](const QString &a, const QString &b) { return QString::localeAwareCompare(a, b) < 0; });
	fontCount = static_cast<int>(fonts.size());
	familyCount = static_cast<int>(families.size());
}

std::vector<int> Catalog::styles(const QString &family) const {
	std::vector<int> rows;
	for (size_t i = 0; i < fonts.size(); ++i) {
		if (fonts[i].family == family) {
			rows.push_back(static_cast<int>(i));
		}
	}
	std::sort(rows.begin(), rows.end(), [this](int a, int b) {
		const int rankA = styleRank(fonts[a].style), rankB = styleRank(fonts[b].style);
		return rankA != rankB ? rankA < rankB :
			QString::localeAwareCompare(fonts[a].style, fonts[b].style) < 0;
	});
	return rows;
}

const CatalogFont *Catalog::fontAt(int familyRow, int styleRow) const {
	if (familyRow < 0 || familyRow >= families.size()) {
		return nullptr;
	}
	const std::vector<int> rows = styles(families[familyRow]);
	if (styleRow < 0 || styleRow >= static_cast<int>(rows.size())) {
		return nullptr;
	}
	return &fonts[rows[styleRow]];
}

QStringList Catalog::familyFiles(int familyRow) const {
	QStringList files;
	if (familyRow < 0 || familyRow >= families.size()) {
		return files;
	}
	for (int row : styles(families[familyRow])) {
		const CatalogFont &font = fonts[row];
		if (!font.file.isEmpty() && !files.contains(font.file)) {
			files << font.file;
		}
	}
	return files;
}

bool catalogLoadManifest(const QString &manifestPath, Catalog *catalog, QString *error) {
	QFile file(manifestPath);
	if (!file.open(QIODevice::ReadOnly)) {
		if (error) {
			*error = "The font catalog could not be read: " + manifestPath;
		}
		return false;
	}
	QJsonParseError parse;
	const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parse);
	if (document.isNull() || !document.isObject()) {
		if (error) {
			*error = "The font catalog is damaged: " + parse.errorString();
		}
		return false;
	}
	const QJsonObject root = document.object();
	catalog->image = root.value("image").toString();
	catalog->volume = root.value("volume").toString();
	catalog->totalFiles = root.value("total_files").toInt();
	catalog->bitmapCount = root.value("bitmap_count").toInt();
	catalog->unreadable = root.value("unreadable_count").toInt();
	catalog->readErrors = root.value("read_error_count").toInt();
	for (const QJsonValue &value : root.value("unreadable").toArray()) {
		if (value.isString()) {
			catalog->unreadableList << value.toString();
		}
	}
	const QDir fonts(QFileInfo(manifestPath).absolutePath() + "/fonts");
	for (const QJsonValue &value : root.value("fonts").toArray()) {
		if (!value.isObject()) {
			continue;
		}
		const QJsonObject object = value.toObject();
		CatalogFont font;
		font.family = object.value("family").toString().trimmed();
		font.style = object.value("style").toString().trimmed();
		font.fullName = object.value("fullname").toString().trimmed();
		font.source = object.value("source").toString();
		font.format = object.value("format").toString();
		font.bytes = static_cast<qint64>(object.value("bytes").toDouble());
		font.index = object.value("index").toInt();
		const QString name = object.value("file").toString();
		if (name.isEmpty() || font.family.isEmpty()) {
			continue;
		}
		font.file = QFileInfo(name).isAbsolute() ? name : fonts.absoluteFilePath(name);
		if (!QFileInfo(font.file).isFile()) {
			++catalog->unreadable;
			continue;
		}
		if (font.style.isEmpty()) {
			font.style = "Regular";
		}
		if (font.fullName.isEmpty()) {
			font.fullName = font.family + " " + font.style;
		}
		if (font.format.isEmpty()) {
			font.format = formatFor(QFileInfo(font.file).suffix());
		}
		catalog->fonts.push_back(std::move(font));
	}
	if (catalog->fonts.empty()) {
		if (error) {
			*error = catalog->unreadable
				? "None of the fonts in this catalog could be read."
				: "This disc has no installable fonts.";
		}
		return false;
	}
	catalog->rebuild();
	return true;
}

bool catalogScanFolder(const QString &path, Catalog *catalog, QString *error) {
	const QFileInfo info(path);
	if (!info.isDir()) {
		if (error) {
			*error = "This font source is not a folder: " + path;
		}
		return false;
	}
	catalog->image = info.absoluteFilePath();
	catalog->volume = info.fileName().isEmpty() ? info.absoluteFilePath() : info.fileName();
	QSet<QString> seen;
	QDirIterator it(info.absoluteFilePath(),
		{ "*.ttf", "*.otf", "*.ttc", "*.otc", "*.pfb", "*.pfa" },
		QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const QString file = it.next();
		QString readError;
		const std::vector<FontFace> faces = fontInspect(file, &readError);
		catalog->totalFiles++;
		for (const FontFace &face : faces) {
			const QString key = face.family.toCaseFolded() + "\n" + face.style.toCaseFolded();
			if (seen.contains(key)) {
				continue;
			}
			seen.insert(key);
			CatalogFont font;
			font.family = face.family;
			font.style = face.style.isEmpty() ? "Regular" : face.style;
			font.fullName = face.name;
			font.file = file;
			font.source = file;
			font.format = formatFor(QFileInfo(file).suffix());
			font.index = face.index;
			font.bytes = QFileInfo(file).size();
			catalog->fonts.push_back(std::move(font));
		}
	}
	if (catalog->fonts.empty()) {
		if (error) {
			*error = "No installable fonts were found in " + info.fileName() + ".";
		}
		return false;
	}
	catalog->rebuild();
	return true;
}

QString catalogCacheDir(const QString &source, const QString &name) {
	const QFileInfo info(source);
	QByteArray key = info.absoluteFilePath().toUtf8();
	if (info.isFile()) {
		key += '\n' + QByteArray::number(info.size()) + '\n' +
			QByteArray::number(info.lastModified().toSecsSinceEpoch());
	} else {
		key += '\n' + name.toUtf8();
	}
	QString root = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
	if (root.isEmpty()) {
		root = QDir::homePath() + "/.cache";
	}
	return root + "/zacos9/font-case/" +
		QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex());
}

bool catalogInstall(const QStringList &files, QStringList *installed,
	QStringList *skipped, QString *error) {
	const QString directory = userFontsPath();
	if (directory.isEmpty() || !QDir().mkpath(directory)) {
		if (error) {
			*error = "The user Fonts folder could not be created.";
		}
		return false;
	}
	for (const QString &file : files) {
		const QFileInfo info(file);
		if (!info.isFile() || !info.isReadable()) {
			if (error) {
				*error = "This font is no longer available: " + file;
			}
			return false;
		}
		const QString wanted = directory + "/" + info.fileName();
		if (QFileInfo::exists(wanted)) {
			if (sameContents(file, wanted)) {
				if (skipped) {
					*skipped << info.fileName();
				}
				continue;
			}
			const QString target = uniqueTarget(directory, info.fileName());
			if (!QFile::copy(file, target)) {
				if (error) {
					*error = "This font could not be installed: " + info.fileName();
				}
				return false;
			}
		} else if (!QFile::copy(file, wanted)) {
			if (error) {
				*error = "This font could not be installed: " + info.fileName();
			}
			return false;
		}
		if (installed) {
			*installed << info.fileName();
		}
	}
	return true;
}
