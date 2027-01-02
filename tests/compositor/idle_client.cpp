/* For test_idle.py, test_inhibit.py and test_lock.py:
 *   idle_client             a window filling the last screen until killed;
 *                           prints "fullscreen SCREEN" once it does
 *   idle_client --dbus      an ordinary window that asks
 *                           org.freedesktop.ScreenSaver to stay awake, as a
 *                           browser playing video does; prints "inhibited
 *                           COOKIE" once the window shows
 *   idle_client --keys      an ordinary window that prints "shown", then
 *                           "key TEXT" for every key it gets, "press X Y" and
 *                           "release X Y" for every click
 *   idle_client --field     a window with a text field, focused, and an Off
 *                           button below it that takes the focus: prints
 *                           "shown", then "text TEXT" as the field changes
 *                           (test_onscreen_keyboard.py); built as
 *                           test-field-client, it says so as ZacOS's own
 *                           programs do (platinumShellInit)
 *   ... --app-id ID         with that Wayland app id (test_app_switch.py)
 *   ... --color #RRGGBB     with that background (test_frontdesk_switch.py)
 *   ... --modal             a movable-modal window (test_dialog_stacking.py,
 *                           with test-field-client)
 *   ... --pos X Y           at that screen position (test_dialog_stacking.py,
 *                           with test-field-client)
 *   ... --title TEXT        with that window title (a blank title is
 *                           Executor's Hot Band; test_hotband_stacking.py) */
#include <QApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <QDBusInterface>
#include <QDBusReply>
#include <QMouseEvent>
#include <QScreen>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef PLATINUM_FIELD
#include "platinumshell.h"
#endif

/* Says which keys reach it. */
class KeyWindow : public QWidget {
protected:
	void keyPressEvent(QKeyEvent *e) override {
		std::printf("key %s\n", qPrintable(e->text()));
		std::fflush(stdout);
	}
	void mousePressEvent(QMouseEvent *e) override {
		std::printf("press %d %d\n", e->position().toPoint().x(), e->position().toPoint().y());
		std::fflush(stdout);
	}
	void mouseReleaseEvent(QMouseEvent *e) override {
		std::printf("release %d %d\n", e->position().toPoint().x(), e->position().toPoint().y());
		std::fflush(stdout);
	}
};

int main(int argc, char **argv) {
	QApplication app(argc, argv);
	const char *color = "#00aa00";
	const char *title = nullptr;
#ifdef PLATINUM_FIELD
	bool modal = false;
	QPoint position;
	bool positioned = false;
#endif
	for (int i = 1; i < argc; i++) {
		if (std::strcmp(argv[i], "--modal") == 0) {
#ifdef PLATINUM_FIELD
			modal = true;
#endif
		} else if (std::strcmp(argv[i], "--pos") == 0 && i + 2 < argc) {
#ifdef PLATINUM_FIELD
			position = QPoint(std::atoi(argv[i + 1]), std::atoi(argv[i + 2]));
			positioned = true;
#endif
			i += 2;
		} else if (i + 1 < argc && std::strcmp(argv[i], "--app-id") == 0) {
			QGuiApplication::setDesktopFileName(argv[i + 1]);
			i++;
		} else if (i + 1 < argc && std::strcmp(argv[i], "--color") == 0) {
			color = argv[i + 1];
			i++;
		} else if (i + 1 < argc && std::strcmp(argv[i], "--title") == 0) {
			title = argv[i + 1];
			i++;
		}
	}
	const bool dbus = argc > 1 && std::strcmp(argv[1], "--dbus") == 0;
	const bool keys = argc > 1 && std::strcmp(argv[1], "--keys") == 0;
	if (argc > 1 && std::strcmp(argv[1], "--field") == 0) {
#ifdef PLATINUM_FIELD
		platinumShellInit();
#endif
		QWidget form;
		form.setWindowTitle(title ? title : "Field test");
		auto *field = new QLineEdit(&form);
		auto *off = new QPushButton("Off", &form);
		off->setFocusPolicy(Qt::StrongFocus);
		auto *column = new QVBoxLayout(&form);
		column->addWidget(field);
		column->addWidget(off);
		QObject::connect(field, &QLineEdit::textChanged, [](const QString &text) {
			std::printf("text %s\n", qPrintable(text));
			std::fflush(stdout);
		});
		form.resize(320, 120);
		form.show();
		QTimer::singleShot(500, &form, [&] {
			form.activateWindow();
			field->setFocus();
			std::printf("shown\n");
			std::fflush(stdout);
		});
		return app.exec();
	}
	KeyWindow window;
	window.setWindowTitle(title ? title : "Idle test film");
	window.setAttribute(Qt::WA_StyledBackground, true); /* a subclass, so the style sheet paints */
	window.setStyleSheet(QStringLiteral("background-color: %1;").arg(color));
	window.resize(320, 200);
	window.show();
#ifdef PLATINUM_FIELD
	if (modal || positioned) {
		platinumShellInit();
		if (modal) {
			QTimer::singleShot(50, &window, [&window] {
				platinumSetFrameStyle(&window, FrameStyle::MovableModal);
			});
		}
		if (positioned) {
			QTimer::singleShot(50, &window, [&window, position] {
				platinumSetWindowPosition(&window, position);
			});
		}
	}
#endif
	if (keys) {
		QTimer::singleShot(500, &window, [&] {
			window.activateWindow();
			std::printf("shown\n");
			std::fflush(stdout);
		});
		return app.exec();
	}
	if (dbus) {
		QTimer::singleShot(500, &window, [&] {
			QDBusInterface saver("org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver",
				"org.freedesktop.ScreenSaver");
			QDBusReply<uint> cookie = saver.call("Inhibit", "idle-test", "Playing a film");
			std::printf("inhibited %u\n", cookie.isValid() ? cookie.value() : 0u);
			std::fflush(stdout);
		});
		return app.exec();
	}
	window.windowHandle()->setScreen(app.screens().last());
	window.showFullScreen();
	QTimer poll;
	poll.callOnTimeout([&] {
		if (window.isFullScreen() && window.size() == window.screen()->size()) {
			std::printf("fullscreen %s\n", qPrintable(window.screen()->name()));
			std::fflush(stdout);
			poll.stop();
		}
	});
	poll.start(100);
	return app.exec();
}
