/* WhiteGate's pinned release (shell/update/whitegate.cpp): the package for
 * each architecture, its checksum, and reading SHA256SUMS. */
#include "whitegate.h"

#include <QRegularExpression>
#include <cstdio>

static int failures = 0;

static void check(bool ok, const char *what) {
	if (!ok) {
		std::fprintf(stderr, "FAIL: %s\n", what);
		failures++;
	}
}

int main() {
	using namespace whitegate;
	/* Pinned and fetched over HTTPS from a fixed release, never "latest". */
	const QString url = QString::fromLatin1(RELEASE_URL);
	check(url.startsWith("https://github.com/wainohito/whitegate/releases/download/v"), "release URL");
	check(url.endsWith(QStringLiteral("/v%1/").arg(QLatin1String(VERSION))), "URL names the version");
	check(!url.contains("latest"), "no latest");

	check(debName("amd64") == QStringLiteral("whitegate_%1_amd64.deb").arg(QLatin1String(VERSION)), "amd64 name");
	check(!debName("arm64").isEmpty() && !debName("i386").isEmpty(), "arm64 and i386");
	check(debName("riscv64").isEmpty() && expectedSha256("riscv64").isEmpty(), "unknown architecture");
	static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
	for (const char *arch : { "amd64", "arm64", "i386" }) {
		check(hex.match(expectedSha256(arch)).hasMatch(), "pinned SHA-256 is 64 lower-case hex digits");
	}

	const QString amd = expectedSha256("amd64");
	const QByteArray sums =
		"bf0fcddcd201308ede645ebee2937518a45fb4b34e5e29aaa1314a96652b6def  whitegate_0.2.1.dsc\n" +
		amd.toUpper().toLatin1() + "  " + debName("amd64").toLatin1() + "\n"
		"16c4319bed7184f2a48c3500a5858aed9bf1e899b2ebf2233dc1d6a3bbb99f35 *whitegate-wmaker_0.2.1_amd64.deb\r\n";
	check(sumFor(sums, debName("amd64")) == amd, "listed package, read in lower case");
	check(sumFor(sums, "whitegate-wmaker_0.2.1_amd64.deb") ==
		"16c4319bed7184f2a48c3500a5858aed9bf1e899b2ebf2233dc1d6a3bbb99f35", "binary-mode line and CRLF");
	check(sumFor(sums, debName("arm64")).isEmpty(), "package not listed");
	check(sumFor(sums, "whitegate_0.2.1").isEmpty(), "no prefix match");
	check(sumFor("abc  " + debName("amd64").toLatin1() + "\n", debName("amd64")).isEmpty(), "short checksum");
	check(sumFor("<html>Not Found</html>", debName("amd64")).isEmpty(), "not a checksum file");

	if (failures == 0) {
		std::puts("ok");
	}
	return failures == 0 ? 0 : 1;
}
