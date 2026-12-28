#include <QApplication>
#include <QGuiApplication>

#include "macinstall.h"
#include "tr.h"

int main(int argc, char *argv[]) {
	/* The compositor draws every window frame; Qt must not add its own. */
	qputenv("QT_WAYLAND_DISABLE_WINDOWDECORATION", "1");
	QApplication app(argc, argv);
	zacos9_i18n_init();
	/* Its window is interface: labels are translated as they are drawn. */
	zacos9_i18n_labels(1);
	QApplication::setApplicationName(tr9("Mac Classic App Installer"));
	QGuiApplication::setDesktopFileName("zacos9-macinstall");

	MacInstallWindow w(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString());
	w.show();
	return app.exec();
}
