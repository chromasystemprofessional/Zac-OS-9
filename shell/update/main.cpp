/*
 * zacos9-update: Software Update, from the Apple menu (see update.h).
 */
#include <QApplication>

#include "platinumshell.h"
#include "update.h"
#include "settings.h"
#include "tr.h"

#include <cstring>

int main(int argc, char *argv[]) {
	/* zacos9-wm draws every frame; Qt must not add its own. */
	qputenv("QT_WAYLAND_DISABLE_WINDOWDECORATION", "1");
	QApplication app(argc, argv);
	zacos9_i18n_init();
	QApplication::setApplicationName(tr9("Software Update"));
	QGuiApplication::setDesktopFileName("zacos9-update");
	platinumShellInit();

	if (app.arguments().contains("--whatsnew")) {
		return whatsnewRun();
	}
	/* The daily check comes from a user timer that every desktop runs.
	 * Only a ZacOS 9 session shows its window: an LXQt or IceWM login must
	 * not get Software Update (issue #243). */
	if (app.arguments().contains("--background") &&
			!zacosSessionAllowed(qgetenv("XDG_CURRENT_DESKTOP"))) {
		return 0;
	}
	UpdateWindow w;
	/* The Security control panel, when the firewall is turned on and
	 * WhiteGate isn't installed. */
	w.whitegateOnly = app.arguments().contains("--whitegate");
	if (app.arguments().contains("--background")) {
		char v[16];
		if (pl_setting("update-check", v, sizeof(v)) && strcmp(v, "never") == 0) {
			return 0; /* Check daily is off */
		}
		w.background = true;
	} else {
		w.show();
		platinumSetFrameStyle(&w, FrameStyle::MovableModal);
	}
	w.start();
	return app.exec();
}
