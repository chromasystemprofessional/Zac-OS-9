#include "pictimage.h"

#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QPen>
#include <QVector>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace {

constexpr int MAX_SIDE = 16384;
constexpr qint64 MAX_PIXELS = 32LL * 1024 * 1024;
constexpr qint64 MAX_FILE_BYTES = 128LL * 1024 * 1024;
constexpr qint64 MAX_FORK_BYTES = 64LL * 1024 * 1024;

quint16 be16(const QByteArray &d, qsizetype at) {
	if (at < 0 || at + 2 > d.size()) {
		return 0;
	}
	const auto *p = reinterpret_cast<const uchar *>(d.constData() + at);
	return quint16((quint16(p[0]) << 8) | p[1]);
}

quint32 be32(const QByteArray &d, qsizetype at) {
	if (at < 0 || at + 4 > d.size()) {
		return 0;
	}
	const auto *p = reinterpret_cast<const uchar *>(d.constData() + at);
	return (quint32(p[0]) << 24) | (quint32(p[1]) << 16) |
		(quint32(p[2]) << 8) | quint32(p[3]);
}

bool pictSignatureAt(const QByteArray &d, int at) {
	if (at < 0 || at + 14 > d.size()) {
		return false;
	}
	const auto *p = reinterpret_cast<const uchar *>(d.constData());
	if (p[at + 10] == 0x00 && p[at + 11] == 0x11 &&
			p[at + 12] == 0x02 && p[at + 13] == 0xFF) {
		return true;
	}
	// Version 1 uses a one-byte Version opcode and version byte.
	return p[at + 10] == 0x11 && (p[at + 11] == 0x01 || p[at + 11] == 0x02);
}

struct PictRect {
	int top = 0, left = 0, bottom = 0, right = 0;
	int width() const { return right - left; }
	int height() const { return bottom - top; }
	bool valid() const { return width() > 0 && height() > 0; }
};

class Reader {
public:
	Reader(const QByteArray &bytes, int start = 0, int end = -1)
		: d(bytes), pos(start), stop(end < 0 ? int(bytes.size()) : end) {}

	bool ok = true;
	QString error;

	int position() const { return pos; }
	const QByteArray &raw() const { return d; }
	int left() const { return stop - pos; }

	bool require(qint64 n) {
		if (n < 0 || qint64(pos) + n > stop) {
			return fail("truncated PICT data");
		}
		return true;
	}
	bool fail(const QString &message) {
		if (ok) {
			ok = false;
			error = message;
		}
		return false;
	}

	quint8 u8() {
		if (!require(1)) {
			return 0;
		}
		return quint8(d.at(pos++));
	}
	qint8 i8() { return qint8(u8()); }
	quint16 u16() {
		if (!require(2)) {
			return 0;
		}
		const quint16 v = be16(d, pos);
		pos += 2;
		return v;
	}
	qint16 i16() { return qint16(u16()); }
	quint32 u32() {
		if (!require(4)) {
			return 0;
		}
		const quint32 v = be32(d, pos);
		pos += 4;
		return v;
	}
	bool skip(qint64 n) {
		if (!require(n)) {
			return false;
		}
		pos += int(n);
		return true;
	}
	bool align() {
		return (pos & 1) == 0 || skip(1);
	}
	quint8 peek8(int ahead = 0) const {
		if (pos + ahead < 0 || qint64(pos) + ahead >= stop) {
			return 0;
		}
		return quint8(d.at(pos + ahead));
	}
	quint16 peek16(int ahead = 0) const {
		if (qint64(pos) + ahead + 2 > stop) {
			return 0;
		}
		return be16(d, pos + ahead);
	}
	QByteArray bytes(int n) {
		if (n < 0 || !require(n)) {
			return {};
		}
		const QByteArray out = d.mid(pos, n);
		pos += n;
		return out;
	}
	PictRect rect() {
		PictRect r;
		r.top = i16();
		r.left = i16();
		r.bottom = i16();
		r.right = i16();
		return r;
	}

private:
	const QByteArray &d;
	int pos;
	int stop;
};

QRgb readRgbColour(Reader &r) {
	const int red = r.u16() >> 8;
	const int green = r.u16() >> 8;
	const int blue = r.u16() >> 8;
	return qRgba(red, green, blue, 255);
}

struct PictMap {
	int rowBytes = 0;
	PictRect bounds;
	bool isPixmap = false;
	int packType = 0;
	int pixelSize = 1;
	int componentCount = 1;
	int componentSize = 1;
	bool hasPalette = false;
	std::array<QRgb, 256> palette{};
};

bool readInlineMap(Reader &r, bool withBase, bool withTable, PictMap &m) {
	if (withBase) {
		r.skip(4); // baseAddr placeholder
	}
	const quint16 rowWord = r.u16();
	m.isPixmap = withBase || (rowWord & 0x8000) != 0;
	m.rowBytes = rowWord & 0x3FFF;
	m.bounds = r.rect();
	if (!r.ok) {
		return false;
	}
	if (!m.isPixmap) {
		m.pixelSize = 1;
		m.packType = 0;
		m.componentCount = 1;
		m.componentSize = 1;
		return true;
	}
	r.skip(2); // pmVersion
	m.packType = r.u16();
	r.skip(4 + 8 + 2); // packSize, hRes/vRes, pixelType
	m.pixelSize = r.u16();
	m.componentCount = r.u16();
	m.componentSize = r.u16();
	r.skip(12); // planeBytes, pmTable, pmReserved
	if (!r.ok) {
		return false;
	}
	for (int i = 0; i < 256; i++) {
		m.palette[size_t(i)] = qRgb(i, i, i);
	}
	if (withTable && m.pixelSize <= 8) {
		r.u32(); // seed
		const quint16 flags = r.u16();
		const quint16 ctSize = r.u16();
		const int entries = std::min<int>(int(ctSize) + 1, 256);
		const bool indexedByPosition = (flags & 0x8000) != 0;
		m.hasPalette = true;
		for (int i = 0; i < entries; i++) {
			const int value = r.u16();
			const int red = r.u16() >> 8;
			const int green = r.u16() >> 8;
			const int blue = r.u16() >> 8;
			const int index = indexedByPosition ? i : value;
			if (index >= 0 && index < 256) {
				m.palette[size_t(index)] = qRgba(red, green, blue, 255);
			}
		}
	}
	return r.ok;
}

bool decodePackBits(const char *data, int length, QByteArray &out, int expected, int unit) {
	out.fill('\0', expected);
	if (unit < 1) {
		return false;
	}
	int written = 0;
	int at = length;
	int p = 0;
	auto emitRun = [&](const char *src, int count) {
		while (count-- > 0 && written + unit <= expected) {
			memcpy(out.data() + written, src, size_t(unit));
			written += unit;
		}
	};
	while (p < at && written < expected) {
		const qint8 flag = qint8(uchar(data[p++]));
		if (flag >= 0) {
			const int n = int(flag) + 1;
			const int bytes = n * unit;
			if (p + bytes > at) {
				return false;
			}
			for (int i = 0; i < n && written < expected; i++) {
				emitRun(data + p + i * unit, 1);
			}
			p += bytes;
		} else if (flag != -128) {
			const int n = 1 - int(flag);
			if (p + unit > at) {
				return false;
			}
			emitRun(data + p, n);
			p += unit;
		}
	}
	return true;
}

bool readRows(Reader &r, const PictMap &m, bool packedBitMap,
		QVector<QRgb> &pixels, int &pixelWidth, int &pixelHeight) {
	const int width = m.bounds.width();
	const int height = m.bounds.height();
	if (!m.bounds.valid() || width > MAX_SIDE || height > MAX_SIDE ||
			qint64(width) * height > MAX_PIXELS || m.rowBytes <= 0 ||
			m.rowBytes > MAX_SIDE * 4) {
		r.fail("PICT bitmap has invalid dimensions");
		return false;
	}
	int minRowBytes = 0;
	if (!m.isPixmap) {
		minRowBytes = (width + 7) / 8;
	} else {
		switch (m.pixelSize) {
		case 1: minRowBytes = (width + 7) / 8; break;
		case 2: minRowBytes = (width * 2 + 7) / 8; break;
		case 4: minRowBytes = (width * 4 + 7) / 8; break;
		case 8: minRowBytes = width; break;
		case 16: minRowBytes = width * 2; break;
		case 24: minRowBytes = width * 3; break;
		case 32: minRowBytes = width * 4; break;
		default: break;
		}
	}
	if (m.isPixmap && m.pixelSize == 32 && m.packType == 2) {
		minRowBytes = width * 3;
	} else if (m.isPixmap && m.pixelSize == 32 &&
			m.packType == 4 && (m.componentCount == 3 || m.componentCount == 4)) {
		minRowBytes = width * m.componentCount;
	}
	if (m.rowBytes < minRowBytes) {
		r.fail("PICT bitmap row is too short");
		return false;
	}
	pixelWidth = width;
	pixelHeight = height;
	pixels.resize(width * height);
	const auto pixelColour = [&](int index) -> QRgb {
		if (m.pixelSize == 1 && !m.hasPalette) {
			return index ? qRgb(0, 0, 0) : qRgb(255, 255, 255);
		}
		if (!m.hasPalette && m.pixelSize < 8) {
			const int max = (1 << m.pixelSize) - 1;
			return qRgb(index * 255 / max, index * 255 / max, index * 255 / max);
		}
		return m.palette[size_t(std::clamp(index, 0, 255))];
	};
	if (!m.isPixmap) {
		QByteArray row;
		const int bytesPerRow = m.rowBytes;
		for (int y = 0; y < height; y++) {
			row.fill('\0', bytesPerRow);
			if (packedBitMap && bytesPerRow >= 8) {
				const int count = bytesPerRow > 250 ? r.u16() : r.u8();
				if (!r.require(count)) {
					return false;
				}
				const QByteArray compressed = r.bytes(count);
				if (!decodePackBits(compressed.constData(), compressed.size(), row,
						bytesPerRow, 1)) {
					r.fail("invalid PackBits PICT bitmap row");
					return false;
				}
			} else {
				const QByteArray raw = r.bytes(bytesPerRow);
				if (!r.ok) {
					return false;
				}
				memcpy(row.data(), raw.constData(), size_t(bytesPerRow));
			}
			for (int x = 0; x < width; x++) {
				const bool ink = (uchar(row.at(x >> 3)) & (0x80u >> (x & 7))) != 0;
				const int index = ink ? 1 : 0;
				pixels[y * width + x] = index ? pixelColour(1) : pixelColour(0);
			}
		}
		return true;
	}

	const int pixelSize = m.pixelSize;
	if (pixelSize != 1 && pixelSize != 2 && pixelSize != 4 && pixelSize != 8 &&
			pixelSize != 16 && pixelSize != 24 && pixelSize != 32) {
		r.fail(QString("unsupported PICT pixel size %1").arg(pixelSize));
		return false;
	}
	const bool componentPacked = pixelSize == 32 && m.packType == 4 &&
		(m.componentCount == 3 || m.componentCount == 4);
	QByteArray row;
	for (int y = 0; y < height; y++) {
		if (componentPacked) {
			const int expected = width * m.componentCount;
			const int count = m.rowBytes > 250 ? r.u16() : r.u8();
			if (!r.require(count)) {
				return false;
			}
			const QByteArray compressed = r.bytes(count);
			QByteArray planes;
			if (!decodePackBits(compressed.constData(), compressed.size(), planes,
					expected, 1)) {
				r.fail("invalid PackBits PICT components");
				return false;
			}
			for (int x = 0; x < width; x++) {
				int a = 255, red, green, blue;
				if (m.componentCount == 4) {
					a = uchar(planes.at(x));
					red = uchar(planes.at(width + x));
					green = uchar(planes.at(2 * width + x));
					blue = uchar(planes.at(3 * width + x));
					if (a == 0) {
						a = 255;
					}
				} else {
					red = uchar(planes.at(x));
					green = uchar(planes.at(width + x));
					blue = uchar(planes.at(2 * width + x));
				}
				pixels[y * width + x] = qRgba(red, green, blue, a);
			}
			continue;
		}
		int expected = m.rowBytes;
		if (m.packType == 2 && pixelSize == 32) {
			expected = width * 3;
		}
		const bool packed = m.packType != 1 && m.packType != 2 &&
			(m.packType > 2 || m.rowBytes >= 8);
		int unit = 1;
		if (m.packType == 3 && pixelSize == 16) {
			unit = 2;
		} else if (m.packType == 4 && pixelSize == 32) {
			unit = 4;
		}
		if (packed) {
			const int count = m.rowBytes > 250 ? r.u16() : r.u8();
			if (!r.require(count)) {
				return false;
			}
			const QByteArray compressed = r.bytes(count);
			if (!decodePackBits(compressed.constData(), compressed.size(), row,
					expected, unit)) {
				r.fail("invalid PackBits PICT row");
				return false;
			}
		} else {
			row = r.bytes(expected);
			if (!r.ok) {
				return false;
			}
		}
		if (pixelSize == 1) {
			for (int x = 0; x < width; x++) {
				const bool ink = (uchar(row.at(x >> 3)) & (0x80u >> (x & 7))) != 0;
				pixels[y * width + x] = pixelColour(ink ? 1 : 0);
			}
		} else if (pixelSize == 2) {
			for (int x = 0; x < width; x++) {
				const int shift = 6 - 2 * (x & 3);
				const int index = (uchar(row.at(x >> 2)) >> shift) & 0x03;
				pixels[y * width + x] = pixelColour(index);
			}
		} else if (pixelSize == 4) {
			for (int x = 0; x < width; x++) {
				const uchar byte = uchar(row.at(x >> 1));
				const int index = (x & 1) ? (byte & 0x0F) : (byte >> 4);
				pixels[y * width + x] = pixelColour(index);
			}
		} else if (pixelSize == 8) {
			for (int x = 0; x < width; x++) {
				pixels[y * width + x] = pixelColour(uchar(row.at(x)));
			}
		} else if (pixelSize == 16) {
			for (int x = 0; x < width && 2 * x + 1 < row.size(); x++) {
				const quint16 value = quint16((uchar(row.at(2 * x)) << 8) |
					uchar(row.at(2 * x + 1)));
				const int r5 = (value >> 10) & 0x1F;
				const int g5 = (value >> 5) & 0x1F;
				const int b5 = value & 0x1F;
				pixels[y * width + x] = qRgb((r5 << 3) | (r5 >> 2),
					(g5 << 3) | (g5 >> 2), (b5 << 3) | (b5 >> 2));
			}
		} else if (pixelSize == 24) {
			for (int x = 0; x < width && 3 * x + 2 < row.size(); x++) {
				pixels[y * width + x] = qRgb(uchar(row.at(3 * x)),
					uchar(row.at(3 * x + 1)), uchar(row.at(3 * x + 2)));
			}
		} else { // 32
			const bool fourBytes = row.size() >= width * 4 &&
				!(m.packType == 2 || (m.packType == 4 && m.componentCount == 3));
			for (int x = 0; x < width; x++) {
				if (fourBytes) {
					if (4 * x + 3 >= row.size()) {
						break;
					}
					int a = uchar(row.at(4 * x));
					if (a == 0) {
						a = 255;
					}
					pixels[y * width + x] = qRgba(uchar(row.at(4 * x + 1)),
						uchar(row.at(4 * x + 2)), uchar(row.at(4 * x + 3)), a);
				} else {
					if (3 * x + 2 >= row.size()) {
						break;
					}
					pixels[y * width + x] = qRgb(uchar(row.at(3 * x)),
						uchar(row.at(3 * x + 1)), uchar(row.at(3 * x + 2)));
				}
			}
		}
	}
	return true;
}

struct PictState {
	PictRect frame;
	QRgb fore = qRgb(0, 0, 0);
	QRgb back = qRgb(255, 255, 255);
	int mode = 0;
	int penWidth = 1;
	int penHeight = 1;
	int penX = 0, penY = 0;
	PictRect lastRect;
};

inline void putPixel(QImage &image, int x, int y, QRgb colour) {
	if (x < 0 || y < 0 || x >= image.width() || y >= image.height()) {
		return;
	}
	*reinterpret_cast<QRgb *>(image.scanLine(y) + x * 4) = colour;
}

PictRect mapRect(const PictRect &r, const PictRect &frame) {
	PictRect out;
	out.left = r.left - frame.left;
	out.top = r.top - frame.top;
	out.right = r.right - frame.left;
	out.bottom = r.bottom - frame.top;
	return out;
}

int channel(int value, int shift) { return (value >> shift) & 0xFF; }

QRgb combinePixels(QRgb src, QRgb dst, int mode) {
	switch (mode & 0x07) {
	case 1: // srcOr
		return qRgba(channel(src, 16) | channel(dst, 16),
			channel(src, 8) | channel(dst, 8),
			channel(src, 0) | channel(dst, 0), 255);
	case 2: // srcXor
		return qRgba(channel(src, 16) ^ channel(dst, 16),
			channel(src, 8) ^ channel(dst, 8),
			channel(src, 0) ^ channel(dst, 0), 255);
	case 3: // srcBic
		return qRgba(channel(src, 16) & ~channel(dst, 16) & 0xFF,
			channel(src, 8) & ~channel(dst, 8) & 0xFF,
			channel(src, 0) & ~channel(dst, 0) & 0xFF, 255);
	case 4: // notSrcCopy
		return qRgba(255 - channel(src, 16), 255 - channel(src, 8),
			255 - channel(src, 0), 255);
	case 5: // notSrcOr
		return qRgba(~(channel(src, 16) | channel(dst, 16)) & 0xFF,
			~(channel(src, 8) | channel(dst, 8)) & 0xFF,
			~(channel(src, 0) | channel(dst, 0)) & 0xFF, 255);
	case 6: // notSrcXor
		return qRgba(~(channel(src, 16) ^ channel(dst, 16)) & 0xFF,
			~(channel(src, 8) ^ channel(dst, 8)) & 0xFF,
			~(channel(src, 0) ^ channel(dst, 0)) & 0xFF, 255);
	case 7: // notSrcBic
		return qRgba(~(channel(src, 16) & ~channel(dst, 16)) & 0xFF,
			~(channel(src, 8) & ~channel(dst, 8)) & 0xFF,
			~(channel(src, 0) & ~channel(dst, 0)) & 0xFF, 255);
	default:
		return src;
	}
}

void blitBitmap(QImage &image, const QVector<QRgb> &pixels, int sourceWidth,
		int sourceHeight, const PictRect &bounds, const PictRect &srcRect,
		const PictRect &dstRect, const PictRect &frame, int mode) {
	if (sourceWidth <= 0 || sourceHeight <= 0 || !dstRect.valid()) {
		return;
	}
	const int sw = srcRect.valid() ? srcRect.width() : bounds.width();
	const int sh = srcRect.valid() ? srcRect.height() : bounds.height();
	const int dw = dstRect.width();
	const int dh = dstRect.height();
	if (sw <= 0 || sh <= 0) {
		return;
	}
	for (int dy = 0; dy < dh; dy++) {
		const int sy = srcRect.top + dy * sh / dh - bounds.top;
		if (sy < 0 || sy >= sourceHeight) {
			continue;
		}
		const int oy = dstRect.top + dy - frame.top;
		for (int dx = 0; dx < dw; dx++) {
			const int sx = srcRect.left + dx * sw / dw - bounds.left;
			if (sx < 0 || sx >= sourceWidth) {
				continue;
			}
			const int ox = dstRect.left + dx - frame.left;
			if (ox < 0 || oy < 0 || ox >= image.width() || oy >= image.height()) {
				continue;
			}
			const QRgb src = pixels[sy * sourceWidth + sx];
			QRgb *dst = reinterpret_cast<QRgb *>(image.scanLine(oy) + ox * 4);
			*dst = combinePixels(src, *dst, mode);
		}
	}
}

void fillRectCanvas(QImage &image, const PictRect &rect, QRgb colour, bool frame, bool invert,
		int penWidth, int penHeight) {
	if (!rect.valid()) {
		return;
	}
	const int x0 = std::max(0, rect.left);
	const int y0 = std::max(0, rect.top);
	const int x1 = std::min(image.width(), rect.right);
	const int y1 = std::min(image.height(), rect.bottom);
	if (!frame) {
		for (int y = y0; y < y1; y++) {
			QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
			for (int x = x0; x < x1; x++) {
				if (invert) {
					const QRgb old = line[x];
					line[x] = qRgba(255 - qRed(old), 255 - qGreen(old), 255 - qBlue(old), 255);
				} else {
					line[x] = colour;
				}
			}
		}
		return;
	}
	const int pw = std::max(1, penWidth);
	const int ph = std::max(1, penHeight);
	for (int y = y0; y < std::min(y1, y0 + ph); y++) {
		QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
		for (int x = x0; x < x1; x++) {
			line[x] = invert ? qRgba(255 - qRed(line[x]), 255 - qGreen(line[x]),
				255 - qBlue(line[x]), 255) : colour;
		}
	}
	for (int y = std::max(y0, y1 - ph); y < y1; y++) {
		QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
		for (int x = x0; x < x1; x++) {
			line[x] = invert ? qRgba(255 - qRed(line[x]), 255 - qGreen(line[x]),
				255 - qBlue(line[x]), 255) : colour;
		}
	}
	for (int y = y0; y < y1; y++) {
		QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
		for (int x = x0; x < std::min(x1, x0 + pw); x++) {
			line[x] = invert ? qRgba(255 - qRed(line[x]), 255 - qGreen(line[x]),
				255 - qBlue(line[x]), 255) : colour;
		}
		for (int x = std::max(x0, x1 - pw); x < x1; x++) {
			line[x] = invert ? qRgba(255 - qRed(line[x]), 255 - qGreen(line[x]),
				255 - qBlue(line[x]), 255) : colour;
		}
	}
}

void drawLineCanvas(QImage &image, int x0, int y0, int x1, int y1, QRgb colour,
		int penWidth, int penHeight) {
	const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
	const int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
	int error = dx + dy;
	int x = x0, y = y0;
	const int pw = std::max(1, penWidth), ph = std::max(1, penHeight);
	for (;;) {
		for (int py = 0; py < ph; py++) {
			for (int px = 0; px < pw; px++) {
				putPixel(image, x + px, y + py, colour);
			}
		}
		if (x == x1 && y == y1) {
			break;
		}
		const int e2 = error * 2;
		if (e2 >= dy) {
			error += dy;
			x += sx;
		}
		if (e2 <= dx) {
			error += dx;
			y += sy;
		}
	}
}

void drawOvalCanvas(QImage &image, const PictRect &rect, int verb, QRgb fore, QRgb back) {
	if (!rect.valid()) {
		return;
	}
	const bool filled = verb == 1 || verb == 2 || verb == 4;
	const QRgb colour = verb == 2 ? back : fore;
	const QRectF area(rect.left, rect.top, rect.width(), rect.height());
	if (verb == 3) {
		QImage tmp(image.size(), QImage::Format_ARGB32);
		tmp.fill(Qt::transparent);
		QPainter p(&tmp);
		p.setRenderHint(QPainter::Antialiasing, false);
		p.setPen(Qt::NoPen);
		p.setBrush(Qt::white);
		p.drawEllipse(area);
		p.end();
		for (int y = std::max(0, rect.top); y < std::min(image.height(), rect.bottom); y++) {
			const QRgb *mask = reinterpret_cast<const QRgb *>(tmp.constScanLine(y));
			QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
			for (int x = std::max(0, rect.left); x < std::min(image.width(), rect.right); x++) {
				if (qAlpha(mask[x]) != 0) {
					const QRgb old = line[x];
					line[x] = qRgba(255 - qRed(old), 255 - qGreen(old), 255 - qBlue(old), 255);
				}
			}
		}
		return;
	}
	QPainter p(&image);
	p.setRenderHint(QPainter::Antialiasing, false);
	const QColor qc = QColor::fromRgba(colour);
	p.setPen(QPen(qc, verb == 0 ? 1 : 0, Qt::SolidLine));
	p.setBrush(filled ? QBrush(qc) : Qt::NoBrush);
	p.drawEllipse(area);
}

void drawRoundedRectCanvas(QImage &image, const PictRect &rect, int verb, QRgb fore, QRgb back) {
	if (!rect.valid()) {
		return;
	}
	const bool filled = verb == 1 || verb == 2 || verb == 4;
	const QRgb colour = verb == 2 ? back : fore;
	const QRectF area(rect.left, rect.top, rect.width(), rect.height());
	QPainter p(&image);
	p.setRenderHint(QPainter::Antialiasing, false);
	const QColor qc = QColor::fromRgba(colour);
	p.setPen(QPen(qc, verb == 0 ? 1 : 0, Qt::SolidLine));
	p.setBrush(filled ? QBrush(qc) : Qt::NoBrush);
	p.drawRoundedRect(area, std::min(rect.width(), rect.height()) / 8.0,
		std::min(rect.width(), rect.height()) / 8.0);
}

bool handleOpcode(Reader &r, int opcode, bool v2, PictState &st, QImage &image, bool &drew) {
	const auto applyVerb = [&](const PictRect &mapped, int verb) {
		const QRgb colour = verb == 2 ? st.back : st.fore;
		if (mapped.valid()) {
			fillRectCanvas(image, mapped, colour, verb == 0, verb == 3,
				st.penWidth, st.penHeight);
			drew = true;
		}
	};
	switch (opcode) {
	case 0x0000: // NOP
		return true;
	case 0x0002: case 0x0009: case 0x000A: // BkPat, PnPat, FillPat
		return r.skip(8);
	case 0x0003: case 0x0005: case 0x000D: // TxFont, TxMode, TxSize
		return r.skip(2);
	case 0x0004: // TxFace (one byte; v2 next opcode aligns)
		return r.skip(1);
	case 0x0006: case 0x0007: { // SpExtra, PnSize
		if (opcode == 0x0007) {
			const int v = r.i16();
			const int h = r.i16();
			st.penHeight = std::max(1, std::abs(v));
			st.penWidth = std::max(1, std::abs(h));
			return r.ok;
		}
		return r.skip(4);
	}
	case 0x0008: // PnMode
		st.mode = r.u16();
		return r.ok;
	case 0x000B: case 0x000C: // OvSize, Origin
		return r.skip(4);
	case 0x000E: case 0x000F: // old FgColor/BkColor
		return r.skip(4);
	case 0x0010: // TxRatio
		return r.skip(8);
	case 0x0011: // Version
		return r.skip(v2 ? 2 : 1);
	case 0x0012: case 0x0013: case 0x0014: { // PixPat
		const int type = r.u16();
		if (!r.skip(8)) {
			return false;
		}
		if (type == 1) {
			PictMap map;
			if (!readInlineMap(r, false, true, map)) {
				return false;
			}
			const int rows = std::max(0, map.bounds.height());
			if (qint64(map.rowBytes) * rows > MAX_PIXELS * 4) {
				return r.fail("PICT colour pattern is too large");
			}
			return r.skip(qint64(map.rowBytes) * rows);
		}
		return true;
	}
	case 0x0015: case 0x0016: // PnLocHFrac, ChExtra
		return r.skip(2);
	case 0x0017: case 0x0018: case 0x0019: case 0x001C: case 0x001E:
		return true;
	case 0x001A: // RGBFgCol
		st.fore = readRgbColour(r);
		return r.ok;
	case 0x001B: // RGBBkCol
		st.back = readRgbColour(r);
		return r.ok;
	case 0x001D: case 0x001F: // HiliteColor, OpColor
		return r.skip(6);
	case 0x0020: { // Line
		const int h1 = r.i16(), v1 = r.i16();
		const int h2 = r.i16(), v2p = r.i16();
		if (!r.ok) {
			return false;
		}
		drawLineCanvas(image, h1 - st.frame.left, v1 - st.frame.top,
			h2 - st.frame.left, v2p - st.frame.top, st.fore, st.penWidth, st.penHeight);
		st.penX = h2;
		st.penY = v2p;
		drew = true;
		return true;
	}
	case 0x0021: { // LineFrom
		const int h2 = r.i16(), v2p = r.i16();
		if (!r.ok) {
			return false;
		}
		drawLineCanvas(image, st.penX - st.frame.left, st.penY - st.frame.top,
			h2 - st.frame.left, v2p - st.frame.top, st.fore, st.penWidth, st.penHeight);
		st.penX = h2;
		st.penY = v2p;
		drew = true;
		return true;
	}
	case 0x0022: { // ShortLine
		const int h1 = r.i16(), v1 = r.i16();
		const int dh = r.i8(), dv = r.i8();
		if (!r.ok) {
			return false;
		}
		const int h2 = h1 + dh, v2p = v1 + dv;
		drawLineCanvas(image, h1 - st.frame.left, v1 - st.frame.top,
			h2 - st.frame.left, v2p - st.frame.top, st.fore, st.penWidth, st.penHeight);
		st.penX = h2;
		st.penY = v2p;
		drew = true;
		return true;
	}
	case 0x0023: { // ShortLineFrom
		const int dh = r.i8(), dv = r.i8();
		if (!r.ok) {
			return false;
		}
		const int h2 = st.penX + dh, v2p = st.penY + dv;
		drawLineCanvas(image, st.penX - st.frame.left, st.penY - st.frame.top,
			h2 - st.frame.left, v2p - st.frame.top, st.fore, st.penWidth, st.penHeight);
		st.penX = h2;
		st.penY = v2p;
		drew = true;
		return true;
	}
	case 0x0028: { // LongText
		if (!r.skip(4)) {
			return false;
		}
		const int n = r.u8();
		if (!r.skip(n)) {
			return false;
		}
		drew = true;
		return true;
	}
	case 0x0029: case 0x002A: { // DHText, DVText
		if (!r.skip(1)) {
			return false;
		}
		const int n = r.u8();
		if (!r.skip(n)) {
			return false;
		}
		drew = true;
		return true;
	}
	case 0x002B: { // DHDVText
		if (!r.skip(2)) {
			return false;
		}
		const int n = r.u8();
		if (!r.skip(n)) {
			return false;
		}
		drew = true;
		return true;
	}
	case 0x0030: case 0x0031: case 0x0032: case 0x0033: case 0x0034:
	case 0x0035: case 0x0036: case 0x0037:
	case 0x0040: case 0x0041: case 0x0042: case 0x0043: case 0x0044:
	case 0x0045: case 0x0046: case 0x0047:
	case 0x0050: case 0x0051: case 0x0052: case 0x0053: case 0x0054:
	case 0x0055: case 0x0056: case 0x0057: {
		const PictRect rect = r.rect();
		if (!r.ok) {
			return false;
		}
		st.lastRect = rect;
		const PictRect mapped = mapRect(rect, st.frame);
		const int verb = opcode & 0x07;
		if (opcode >= 0x0050) {
			drawOvalCanvas(image, mapped, verb, st.fore, st.back);
			drew = true;
		} else if (opcode >= 0x0040) {
			if (opcode <= 0x0044) {
				drawRoundedRectCanvas(image, mapped, verb, st.fore, st.back);
				drew = true;
			}
		} else {
			applyVerb(mapped, verb);
		}
		return true;
	}
	case 0x0038: case 0x0039: case 0x003A: case 0x003B: case 0x003C:
	case 0x003D: case 0x003E: case 0x003F:
	case 0x0048: case 0x0049: case 0x004A: case 0x004B: case 0x004C:
	case 0x004D: case 0x004E: case 0x004F:
	case 0x0058: case 0x0059: case 0x005A: case 0x005B: case 0x005C:
	case 0x005D: case 0x005E: case 0x005F: {
		const PictRect mapped = mapRect(st.lastRect, st.frame);
		const int verb = opcode & 0x07;
		if (opcode >= 0x0058) {
			drawOvalCanvas(image, mapped, verb, st.fore, st.back);
		} else if (opcode <= 0x004C) {
			drawRoundedRectCanvas(image, mapped, verb, st.fore, st.back);
		} else if (opcode <= 0x003F) {
			applyVerb(mapped, verb);
		}
		return true;
	}
	case 0x0060: case 0x0061: case 0x0062: case 0x0063: case 0x0064:
	case 0x0065: case 0x0066: case 0x0067: {
		const PictRect rect = r.rect();
		r.i16();
		r.i16();
		if (!r.ok) {
			return false;
		}
		st.lastRect = rect;
		drew = true;
		return true;
	}
	case 0x0068: case 0x0069: case 0x006A: case 0x006B: case 0x006C:
	case 0x006D: case 0x006E: case 0x006F:
		return r.skip(4);
	case 0x0001: { // ClipRgn
		const int size = r.u16();
		if (!r.ok || size < 2) {
			return r.fail("invalid PICT clip region");
		}
		return r.skip(size - 2);
	}
	case 0x0070: case 0x0071: case 0x0072: case 0x0073: case 0x0074:
	case 0x0075: case 0x0076: case 0x0077:
	case 0x0080: case 0x0081: case 0x0082: case 0x0083: case 0x0084:
	case 0x0085: case 0x0086: case 0x0087: {
		const int size = r.u16();
		if (!r.ok || size < 2) {
			return r.fail("invalid PICT region/polygon");
		}
		return r.skip(size - 2);
	}
	case 0x0078: case 0x0079: case 0x007A: case 0x007B: case 0x007C:
	case 0x0088: case 0x0089: case 0x008A: case 0x008B: case 0x008C:
		return true;
	case 0x0090: case 0x0091: case 0x0098: case 0x0099:
	case 0x009A: case 0x009B: {
		const bool direct = opcode == 0x009A || opcode == 0x009B;
		const bool packedBits = opcode == 0x0098 || opcode == 0x0099;
		const bool withRgn = opcode == 0x0091 || opcode == 0x0099 || opcode == 0x009B;
		PictMap map;
		if (!readInlineMap(r, direct, true, map)) {
			return false;
		}
		const PictRect srcRect = r.rect();
		const PictRect dstRect = r.rect();
		const int mode = r.i16();
		if (!r.ok) {
			return false;
		}
		if (withRgn) {
			const int size = r.u16();
			if (!r.ok || size < 2) {
				return r.fail("invalid PICT bitmap region");
			}
			if (!r.skip(size - 2)) {
				return false;
			}
		}
		QVector<QRgb> pixels;
		int width = 0, height = 0;
		if (!readRows(r, map, packedBits, pixels, width, height)) {
			return false;
		}
		blitBitmap(image, pixels, width, height, map.bounds, srcRect, dstRect,
			st.frame, mode);
		drew = true;
		return true;
	}
	case 0x00A0: // ShortComment
		return r.skip(2);
	case 0x00A1: { // LongComment
		if (!r.skip(2)) {
			return false;
		}
		const int size = r.u16();
		return r.skip(size);
	}
	case 0x00FF: // OpEndPic
		return true;
	default:
		break;
	}
	if (opcode >= 0x0100 && opcode <= 0x7FFF) {
		// Appendix A: opcode $nnXX carries 2 * nn bytes of data.
		return r.skip(2 * (opcode >> 8));
	}
	return r.fail(QString("unsupported PICT opcode 0x%1").arg(opcode, 4, 16, QChar('0')));
}

bool appleDoubleFork(const QByteArray &data, QByteArray &fork) {
	if (data.size() < 26 || data.left(4) != QByteArray("\x00\x05\x16\x07", 4) ||
			data.mid(4, 4) != QByteArray("\x00\x02\x00\x00", 4)) {
		return false;
	}
	const int count = be16(data, 24);
	const int tableEnd = 26 + 12 * count;
	if (count > 1024 || tableEnd > data.size()) {
		return false;
	}
	for (int i = 0; i < count; i++) {
		const int at = 26 + 12 * i;
		const quint32 kind = be32(data, at);
		const quint32 offset = be32(data, at + 4);
		const quint32 length = be32(data, at + 8);
		if (kind != 2) {
			continue;
		}
		if (offset < quint32(tableEnd) || qint64(offset) + length > data.size()) {
			return false;
		}
		fork = data.mid(int(offset), int(length));
		return true;
	}
	return false;
}

QByteArray firstPictResource(const QByteArray &fork) {
	if (fork.size() < 16) {
		return {};
	}
	const quint32 dataOffset = be32(fork, 0);
	const quint32 mapOffset = be32(fork, 4);
	const quint32 dataLength = be32(fork, 8);
	const quint32 mapLength = be32(fork, 12);
	if (mapOffset < 16 || mapLength < 28 || dataOffset < 16 ||
			qint64(dataOffset) + dataLength > fork.size() ||
			qint64(mapOffset) + mapLength > fork.size()) {
		return {};
	}
	const qint64 mapEnd = qint64(mapOffset) + mapLength;
	const int typeList = int(mapOffset) + be16(fork, int(mapOffset) + 24);
	if (typeList + 2 > mapEnd) {
		return {};
	}
	const int types = be16(fork, typeList) + 1;
	if (types > 4096) {
		return {};
	}
	int at = typeList + 2;
	for (int t = 0; t < types && at + 8 <= mapEnd; t++, at += 8) {
		const QByteArray type = fork.mid(at, 4);
		const int count = be16(fork, at + 4) + 1;
		const int references = typeList + be16(fork, at + 6);
		if (type != "PICT" || count > 20000 || references < typeList ||
				references + 12 * count > mapEnd) {
			continue;
		}
		for (int i = 0; i < count; i++) {
			const int reference = references + 12 * i;
			const quint32 offset = dataOffset +
				((quint32(uchar(fork.at(reference + 5))) << 16) |
				 (quint32(uchar(fork.at(reference + 6))) << 8) |
				 quint32(uchar(fork.at(reference + 7))));
			if (qint64(offset) + 4 > fork.size()) {
				continue;
			}
			const quint32 length = be32(fork, int(offset));
			if (qint64(offset) + 4 + length > fork.size()) {
				continue;
			}
			return fork.mid(int(offset) + 4, int(length));
		}
	}
	return {};
}

bool classicPictFile(const QFileInfo &info) {
	QFile finf(info.absolutePath() + "/.finf/" + info.fileName());
	return finf.open(QIODevice::ReadOnly) && finf.read(4) == "PICT";
}

QImage decodeResourceForkPict(const QFileInfo &info, QString *error) {
	const QString dir = info.absolutePath();
	const QString base = info.fileName();
	const QStringList paths{
		dir + "/._" + base,
		dir + "/.rsrc/" + base,
		info.absoluteFilePath() + "/..namedfork/rsrc",
	};
	for (const QString &path : paths) {
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly)) {
			continue;
		}
		const QByteArray raw = file.read(MAX_FORK_BYTES + 1);
		if (raw.size() > MAX_FORK_BYTES) {
			continue;
		}
		QByteArray fork;
		if (!appleDoubleFork(raw, fork)) {
			fork = raw;
		}
		const QByteArray body = firstPictResource(fork);
		if (body.isEmpty()) {
			continue;
		}
		QString decodeError;
		QImage image = decodePict(body, &decodeError);
		if (!image.isNull()) {
			return image;
		}
		if (error) {
			*error = decodeError;
		}
	}
	return {};
}

} // namespace

bool isPictData(const QByteArray &data) {
	if (pictSignatureAt(data, 0)) {
		return true;
	}
	return data.size() > 522 && pictSignatureAt(data, 512);
}

bool isPictFile(const QString &path) {
	const QFileInfo info(path);
	if (!info.exists() || info.isDir()) {
		return false;
	}
	if (classicPictFile(info)) {
		return true;
	}
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}
	return isPictData(file.read(526));
}

QImage decodePict(const QByteArray &data, QString *error) {
	if (error) {
		error->clear();
	}
	auto fail = [&](const QString &message) -> QImage {
		if (error) {
			*error = message;
		}
		return {};
	};
	int start = 0;
	if (pictSignatureAt(data, 0)) {
		start = 0;
	} else if (data.size() > 522 && pictSignatureAt(data, 512)) {
		start = 512;
	} else {
		return fail("not a PICT picture");
	}
	Reader r(data, start);
	r.skip(2); // picSize, unreliable
	PictState st;
	st.frame = r.rect();
	if (!r.ok) {
		return fail(r.error);
	}
	const int width = st.frame.width();
	const int height = st.frame.height();
	if (!st.frame.valid() || width > MAX_SIDE || height > MAX_SIDE ||
			qint64(width) * height > MAX_PIXELS) {
		return fail("PICT frame has invalid dimensions");
	}
	bool v2 = false;
	if (r.peek16() == 0x0011 && r.peek16(2) == 0x02FF) {
		v2 = true;
		if (!r.skip(4)) {
			return fail(r.error);
		}
	} else if (r.peek8() == 0x11) {
		if (!r.skip(2)) {
			return fail(r.error);
		}
	} else {
		return fail("PICT has no version opcode");
	}
	QImage image(width, height, QImage::Format_ARGB32);
	image.fill(qRgb(255, 255, 255));
	bool drew = false;
	while (r.ok && r.left() > 0) {
		if (v2 && !r.align()) {
			break;
		}
		if (r.left() <= 0) {
			break;
		}
		const int opcode = v2 ? r.u16() : r.u8();
		if (!r.ok || opcode == 0x00FF) {
			break;
		}
		if (!handleOpcode(r, opcode, v2, st, image, drew)) {
			break;
		}
	}
	if (!r.ok) {
		return fail(r.error);
	}
	if (!drew) {
		return fail("PICT has no drawable image");
	}
	return image;
}

QImage loadPictureFile(const QString &path, QString *error) {
	if (error) {
		error->clear();
	}
	const QFileInfo info(path);
	if (!info.isFile()) {
		if (error) {
			*error = "The picture could not be opened.";
		}
		return {};
	}
	QImageReader reader(path);
	reader.setAutoTransform(true);
	QImage image = reader.read();
	if (!image.isNull()) {
		return image;
	}
	const QString readerError = reader.errorString();
	QFile file(path);
	if (info.size() <= MAX_FILE_BYTES && file.open(QIODevice::ReadOnly)) {
		const QByteArray data = file.read(MAX_FILE_BYTES + 1);
		if (data.size() <= MAX_FILE_BYTES && isPictData(data)) {
			QString pictError;
			QImage pict = decodePict(data, &pictError);
			if (!pict.isNull()) {
				return pict;
			}
			if (error) {
				*error = pictError;
			}
			return {};
		}
	}
	QImage pict = decodeResourceForkPict(info, error);
	if (!pict.isNull()) {
		return pict;
	}
	if (error && error->isEmpty()) {
		*error = readerError.isEmpty() ? "The picture could not be read." : readerError;
	}
	return {};
}
