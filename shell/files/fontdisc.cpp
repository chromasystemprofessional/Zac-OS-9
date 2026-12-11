#include "fontdisc.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>
#include <QtEndian>

namespace {
constexpr int ENOUGH_FONTS = 10;

bool fontSuffix(const QString &path) {
	static const QStringList suffixes = { "ttf", "otf", "ttc", "otc", "pfb", "pfa" };
	return suffixes.contains(QFileInfo(path).suffix().toLower());
}

bool labelSoundsLikeFonts(const QString &label) {
	const QString text = label.toLower();
	return text.contains("font") || text.contains("folio") || text.contains("typeface") ||
		text.contains("typography");
}

quint32 bigEndian32(const QByteArray &data, int offset) {
	if (offset < 0 || offset + 4 > data.size()) {
		return 0;
	}
	return qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(data.constData() + offset));
}

/* The name in a classic HFS volume header, directly or in a partition map.
 * HFS+ keeps its name in the catalog, which is not worth reading here; a
 * mounted HFS+ volume already has its label from QStorageInfo. */
QString hfsVolumeName(const QString &device) {
	if (device.isEmpty()) {
		return {};
	}
	QFile file(device);
	if (!file.open(QIODevice::ReadOnly)) {
		return {};
	}
	const auto read = [&](qint64 offset, qint64 size) {
		return file.seek(offset) ? file.read(size) : QByteArray();
	};
	const QByteArray head = read(0, 2048);
	quint64 base = 0;
	if (head.startsWith("ER")) {
		for (int index = 1; index < 64; ++index) {
			const QByteArray entry = read(qint64(index) * 512, 512);
			if (!entry.startsWith("PM") || entry.size() < 80) {
				break;
			}
			const QByteArray kind = entry.mid(48, 32);
			if (kind.startsWith("Apple_HFS")) {
				base = quint64(bigEndian32(entry, 8)) * 512;
				break;
			}
		}
	}
	const QByteArray mdb = read(qint64(base) + 1024, 512);
	if (!mdb.startsWith("BD") || mdb.size() < 64) {
		return {};
	}
	QString name = QString::fromLatin1(mdb.mid(36, 28));
	name.remove(QChar('\0'));
	return name.trimmed();
}

/* The number of font files in a mounted folder, stopping at ten. */
int countFontFiles(const QString &mountPath) {
	int found = 0, seen = 0;
	QDirIterator it(mountPath, QDir::Files | QDir::Readable | QDir::NoSymLinks,
		QDirIterator::Subdirectories);
	while (it.hasNext() && seen < 5000) {
		const QString path = it.next();
		++seen;
		if (fontSuffix(path) && ++found >= ENOUGH_FONTS) {
			break;
		}
	}
	return found;
}
} // namespace

QString FontDisc::openPath() const {
	if (mac && !device.isEmpty()) {
		return device;
	}
	return path;
}

bool fontDiscLook(const QString &mountPath, const QString &device, FontDisc *disc) {
	disc->path = mountPath.startsWith(QLatin1String("media:")) ? QString() : mountPath;
	disc->device = device;
	disc->name = QFileInfo(disc->path).fileName();

	QStorageInfo storage;
	if (!disc->path.isEmpty()) {
		storage.setPath(disc->path);
	}
	const QString type = storage.fileSystemType().toLower();
	const bool hfs = type == "hfs" || type == "hfsplus" || type == "hfsx";
	if (storage.isValid() && !storage.name().isEmpty()) {
		disc->name = storage.name();
	}
	if (disc->path.isEmpty() || !QFileInfo(disc->path).isDir()) {
		/* An unmounted disc: only its HFS label can tell us. */
		const QString label = hfsVolumeName(device);
		if (!label.isEmpty() && labelSoundsLikeFonts(label)) {
			disc->mac = true;
			disc->name = label;
			disc->path.clear();
			disc->fontCount = 0;
			return true;
		}
		return false;
	}
	disc->fontCount = countFontFiles(disc->path);
	disc->mac = hfs;
	if (disc->fontCount >= ENOUGH_FONTS) {
		return true;
	}
	if (hfs && labelSoundsLikeFonts(disc->name)) {
		/* A Mac suitcase has no data fork to count; its volume label is
		 * the clue, and the reader will find the fonts in the forks. */
		disc->fontCount = 0;
		return true;
	}
	return false;
}
