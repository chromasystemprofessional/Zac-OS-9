/*
 * zacos9-fontsettings: the Font Manager control panel.
 *
 *   zacos9-fontsettings            the panel
 *   zacos9-fontsettings --update   at login (zacos9-session), before any
 *                                  program starts: forgets fonts no longer
 *                                  installed and writes fonts-chosen.conf
 *                                  (the defaults, the first time)
 */
#include <QApplication>
#include <cstdio>
#include <cstring>

#include "fontchoice.h"
#include "fontsettings.h"
#include "platinumshell.h"
#include "settings.h"
#include "tr.h"

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--update") == 0) {
			QCoreApplication app(argc, argv);
			const QList<FontFace> faces = installedFaces(false);
			FontChoice choice = loadFontChoice(faces);
			pruneFontChoice(&choice, faces);
			QString error;
			if (!saveFontChoice(choice, faces, &error)) {
				std::fprintf(stderr, "zacos9-fontsettings: %s\n", qPrintable(error));
				return 1;
			}
			return 0;
		}
	}
	/* zacos9-wm draws every frame; Qt must not add its own. */
	qputenv("QT_WAYLAND_DISABLE_WINDOWDECORATION", "1");
	QApplication app(argc, argv);
	zacos9_i18n_init();
	QApplication::setApplicationName(tr9("Font Manager"));
	QApplication::setDoubleClickInterval(pl_double_click_ms());
	QGuiApplication::setDesktopFileName("zacos9-fontsettings"); /* Wayland app_id */
	platinumShellInit();
	auto *window = new FontSettingsWindow;
	window->setAttribute(Qt::WA_DeleteOnClose);
	window->show();
	return app.exec();
}
