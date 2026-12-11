/* Manual check for the Font Case window's layout: run with a font disc
 * image and a PNG path, offscreen, and look at what it draws. Not part of
 * the test suite: it needs a disc image that does not ship. */

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QTextStream>

#define private public
#include "fontcase.h"
#undef private

int main(int argc, char **argv) {
	qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	if (argc < 2) {
		QTextStream(stderr) << "usage: test-fontcase-window IMAGE [PNG]\n";
		return 2;
	}
	FontCaseWindow window;
	window.show();
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < 30000 && (window.m_busy || window.m_catalog.fonts.empty())) {
		QApplication::processEvents(QEventLoop::AllEvents, 20);
	}
	QApplication::processEvents(QEventLoop::AllEvents, 50);
	if (argc >= 3) {
		window.grab().save(QString::fromLocal8Bit(argv[2]));
	}
	QTextStream(stdout) << "fonts " << window.m_catalog.fontCount
		<< " families " << window.m_catalog.familyCount
		<< " busy " << (window.m_busy ? 1 : 0) << '\n';
	return window.m_catalog.fonts.empty() ? 1 : 0;
}
