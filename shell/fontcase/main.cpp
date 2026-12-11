/*
 * zacos9-fontcase: the Font Case, a reader for the fonts on a Mac
 * font disc (Font Folio and the like), with previews and installation
 * into the user's Fonts folder.
 */
#include <QApplication>

#include "fontcase.h"
#include "platinumshell.h"
#include "tr.h"

int main(int argc, char *argv[]) {
	/* zacos9-wm draws every frame; Qt must not add its own. */
	qputenv("QT_WAYLAND_DISABLE_WINDOWDECORATION", "1");
	QApplication app(argc, argv);
	zacos9_i18n_init();
	QApplication::setApplicationName(tr9("Font Case"));
	QGuiApplication::setDesktopFileName("zacos9-fontcase"); /* Wayland app_id */
	platinumShellInit();

	FontCaseWindow window;
	window.show();
	return app.exec();
}
