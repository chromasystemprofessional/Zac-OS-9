/*
 * The virus check's core (shell/antivirus/avcore.cpp): reading clamscan's
 * report, which files are still being downloaded, the definitions'
 * state, and the quarantine (moving a file in, its record, putting it
 * back under a free name, deleting it).
 */
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>

#include "avcore.h"

static int fails;

static void check(bool ok, const char *what) {
	std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

static void write(const QString &path, const QByteArray &data) {
	QFile f(path);
	f.open(QIODevice::WriteOnly);
	f.write(data);
}

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	QTemporaryDir root;
	qputenv("ZACOS9_QUARANTINE", (root.path() + "/q").toUtf8());
	qputenv("ZACOS9_CLAMAV_DB", (root.path() + "/db").toUtf8());

	/* clamscan --stdout --no-summary */
	AvLine l = avParseLine("/home/a/Downloads/x.pdf: OK");
	check(l.kind == AvLine::Clean && l.path == "/home/a/Downloads/x.pdf", "a clean file");
	l = avParseLine("/home/a/Downloads/eicar.com: Eicar-Test-Signature FOUND");
	check(l.kind == AvLine::Found && l.virus == "Eicar-Test-Signature" && l.path == "/home/a/Downloads/eicar.com",
		"a virus, with its name");
	l = avParseLine("/home/a/Downloads/odd: name.txt: Win.Trojan.Agent-1 FOUND");
	check(l.kind == AvLine::Found && l.path == "/home/a/Downloads/odd: name.txt", "a path with \": \" in it");
	l = avParseLine("/home/a/empty: Empty file");
	check(l.kind == AvLine::Other && l.path == "/home/a/empty", "an empty file is neither");
	check(avParseLine("LibClamAV Warning: something").kind == AvLine::Other, "ClamAV's own messages are ignored");

	check(avStillDownloading("setup.exe.part") && avStillDownloading("big.iso.crdownload") &&
		avStillDownloading(".hidden") && !avStillDownloading("report.pdf"), "files still being written");

	/* Definitions. */
	check(!avDefinitionsReady(), "no definitions yet");
	QDir().mkpath(root.path() + "/db");
	write(root.path() + "/db/main.cvd", "x");
	check(!avDefinitionsReady(), "main alone isn't enough");
	write(root.path() + "/db/daily.cld", "x");
	check(avDefinitionsReady() && avDefinitionsDate().isValid(), "main and daily: ready, with a date");

	/* Quarantine. */
	const QString downloads = root.path() + "/Downloads";
	QDir().mkpath(downloads);
	const QString bad = downloads + "/bad.exe";
	write(bad, "EICAR");
	QString error;
	check(avQuarantine(bad, "Eicar-Test-Signature", &error) && !QFile::exists(bad), "a file is moved in");
	QList<AvQuarantined> items = avQuarantined();
	check(items.size() == 1 && items[0].original == bad && items[0].virus == "Eicar-Test-Signature" &&
		items[0].size == 5, "and recorded");
	QFile data(root.path() + "/q/" + items.value(0).id + ".data");
	check(!data.open(QIODevice::ReadOnly), "nobody can read it there");
	check(!avQuarantine(downloads + "/gone.exe", "X", &error) && !error.isEmpty(), "a missing file says why");

	write(bad, "new download"); /* the same name downloaded again since */
	QString to;
	check(avRestore(items[0].id, &to, &error) && to == downloads + "/bad 2.exe", "put back beside, under a free name");
	QFile restored(to);
	check(restored.open(QIODevice::ReadOnly) && restored.readAll() == "EICAR", "readable again, as it was");
	check(avQuarantined().isEmpty(), "and gone from the quarantine");

	write(bad, "EICAR");
	avQuarantine(bad, "Eicar-Test-Signature", &error);
	items = avQuarantined();
	check(items.size() == 1 && avDelete(items[0].id) && avQuarantined().isEmpty() &&
		QDir(root.path() + "/q").entryList(QDir::Files).isEmpty(), "deleted for good");
	check(!avRestore("../escape", &to, &error) && !avDelete("../escape"), "an id can't name another folder");

	return fails ? 1 : 0;
}
