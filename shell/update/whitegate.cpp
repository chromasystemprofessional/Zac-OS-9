#include "whitegate.h"

#include <QList>
#include <QRegularExpression>

namespace whitegate {

namespace {
struct Package {
	const char *arch;
	const char *sha256;
};
/* From the v0.2.1 release's SHA256SUMS. */
const Package PACKAGES[] = {
	{ "amd64", "48af24f6ac8f2b76ba86929bcd30cf073ab854b596f84a77112147c29aca49e9" },
	{ "arm64", "a812664f3dee6f95bbddedac313d4d67b884831cd0900f56e7d6ecdfe02861c1" },
	{ "i386", "6e04215c3009de586a72c8ff67355fe3a376015e149b7913a9e649726c1a3e2b" },
};
}

QString debName(const QString &arch) {
	return expectedSha256(arch).isEmpty() ? QString()
		: QStringLiteral("whitegate_%1_%2.deb").arg(QLatin1String(VERSION), arch);
}

QString expectedSha256(const QString &arch) {
	for (const Package &p : PACKAGES) {
		if (arch == QLatin1String(p.arch)) {
			return QString::fromLatin1(p.sha256);
		}
	}
	return QString();
}

QString sumFor(const QByteArray &sums, const QString &name) {
	static const QRegularExpression line(QStringLiteral("^([0-9A-Fa-f]{64}) [ *](.+)$"));
	for (const QByteArray &raw : sums.split('\n')) {
		const auto m = line.match(QString::fromUtf8(raw).trimmed());
		if (m.hasMatch() && m.captured(2) == name) {
			return m.captured(1).toLower();
		}
	}
	return QString();
}

}
