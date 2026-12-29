#include "items.h"
#include "macicons.h"

#include "clippings.h"
#include "desktopprinter.h"

#include <QDir>
#include <QBuffer>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMimeDatabase>
#include <QPainter>
#include <QSaveFile>
#include <QStandardPaths>
#include <QFile>
#include <QSet>
#include <QTextBoundaryFinder>
#include <QDirIterator>
#include <QtEndian>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <sys/xattr.h>

#include "appdb.h"
#include "alias.h"
#include "fileassoc.h"
#include "apptrash.h"
#include "sharingclient.h"
#include "thumbnails.h"
#include "theme.h"
#include "fonts.h"
#include "vfs.h"
#include "settings.h"
#include "cueimage.h"
#include "localvolumes.h"
#include "tr.h"

static constexpr int LABEL_MAX_INK = 400;   /* a whole name on one line (list view) */
static constexpr int LABEL_GAP = 2;      /* icon bottom to label box top */
static constexpr int LABEL_PAD_X = 2;    /* label box padding beside the ink */
static constexpr int LABEL_H = 13;       /* label box height */
static constexpr int LABEL_BASELINE = 10;
static constexpr const char *CUSTOM_ICON_ATTR = "user.zacos9.custom-icon";
static constexpr ssize_t CUSTOM_ICON_MAX = 64 * 1024;

/* Fallback cap for a label no view has fitted to a grid cell yet (direct
 * painting in tests, list metrics): effectively the whole name. Views set
 * a cell width with Item::setIconLabelCell(). */
static constexpr int ICON_LABEL_MAX_INK = 10000;

/* `name` broken into lines whose ink (`ink`) fits `maxInk`: at spaces and
 * after hyphens where it can (Unicode line breaks), else between characters
 * for a word too long for a line. Spaces at a break are dropped. */
static QStringList wrapName(const QString &name, int maxInk,
		const std::function<int(const QString &)> &ink) {
	const auto line = [&](int from, int to) {
		while (to > from && name.at(to - 1).isSpace()) {
			to--;
		}
		return name.mid(from, to - from);
	};
	QList<int> breaks;
	QTextBoundaryFinder lineBreaks(QTextBoundaryFinder::Line, name);
	for (int p = lineBreaks.toNextBoundary(); p > 0; p = lineBreaks.toNextBoundary()) {
		breaks.push_back(p);
	}
	QStringList lines;
	int start = 0;
	while (start < name.size()) {
		int end = -1;
		for (int b : breaks) { /* the furthest break that still fits */
			if (b <= start) {
				continue;
			}
			if (ink(line(start, b)) > maxInk) {
				break;
			}
			end = b;
		}
		if (end < 0) { /* one word wider than a line: as much of it as fits */
			QTextBoundaryFinder chars(QTextBoundaryFinder::Grapheme, name);
			chars.setPosition(start);
			end = chars.toNextBoundary();
			for (int p = chars.toNextBoundary(); p > 0 && ink(line(start, p)) <= maxInk;
					p = chars.toNextBoundary()) {
				end = p;
			}
		}
		lines.push_back(line(start, end));
		start = end;
	}
	if (lines.isEmpty()) {
		lines.push_back(name);
	}
	return lines;
}

/* Lines drawn one under another, each centred (under an icon) or from the
 * left (beside one), as one text: the label code draws and measures it as
 * it would a single line. */
static Text stacked(std::vector<Text> &lines, bool centred) {
	int width = 0, pitch = 0;
	for (const Text &l : lines) {
		if (!l.t) {
			return std::move(lines.front());
		}
		width = std::max(width, l.inkWidth());
		pitch = std::max(pitch, l.t->height);
	}
	if (lines.size() == 1 || width == 0) {
		return std::move(lines.front());
	}
	auto *t = static_cast<plat_text *>(calloc(1, sizeof(plat_text)));
	t->width = t->stride = t->advance = width;
	t->height = pitch * static_cast<int>(lines.size());
	t->baseline = lines.front().t->baseline;
	t->ink_l = 0;
	t->ink_r = width - 1;
	t->mask = static_cast<uint8_t *>(calloc(static_cast<size_t>(t->stride * t->height), 1));
	/* Its lines, so a 2x or 1.5x screen draws them again at its own pixels
	 * (lib/text.c render_stacked) rather than enlarging these. */
	QStringList joined;
	for (const Text &l : lines) {
		joined << QString::fromUtf8(l.t->utf8 ? l.t->utf8 : "");
	}
	t->utf8 = strdup(joined.join('\n').toUtf8().constData());
	t->font = lines.front().t->font;
	t->stacked = centred ? 2 : 1;
	for (size_t i = 0; i < lines.size(); i++) {
		const plat_text *l = lines[i].t;
		if (l->ink_l < 0) {
			continue;
		}
		const int x0 = (centred ? (width - lines[i].inkWidth()) / 2 : 0) - l->ink_l;
		const int y0 = pitch * static_cast<int>(i);
		for (int y = 0; y < l->height; y++) {
			for (int x = l->ink_l; x <= l->ink_r; x++) {
				t->mask[(y0 + y) * t->stride + x0 + x] = l->mask[y * l->stride + x];
			}
		}
	}
	Text result;
	result.t = t;
	return result;
}

/* Fills `cache` with the name wrapped to `ink`, unless it already is. */
static const Text &wrapped(const Item &item, Item::WrappedLabel &cache, int ink, bool centred) {
	if (!cache.text || cache.width != ink) {
		const QStringList parts = wrapName(item.visibleName(), ink,
			[&](const QString &s) { return item.renderString(s, 100000).inkWidth(); });
		std::vector<Text> lines;
		for (const QString &part : parts) {
			lines.push_back(item.renderString(part, 100000));
		}
		cache.width = ink;
		cache.lines = static_cast<int>(lines.size());
		cache.text = std::make_unique<Text>(stacked(lines, centred));
	}
	return *cache.text;
}

void Item::setIconLabelCell(int cellW) {
	iconLabelInk = std::max(8, cellW - 2 * LABEL_PAD_X);
}

/* One line, kept within `ink` by dropping graphemes from the middle around
 * an ellipsis. Keeping both ends preserves the extension of a file name. */
static QString middleElided(const Item &item, const QString &name, int ink) {
	const auto width = [&](const QString &s) {
		return item.renderString(s, 100000).inkWidth();
	};
	if (width(name) <= ink) {
		return name;
	}
	const auto clustersOf = [](const QString &s) {
		QStringList clusters;
		QTextBoundaryFinder boundaries(QTextBoundaryFinder::Grapheme, s);
		int start = 0, end;
		while ((end = boundaries.toNextBoundary()) >= 0) {
			clusters << s.mid(start, end - start);
			start = end;
		}
		if (start < s.size()) {
			clusters << s.mid(start);
		}
		return clusters;
	};
	/* A file's extension stays whole when it fits beside the ellipsis. */
	const int dot = name.lastIndexOf('.');
	if (dot > 0 && dot < name.size() - 1) {
		const QString suffix = name.mid(dot);
		const QStringList prefix = clustersOf(name.left(dot));
		if (width(QStringLiteral("…") + suffix) <= ink) {
			int low = 0, high = prefix.size();
			while (low < high) {
				const int keep = (low + high + 1) / 2;
				const QString candidate = prefix.mid(0, keep).join(QString()) +
					QStringLiteral("…") + suffix;
				if (width(candidate) <= ink) {
					low = keep;
				} else {
					high = keep - 1;
				}
			}
			if (low > 0) {
				return prefix.mid(0, low).join(QString()) + QStringLiteral("…") + suffix;
			}
		}
	}
	const QStringList clusters = clustersOf(name);
	const auto shortened = [&](int keep) {
		return clusters.mid(0, (keep + 1) / 2).join(QString()) +
			QStringLiteral("…") + clusters.mid(clusters.size() - keep / 2).join(QString());
	};
	int low = 0, high = std::max(0, static_cast<int>(clusters.size()) - 1);
	while (low < high) {
		const int keep = (low + high + 1) / 2;
		if (width(shortened(keep)) <= ink) {
			low = keep;
		} else {
			high = keep - 1;
		}
	}
	return shortened(low);
}

const Text &Item::labelText() {
	const int ink = iconLabelInk > 0 ? iconLabelInk : ICON_LABEL_MAX_INK;
	if (!label.text || label.width != ink) {
		const QString full = visibleName();
		const QString shown = middleElided(*this, full, ink);
		label.width = ink;
		label.lines = 1;
		label.elided = shown != full;
		label.text = std::make_unique<Text>(renderString(shown, ink));
	}
	return *label.text;
}

const Text &Item::sideLabelText(int ink) {
	return wrapped(*this, sideLabel, ink, false);
}

int Item::labelBoxHeight(const WrappedLabel &l, int plainH) const {
	const bool measured = l.text && l.text->t && (!fontFile.isEmpty() || l.lines > 1);
	return measured ? l.text->t->height + 2 : plainH;
}

int Item::labelBaseline(const WrappedLabel &l, int plainBaseline) const {
	const bool measured = l.text && l.text->t && (!fontFile.isEmpty() || l.lines > 1);
	return measured ? l.text->t->baseline + 1 : plainBaseline;
}

const Text &Item::fullLabelText() {
	if (!fullLabel) {
		fullLabel = std::make_unique<Text>(renderName(LABEL_MAX_INK));
	}
	return *fullLabel;
}

Text Item::renderName(int maxWidth) const {
	return renderString(visibleName(), maxWidth);
}

bool Item::nameTruncated(int maxWidth) const {
	Text whole = renderName(100000);
	Text shown = renderName(maxWidth);
	const QString full = whole.t && whole.t->utf8 ? QString::fromUtf8(whole.t->utf8) : QString();
	const QString text = shown.t && shown.t->utf8 ? QString::fromUtf8(shown.t->utf8) : QString();
	return !full.isEmpty() && text != full;
}

Text Item::renderString(const QString &s, int maxWidth) const {
	if (fontFile.isEmpty()) {
		return Text(s, maxWidth, nameFont());
	}
	Text result;
	result.t = fontRenderName(s, maxWidth, fontFile, fontFaceIndex);
	return result;
}

const QString &Item::kindName() {
	if (kindText.isEmpty()) {
		if (kind == PL_ICON_DISK_IMAGE) {
			kindText = isMacDiskImage(path) ? tr9("Macintosh disk image") : tr9("disk image");
		} else if (kind == PL_ICON_ROM_PS3) {
			kindText = tr9("PlayStation 3 game");
		} else if (isDir) {
			kindText = tr9("folder");
		} else if (kind == PL_ICON_WINDOWS) {
			kindText = tr9("Windows application");
		} else if (kind == PL_ICON_CLASSIC) {
			kindText = tr9("classic application");
		} else if (kind == PL_ICON_APPLICATION) {
			kindText = tr9("application program");
		} else if (kind == PL_ICON_CLIPPING) {
			kindText = clippingKind(path) == ClippingKind::Picture ? tr9("picture clipping") : tr9("text clipping");
		} else if (kind == PL_ICON_INTERNET_LOCATION) {
			kindText = tr9("Internet location");
		} else if (kind == PL_ICON_PRINTER) {
			kindText = tr9("desktop printer");
		} else if (kind == PL_ICON_ROM_NES) {
			kindText = tr9("NES game");
		} else if (kind == PL_ICON_ROM_SNES) {
			kindText = tr9("Super NES game");
		} else if (kind == PL_ICON_ROM_PS1) {
			kindText = tr9("PlayStation disc");
		} else if (kind == PL_ICON_ROM_PS2) {
			kindText = tr9("PlayStation 2 disc");
		} else if (kind == PL_ICON_ROM_N64) {
			kindText = tr9("Nintendo 64 game");
		} else if (kind == PL_ICON_ROM_SEGA) {
			kindText = tr9("Sega game");
		} else if (kind == PL_ICON_ROM_GAMEBOY) {
			kindText = tr9("Game Boy game");
		} else {
			const QString mime = fileMimeType(path);
			const QMimeType type = QMimeDatabase().mimeTypeForName(mime);
			kindText = type.comment().isEmpty() ? mime : type.comment();
		}
	}
	return kindText;
}

QString trashFilesPath() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
		"/Trash/files";
}

QString favoritesPath() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
		"/zacos9/Favorites";
}

QString toyBoxPath() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
		"/zacos9/Toy Box Items";
}

QString displayName(const QString &path) {
	if (vfsIsVirtual(path)) {
		return vfsShownName(path);
	}
	if (path == "/") {
		/* Debian's own filesystem; the startup disk is the Macintosh
		 * view, which has a name of its own (see vfs.h). */
		return "Unix";
	}
	if (QDir(path) == QDir(trashFilesPath())) {
		return "Trash";
	}
	const QString volume = localVolumeLabelForPath(path);
	if (!volume.isEmpty()) {
		return volume;
	}
	return QFileInfo(path).fileName();
}

bool isWindowsExecutable(const QString &path) {
	const QFileInfo info(path);
	if (!info.isFile()) {
		return false;
	}
	const QString suffix = info.suffix().toLower();
	return suffix == "exe" || suffix == "msi";
}

static bool readClassicFinf(const QString &finfPath, QByteArray *type, QByteArray *creator) {
	QFile finf(finfPath);
	if (!finf.open(QIODevice::ReadOnly)) {
		return false;
	}
	const QByteArray info = finf.read(8);
	if (info.size() < 8) {
		return false;
	}
	if (type) {
		*type = info.left(4);
	}
	if (creator) {
		*creator = info.mid(4, 4);
	}
	return true;
}

bool classicFileInfo(const QString &path, QByteArray *type, QByteArray *creator) {
	const QFileInfo info(path);
	if (!info.isFile()) {
		return false;
	}
	if (readClassicFinf(info.absolutePath() + "/.finf/" + info.fileName(), type, creator)) {
		return true;
	}
	/* A kernel-mounted HFS volume exposes the Finder type and creator as
	 * xattrs; its resource fork is read from the backing image when needed. */
	const QByteArray encoded = QFile::encodeName(path);
	char value[4];
	const ssize_t typeSize = getxattr(encoded.constData(), "hfs.type", value, sizeof value);
	if (typeSize != 4) {
		return false;
	}
	const QByteArray hfsType(value, 4);
	const ssize_t creatorSize = getxattr(encoded.constData(), "hfs.creator", value, sizeof value);
	if (creatorSize != 4) {
		return false;
	}
	if (type) {
		*type = hfsType;
	}
	if (creator) {
		*creator = QByteArray(value, 4);
	}
	return true;
}

bool isClassicApplication(const QString &path) {
	QByteArray type;
	return classicFileInfo(path, &type) && type == "APPL";
}

/* Whether a resource fork has a CODE resource with ID 0: the 68K entry point
 * Executor 2000 looks for. The map is read in bounded pieces so a damaged or
 * huge sidecar cannot make the Finder read it all. */
static bool resourceForkHasCode0(const QString &path) {
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}
	auto bytesAt = [&file](qint64 offset, qint64 length, QByteArray *out) {
		if (offset < 0 || length < 0 || !file.seek(offset)) {
			return false;
		}
		*out = file.read(length);
		return out->size() == length;
	};
	auto be16 = [](const QByteArray &data, int at) {
		return qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData() + at));
	};
	auto be32 = [](const QByteArray &data, int at) {
		return qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(data.constData() + at));
	};

	QByteArray header;
	if (!bytesAt(0, 16, &header)) {
		return false;
	}
	const quint32 mapOffset = be32(header, 4);
	const quint32 mapLength = be32(header, 12);
	const qint64 fileSize = file.size();
	if (mapLength < 28 || mapOffset > static_cast<quint64>(fileSize) ||
			mapLength > static_cast<quint64>(fileSize) - mapOffset) {
		return false;
	}

	QByteArray mapHeader;
	if (!bytesAt(mapOffset + 24, 4, &mapHeader)) {
		return false;
	}
	const quint32 typeListOffset = be16(mapHeader, 0);
	if (typeListOffset > mapLength - 2) {
		return false;
	}
	QByteArray countBytes;
	if (!bytesAt(mapOffset + typeListOffset, 2, &countBytes)) {
		return false;
	}
	const quint32 typeCount = quint32(be16(countBytes, 0)) + 1;
	if (quint64(typeCount) * 8 > mapLength - typeListOffset - 2) {
		return false;
	}
	QByteArray types;
	if (!bytesAt(mapOffset + typeListOffset + 2, qint64(typeCount) * 8, &types)) {
		return false;
	}
	for (quint32 i = 0; i < typeCount; i++) {
		const int at = int(i) * 8;
		if (types.mid(at, 4) != "CODE") {
			continue;
		}
		const quint32 resourceCount = quint32(be16(types, at + 4)) + 1;
		const quint32 refListOffset = be16(types, at + 6);
		const quint64 refStart = quint64(typeListOffset) + refListOffset;
		if (refStart > mapLength || quint64(resourceCount) * 12 > mapLength - refStart) {
			return false;
		}
		QByteArray references;
		if (!bytesAt(mapOffset + refStart, qint64(resourceCount) * 12, &references)) {
			return false;
		}
		for (quint32 i = 0; i < resourceCount; i++) {
			if (be16(references, int(i) * 12) == 0) {
				return true;
			}
		}
		return false;
	}
	return false;
}

bool isClassicApplication68k(const QString &path) {
	if (!isClassicApplication(path)) {
		return false;
	}
	const QFileInfo info(path);
	const QString rsrc = info.absolutePath() + "/.rsrc/" + info.fileName();
	return QFileInfo(rsrc).isFile() && resourceForkHasCode0(rsrc);
}

QString classicApplicationForDocument(const QString &path) {
	QByteArray type, creator;
	if (!classicFileInfo(path, &type, &creator) || type == "APPL" || creator.isEmpty()) {
		return QString();
	}
	QStringList roots;
	const QString folder = QFileInfo(path).absolutePath();
	if (QFileInfo(folder + "/.finf").isDir()) {
		roots << folder;
	}
	auto addRoot = [&roots](const QString &root) {
		if (!root.isEmpty() && QFileInfo(root).isDir() && !roots.contains(root)) {
			roots << root;
		}
	};
	addRoot(QString::fromLocal8Bit(qgetenv("ZACOS9_EXECUTOR_DIR")));
	addRoot(QString::fromLocal8Bit(qgetenv("ZACOS9_CLASSIC_DIR")));
	addRoot(QDir::homePath() + "/Classic");
	QSet<QString> visited;
	for (const QString &root : roots) {
		QDirIterator it(root, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks,
			QDirIterator::Subdirectories);
		while (it.hasNext()) {
			const QString dir = it.next();
			if (QFileInfo(dir).fileName() != ".finf") {
				continue;
			}
			const QString parent = QFileInfo(dir).absolutePath();
			if (visited.contains(parent)) {
				continue;
			}
			visited.insert(parent);
			const QFileInfoList entries = QDir(dir).entryInfoList(QDir::Files | QDir::Hidden,
				QDir::Name);
			for (const QFileInfo &entry : entries) {
				QByteArray appType, appCreator;
				if (!readClassicFinf(entry.absoluteFilePath(), &appType, &appCreator) ||
						appType != "APPL" || appCreator != creator) {
					continue;
				}
				const QString app = parent + "/" + entry.fileName();
				if (QFileInfo(app).isFile() && isClassicApplication68k(app)) {
					return app;
				}
			}
		}
	}
	return QString();
}

bool isSharedFolder(const QString &path) {
	/* The list, read again when it changes. */
	static QSet<QString> paths;
	static QDateTime stamp;
	const QFileInfo list(sharingConfFile("shared-folders"));
	if (list.lastModified() != stamp) {
		stamp = list.lastModified();
		paths.clear();
		for (const SharedFolder &f : sharedFolders()) {
			paths.insert(f.path);
		}
	}
	return !paths.isEmpty() && paths.contains(QFileInfo(path).canonicalFilePath());
}

pl_icon_kind mediaIconKind(MediaKind kind) {
	switch (kind) {
	case MediaKind::OpticalData:
	case MediaKind::OpticalVideo:
	case MediaKind::OpticalBlank:
		return PL_ICON_OPTICAL;
	case MediaKind::OpticalAudio:
		return PL_ICON_AUDIO_CD;
	case MediaKind::Floppy:
		return PL_ICON_FLOPPY;
	case MediaKind::Zip:
	case MediaKind::Jaz:
		return PL_ICON_ZIP;
	case MediaKind::Disk:
	case MediaKind::Usb:
	case MediaKind::LoopImage:
		break;
	}
	return PL_ICON_DISK;
}

bool isPs3GameFolder(const QString &path) {
	const QFileInfo info(path);
	if (!info.isDir()) {
		return false;
	}
	/* A disc dump keeps the game under PS3_GAME; an installed PSN game
	 * has PARAM.SFO and USRDIR at the folder's top. */
	if (QFileInfo(path + "/PS3_GAME").isDir()) {
		return QFileInfo(path + "/PS3_GAME/PARAM.SFO").isFile() ||
			QFileInfo(path + "/PS3_GAME/USRDIR/EBOOT.BIN").isFile();
	}
	return QFileInfo(path + "/PARAM.SFO").isFile() &&
		QFileInfo(path + "/USRDIR/EBOOT.BIN").isFile();
}

pl_icon_kind iconKindFor(const QString &path) {
	QFileInfo info(path);
	if (info.isSymLink()) {
		const QString target = info.canonicalFilePath();
		if (target.isEmpty() || QFileInfo(target).isSymLink()) {
			return PL_ICON_DOCUMENT;
		}
		info.setFile(target);
	}
	const QString iconPath = info.absoluteFilePath();
	/* A data CUE sheet outside the Games folder is a disk image; a game
	 * CUE there stays a PlayStation disc. An empty or unreadable CUE
	 * keeps the old PlayStation behavior. */
	if (info.suffix().compare("cue", Qt::CaseInsensitive) == 0 &&
			!iconPath.startsWith(QDir::homePath() + "/Games/") &&
			cueImageInfo(iconPath).hasTracks) {
		return PL_ICON_DISK_IMAGE;
	}
	/* A console game disc (PlayStation 2 .iso/.mdf) takes priority over a
	 * generic mountable disc image. */
	const pl_icon_kind rom = romIconKind(iconPath);
	if (rom != PL_ICON_DOCUMENT) {
		return rom;
	}
	if (isDiskImage(iconPath)) {
		return PL_ICON_DISK_IMAGE;
	}
	if (info.isDir()) {
		return isPs3GameFolder(iconPath) ? PL_ICON_ROM_PS3 : PL_ICON_FOLDER;
	}
	switch (clippingKind(iconPath)) {
	case ClippingKind::Text:
	case ClippingKind::Picture: return PL_ICON_CLIPPING;
	case ClippingKind::Location: return PL_ICON_INTERNET_LOCATION;
	case ClippingKind::None: break;
	}
	if (!desktopPrinterQueue(iconPath).isEmpty()) {
		return PL_ICON_PRINTER;
	}
	if (isWindowsExecutable(iconPath)) {
		return PL_ICON_WINDOWS;
	}
	if (isClassicApplication(iconPath)) {
		return PL_ICON_CLASSIC;
	}
	static QMimeDatabase db;
	const QString mime = db.mimeTypeForFile(info).name();
	if (mime == "application/x-executable" || mime == "application/x-sharedlib" ||
			mime == "application/x-pie-executable" ||
			mime == "application/x-desktop") {
		return PL_ICON_APPLICATION;
	}
	return PL_ICON_DOCUMENT;
}

/* The first `length` bytes at `offset`, or fewer if the file is short or
 * cannot be opened. */
static QByteArray fileHeader(const QString &path, qint64 offset, int length) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly) || !f.seek(offset)) {
		return QByteArray();
	}
	return f.read(length);
}

/* The .cue sheet beside a disc track (same directory and stem). A
 * PlayStation game is usually a .cue naming one or more .bin tracks; the
 * cue carries the disc's layout, so the cue itself is the disc. */
QString siblingCuePath(const QString &binPath) {
	const QFileInfo info(binPath);
	const QString cue = info.completeBaseName() + ".cue";
	const QDir dir = info.absoluteDir();
	const QStringList names = dir.entryList(QDir::Files, QDir::Name);
	for (const QString &name : names) {
		if (name.compare(cue, Qt::CaseInsensitive) == 0) {
			return dir.absoluteFilePath(name);
		}
	}
	return QString();
}

static bool hasSiblingCue(const QFileInfo &info) {
	return !siblingCuePath(info.absoluteFilePath()).isEmpty();
}

/* Does a .bin track sit beside this cue sheet (same directory and stem)? */
static bool hasSiblingBin(const QFileInfo &info) {
	const QString bin = info.completeBaseName() + ".bin";
	const QDir dir = info.absoluteDir();
	const QStringList names = dir.entryList(QDir::Files, QDir::Name);
	for (const QString &name : names) {
		if (name.compare(bin, Qt::CaseInsensitive) == 0) {
			return true;
		}
	}
	return false;
}

bool renameGameTrack(const QString &binPath, const QString &newName, QString *error) {
	const QFileInfo bin(binPath);
	const QString oldCue = siblingCuePath(binPath);
	if (oldCue.isEmpty() || !newName.endsWith(QLatin1String(".bin"), Qt::CaseInsensitive)) {
		if (error) {
			*error = "not a track";
		}
		return false;
	}
	const QString oldBin = bin.absoluteFilePath();
	const QString dir = bin.absolutePath();
	const QString newBin = dir + "/" + newName;
	const QFileInfo cueInfo(oldCue);
	const QString newCue = dir + "/" + newName.left(newName.size() - 4) + "." +
		(cueInfo.suffix().isEmpty() ? QStringLiteral("cue") : cueInfo.suffix());
	if (newBin == oldBin && newCue == oldCue) {
		return true;
	}
	/* Leave the pair alone if either new name is used. The track's own
	 * old name is not a collision when only its case changes. */
	if ((newBin != oldBin && QFileInfo::exists(newBin)) ||
			(newCue != oldCue && QFileInfo::exists(newCue))) {
		if (error) {
			*error = "taken";
		}
		return false;
	}
	/* The cue goes first: if the track's rename then fails, the cue can
	 * still be put back, so the game is never left without its cue. */
	if (!QDir().rename(oldCue, newCue)) {
		if (error) {
			*error = "cue";
		}
		return false;
	}
	if (!QDir().rename(oldBin, newBin)) {
		QDir().rename(newCue, oldCue);
		if (error) {
			*error = "track";
		}
		return false;
	}
	return true;
}

pl_icon_kind romIconKind(const QString &path) {
	const QFileInfo info(path);
	const QString suffix = info.suffix().toLower();
	/* Cheap suffix gate: only a handful of extensions are ROMs, so every other
	 * file (the common case) returns here without a stat() call. */
	if (suffix != "nes" && suffix != "sfc" && suffix != "smc" && suffix != "n64" &&
			suffix != "z64" && suffix != "v64" && suffix != "gen" && suffix != "smd" &&
			suffix != "sms" && suffix != "md" && suffix != "gb" && suffix != "gbc" &&
			suffix != "gba" && suffix != "cue" && suffix != "bin" &&
			suffix != "iso" && suffix != "mdf") {
		return PL_ICON_DOCUMENT;
	}
	if (!info.isFile()) {
		return PL_ICON_DOCUMENT;
	}
	/* NES: the four-byte "NES\x1a" header names it. */
	if (suffix == "nes") {
		return fileHeader(path, 0, 4) == QByteArray("NES\x1A", 4) ? PL_ICON_ROM_NES
			: PL_ICON_DOCUMENT;
	}
	if (suffix == "sfc" || suffix == "smc") {
		return PL_ICON_ROM_SNES;
	}
	if (suffix == "n64" || suffix == "z64" || suffix == "v64") {
		return PL_ICON_ROM_N64;
	}
	if (suffix == "gen" || suffix == "smd" || suffix == "sms") {
		return PL_ICON_ROM_SEGA;
	}
	/* .md is Mega Drive, but also Markdown: a cartridge is large and carries
	 * the "SEGA" header at 0x100; a document is neither. */
	if (suffix == "md") {
		return info.size() >= 128 * 1024 && fileHeader(path, 0x100, 4) == QByteArray("SEGA", 4)
			? PL_ICON_ROM_SEGA : PL_ICON_DOCUMENT;
	}
	if (suffix == "gb" || suffix == "gbc" || suffix == "gba") {
		return PL_ICON_ROM_GAMEBOY;
	}
	/* PlayStation: a .cue sheet, or a disc track that has one beside it
	 * (so a bare .bin stays an ordinary document). */
	if (suffix == "cue") {
		return PL_ICON_ROM_PS1;
	}
	if (suffix == "bin") {
		return hasSiblingCue(info) ? PL_ICON_ROM_PS1 : PL_ICON_DOCUMENT;
	}
	/* PlayStation 2: a DVD/CD disc image — but only inside the Games folder,
	 * so a generic .iso elsewhere (a Linux install disc, say) stays a
	 * mountable image rather than a game. */
	if (suffix == "iso" || suffix == "mdf") {
		const QString games = QDir::homePath() + "/Games";
		return info.absoluteFilePath().startsWith(games + "/") ? PL_ICON_ROM_PS2
			: PL_ICON_DOCUMENT;
	}
	return PL_ICON_DOCUMENT;
}

/* A generic disk image. The suffix is only a hint: each format's own
 * header decides, so a text file called .iso is not a disk and a UDF-only
 * DVD image is one even without ISO 9660's CD001. */
bool isDiskImage(const QString &path) {
	if (isMacDiskImage(path)) {
		return true;
	}
	static const QStringList suffixes = {
		"iso", "img", "dsk", "ima", "vfd", "hfv", "hda", "toast", "cdr", "image",
	};
	const QFileInfo info(path);
	if (!info.isFile()) {
		return false;
	}
	if (info.suffix().compare("cue", Qt::CaseInsensitive) == 0) {
		return cueImageInfo(path).hasTracks;
	}
	if (info.size() < 512 ||
			!suffixes.contains(info.suffix().toLower())) {
		return false;
	}
	const QByteArray boot = fileHeader(path, 0, 512);
	if (boot.size() == 512) {
		const bool bootSignature =
			static_cast<unsigned char>(boot[510]) == 0x55 &&
			static_cast<unsigned char>(boot[511]) == 0xAA;
		if (boot.mid(3, 8) == "NTFS    " || boot.mid(3, 8) == "EXFAT   ") {
			return true;
		}
		if (bootSignature && (boot.mid(54, 8).startsWith("FAT") ||
				boot.mid(82, 8).startsWith("FAT32"))) {
			return true;
		}
		/* MBR: a partition entry with a type. */
		if (bootSignature) {
			for (int entry = 0; entry < 4; entry++) {
				if (boot[446 + entry * 16 + 4] != '\0') {
					return true;
				}
			}
		}
	}
	if (fileHeader(path, 512, 8) == "EFI PART") {
		return true;
	}
	if (fileHeader(path, 1080, 2) == QByteArray("\x53\xEF", 2)) {
		return true;
	}
	if (info.size() >= 34 * 1024) {
		if (fileHeader(path, 32769, 5) == "CD001") {
			return true;
		}
		if (fileHeader(path, 32768, 5) == "BEA01" ||
				fileHeader(path, 34816, 5) == "NSR02" ||
				fileHeader(path, 34816, 5) == "NSR03") {
			return true;
		}
	}
	return false;
}

bool isOpticalImage(const QString &path) {
	const QFileInfo info(path);
	if (info.suffix().compare("cue", Qt::CaseInsensitive) == 0) {
		const CueImage cue = cueImageInfo(path);
		return cue.hasTracks && cue.error.isEmpty();
	}
	if (!info.isFile() || info.size() < 34 * 1024) {
		return false;
	}
	if (fileHeader(path, 32769, 5) == "CD001") {
		return true;
	}
	return fileHeader(path, 32768, 5) == "BEA01" ||
		fileHeader(path, 34816, 5) == "NSR02" ||
		fileHeader(path, 34816, 5) == "NSR03";
}

bool isMacDiskImage(const QString &path) {
	static const QStringList suffixes = {
		"dsk", "img", "hfv", "hda", "toast", "iso", "cdr", "image",
	};
	QFileInfo info(path);
	if (info.isDir() && info.suffix().compare("sparsebundle", Qt::CaseInsensitive) == 0) {
		return QFileInfo(path + "/Info.plist").isFile();
	}
	if (info.isFile() && (info.suffix().compare("dmg", Qt::CaseInsensitive) == 0 ||
			info.suffix().compare("sparseimage", Qt::CaseInsensitive) == 0)) {
		return true;
	}
	if (!info.isFile() || !suffixes.contains(info.suffix().toLower())) {
		return false;
	}
	if (info.size() >= 400 * 1024) {
		QFile f(path);
		if (f.open(QIODevice::ReadOnly)) {
			const QByteArray head = f.read(1026);
			if (head.size() == 1026) {
				const QByteArray sig = head.mid(1024, 2);
				if (sig == "BD" || sig == "H+" || sig == "HX" || head.startsWith("ER") ||
						head.mid(32, 4) == "NXSB" ||
						head.mid(512, 8) == "EFI PART" ||
						(head.mid(82, 2) == QByteArray("\x01\x00", 2) &&
						 static_cast<unsigned char>(head[0]) <= 63)) {
					return true;
				}
			}
		}
	}
	/* Disk Copy 6's compressed NDIF images have no header in the data
	 * fork; their 'bcem' resource map in the sidecar says how to rebuild
	 * the disk, and can be smaller than a raw 400K floppy. */
	return macHasResourceType(path, "bcem");
}

int readLabel(const QString &path) {
	char buf[8];
	ssize_t n = lgetxattr(QFile::encodeName(path).constData(), LABEL_ATTR, buf, sizeof(buf) - 1);
	if (n <= 0) {
		return 0;
	}
	buf[n] = '\0';
	int label = atoi(buf);
	return label > 0 && label < PL_LABEL_COUNT ? label : 0;
}

bool writeLabel(const QString &path, int label) {
	const QByteArray name = QFile::encodeName(path);
	if (label <= 0) {
		return lremovexattr(name.constData(), LABEL_ATTR) == 0 || errno == ENODATA;
	}
	const QByteArray value = QByteArray::number(label);
	return lsetxattr(name.constData(), LABEL_ATTR, value.constData(), value.size(), 0) == 0;
}

static QImage decodeCustomIconPng(const QByteArray &encoded) {
	if (encoded.isEmpty() || encoded.size() > CUSTOM_ICON_MAX) {
		return {};
	}
	QBuffer buffer;
	buffer.setData(encoded);
	if (!buffer.open(QIODevice::ReadOnly)) {
		return {};
	}
	QImageReader reader(&buffer, "PNG");
	if (reader.size() != QSize(PL_ICON_LARGE, PL_ICON_LARGE)) {
		return {};
	}
	const QImage image = reader.read();
	if (image.isNull()) {
		return {};
	}
	return image.convertToFormat(QImage::Format_ARGB32);
}

/* A stable key for an item whose custom icon cannot live in a user.*
 * extended attribute on the file itself (symbolic links, which the Linux
 * VFS forbids user.* xattrs on; virtual Macintosh-view items; and system
 * .desktop entries owned by root). An application in Applications and its
 * .desktop file share the same key so changing either changes both; an
 * alias has its own key so it can be given an icon of its own. */
static QString customIconKey(const QString &path) {
	if (vfsIsVirtual(path)) {
		if (const VNode *node = vfsNode(path);
				node && node->actionId.isEmpty() && !node->appId.isEmpty()) {
			return QStringLiteral("app:") + node->appId;
		}
		return QStringLiteral("vfs:") + path;
	}
	const QFileInfo info(path);
	if (info.isSymLink()) {
		return QStringLiteral("link:") + info.absoluteFilePath();
	}
	const QString canonical = info.canonicalFilePath();
	const QString resolved = canonical.isEmpty() ? info.absoluteFilePath() : canonical;
	if (resolved.endsWith(QLatin1String(".desktop"), Qt::CaseInsensitive)) {
		if (const AppEntry *app = appByFile(resolved)) {
			return QStringLiteral("app:") + app->id;
		}
		return QStringLiteral("app:") + QFileInfo(resolved).fileName();
	}
	return QStringLiteral("file:") + resolved;
}

static QString customIconStorePath(const QString &key) {
	const QByteArray hash = QCryptographicHash::hash(key.toUtf8(),
		QCryptographicHash::Sha256).toHex();
	return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
		"/zacos9/custom-icons/" + QString::fromLatin1(hash) + ".png";
}

/* A file inside a backed VFS folder (Theme Files, Applications) has a
 * virtual path with a real file behind it; the Theme Installer stamps
 * its icon on the real file, so look there. */
static QString vfsItemBacking(const QString &path) {
	const int slash = path.lastIndexOf('/');
	if (slash <= 0) {
		return QString();
	}
	const VNode *parent = vfsNode(path.left(slash));
	if (!parent || parent->kind != VKind::Backed || parent->backing.isEmpty()) {
		return QString();
	}
	return parent->backing + "/" + path.mid(slash + 1);
}

static QImage directCustomIconImage(const QString &path) {
	QString real = path;
	if (vfsIsVirtual(path)) {
		const QString backing = vfsItemBacking(path);
		if (!backing.isEmpty()) {
			real = backing;
		}
	}
	if (!vfsIsVirtual(real) && !QFileInfo(real).isSymLink()) {
		const QByteArray name = QFile::encodeName(real);
		const ssize_t size = lgetxattr(name.constData(), CUSTOM_ICON_ATTR, nullptr, 0);
		if (size > 0 && size <= CUSTOM_ICON_MAX) {
			QByteArray encoded(static_cast<int>(size), Qt::Uninitialized);
			if (lgetxattr(name.constData(), CUSTOM_ICON_ATTR, encoded.data(),
					static_cast<size_t>(encoded.size())) == size) {
				const QImage img = decodeCustomIconPng(encoded);
				if (!img.isNull()) {
					return img;
				}
			}
		}
	}
	const QString store = customIconStorePath(customIconKey(real));
	QFile f(store);
	if (f.exists() && f.size() > 0 && f.size() <= CUSTOM_ICON_MAX && f.open(QIODevice::ReadOnly)) {
		return decodeCustomIconPng(f.readAll());
	}
	return {};
}

/* A user-given icon, else the one the item itself carries from Mac OS 9
 * (a folder's Icon\r resource, or a file's own fork). */
static QImage ownIconImage(const QString &path) {
	const QImage custom = directCustomIconImage(path);
	if (!custom.isNull()) {
		return custom;
	}
	return macResourceIconImage(path);
}

QImage customIconImage(const QString &path) {
	const QImage direct = ownIconImage(path);
	if (!direct.isNull()) {
		return direct;
	}
	/* Resolve aliases to their target. */
	const QFileInfo info(path);
	QString target = path;
	if (info.isSymLink()) {
		QString virtualTarget;
		if (aliasVirtualTarget(path, &virtualTarget)) {
			target = virtualTarget;
		} else {
			const QString canonical = info.canonicalFilePath();
			if (!canonical.isEmpty() && canonical != info.absoluteFilePath()) {
				target = canonical;
			}
		}
	}
	/* A Finder application item names the application, not its desktop
	 * entry; look through to the entry for its icon and custom icon. */
	if (vfsIsVirtual(target)) {
		const VNode *node = vfsNode(target);
		if (node && node->kind == VKind::Launcher && node->actionId.isEmpty() &&
				!node->appId.isEmpty()) {
			if (const AppEntry *app = appById(node->appId)) {
				target = app->file;
			}
		}
	}
	/* An alias without a custom icon of its own inherits its original's. */
	if (target != path) {
		const QImage inherited = ownIconImage(target);
		if (!inherited.isNull()) {
			return inherited;
		}
	}
	/* An application's own icon (ZacOS's pieces and installed apps) is
	 * shown for the app and any alias to it, the way Mac OS showed an
	 * application's icon for its documents. */
	const QString resolved = target.endsWith(QLatin1String(".desktop"), Qt::CaseInsensitive)
		? target : QString();
	if (!resolved.isEmpty()) {
		if (const AppEntry *app = appByFile(resolved)) {
			if (!app->icon32.empty()) {
				QImage icon(PL_ICON_LARGE, PL_ICON_LARGE, QImage::Format_ARGB32);
				icon.fill(Qt::transparent);
				for (int y = 0; y < PL_ICON_LARGE; y++) {
					memcpy(icon.scanLine(y), app->icon32.data() + y * PL_ICON_LARGE,
						PL_ICON_LARGE * sizeof(uint32_t));
				}
				return icon;
			}
		}
	}
	return {};
}

bool writeCustomIconImage(const QString &path, const QImage &source) {
	if (source.isNull() || source.width() > 4096 || source.height() > 4096 ||
			static_cast<qint64>(source.width()) * source.height() > 16 * 1024 * 1024) {
		errno = source.isNull() ? EINVAL : EFBIG;
		return false;
	}
	QImage image(PL_ICON_LARGE, PL_ICON_LARGE, QImage::Format_ARGB32);
	image.fill(Qt::transparent);
	const QImage scaled = source.scaled(PL_ICON_LARGE, PL_ICON_LARGE, Qt::KeepAspectRatio,
		Qt::SmoothTransformation);
	QPainter painter(&image);
	painter.drawImage((PL_ICON_LARGE - scaled.width()) / 2,
		(PL_ICON_LARGE - scaled.height()) / 2, scaled);
	painter.end();
	QByteArray encoded;
	QBuffer buffer(&encoded);
	if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG") ||
			encoded.isEmpty() || encoded.size() > CUSTOM_ICON_MAX) {
		errno = EFBIG;
		return false;
	}
	const QFileInfo info(path);
	if (!vfsIsVirtual(path) && !info.isSymLink()) {
		const QByteArray name = QFile::encodeName(path);
		if (lsetxattr(name.constData(), CUSTOM_ICON_ATTR, encoded.constData(),
				static_cast<size_t>(encoded.size()), 0) == 0) {
			QFile::remove(customIconStorePath(customIconKey(path)));
			return true;
		}
		if (!info.exists() || (errno != EACCES && errno != EPERM && errno != EROFS &&
				errno != ENOTSUP && errno != EOPNOTSUPP)) {
			return false;
		}
	}
	const QString store = customIconStorePath(customIconKey(path));
	if (!QDir().mkpath(QFileInfo(store).absolutePath())) {
		return false;
	}
	QSaveFile f(store);
	return f.open(QIODevice::WriteOnly) && f.write(encoded) == encoded.size() && f.commit();
}

bool clearCustomIconImage(const QString &path) {
	bool ok = true;
	if (!vfsIsVirtual(path) && !QFileInfo(path).isSymLink()) {
		const QByteArray name = QFile::encodeName(path);
		if (lremovexattr(name.constData(), CUSTOM_ICON_ATTR) != 0 && errno != ENODATA &&
				errno != EACCES && errno != EPERM && errno != EROFS &&
				errno != ENOTSUP && errno != EOPNOTSUPP) {
			ok = false;
		}
	}
	const QString store = customIconStorePath(customIconKey(path));
	if (QFile::exists(store) && !QFile::remove(store)) {
		ok = false;
	}
	return ok;
}

/* Folders a classic Mac makes on any file server it writes to, and hides
 * there with its own invisible flag. */
static bool macHousekeeping(const QString &name) {
	static const QStringList names = { "Network Trash Folder", "TheVolumeSettingsFolder",
		"TheFindByContentFolder", "Temporary Items", "Icon\r" };
	return names.contains(name);
}

/* Is this inside ~/Games (or any folder below it)? */
static bool inGamesFolder(const QFileInfo &info) {
	return info.absoluteFilePath().startsWith(QDir::homePath() + "/Games/");
}

/* A bin/cue PlayStation game shows as its .bin in ~/Games (and any folder
 * below it): the cue is the same game's track list, not a second item. A cue
 * without a same-named .bin stays visible. */
static bool hiddenGameCue(const QFileInfo &info) {
	if (info.suffix().compare(QLatin1String("cue"), Qt::CaseInsensitive) != 0) {
		return false;
	}
	return inGamesFolder(info) && hasSiblingBin(info);
}

std::vector<std::unique_ptr<Item>> listFolder(const QString &path) {
	if (vfsIsVirtual(path)) {
		return vfsList(path);
	}
	std::vector<std::unique_ptr<Item>> items;
	QDir dir(path);
	const auto entries = dir.entryInfoList(
		QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System, QDir::Name | QDir::IgnoreCase);
	for (const QFileInfo &info : entries) {
		if (!macHousekeeping(info.fileName()) && !hiddenGameCue(info)) {
			items.push_back(makeItem(info));
		}
	}
	return items;
}

std::unique_ptr<Item> makeItem(const QFileInfo &info) {
	auto item = std::make_unique<Item>();
	item->name = info.fileName();
	item->path = info.absoluteFilePath();
	item->kind = iconKindFor(item->path);
	item->isDir = info.isDir();
	item->isAlias = info.isSymLink();
	item->shared = item->isDir && isSharedFolder(item->path);
	item->size = info.isDir() ? 0 : info.size();
	item->modified = info.lastModified();
	item->labelIndex = readLabel(item->path);
	const QImage custom = customIconImage(item->path);
	if (!custom.isNull()) {
		const QImage small = custom.scaled(PL_ICON_SMALL, PL_ICON_SMALL,
			Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
		item->customIcon32.resize(PL_ICON_LARGE * PL_ICON_LARGE);
		item->customIcon16.resize(PL_ICON_SMALL * PL_ICON_SMALL);
		for (int y = 0; y < PL_ICON_LARGE; y++) {
			memcpy(item->customIcon32.data() + y * PL_ICON_LARGE, custom.constScanLine(y),
				PL_ICON_LARGE * sizeof(uint32_t));
		}
		for (int y = 0; y < PL_ICON_SMALL; y++) {
			memcpy(item->customIcon16.data() + y * PL_ICON_SMALL, small.constScanLine(y),
				PL_ICON_SMALL * sizeof(uint32_t));
		}
	}
	if (!item->isDir) {
		QString shown = nameWithoutExtension(item->name);
		/* The track of a hidden bin/cue pair shows without .bin too. */
		if (item->kind == PL_ICON_ROM_PS1 &&
				item->name.endsWith(QLatin1String(".bin"), Qt::CaseInsensitive) &&
				inGamesFolder(info) && !siblingCuePath(item->path).isEmpty()) {
			shown = item->name.left(item->name.size() - 4);
			item->hiddenCue = !shown.isEmpty();
		}
		if (shown != item->name) {
			item->shownName = shown;
		}
	}
	if (appTrashMarker(item->path)) {
		item->shownName.clear();
		TrashedApplication entry;
		QString error;
		if (appTrashRead(item->path, &entry, &error)) {
			item->name = entry.name;
			item->kind = PL_ICON_APPLICATION;
			if (item->customIcon32.empty()) {
				if (const AppEntry *app = appById(entry.id)) {
					item->customIcon32 = app->icon32;
					item->customIcon16 = app->icon16;
				}
			}
		} else {
			qWarning().noquote() << error;
		}
	}
	/* An application's alias: a link to its desktop file. It looks and
	 * opens like the application. */
	QString virtualTarget;
	const QString target = item->isAlias ? info.canonicalFilePath() : QString();
	if (target.endsWith(QLatin1String(".desktop"))) {
		item->kind = pl_icon_for_program(target.toUtf8().constData()); /* ZacOS's own have theirs */
		if (item->customIcon32.empty()) {
			if (const AppEntry *app = appByFile(target)) {
				item->customIcon32 = app->icon32;
				item->customIcon16 = app->icon16;
			}
		}
	} else if (item->isAlias && aliasVirtualTarget(item->path, &virtualTarget)) {
		/* An alias of one of the Finder's own items names a virtual
		 * path; give it that item's icon and folder behaviour. */
		if (const VNode *node = vfsNode(virtualTarget)) {
			item->kind = node->icon;
			item->isDir = node->kind != VKind::Launcher && node->kind != VKind::Font &&
				(node->kind != VKind::Resource || node->resourceDirectory);
			if (node->kind == VKind::Launcher && node->actionId.isEmpty() &&
					!node->appId.isEmpty()) {
				if (const AppEntry *app = appById(node->appId)) {
					item->customIcon32 = app->icon32;
					item->customIcon16 = app->icon16;
				}
			}
		}
	} else if (item->isAlias) {
		/* An alias of an ordinary file: take the target's custom icon,
		 * so Get Info and the Sniffer show what the original shows. */
		const QString resolved = info.canonicalFilePath();
		if (!resolved.isEmpty() && resolved != item->path && item->customIcon32.empty()) {
			const QImage inherited = customIconImage(resolved);
			if (!inherited.isNull()) {
				const QImage small = inherited.scaled(PL_ICON_SMALL, PL_ICON_SMALL,
					Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
				item->customIcon32.resize(PL_ICON_LARGE * PL_ICON_LARGE);
				item->customIcon16.resize(PL_ICON_SMALL * PL_ICON_SMALL);
				for (int y = 0; y < PL_ICON_LARGE; y++) {
					memcpy(item->customIcon32.data() + y * PL_ICON_LARGE, inherited.constScanLine(y),
						PL_ICON_LARGE * sizeof(uint32_t));
				}
				for (int y = 0; y < PL_ICON_SMALL; y++) {
					memcpy(item->customIcon16.data() + y * PL_ICON_SMALL, small.constScanLine(y),
						PL_ICON_SMALL * sizeof(uint32_t));
				}
			}
		}
	}
	return item;
}

/* The label's box, centred under the icon; with `limitW`, moved sideways
 * to stay within 0..limitW-1 (a whole name near a screen's edge). */
static void labelBox(Item &item, int x, int y, int *l, int *t, int *r, int *b, int limitW = 0) {
	int w = item.shownLabel().inkWidth();
	int cx = x + PL_ICON_LARGE / 2;
	*l = cx - w / 2 - LABEL_PAD_X;
	*r = *l + w - 1 + 2 * LABEL_PAD_X;
	if (limitW > 0) {
		const int shift = *r > limitW - 1 ? limitW - 1 - *r : *l < 0 ? -*l : 0;
		*l += shift;
		*r += shift;
	}
	*t = y + PL_ICON_LARGE + LABEL_GAP;
	*b = *t + item.labelBoxHeight(item.label, LABEL_H) - 1;
}

int nearestFreeSlot(QPoint p, const std::function<QPoint(int)> &slot, int slotCount,
		const QSet<int> &taken) {
	int best = -1;
	qint64 bestDist = 0;
	for (int s = 0; s < slotCount; s++) {
		if (taken.contains(s)) {
			continue;
		}
		const QPoint d = slot(s) - p;
		const qint64 dist = qint64(d.x()) * d.x() + qint64(d.y()) * d.y();
		if (best < 0 || dist < bestDist) {
			best = s;
			bestDist = dist;
		}
	}
	return best;
}

void placeIcons(const std::vector<Item *> &items, const QHash<QString, QPoint> &placed,
		const std::function<QPoint(int)> &slot, int cellW, int cellH, int iconInset) {
	const int inset = iconInset >= 0 ? iconInset : (cellW - PL_ICON_LARGE) / 2;
	auto footprint = [&](QPoint icon) {
		return QRect(icon.x() - inset, icon.y(), cellW, cellH);
	};
	std::vector<QRect> taken;
	std::vector<Item *> unplaced;
	for (Item *item : items) {
		auto it = placed.find(item->key());
		if (it != placed.end()) {
			item->pos = *it;
			taken.push_back(footprint(item->pos));
		} else {
			unplaced.push_back(item);
		}
	}
	int s = 0;
	for (Item *item : unplaced) {
		for (;; s++) {
			const QRect cell = footprint(slot(s));
			bool clash = false;
			for (const QRect &r : taken) {
				clash |= r.intersects(cell);
			}
			if (!clash) {
				break;
			}
		}
		item->pos = slot(s);
		taken.push_back(footprint(item->pos));
		s++;
	}
}

bool acceptsDrops(const Item &item) {
	/* Most curated folders have nowhere to put a file; only the ones
	 * standing for a real directory, and the few vfsAcceptsDrops() names
	 * as taking a particular kind of drop, do. */
	if (item.isVirtual) {
		return vfsAcceptsDrops(item.path);
	}
	/* A desktop printer prints what's dropped on it. */
	return item.kind == PL_ICON_FOLDER || item.kind == PL_ICON_DISK ||
		item.kind == PL_ICON_TRASH_EMPTY || item.kind == PL_ICON_TRASH_FULL || item.kind == PL_ICON_PRINTER;
}

bool iconLabelContains(Item &item, int x, int y, QPoint p, int limitW) {
	int l, t, r, b;
	labelBox(item, x, y, &l, &t, &r, &b, limitW);
	return QRect(QPoint(l, t), QPoint(r, b)).contains(p);
}

namespace {

/* `pixels` (straight-alpha ARGB, from x from) scaled to `to` square. */
std::vector<uint32_t> scaledArgb(const std::vector<uint32_t> &pixels, int from, int to) {
	if (from == to) {
		return pixels;
	}
	const QImage src(reinterpret_cast<const uchar *>(pixels.data()), from, from,
		from * 4, QImage::Format_ARGB32);
	const QImage img = src.scaled(to, to, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
		.convertToFormat(QImage::Format_ARGB32);
	std::vector<uint32_t> out(static_cast<size_t>(to) * to);
	for (int y = 0; y < to; y++) {
		memcpy(out.data() + static_cast<size_t>(y) * to, img.constScanLine(y),
			static_cast<size_t>(to) * sizeof(uint32_t));
	}
	return out;
}

/* The Platinum document page with its text lines wiped, and the
 * application's icon laid on it (16 px on the large page, 8 on the
 * small), as the Mac drew an application's documents. */
std::vector<uint32_t> composeDocument(const std::vector<uint32_t> &appIcon16, int size) {
	Pixels page(size, size);
	/* The page is artwork: keep its paper and ink in the icon's own colours. */
	page.c.raw = true;
	pl_icon_paint(&page.c, 0, 0, PL_ICON_DOCUMENT, size, false);
	const bool large = size >= 32;
	/* Inside the page's frame, below its folded corner. */
	if (large) {
		pl_fill(&page.c, 7, 8, 24, 29, C_WHITE);
	} else {
		pl_fill(&page.c, 4, 5, 11, 13, C_WHITE);
	}
	const int glyph = large ? 16 : 8;
	const std::vector<uint32_t> icon = scaledArgb(appIcon16, 16, glyph);
	pl_image_blend(&page.c, large ? 8 : 4, large ? 12 : 5, icon.data(), glyph, glyph, false);
	std::vector<uint32_t> out(static_cast<size_t>(size) * size);
	for (int y = 0; y < size; y++) {
		memcpy(out.data() + static_cast<size_t>(y) * size, page.img.constScanLine(y),
			static_cast<size_t>(size) * sizeof(uint32_t));
	}
	return out;
}

/* MIME types that are packaging formats: zip, 7z, rar, tar and the
 * compression formats; StuffIt's .sit included. */
bool isArchiveMime(const QString &mime) {
	static const QSet<QString> archives{
		"application/zip", "application/x-zip-compressed",
		"application/x-7z-compressed", "application/vnd.rar",
		"application/x-rar-compressed", "application/x-tar",
		"application/gzip", "application/x-gzip", "application/x-bzip2",
		"application/x-xz", "application/x-stuffit", "application/x-sit", "application/mac-binhex40",
		"application/x-sitx", "application/x-compress", "application/x-lzip",
		"application/zstd", "application/x-lz4", "application/x-zstd",
	};
	return archives.contains(mime);
}

/* A document page with a zipper down it: an archive (zip, stuffit, 7z)
 * is a package of files, and the zipper says so even at 16 px. */
std::vector<uint32_t> composeArchive(int size) {
	Pixels page(size, size);
	pl_icon_paint(&page.c, 0, 0, PL_ICON_DOCUMENT, size, false);
	const bool large = size >= 32;
	const int x = size / 2 - (large ? 1 : 0);
	const int top = large ? 8 : 5, bottom = large ? 28 : 13;
	for (int y = top; y <= bottom; y++) {
		const bool left = ((y - top) / (large ? 2 : 1)) % 2 == 0;
		pl_put(&page.c, x + (left ? 0 : 1), y, 0xFF3A3A3Au);
		pl_put(&page.c, x + (left ? 1 : 0), y, 0xFFA8A8A8u);
	}
	std::vector<uint32_t> out(static_cast<size_t>(size) * size);
	for (int y = 0; y < size; y++) {
		memcpy(out.data() + static_cast<size_t>(y) * size, page.img.constScanLine(y),
			static_cast<size_t>(size) * sizeof(uint32_t));
	}
	return out;
}

} // namespace

const std::vector<uint32_t> *documentIcon(const QString &mimeType, int size) {
	struct Icons {
		std::vector<uint32_t> large, small;
	};
	static QHash<QString, Icons> cache;
	static unsigned generation = 0;
	static bool watchingApps = false;
	if (!watchingApps) {
		watchingApps = true;
		/* A newly installed (or removed) application can change the
		 * default for any type, and brings its icon. */
		appOnChange([] { fileAssocInvalidate(); });
	}
	if (generation != fileAssocGeneration()) {
		generation = fileAssocGeneration();
		cache.clear();
	}
	if (mimeType.isEmpty()) {
		return nullptr;
	}
	if (isArchiveMime(mimeType)) {
		static std::vector<uint32_t> archiveLarge, archiveSmall;
		if (archiveLarge.empty()) {
			archiveLarge = composeArchive(PL_ICON_LARGE);
			archiveSmall = composeArchive(PL_ICON_SMALL);
		}
		return size >= 32 ? &archiveLarge : &archiveSmall;
	}
	auto it = cache.find(mimeType);
	if (it == cache.end()) {
		Icons icons;
		const QString id = defaultAppFor(mimeType);
		/* The icon comes straight from the application's desktop entry:
		 * asking the Applications database for it would make the first
		 * folder draw wait on dpkg for every installed application. */
		if (mimeType == QLatin1String("application/x-hypercard-stack")) {
			/* HyperCard stacks are themselves the document icon; the
			 * Finder should not draw a page around them. */
			icons.large = id.isEmpty() ? std::vector<uint32_t>{}
				: appIconPixels(id, PL_ICON_LARGE);
			icons.small = id.isEmpty() ? std::vector<uint32_t>{}
				: appIconPixels(id, PL_ICON_SMALL);
		} else {
			const std::vector<uint32_t> glyph = id.isEmpty() ? std::vector<uint32_t>{}
				: appIconPixels(id, 16);
			if (glyph.size() == 16 * 16) {
				icons.large = composeDocument(glyph, PL_ICON_LARGE);
				icons.small = composeDocument(glyph, PL_ICON_SMALL);
			}
		}
		it = cache.insert(mimeType, icons);
	}
	const std::vector<uint32_t> &icon = size >= 32 ? it->large : it->small;
	return icon.empty() ? nullptr : &icon;
}

/* "A" on a font's suitcase label (the white panel of
 * assets/icons/platinum-icons.picon's "font" icon): in the font itself on
 * the large icon; on the small one, five pixels square, the same for all. */
static void paintFontSample(pl_canvas *c, const Item &item, int x, int y, int size) {
	if (size < 32) {
		static const char *const small[] = { "..0..", ".0.0.", ".000.", "0...0", "0...0" };
		pl_grays(c, x + 5, y + 7, small, 5);
		return;
	}
	const QRect panel(x + 9, y + 13, 14, 12);
	const QRect label = panel.intersected(QRect(c->x, c->y, c->width, c->height));
	if (label.isEmpty()) {
		return;
	}
	Text sample;
	sample.t = fontRenderSample(item.fontFile, item.fontFaceIndex, 15);
	const plat_text *t = sample.t;
	if (!t || t->ink_l < 0) {
		return;
	}
	int top = -1, bottom = -1;
	for (int row = 0; row < t->height; row++) {
		for (int col = t->ink_l; col <= t->ink_r; col++) {
			if (t->mask[row * t->stride + col]) {
				top = top < 0 ? row : top;
				bottom = row;
				break;
			}
		}
	}
	if (top < 0) {
		return;
	}
	/* Drawn on a canvas of just the label, so a wide glyph stays on it. */
	pl_canvas onLabel = *c;
	onLabel.raw = true; /* the font sample is drawn on the icon's own page */
	onLabel.px = c->px + (label.top() - c->y) * c->stride + (label.left() - c->x);
	onLabel.x = label.left();
	onLabel.y = label.top();
	onLabel.width = label.width();
	onLabel.height = label.height();
	const int inkX = panel.left() + (panel.width() - (t->ink_r - t->ink_l + 1) + 1) / 2;
	const int inkTop = panel.top() + (panel.height() - (bottom - top + 1) + 1) / 2;
	pl_text(&onLabel, t, inkX, inkTop + (t->baseline - top), C_BLACK);
}

void paintIcon(pl_canvas *c, Item &item, int x, int y, int size, bool highlight) {
	if (!item.thumbnailResolved) {
		if (item.isVirtual || item.isDir || item.kind != PL_ICON_DOCUMENT ||
				!item.customIcon32.empty() ||
				thumbnailFor(item.path, &item.customIcon32, &item.customIcon16) !=
					ThumbnailState::Pending) {
			item.thumbnailResolved = true;
		}
	}
	const std::vector<uint32_t> *custom = size >= 32 ? &item.customIcon32 : &item.customIcon16;
	if (custom->empty() && !item.isVirtual && !item.isDir && item.kind == PL_ICON_DOCUMENT) {
		if (!item.mimeResolved) {
			item.mimeType = fileMimeType(item.path);
			item.mimeResolved = true;
		}
		if (const std::vector<uint32_t> *doc = documentIcon(item.mimeType, size)) {
			custom = doc;
		}
	}
	if (!custom->empty()) {
		/* A real application icon: real alpha, and no Finder-label tint
		 * (it would fight the icon's own colors). */
		pl_image_blend(c, x, y, custom->data(), size, size, highlight);
	} else {
		pl_icon_paint_label(c, x, y, item.iconKind(), size, highlight, item.labelColor());
		if (item.kind == PL_ICON_FONT && !item.fontFile.isEmpty()) {
			paintFontSample(c, item, x, y, size);
		}
		if (item.isUsbVolume && item.iconKind() == PL_ICON_DISK) {
			const int badgeSize = size >= 32 ? 16 : 8;
			Pixels badge(PL_ICON_SMALL, PL_ICON_SMALL);
			pl_icon_paint_label(&badge.c, 0, 0, PL_ICON_EXT_USB,
				PL_ICON_SMALL, highlight, item.labelColor());
			const QImage scaled = badge.img.scaled(badgeSize, badgeSize,
				Qt::IgnoreAspectRatio, Qt::FastTransformation);
			pl_image(c, x + size - badgeSize, y + size - badgeSize,
				reinterpret_cast<const uint32_t *>(scaled.constBits()), badgeSize, badgeSize);
		}
	}
}

/* One canvas pixel, or `fallback` outside it. */
static uint32_t canvas_pixel(pl_canvas *c, int x, int y, uint32_t fallback) {
	const int cx = x + c->x;
	const int cy = y + c->y;
	if (cx < 0 || cy < 0 || cx >= c->width || cy >= c->height) {
		return fallback;
	}
	return c->px[cy * c->stride + cx];
}

void paintIconItem(pl_canvas *c, Item &item, int x, int y, bool onDesktop,
		bool showLabel, bool open) {
	const bool highlight = item.selected || item.dropTarget;
	if (open) {
		/* Mac OS 9 marks an open item's icon with a black dot on alternate
		 * pixels until its window closes. It is not transparent: the
		 * icon's own colours stay behind the dots. Save what is
		 * underneath, paint the icon, then dot the pixels the icon
		 * actually covered. */
		const int n = PL_ICON_LARGE;
		std::vector<uint32_t> under(static_cast<size_t>(n) * n);
		for (int yy = 0; yy < n; yy++) {
			for (int xx = 0; xx < n; xx++) {
				under[static_cast<size_t>(yy) * n + xx] = canvas_pixel(c, x + xx, y + yy, 0);
			}
		}
		paintIcon(c, item, x, y, PL_ICON_LARGE, highlight);
		for (int yy = 0; yy < n; yy++) {
			for (int xx = 0; xx < n; xx++) {
				const size_t at = static_cast<size_t>(yy) * n + xx;
				if (((xx + yy) & 1) != 0 && c->px && canvas_pixel(c, x + xx, y + yy, 0) != under[at]) {
					pl_put_raw(c, x + xx, y + yy, C_BLACK);
				}
			}
		}
	} else {
		paintIcon(c, item, x, y, PL_ICON_LARGE, highlight);
	}
	/* Mac OS 9's default desktop printer: a bold outline round its icon. */
	if (item.kind == PL_ICON_PRINTER) {
		const QString def = desktopDefaultPrinter();
		if (!def.isEmpty() && desktopPrinterQueue(item.path) == def) {
			for (int i = 0; i < 2; i++) {
				pl_outline(c, x - 3 + i, y - 3 + i, x + PL_ICON_LARGE + 2 - i, y + PL_ICON_LARGE + 2 - i, C_BLACK);
			}
		}
	}
	if (showLabel) {
		paintIconLabel(c, item, x, y, onDesktop);
	}
}

void paintIconLabel(pl_canvas *c, Item &item, int x, int y, bool onDesktop) {
	int l, t, r, b;
	labelBox(item, x, y, &l, &t, &r, &b, c->width);
	uint32_t ink = C_BLACK;
	if (item.selected) {
		pl_fill(c, l, t, r, b, C_BLACK);
		ink = C_WHITE;
	} else if (onDesktop) {
		pl_fill(c, l, t, r, b, C_WHITE);
	}
	const auto *text = item.shownLabel().t;
	pl_text(c, text, l + LABEL_PAD_X, t + item.labelBaseline(item.label, LABEL_BASELINE), ink);
}

bool iconItemContains(Item &item, int x, int y, QPoint p, int limitW) {
	if (QRect(x, y, PL_ICON_LARGE, PL_ICON_LARGE).contains(p)) {
		return true;
	}
	int l, t, r, b;
	labelBox(item, x, y, &l, &t, &r, &b, limitW);
	return QRect(QPoint(l, t), QPoint(r, b)).contains(p);
}

QRect iconItemRect(Item &item, int x, int y, int limitW) {
	int l, t, r, b;
	labelBox(item, x, y, &l, &t, &r, &b, limitW);
	return QRect(x, y, PL_ICON_LARGE, PL_ICON_LARGE).united(QRect(QPoint(l, t), QPoint(r, b)));
}

void paintMarquee(pl_canvas *c, const QRect &r) {
	const QRect visible = r.intersected(QRect(c->x, c->y, c->width, c->height));
	if (visible.isEmpty()) {
		return;
	}
	const uint32_t ink = zac_theme_program_dark() ? 0xFFC8C8C8u : GRAY(0x5);
	auto dot = [&](int x, int y) {
		if (((x + y) & 1) == 0) {
			pl_put(c, x, y, ink);
		}
	};
	for (int x = visible.left(); x <= visible.right(); x++) {
		dot(x, r.top());
		dot(x, r.bottom());
	}
	for (int y = visible.top(); y <= visible.bottom(); y++) {
		dot(r.left(), y);
		dot(r.right(), y);
	}
}

void sortIcons(std::vector<Item *> &items, Arrange by) {
	const auto byName = [](Item *a, Item *b) {
		return QString::localeAwareCompare(a->visibleName(), b->visibleName()) < 0;
	};
	/* Newest first; items without a date (virtual ones) after the rest. */
	const auto newest = [&](const QDateTime &da, const QDateTime &db, Item *a, Item *b) {
		if (da.isValid() != db.isValid()) {
			return da.isValid();
		}
		return da != db ? da > db : byName(a, b);
	};
	switch (by) {
	case Arrange::CleanUp:
	case Arrange::Name:
		std::stable_sort(items.begin(), items.end(), byName);
		break;
	case Arrange::Modified:
		std::stable_sort(items.begin(), items.end(), [&](Item *a, Item *b) {
			return newest(a->modified, b->modified, a, b);
		});
		break;
	case Arrange::Created: {
		QHash<Item *, QDateTime> born;
		for (Item *item : items) {
			born.insert(item, item->isVirtual ? QDateTime() : QFileInfo(item->path).birthTime());
		}
		std::stable_sort(items.begin(), items.end(), [&](Item *a, Item *b) {
			return newest(born.value(a), born.value(b), a, b);
		});
		break;
	}
	case Arrange::Size:
		std::stable_sort(items.begin(), items.end(), [&](Item *a, Item *b) {
			return a->size != b->size ? a->size > b->size : byName(a, b);
		});
		break;
	case Arrange::Kind:
		std::stable_sort(items.begin(), items.end(), [&](Item *a, Item *b) {
			const int c = QString::localeAwareCompare(a->kindName(), b->kindName());
			return c != 0 ? c < 0 : byName(a, b);
		});
		break;
	case Arrange::Label:
		std::stable_sort(items.begin(), items.end(), [&](Item *a, Item *b) {
			const int ra = a->labelIndex ? a->labelIndex : PL_LABEL_COUNT;
			const int rb = b->labelIndex ? b->labelIndex : PL_LABEL_COUNT;
			return ra != rb ? ra < rb : byName(a, b);
		});
		break;
	}
}

void arrangeIcons(std::vector<Item *> items, Arrange how,
		const std::function<QPoint(int)> &slot, int slotCount) {
	if (how != Arrange::CleanUp) {
		sortIcons(items, how);
		for (int i = 0; i < static_cast<int>(items.size()) && i < slotCount; i++) {
			items[static_cast<size_t>(i)]->pos = slot(i);
		}
		return;
	}
	std::stable_sort(items.begin(), items.end(), [](Item *a, Item *b) {
		return a->pos.y() != b->pos.y() ? a->pos.y() < b->pos.y() : a->pos.x() < b->pos.x();
	});
	std::vector<bool> taken(static_cast<size_t>(std::max(0, slotCount)), false);
	for (Item *item : items) {
		int best = -1;
		qint64 bestDist = 0;
		for (int s = 0; s < slotCount; s++) {
			if (taken[static_cast<size_t>(s)]) {
				continue;
			}
			const QPoint d = slot(s) - item->pos;
			const qint64 dist = qint64(d.x()) * d.x() + qint64(d.y()) * d.y();
			if (best < 0 || dist < bestDist) {
				best = s;
				bestDist = dist;
			}
		}
		if (best < 0) {
			break;
		}
		taken[static_cast<size_t>(best)] = true;
		item->pos = slot(best);
	}
}
