#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <cassert>

#include "burn.h"

static void writeFile(const QString &path, const QByteArray &data) {
	QFile file(path);
	assert(file.open(QIODevice::WriteOnly));
	assert(file.write(data) == data.size());
}

static QString makeIso(const QTemporaryDir &dir) {
	const QString path = dir.path() + "/test.iso";
	QByteArray data(34 * 1024, '\0');
	data.replace(32769, 5, "CD001");
	writeFile(path, data);
	return path;
}

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	QTemporaryDir dir;
	assert(dir.isValid());
	const QString iso = makeIso(dir);
	assert(opticalImageKind(iso) == OpticalImageKind::Iso);
	const QString text = dir.path() + "/not-an-image.iso";
	writeFile(text, QByteArray(40 * 1024, 'x'));
	assert(opticalImageKind(text) == OpticalImageKind::None);

	BurnRequest optical;
	optical.image = iso;
	optical.destination.kind = BurnDestinationKind::Optical;
	optical.destination.device = "/dev/sr0";
	optical.eject = true;
	BurnCommand command = burnCommand(optical, "/helpers/disk", true);
	assert(command.program == "xorriso");
	assert(command.mergedChannels);
	assert(command.arguments == QStringList({ "-as", "cdrecord", "-v",
		"dev=/dev/sr0", "-eject", iso }));
	optical.eject = false;
	command = burnCommand(optical, "/helpers/disk", true);
	assert(!command.arguments.contains("-eject"));

	const QString cue = dir.path() + "/test.cue";
	writeFile(dir.path() + "/test.bin", QByteArray(2352 * 10, '\0'));
	writeFile(cue, "FILE \"test.bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n");
	optical.image = cue;
	command = burnCommand(optical, "/helpers/disk", true);
	assert(command.program == "cdrdao");
	assert(command.arguments == QStringList({ "write", "--device", "/dev/sr0", cue }));

	BurnRequest usb;
	usb.image = iso;
	usb.destination.kind = BurnDestinationKind::Usb;
	usb.destination.device = "/dev/sdb";
	usb.destination.identity = QString(64, 'a');
	usb.verify = true;
	command = burnCommand(usb, "/helpers/disk", true);
	assert(command.program == "pkexec");
	assert(command.arguments == QStringList({ "/helpers/disk", "write-image", "/dev/sdb",
		QString(64, 'a'), iso, "verify" }));
	command = burnCommand(usb, "/helpers/disk", false);
	assert(command.program == "/helpers/disk");
	assert(command.arguments.first() == "write-image");
	usb.verify = false;
	command = burnCommand(usb, "/helpers/disk", false);
	assert(!command.arguments.contains("verify"));

	const QByteArray listing = QJsonDocument(QJsonObject{
		{ "version", 1 },
		{ "disks", QJsonArray{
			QJsonObject{ { "device", "/dev/sdb" }, { "name", "USB Disk" },
				{ "identity", QString(64, 'a') }, { "size", 8000000000.0 },
				{ "eligible", true }, { "unreadable", false }, { "children", QJsonArray{} } },
			QJsonObject{ { "device", "/dev/sdc" }, { "name", "In use" },
				{ "identity", QString(64, 'b') }, { "size", 8000000000.0 },
				{ "eligible", false }, { "unreadable", false }, { "children", QJsonArray{} } },
		} },
	}).toJson();
	std::vector<BurnDestination> disks;
	QString error;
	assert(parseUsbDisks(listing, &disks, &error));
	assert(disks.size() == 1 && disks[0].device == "/dev/sdb" && disks[0].size == 8000000000ULL);
	assert(!parseUsbDisks("not json", &disks, &error));
	assert(!error.isEmpty());

	QString phase, status;
	double fraction = 0;
	assert(parseHelperProgress(
		"{\"version\":1,\"phase\":\"writing\",\"done\":512,\"total\":1024}",
		&phase, &fraction, &status));
	assert(phase == "writing" && fraction == 0.5 && status.contains("50"));
	assert(parseHelperProgress(
		"{\"version\":1,\"phase\":\"syncing\",\"done\":1024,\"total\":1024}",
		&phase, &fraction, &status));
	assert(phase == "syncing" && fraction < 0 && status.contains("Flushing"));
	assert(parseHelperProgress(
		"{\"version\":1,\"phase\":\"finishing\",\"done\":1024,\"total\":1024}",
		&phase, &fraction, &status));
	assert(phase == "finishing" && fraction < 0 && status.contains("Finishing"));
	assert(!parseHelperProgress("{\"version\":1,\"written\":true}", &phase, &fraction, &status));
	assert(helperFinished(
		"{\"version\":1,\"device\":\"/dev/sdb\",\"written\":true,\"verified\":true}\n",
		"/dev/sdb", true, &error));
	assert(!helperFinished(
		"{\"version\":1,\"device\":\"/dev/sdb\",\"written\":true,\"verified\":false}\n",
		"/dev/sdb", true, &error));
	assert(!error.isEmpty());
	assert(!helperFinished("", "/dev/sdb", false, &error));

	fraction = 0;
	assert(opticalProgress("[ 42% ] Writing", &fraction) && fraction == 0.42);
	assert(!opticalProgress("no progress here", &fraction));

	const QString helper = dir.path() + "/helper";
	writeFile(helper,
		"#!/bin/sh\n"
		"echo '{\"version\":1,\"phase\":\"writing\",\"done\":1,\"total\":2}'\n"
		"echo '{\"version\":1,\"device\":\"/dev/sdb\",\"written\":true,"
		"\"verified\":true,\"bytes\":2}'\n");
	QFile helperFile(helper);
	assert(helperFile.open(QIODevice::ReadOnly));
	helperFile.close();
	assert(helperFile.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
	BurnRequest jobRequest = usb;
	bool done = false, ok = false, sawProgress = false;
	QString jobError;
	BurnJob job;
	assert(job.start(jobRequest, helper, false,
		[&](const QString &phase, double value, const QString &) {
			if (phase == "writing" && value == 0.5) {
				sawProgress = true;
			}
		},
		[&](bool good, const QString &error) {
			done = true;
			ok = good;
			jobError = error;
		}));
	QElapsedTimer timer;
	timer.start();
	while (!done && timer.elapsed() < 5000) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
	}
	assert(done && ok && sawProgress && jobError.isEmpty());
	return 0;
}
