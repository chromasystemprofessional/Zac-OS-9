#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>

/*
 * Native Macintosh QuickDraw PICT decoding: version 1 and 2 pictures,
 * including the 512-byte file header, bitmaps, indexed and direct-colour
 * PixMaps, PackBits and component-packed rows, colour tables, and the common
 * QuickDraw drawing opcodes. No external converter is needed.
 */

/* Whether `data` begins with a PICT resource or a 512-byte-header PICT file. */
bool isPictData(const QByteArray &data);

/* Whether the file at `path` is a PICT: by its content, or by a classic Mac
 * 'PICT' file type in a SheepShaver .finf sidecar. */
bool isPictFile(const QString &path);

/* Decode a PICT resource or file to an opaque ARGB image. Returns a null
 * image and fills `error` when the data is not a readable PICT. */
QImage decodePict(const QByteArray &data, QString *error = nullptr);

/* Load a picture with Qt's image readers, or decode it natively when it is a
 * PICT. Returns a null image and fills `error` on failure. */
QImage loadPictureFile(const QString &path, QString *error = nullptr);
