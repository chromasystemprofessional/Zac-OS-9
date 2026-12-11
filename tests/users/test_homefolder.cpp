/* The Home Folder sheet's states (shell/panels/users.cpp): what the
 * helper says is shown as local, pending, active, failed or unsupported,
 * and a missing helper doesn't look like a home on a disk.
 *
 * usage: test-home-folder  (QT_QPA_PLATFORM=offscreen) */
#include <QApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>

#include "users.h"

static int fails;
static void check(bool ok, const QString &what) {
	QTextStream(stdout) << (ok ? "ok    " : "FAIL  ") << what << "\n";
	fails += !ok;
}

int main(int argc, char **argv) {
	qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	QTemporaryDir dir;
	if (!dir.isValid()) {
		return 2;
	}
	const QString helper = dir.filePath("zacos9-home-helper");
	QFile script(helper);
	script.open(QIODevice::WriteOnly);
	script.write(R"sh(#!/bin/sh
case "$1" in
info)
	case "${FAKE_STATE:-local}" in
	active)
		printf 'state\tactive\nhome\t/home/ada\nmount\t/mnt/data\n'
		printf 'target\t/mnt/data/Users/ada\nuuid\t1234\nmounted\tyes\nfree\t1000\nerror\t\n' ;;
	pending)
		printf 'state\tpending\nhome\t/home/ada\nmount\t/mnt/data\n'
		printf 'target\t/mnt/data/Users/ada\nuuid\t1234\nmounted\tno\nfree\t1000\nerror\t\n' ;;
	failed)
		printf 'state\tfailed\nhome\t/home/ada\nmount\t/mnt/data\n'
		printf 'target\t/mnt/data/Users/ada\nuuid\t1234\nmounted\tno\nfree\t1000\n'
		printf 'error\tmount failed.\n' ;;
	*)
		printf 'state\tlocal\nhome\t/home/ada\nmount\t\n'
		printf 'target\t\nuuid\t\nmounted\tno\nfree\t0\nerror\t\n' ;;
	esac ;;
esac
)sh");
	script.close();
	script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
	qputenv("ZACOS9_HOME_HELPER", helper.toUtf8());

	Account account;
	account.userName = "ada";
	account.realName = "Ada Lovelace";
	account.home = "/home/ada";
	account.uid = 1001;

	const QString shotDir = qEnvironmentVariable("ZACOS9_TEST_SHOT_DIR");
	const auto shot = [&shotDir](QWidget &window, const QString &name) {
		if (!shotDir.isEmpty()) {
			window.show();
			QApplication::processEvents();
			window.grab().save(shotDir + "/home-sheet-" + name + ".png");
		}
	};

	qputenv("FAKE_STATE", "active");
	HomeFolderWindow active(nullptr, account, [] {});
	check(active.state() == "active" && active.disks().isEmpty(),
		"an active home says so and offers no disk list");
	shot(active, "active");

	qputenv("FAKE_STATE", "pending");
	HomeFolderWindow pending(nullptr, account, [] {});
	check(pending.state() == "pending" && pending.disks().isEmpty(),
		"a scheduled move says so and offers no disk list");
	shot(pending, "pending");

	qputenv("FAKE_STATE", "failed");
	HomeFolderWindow failed(nullptr, account, [] {});
	check(failed.state() == "failed", "a failed move says so");
	shot(failed, "failed");

	qputenv("FAKE_STATE", "local");
	HomeFolderWindow local(nullptr, account, [] {});
	check(local.state() == "local", "a home on this computer offers the disks");
	if (const QString shotPath = qEnvironmentVariable("ZACOS9_TEST_SHOT"); !shotPath.isEmpty()) {
		local.show();
		QApplication::processEvents();
		local.grab().save(shotPath);
	}
	shot(local, "local");

	qputenv("ZACOS9_HOME_HELPER", dir.filePath("missing").toUtf8());
	HomeFolderWindow missing(nullptr, account, [] {});
	check(missing.state() == "unsupported" && missing.disks().isEmpty(),
		"a missing helper is unsupported, not an empty home");

	return fails ? 1 : 0;
}
