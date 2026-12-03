/*
 * zacos9-pedigree: Pedigree, ZacOS 9's Apple System Profiler (Missing
 * Manual ch. 13): what this computer is, what's in it and plugged into
 * it, and what it runs. Nothing is changed and no password is asked for.
 */
#include <QApplication>

#include "tr.h"

#include "pedigreewindow.h"
#include "platinumshell.h"
#include "settings.h"

int main(int argc, char *argv[]) {
	/* zacos9-wm draws every frame; Qt must not add its own. */
	qputenv("QT_WAYLAND_DISABLE_WINDOWDECORATION", "1");
	QApplication app(argc, argv);
	zacos9_i18n_init();
	/* Its labels and the values it composes are translated as drawn;
	 * hardware names have no translation and stay as they are. */
	zacos9_i18n_labels(1);
	QApplication::setApplicationName("Pedigree");
	QApplication::setDoubleClickInterval(pl_double_click_ms());
	QGuiApplication::setDesktopFileName("zacos9-pedigree"); /* Wayland app_id */
	platinumShellInit();
	PedigreeWindow window;
	window.show();
	return app.exec();
}
