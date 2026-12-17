#include <gio/gio.h>

#include "filechooserportal.h"
#include "standardfiledialog.h"
#include "alias.h"
#include "settings.h"

#include <QApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QLineEdit>
#include <QCheckBox>
#include <QMimeData>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <cstdio>
#include <functional>

static int failures = 0;
static int serial = 0;
static const QString service = "org.freedesktop.impl.portal.desktop.zacos9";

static void check(bool condition, const char *message) {
	if (!condition) {
		std::fprintf(stderr, "FAIL: %s\n", message);
		++failures;
	}
}

static QDBusMessage choose(const QDBusConnection &client, const QString &method,
		const QVariantMap &options,
		const std::function<void(StandardFileDialog *)> &action) {
	const QString handle = QStringLiteral("/org/freedesktop/portal/desktop/request/test/r%1")
		.arg(++serial);
	QDBusMessage call = QDBusMessage::createMethodCall(service,
		"/org/freedesktop/portal/desktop", "org.freedesktop.impl.portal.FileChooser", method);
	call.setArguments({ QVariant::fromValue(QDBusObjectPath(handle)),
		"com.visualstudio.code", "", "Choose Test", options });
	QDBusPendingCallWatcher watcher(client.asyncCall(call, 25000));
	QEventLoop loop;
	QTimer timeout;
	timeout.setSingleShot(true);
	QTimer interact;
	interact.setInterval(10);
	bool acted = false;
	QObject::connect(&interact, &QTimer::timeout, [&]() {
		if (acted) {
			return;
		}
		if (auto *dialog = dynamic_cast<StandardFileDialog *>(
				QApplication::activeModalWidget())) {
			acted = true;
			interact.stop();
			action(dialog);
		}
	});
	QObject::connect(&watcher, &QDBusPendingCallWatcher::finished, &loop, &QEventLoop::quit);
	QObject::connect(&timeout, &QTimer::timeout, [&]() {
		check(false, "chooser request completes within timeout");
		for (QWidget *widget : QApplication::topLevelWidgets()) {
			if (auto *dialog = qobject_cast<QDialog *>(widget)) {
				dialog->reject();
			}
		}
		loop.quit();
	});
	interact.start();
	timeout.start(30000);
	loop.exec();
	check(acted, "a real D-Bus request displays a Standard File dialog");
	return watcher.isFinished() ? watcher.reply() : QDBusMessage();
}

static QVariantMap successfulResults(const QDBusMessage &reply) {
	check(reply.type() == QDBusMessage::ReplyMessage && reply.signature() == "ua{sv}" &&
		reply.arguments().value(0).toUInt() == 0,
		"selection returns the portal success signature");
	return qdbus_cast<QVariantMap>(reply.arguments().value(1));
}

static QString uri(const QString &path) {
	return QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
}

static void enterAlias(StandardFileDialog *dialog, const QString &name) {
	dialog->goDesktop();
	dialog->selectFile(name);
	dialog->fileList()->setFocus();
	dialog->openButton()->click();
}

int main(int argc, char **argv) {
	QTemporaryDir home;
	const QString base = QFileInfo(home.path()).canonicalFilePath();
	qputenv("HOME", QFile::encodeName(base));
	qputenv("XDG_DATA_HOME", QFile::encodeName(base + "/data"));
	qputenv("XDG_CONFIG_HOME", QFile::encodeName(base + "/config"));
	qputenv("XDG_DATA_DIRS", QFile::encodeName(base + "/share"));
	qputenv("XDG_RUNTIME_DIR", QFile::encodeName(base + "/runtime"));
	QDir().mkpath(base + "/runtime");
	QFile::setPermissions(base + "/runtime", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
	QApplication app(argc, argv);
	app.setQuitOnLastWindowClosed(false);
	if (!registerFileChooserPortal()) {
		return 1;
	}
	const QDBusConnection client = QDBusConnection::connectToBus(
		QDBusConnection::SessionBus, "chooser-test-client");
	check(home.isValid(), "create chooser fixture");
	fileChooserWarmUp();

	const QString file = base + "/test.txt";
	QFile fixture(file);
	check(fixture.open(QIODevice::WriteOnly), "create selectable file");
	fixture.write("test");
	fixture.close();
	check(QDir().mkpath(base + "/Suggested"), "create app-suggested directory");
	QFile suggested(base + "/Suggested/suggested.txt");
	check(suggested.open(QIODevice::WriteOnly), "create suggested file");
	suggested.close();
	check(QDir().mkpath(base + "/Documents"), "create Documents for General Controls");
	check(QDir().mkpath(base + "/Home/Documents"), "create the Macintosh view's Documents");

	QTemporaryDir server;
	const QString serverRoot = QFileInfo(server.path()).canonicalFilePath();
	const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
	check(QDir().mkpath(desktop), "create the Desktop for aliases");
	for (const QString &name : { QStringLiteral("AFP Projects"), QStringLiteral("Windows Shared") }) {
		const QString target = serverRoot + "/" + name;
		check(QDir().mkpath(target) && QFile::link(target, desktop + "/" + name),
			"create desktop aliases to folders outside Home");
		QFile document(target + "/document.txt");
		check(document.open(QIODevice::WriteOnly), "create a server document");
		document.write("server");
		document.close();
	}
	check(QFile::link(serverRoot + "/Disconnected", desktop + "/Offline Server"),
		"create an unavailable server alias");
	check(QDir().mkpath(serverRoot + "/Before") &&
		QFile::link(serverRoot + "/Before", desktop + "/Moved Folder") &&
		aliasRecord(desktop + "/Moved Folder", serverRoot + "/Before") &&
		QDir().rename(serverRoot + "/Before", serverRoot + "/After"),
		"create a recorded alias whose original was renamed");

	/* An app-suggested folder inside the Macintosh view starts there now. */
	QByteArray suggestedBytes = QFile::encodeName(base + "/Suggested");
	suggestedBytes.append('\0');
	QVariantMap suggestedOptions{ { "current_folder", suggestedBytes } };
	auto results = successfulResults(choose(client, "OpenFile", suggestedOptions,
		[&](StandardFileDialog *dialog) {
			check(!dialog->isDesktopView() &&
				dialog->directory() == base + "/Suggested",
				"an app-suggested folder opens directly");
			check(dialog->entryNames().contains("suggested.txt"),
				"the suggested folder's files are listed");
			dialog->selectFile("suggested.txt");
			dialog->accept();
		}));
	check(results.value("uris").toStringList() ==
		QStringList{ uri(base + "/Suggested/suggested.txt") },
		"OpenFile returns the selected file URI");

	/* No suggestion: Home, not a disk list. */
	results = successfulResults(choose(client, "OpenFile", {},
		[&](StandardFileDialog *dialog) {
			check(!dialog->isDesktopView() && dialog->directory() == base,
				"with no app folder the dialog starts in Home");
			dialog->selectFile("test.txt");
			dialog->accept();
		}));
	check(results.value("uris").toStringList() == QStringList{ uri(file) },
		"OpenFile returns Home's file");

	/* A folder outside the Macintosh view opens as its own location. */
	const QString outside = QFileInfo(QStringLiteral("/usr/share")).canonicalFilePath();
	QByteArray outsideBytes = QFile::encodeName(outside);
	outsideBytes.append('\0');
	QVariantMap outsideOptions{ { "current_folder", outsideBytes } };
	auto outsideReply = choose(client, "OpenFile", outsideOptions,
		[&](StandardFileDialog *dialog) {
			check(!dialog->isDesktopView() && dialog->directory() == outside,
				"a folder outside the Macintosh view opens there");
			dialog->goDesktop();
			check(dialog->entryNames().contains(QFileInfo(outside).fileName()),
				"and can be reached again from the Desktop");
			dialog->reject();
		});
	check(outsideReply.arguments().value(0).toUInt() == 1,
		"cancelling an outside folder cancels the request");

	/* Last folder used, including an outside one. */
	pl_setting_set("documents-folder", "last");
	fileChooserRememberFolder("com.visualstudio.code", outside);
	auto lastReply = choose(client, "OpenFile", {},
		[&](StandardFileDialog *dialog) {
			check(!dialog->isDesktopView() && dialog->directory() == outside,
				"the last folder used outside the Macintosh view opens there");
			dialog->reject();
		});
	check(lastReply.arguments().value(0).toUInt() == 1, "cancelling it cancels the request");
	pl_setting_set("documents-folder", nullptr);

	/* General Controls' Documents folder. */
	pl_setting_set("documents-folder", "documents");
	choose(client, "OpenFile", {},
		[&](StandardFileDialog *dialog) {
			check(!dialog->isDesktopView() &&
				dialog->directory() == base + "/Documents",
				"with Documents chosen, Open starts in it");
			dialog->reject();
		});
	pl_setting_set("documents-folder", nullptr);

	/* Folder selection: the startup disk's own folders cannot be chosen. */
	QVariantMap directories;
	directories.insert("directory", true);
	results = successfulResults(choose(client, "OpenFile", directories,
		[&](StandardFileDialog *dialog) {
			check(dialog->openButton()->text() == "Choose",
				"a folder chooser says Choose");
			dialog->goUp();
			dialog->accept();
			check(dialog->isVisible() &&
				dialog->errorMessage().contains("folder"),
				"the startup disk itself is not handed to applications as a folder");
			dialog->setDirectory(base + "/Home");
			dialog->selectFile("Documents");
			dialog->accept();
		}));
	check(results.value("uris").toStringList() ==
		QStringList{ uri(base + "/Home/Documents") },
		"folder selection returns the real directory URI");

	/* Save one name. */
	QVariantMap save;
	save.insert("current_name", "new.txt");
	results = successfulResults(choose(client, "SaveFile", save,
		[&](StandardFileDialog *dialog) {
			check(dialog->fileNameEdit()->text() == "new.txt",
				"Save starts with the suggested name");
			dialog->accept();
		}));
	check(results.value("uris").toStringList() ==
		QStringList{ uri(base + "/new.txt") },
		"SaveFile returns the named path");
	check(!QFile::exists(base + "/new.txt"), "the backend does not create saved files");

	/* Save through the button after entering another folder (issue 373). */
	QVariantMap saveNavigate;
	saveNavigate.insert("current_name", "before.txt");
	results = successfulResults(choose(client, "SaveFile", saveNavigate,
		[&](StandardFileDialog *dialog) {
			check(dialog->openButton()->text() == "Save" &&
				dialog->openButton()->isEnabled(),
				"Save starts enabled with the suggested name");
			dialog->fileList()->setFocus();
			dialog->selectFile("Suggested");
			check(dialog->openButton()->text() == "Open" &&
				dialog->openButton()->isEnabled(),
				"choosing a folder from Save offers Open");
			dialog->openButton()->click();
			check(dialog->isVisible() && dialog->directory() == base + "/Suggested" &&
				dialog->openButton()->text() == "Save" &&
				dialog->openButton()->isEnabled(),
				"Save becomes available again in the chosen folder");
			dialog->fileNameEdit()->setText("renamed.txt");
			dialog->fileNameEdit()->clearFocus();
			dialog->openButton()->click();
		}));
	check(results.value("uris").toStringList() ==
		QStringList{ uri(base + "/Suggested/renamed.txt") },
		"SaveFile saves the named file from the chosen folder");

	/* SaveFiles: the portal asks for a folder, then allocates names. */
	QDBusArgument names;
	names.beginArray(QMetaType::fromType<QByteArray>());
	names << QByteArray("test.txt\0", 9) << QByteArray("test.txt\0", 9);
	names.endArray();
	QVariantMap saveFiles;
	saveFiles.insert("files", QVariant::fromValue(names));
	results = successfulResults(choose(client, "SaveFiles", saveFiles,
		[&](StandardFileDialog *dialog) {
			dialog->accept();
		}));
	check(results.value("uris").toStringList() == QStringList{
			uri(base + "/test (1).txt"), uri(base + "/test (2).txt") },
		"SaveFiles asks for a folder and avoids collisions");

	/* Desktop aliases open directly in their resolved folders. */
	for (const QString &name : { QStringLiteral("AFP Projects"),
			QStringLiteral("Windows Shared") }) {
		const QString target = serverRoot + "/" + name;
		results = successfulResults(choose(client, "OpenFile", {},
			[&](StandardFileDialog *dialog) {
				enterAlias(dialog, name);
				check(!dialog->isDesktopView() && dialog->directory() == target,
					"choosing an alias enters its resolved folder");
				dialog->selectFile("document.txt");
				dialog->accept();
			}));
		check(results.value("uris").toStringList() ==
			QStringList{ uri(target + "/document.txt") },
			"OpenFile returns the alias target's document");

		QVariantMap aliasSave;
		aliasSave.insert("current_name", "saved.txt");
		results = successfulResults(choose(client, "SaveFile", aliasSave,
			[&](StandardFileDialog *dialog) {
				enterAlias(dialog, name);
				check(dialog->directory() == target,
					"Save enters the alias target");
				dialog->accept();
			}));
		check(results.value("uris").toStringList() ==
			QStringList{ uri(target + "/saved.txt") },
			"SaveFile writes through the alias target");

		QVariantMap aliasFiles;
		aliasFiles.insert("files", QVariant::fromValue(names));
		results = successfulResults(choose(client, "SaveFiles", aliasFiles,
			[&](StandardFileDialog *dialog) {
				enterAlias(dialog, name);
			}));
		check(results.value("uris").toStringList() == QStringList{
				uri(target + "/test.txt"), uri(target + "/test (1).txt") },
			"SaveFiles can choose an alias target");
	}
	QVariantMap aliasDirectory;
	aliasDirectory.insert("directory", true);
	results = successfulResults(choose(client, "OpenFile", aliasDirectory,
		[&](StandardFileDialog *dialog) {
			dialog->goDesktop();
			dialog->selectFile("AFP Projects");
			dialog->accept();
		}));
	check(results.value("uris").toStringList() ==
		QStringList{ uri(serverRoot + "/AFP Projects") },
		"folder selection can return the alias target itself");

	/* An unavailable alias stays put and says why. */
	auto unavailable = choose(client, "OpenFile", {},
		[&](StandardFileDialog *dialog) {
			dialog->goDesktop();
			dialog->selectFile("Offline Server");
			dialog->openButton()->click();
			check(dialog->isVisible() && dialog->errorMessage().contains("Reconnect"),
				"an unavailable alias reports a reconnection error");
			dialog->reject();
		});
	check(unavailable.arguments().value(0).toUInt() == 1,
		"cancelling an unavailable alias returns cancellation");

	/* Finder's identity-based alias reconnection reaches the new name. */
	choose(client, "OpenFile", {},
		[&](StandardFileDialog *dialog) {
			enterAlias(dialog, "Moved Folder");
			check(dialog->directory() == serverRoot + "/After",
				"the chooser reuses Finder's reconnection for renamed originals");
			dialog->reject();
		});

	/* A folder dropped on the dialog opens there (Mac OS 9's drag-to-jump). */
	choose(client, "OpenFile", {},
		[&](StandardFileDialog *dialog) {
			check(dialog->directory() == base, "drag test starts in Home");
			QMimeData mime;
			mime.setUrls({ QUrl::fromLocalFile(base + "/Suggested") });
			QDragEnterEvent enter(QPoint(10, 10), Qt::CopyAction, &mime,
				Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(dialog, &enter);
			check(enter.isAccepted(), "the dialog accepts a dropped folder");
			QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime,
				Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(dialog, &drop);
			check(dialog->directory() == base + "/Suggested",
				"a dropped folder becomes the current folder");
			dialog->reject();
		});

	return failures == 0 ? 0 : 1;
}
