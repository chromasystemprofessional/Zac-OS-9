#pragma once

/*
 * WhiteGate, the firewall the Security control panel offers
 * (https://github.com/wainohito/whitegate). It isn't in Debian, so
 * Software Update installs it from one release of its own
 * (zacos9-update --whitegate), only when someone turns the firewall on in
 * the panel. The version, where it comes from and what each package's
 * SHA-256 must be are written here: moving to a newer WhiteGate is a change
 * to this file, reviewed like any other, never "the latest" by itself.
 */

#include <QByteArray>
#include <QString>

namespace whitegate {

inline constexpr char VERSION[] = "0.2.1";
/* The release's download folder, ending in '/'. */
inline constexpr char RELEASE_URL[] = "https://github.com/wainohito/whitegate/releases/download/v0.2.1/";
/* The release's list of checksums, as sha256sum writes it. */
inline constexpr char SUMS_NAME[] = "SHA256SUMS";

/* The package for a Debian architecture (whitegate_0.2.1_amd64.deb), or
 * empty when this release has none for it. */
QString debName(const QString &arch);
/* The SHA-256 the package for ARCH must have, in lower-case hex, or empty. */
QString expectedSha256(const QString &arch);
/* NAME's checksum in a SHA256SUMS file ("HEX  NAME" or "HEX *NAME" lines),
 * in lower case, or empty if it isn't listed or isn't 64 hex digits. */
QString sumFor(const QByteArray &sums, const QString &name);

}
