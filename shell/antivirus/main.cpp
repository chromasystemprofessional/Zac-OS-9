/*
 * zacos9-antivirus: the virus check, with ClamAV.
 *
 *   zacos9-antivirus --watch          at login (an autostart entry): scan
 *                                     what arrives in Downloads, while the
 *                                     Security panel has the check on
 *   zacos9-antivirus --scan [FOLDER]  the Scan window (the home folder)
 *   zacos9-antivirus --quarantine     the Quarantine window
 */
#include <QApplication>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <unistd.h>

#include "avcore.h"
#include "avwindows.h"
#include "platinumshell.h"
#include "settings.h"
#include "tr.h"

int main(int argc, char **argv) {
	/* zacos9-wm draws every frame; Qt must not add its own. */
	qputenv("QT_WAYLAND_DISABLE_WINDOWDECORATION", "1");
	QApplication app(argc, argv);
	zacos9_i18n_init();
	QApplication::setApplicationName(tr9("Virus Check"));
	QApplication::setDoubleClickInterval(pl_double_click_ms());
	QGuiApplication::setDesktopFileName("zacos9-antivirus"); /* Wayland app_id */
	platinumShellInit();
	const QStringList args = app.arguments().mid(1);

	if (args.value(0) == "--watch") {
		/* Nothing to do unless the check is on and ClamAV is there. */
		if (!avDownloadScanOn() || !avInstalled()) {
			return 0;
		}
		/* One watch per person: the panel starts one when the check is
		 * turned on, the login item another. */
		const QString name = QString("zacos9-antivirus-watch-%1").arg(getuid());
		QLocalSocket other;
		other.connectToServer(name);
		if (other.waitForConnected(300)) {
			return 0;
		}
		QLocalServer::removeServer(name);
		QLocalServer server;
		server.listen(name);
		/* The watch has no window; an alert closing mustn't end it. */
		app.setQuitOnLastWindowClosed(false);
		DownloadWatcher watcher;
		watcher.start();
		return app.exec();
	}
	QWidget *window = nullptr;
	if (args.value(0) == "--quarantine") {
		window = new QuarantineWindow;
	} else {
		const QString folder = args.value(0) == "--scan" && args.size() > 1 ? args.value(1) : QDir::homePath();
		window = new ScanWindow(QDir(folder).absolutePath());
	}
	window->setAttribute(Qt::WA_DeleteOnClose);
	window->show();
	return app.exec();
}
