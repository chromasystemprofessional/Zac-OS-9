#include "smbclient.h"
#include "process.h"

#include <QDir>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>

/* server/share, percent-escaped the way a URL needs (a share name with
 * a space in it is common enough on real networks to get right). A
 * bracketed IPv6 literal and a :port are URL syntax, so they stay as
 * they are; a link-local literal's % becomes %25. */
static QString smbUri(const QString &server, const QString &share) {
	QString host;
	if (server.startsWith('[')) {
		const int end = server.indexOf(']');
		if (end > 0) {
			QString literal = server.mid(1, end - 1);
			literal.replace('%', "%25");
			host = "[" + literal + "]" + server.mid(end + 1);
		}
	}
	if (host.isEmpty()) {
		const int colon = server.lastIndexOf(':');
		if (colon > 0 && server.indexOf(':') == colon) {
			host = QUrl::toPercentEncoding(server.left(colon)) + server.mid(colon);
		} else {
			host = QUrl::toPercentEncoding(server);
		}
	}
	return "smb://" + host + "/" + QUrl::toPercentEncoding(share);
}

/* gio mount's own exit code is 0 whether or not the mount actually
 * worked (tested against a server refusing the connection); the
 * message on stderr is the only signal it gives, so that is what
 * both callers here go by. */
static bool runGio(const QStringList &args, const QByteArray &stdin_, QString *error) {
	const ProcessResult r = runProcess("gio", args, { stdin_, 20000 });
	if (r.timedOut) {
		*error = "That took too long.";
		return false;
	}
	if (!r.started || r.crashed) {
		*error = r.started ? QString("Process crashed") : r.error;
		return false;
	}
	const QString err = QString::fromUtf8(r.err).trimmed();
	if (!err.isEmpty()) {
		/* "gio: smb://host/share/: Failed to mount Windows share: ..." */
		const int colon = err.indexOf(": ", err.indexOf("://"));
		*error = colon > 0 ? err.mid(colon + 2) : err;
		return false;
	}
	if (r.exitCode != 0) {
		*error = "The network operation failed (exit code " + QString::number(r.exitCode) + ").";
		return false;
	}
	return true;
}

bool smbMount(const QString &server, const QString &share, const QString &user,
		const QString &password, QString *error) {
	const QString uri = smbUri(server, share);
	if (user.isEmpty()) {
		return runGio({ "mount", "-a", uri }, QByteArray(), error);
	}
	/* gio mount's own prompt order: user, domain, password — one line
	 * each; an empty domain line takes its default (the workgroup the
	 * server itself is in, which is what almost every network wants). */
	const QByteArray answers = user.toUtf8() + "\n\n" + password.toUtf8() + "\n";
	return runGio({ "mount", uri }, answers, error);
}

bool smbUnmount(const QString &server, const QString &share) {
	QString error;
	return runGio({ "mount", "-u", smbUri(server, share) }, QByteArray(), &error);
}
