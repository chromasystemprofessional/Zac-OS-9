/*
 * zacos9-burner: the Disc Burner. Writes a disk image to a blank CD/DVD
 * with xorriso or cdrdao, or to a USB disk through the disk helper.
 */
#include <QApplication>
#include <QStringList>

#include "burnerwindow.h"
#include "platinumshell.h"
#include "tr.h"

int main(int argc, char *argv[]) {
	/* zacos9-wm draws every frame; Qt must not add its own. */
	qputenv("QT_WAYLAND_DISABLE_WINDOWDECORATION", "1");
	QApplication app(argc, argv);
	zacos9_i18n_init();
	QApplication::setApplicationName(tr9("Disc Burner"));
	QGuiApplication::setDesktopFileName("zacos9-burner"); /* Wayland app_id */
	platinumShellInit();

	QString image, device;
	const QStringList arguments = QCoreApplication::arguments();
	for (int i = 1; i < arguments.size(); ++i) {
		if (arguments[i] == "--image" && i + 1 < arguments.size()) {
			image = arguments[++i];
		} else if (arguments[i] == "--device" && i + 1 < arguments.size()) {
			device = arguments[++i];
		} else if (!arguments[i].startsWith('-') && image.isEmpty()) {
			image = arguments[i];
		}
	}

	BurnerWindow window(image, device);
	window.show();
	return app.exec();
}
