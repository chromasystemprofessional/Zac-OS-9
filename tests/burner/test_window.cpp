#include <QApplication>
#include <QFile>
#include <QTemporaryDir>
#include <cassert>

#define private public
#include "burnerwindow.h"
#undef private

static void writeFile(const QString &path, const QByteArray &data, bool executable = false) {
	QFile file(path);
	assert(file.open(QIODevice::WriteOnly));
	assert(file.write(data) == data.size());
	file.close();
	if (executable) {
		assert(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
	}
}

int main(int argc, char **argv) {
	qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	QTemporaryDir dir;
	assert(dir.isValid());
	const QString helper = dir.path() + "/helper";
	QByteArray script =
		"#!/bin/sh\n"
		"cat <<'EOF'\n"
		"{\"version\":1,\"disks\":[{\"device\":\"/dev/sdz\",\"name\":\"Test USB\","
		"\"identity\":\"";
	script += QByteArray(64, 'a');
	script +=
		"\",\"size\":8000000000,\"eligible\":true,\"unreadable\":false,\"children\":[]}]}\n"
		"EOF\n";
	writeFile(helper, script, true);
	qputenv("ZACOS9_DISK_HELPER", helper.toUtf8());

	const QString image = dir.path() + "/test.iso";
	QByteArray data(34 * 1024, '\0');
	data.replace(32769, 5, "CD001");
	writeFile(image, data);

	BurnerWindow window(image, "/dev/sdz");
	if (argc > 1) {
		window.show();
		QApplication::processEvents();
		window.grab().save(QString::fromLocal8Bit(argv[1]));
	}
	int row = -1;
	for (int i = 0; i < static_cast<int>(window.m_data.size()); ++i) {
		if (window.m_data[static_cast<size_t>(i)].device == "/dev/sdz") {
			row = i;
		}
	}
	assert(row >= 0);
	assert(window.m_destinations.view().selected == row);
	assert(window.m_burn.enabled);
	assert(window.m_image == image);

	BurnerWindow empty;
	assert(!empty.m_burn.enabled);
	assert(empty.m_image.isEmpty());

	const QString text = dir.path() + "/notes.txt";
	writeFile(text, "not a disk image\n");
	BurnerWindow invalid(text, "/dev/sdz");
	assert(!invalid.m_burn.enabled);

	/* A hybrid ISO with a GPT must still count as an optical image. */
	const QString hybrid = dir.path() + "/hybrid.iso";
	QByteArray hybridData(500 * 1024, '\0');
	hybridData.replace(512, 8, "EFI PART");
	hybridData.replace(32769, 5, "CD001");
	writeFile(hybrid, hybridData);
	BurnerWindow hybridWindow(hybrid, "/dev/sdz");
	assert(hybridWindow.m_burn.enabled);

	const QString cue = dir.path() + "/broken.cue";
	writeFile(cue, "FILE \"missing.bin\" BINARY\n  TRACK 01 MODE1/2352\n");
	BurnerWindow invalidCue(cue, "/dev/sdz");
	assert(!invalidCue.m_burn.enabled);

	BurnerWindow optical(image, "/dev/sr0");
	BurnDestination blank;
	blank.kind = BurnDestinationKind::Optical;
	blank.device = "/dev/sr0";
	blank.name = "Blank Disc";
	optical.m_data = { blank };
	optical.m_destinations.setItems({ "CD/DVD: Blank Disc (/dev/sr0)" }, { PL_ICON_OPTICAL });
	optical.m_destinations.state.selected = 0;
	optical.updateButtons();
	assert(optical.m_burn.enabled);
	assert(!optical.m_verify.enabled);
	assert(optical.m_eject.enabled);
	return 0;
}
