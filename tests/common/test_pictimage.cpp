/* Native Macintosh PICT decoding: version 1 and 2 raster and vector fixtures. */
#include "pictimage.h"

#include <QCoreApplication>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QTextStream>

static int failures;

static void check(bool ok, const char *message) {
	QTextStream(stdout) << (ok ? "ok    " : "FAIL  ") << message << '\n';
	failures += ok ? 0 : 1;
}

static void put16(QByteArray &b, quint16 v) {
	b.append(char(v >> 8));
	b.append(char(v));
}

static void put32(QByteArray &b, quint32 v) {
	b.append(char(v >> 24));
	b.append(char(v >> 16));
	b.append(char(v >> 8));
	b.append(char(v));
}

static void rect(QByteArray &b, int top, int left, int bottom, int right) {
	put16(b, quint16(qint16(top)));
	put16(b, quint16(qint16(left)));
	put16(b, quint16(qint16(bottom)));
	put16(b, quint16(qint16(right)));
}

static QByteArray fileHeader(const QByteArray &body) {
	return QByteArray(512, '\0') + body;
}

static QByteArray v1BitsRect(int width, int height, int rowBytes,
		const QByteArray &pixels, quint8 opcode = 0x90) {
	QByteArray p;
	put16(p, 0);
	rect(p, 0, 0, height, width);
	p.append(char(0x11));
	p.append(char(0x01));
	p.append(char(opcode));
	put16(p, quint16(rowBytes));
	rect(p, 0, 0, height, width);
	rect(p, 0, 0, height, width);
	rect(p, 0, 0, height, width);
	put16(p, 0);
	p.append(pixels);
	p.append(char(0xFF));
	return p;
}

static QByteArray v2Prefix(int width, int height) {
	QByteArray p;
	put16(p, 0);
	rect(p, 0, 0, height, width);
	p.append(char(0x00));
	p.append(char(0x11));
	p.append(char(0x02));
	p.append(char(0xFF));
	put16(p, 0x0C00);
	p.append(QByteArray(24, '\0'));
	return p;
}

static void appendDirectBits(QByteArray &p, int width, int height, int rowBytes,
		int packType, int pixelSize, int components, int componentSize,
		const QByteArray &pixels, quint16 mode = 0) {
	put16(p, 0x009A);
	put32(p, 0); // baseAddr placeholder
	put16(p, quint16(0x8000 | rowBytes));
	rect(p, 0, 0, height, width);
	put16(p, 0); // pmVersion
	put16(p, quint16(packType));
	put32(p, 0); // packSize
	put32(p, 0);
	put32(p, 0);
	put16(p, 0); // pixelType
	put16(p, quint16(pixelSize));
	put16(p, quint16(components));
	put16(p, quint16(componentSize));
	put32(p, 0);
	put32(p, 0);
	put32(p, 0);
	rect(p, 0, 0, height, width);
	rect(p, 0, 0, height, width);
	put16(p, mode);
	p.append(pixels);
	put16(p, 0x00FF);
}

static void appendPackBitsPixMap(QByteArray &p, int width, int height, int rowBytes,
		int packType, int pixelSize, const QByteArray &pixels,
		quint16 ctFlags, const QByteArray &table) {
	put16(p, 0x0098);
	put16(p, quint16(0x8000 | rowBytes));
	rect(p, 0, 0, height, width);
	put16(p, 0); // pmVersion
	put16(p, quint16(packType));
	put32(p, 0);
	put32(p, 0);
	put32(p, 0);
	put16(p, 0);
	put16(p, quint16(pixelSize));
	put16(p, 1);
	put16(p, quint16(pixelSize));
	put32(p, 0);
	put32(p, 0);
	put32(p, 0);
	put32(p, 0); // colour table seed
	put16(p, ctFlags);
	put16(p, quint16(table.size() / 8 - 1));
	p.append(table);
	rect(p, 0, 0, height, width);
	rect(p, 0, 0, height, width);
	put16(p, 0);
	p.append(pixels);
	put16(p, 0x00FF);
}

static void tableEntry(QByteArray &table, int value, int r, int g, int b) {
	put16(table, quint16(value));
	put16(table, quint16(r << 8));
	put16(table, quint16(g << 8));
	put16(table, quint16(b << 8));
}

static bool pixelIs(const QImage &image, int x, int y, int r, int g, int b) {
	const QColor c = image.pixelColor(x, y);
	return c.red() == r && c.green() == g && c.blue() == b && c.alpha() == 255;
}

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	QString error;

	/* Version 1 1-bit BitsRect: 0x80 makes the first pixel black. */
	{
		const QByteArray pict = v1BitsRect(8, 1, 1, QByteArray(1, char(0x80)));
		check(isPictData(pict) && isPictData(fileHeader(pict)),
			"version 1 PICT resource and 512-byte-headed file are recognised");
		const QImage image = decodePict(fileHeader(pict), &error);
		check(!image.isNull() && image.size() == QSize(8, 1) && error.isEmpty(),
			"a version 1 1-bit PICT decodes");
		check(pixelIs(image, 0, 0, 0, 0, 0) && pixelIs(image, 1, 0, 255, 255, 255),
			"BitsRect sets and clears the expected pixels");
	}

	/* Version 1 PackBitsRect: narrow rows are raw, wide rows are compressed. */
	{
		const QImage narrow = decodePict(v1BitsRect(8, 1, 1, QByteArray(1, char(0xFF)), 0x98));
		check(!narrow.isNull() && pixelIs(narrow, 0, 0, 0, 0, 0) &&
			pixelIs(narrow, 7, 0, 0, 0, 0), "a narrow PackBitsRect row is read raw");
		QByteArray packed;
		packed.append(char(2));
		packed.append(char(0xF9));
		packed.append(char(0xFF));
		const QImage wide = decodePict(v1BitsRect(64, 1, 8, packed, 0x98));
		check(!wide.isNull() && pixelIs(wide, 0, 0, 0, 0, 0) &&
			pixelIs(wide, 63, 0, 0, 0, 0), "a wide PackBitsRect row is decompressed");
	}

	/* Version 2 DirectBitsRect, 24-bit pixels. */
	{
		QByteArray p = v2Prefix(2, 1);
		appendDirectBits(p, 2, 1, 6, 0, 24, 3, 8,
			QByteArray("\xFF\x00\x00\x00\x00\xFF", 6));
		const QImage image = decodePict(p, &error);
		check(!image.isNull() && image.size() == QSize(2, 1) &&
			pixelIs(image, 0, 0, 255, 0, 0) && pixelIs(image, 1, 0, 0, 0, 255),
			"a version 2 24-bit DirectBitsRect decodes");
	}

	/* Version 2 DirectBitsRect, 16-bit packType 3 (16-bit PackBits units). */
	{
		QByteArray p = v2Prefix(2, 1);
		QByteArray pixels;
		pixels.append(char(5)); // byte count: one literal packet of two pixels
		pixels.append(char(1));
		pixels.append(char(0x7C));
		pixels.append(char(0x00));
		pixels.append(char(0x03));
		pixels.append(char(0xE0));
		appendDirectBits(p, 2, 1, 4, 3, 16, 3, 5, pixels, 0x0040);
		const QImage image = decodePict(p, &error);
		check(!image.isNull() && pixelIs(image, 0, 0, 255, 0, 0) &&
			pixelIs(image, 1, 0, 0, 255, 0),
			"packType 3 16-bit PackBits rows decode");
	}

	/* Version 2 indexed PixMap with a colour table indexed by position. */
	{
		QByteArray p = v2Prefix(4, 1);
		QByteArray table;
		tableEntry(table, 0, 255, 0, 0); // value 0, but ctFlags says use position
		tableEntry(table, 0, 0, 0, 255);
		appendPackBitsPixMap(p, 4, 1, 4, 0, 8,
			QByteArray("\0\1\1\0", 4), 0x8000, table);
		const QImage image = decodePict(p, &error);
		check(!image.isNull() && pixelIs(image, 0, 0, 255, 0, 0) &&
			pixelIs(image, 1, 0, 0, 0, 255) &&
			pixelIs(image, 3, 0, 255, 0, 0),
			"an indexed PixMap uses its inline colour table");
	}

	/* Version 2 component-packBits 32-bit DirectBitsRect (packType 4). */
	{
		QByteArray p = v2Prefix(2, 1);
		QByteArray pixels;
		// One PackBits literal of 6 plane bytes: R=FF,00 G=00,FF B=00,00.
		pixels.append(char(7));
		pixels.append(char(5));
		pixels.append(char(0xFF));
		pixels.append(char(0x00));
		pixels.append(char(0x00));
		pixels.append(char(0xFF));
		pixels.append(char(0x00));
		pixels.append(char(0x00));
		appendDirectBits(p, 2, 1, 8, 4, 32, 3, 8, pixels);
		const QImage image = decodePict(p, &error);
		check(!image.isNull() && pixelIs(image, 0, 0, 255, 0, 0) &&
			pixelIs(image, 1, 0, 0, 255, 0),
			"component-packed 32-bit rows decode");
	}

	/* A version 1 vector PaintRect. */
	{
		QByteArray p;
		put16(p, 0);
		rect(p, 0, 0, 4, 4);
		p.append(char(0x11));
		p.append(char(0x01));
		p.append(char(0x31));
		rect(p, 0, 0, 4, 4);
		p.append(char(0xFF));
		const QImage image = decodePict(p, &error);
		check(!image.isNull() && pixelIs(image, 1, 1, 0, 0, 0) &&
			pixelIs(image, 0, 0, 0, 0, 0), "a vector PaintRect draws in black");
	}

	/* A PICT resource in an AppleDouble sidecar of a data-fork-less file. */
	{
		QTemporaryDir dir;
		const QString path = dir.path() + "/Picture";
		QFile data(path);
		check(data.open(QIODevice::WriteOnly), "create an empty PICT data fork");
		data.close();
		const QByteArray body = v1BitsRect(8, 1, 1, QByteArray(1, char(0xFF)));
		QByteArray map(28, '\0');
		QByteArray typeList;
		put16(typeList, 0);
		typeList.append("PICT");
		put16(typeList, 0);
		put16(typeList, 10);
		QByteArray refs;
		put16(refs, 42);
		put16(refs, 0);
		refs.append('\0');
		refs.append('\0');
		refs.append('\0');
		refs.append('\0');
		put32(refs, 0);
		QByteArray mapData = map + typeList + refs + QByteArray("\x01T") + '\0';
		mapData[24] = char(0);
		mapData[25] = char(28);
		mapData[26] = char(0);
		mapData[27] = char(28 + typeList.size() + refs.size());
		QByteArray fork;
		put32(fork, 256);
		put32(fork, quint32(256 + 4 + body.size()));
		put32(fork, quint32(4 + body.size()));
		put32(fork, quint32(mapData.size()));
		fork += QByteArray(240, '\0');
		put32(fork, quint32(body.size()));
		fork += body;
		fork += mapData;
		QByteArray ad;
		put32(ad, 0x00051607);
		put32(ad, 0x00020000);
		ad += QByteArray(16, '\0');
		put16(ad, 1);
		put32(ad, 2);
		put32(ad, 38);
		put32(ad, quint32(fork.size()));
		ad += fork;
		QFile sidecar(dir.path() + "/._Picture");
		check(sidecar.open(QIODevice::WriteOnly) && sidecar.write(ad) == ad.size(),
			"write an AppleDouble PICT resource");
		sidecar.close();
		QString err;
		const QImage image = loadPictureFile(path, &err);
		check(!image.isNull() && image.size() == QSize(8, 1) &&
			pixelIs(image, 0, 0, 0, 0, 0), "a PICT resource in a sidecar opens");
	}

	/* File loading, plus malformed input reporting. */
	{
		QTemporaryDir dir;
		const QString path = dir.path() + "/Logo.PIC";
		QFile file(path);
		const QByteArray bytes = fileHeader(v1BitsRect(8, 1, 1, QByteArray(1, char(0x80))));
		check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
			"write a PICT fixture");
		file.close();
		check(isPictFile(path), "isPictFile reads PICT content, even with a .PIC suffix");
		QString loadError;
		const QImage image = loadPictureFile(path, &loadError);
		check(!image.isNull() && loadError.isEmpty(), "loadPictureFile decodes a PICT file");
		check(decodePict(QByteArray("not a picture"), &error).isNull() && !error.isEmpty(),
			"non-PICT data reports an error");
	}
	return failures ? 1 : 0;
}
