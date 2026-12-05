#include "filechooserportal.h"

#include "i18n.h"

#include <QApplication>
#include <QTimer>

int main(int argc, char **argv) {
	QApplication app(argc, argv);
	zacos9_i18n_init(); /* the Standard File dialog in the session's language */
	app.setQuitOnLastWindowClosed(false);
	if (!registerFileChooserPortal()) {
		return 1;
	}
	QTimer::singleShot(0, &app, fileChooserWarmUp);
	return app.exec();
}
