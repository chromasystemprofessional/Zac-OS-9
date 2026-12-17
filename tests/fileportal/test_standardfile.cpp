#include "standardfiledialog.h"
#include "filechooserportal.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLineEdit>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cstdio>

static int failures = 0;

static void check(bool condition, const char *message) {
	if (!condition) {
		std::fprintf(stderr, "FAIL: %s\n", message);
		++failures;
	}
}

int main(int argc, char **argv) {
	QTemporaryDir home;
	const QString base = QFileInfo(home.path()).canonicalFilePath();
	check(!base.isEmpty(), "create a fixture folder");
	qputenv("HOME", QFile::encodeName(base));
	qputenv("XDG_CONFIG_HOME", QFile::encodeName(base + "/config"));
	qputenv("XDG_DATA_HOME", QFile::encodeName(base + "/data"));
	qputenv("XDG_RUNTIME_DIR", QFile::encodeName(base + "/runtime"));
	QDir().mkpath(base + "/runtime");
	QFile::setPermissions(base + "/runtime", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
	QApplication app(argc, argv);
	check(QDir().mkpath(base + "/Home/Documents") &&
		QDir().mkpath(base + "/Home/Pictures"), "create fixture folders");
	const QString desktopPath = QStandardPaths::writableLocation(
		QStandardPaths::DesktopLocation);
	check(!desktopPath.isEmpty() && QDir().mkpath(desktopPath),
		"create the Desktop folder");
	for (const QString name : { "alpha.txt", "beta.txt", "notes.rtf" }) {
		QFile file(base + "/Home/" + name);
		check(file.open(QIODevice::WriteOnly), "create a fixture file");
		file.write("ZacOS Standard File\n");
	}
	QImage picture(80, 60, QImage::Format_RGB32);
	picture.fill(QColor(0x99, 0x99, 0xFF));
	check(picture.save(base + "/Home/Pictures/swatch.png"), "create a fixture picture");

	FileChooserLocation disk;
	disk.name = "Macintosh HD";
	disk.path = base;
	const QList<FileChooserLocation> locations{ disk };
	const QList<StandardFileDialog::Filter> filters{
		{ "Text files", QStringList{ "*.txt" } },
	};
	const QByteArray shot = qgetenv("ZACOS9_PICKER_SCREENSHOT");
	auto screenshot = [&shot](QWidget &widget, const char *name) {
		if (!shot.isEmpty()) {
			widget.grab().save(QString::fromLocal8Bit(shot) + "/" + name);
		}
	};

	StandardFileDialog open(StandardFileDialog::Mode::OpenFile, "Open",
		"com.example.test", locations, disk, base + "/Home", {},
		filters, 0);
	open.show();
	QApplication::processEvents();
	check(!open.isDesktopView(), "the dialog opens in the requested folder");
	check(open.directory() == base + "/Home", "the requested folder is current");
	check(open.entryNames().contains("alpha.txt") &&
		open.entryNames().contains("Documents") &&
		!open.entryNames().contains("notes.rtf"),
		"the list shows folders and matching files");
	open.selectFile("alpha.txt");
	QApplication::processEvents();
	check(open.openButton()->isEnabled(), "a selected file enables Open");
	check(open.showPreview(), "the preview starts visible");
	screenshot(open, "standard-open.png");
	if (QWidget *location = open.findChild<QWidget *>("locationButton")) {
		const QPointF at(10, 10);
		QMouseEvent press(QEvent::MouseButtonPress, at, location->mapToGlobal(at.toPoint()),
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(location, &press);
		QMouseEvent release(QEvent::MouseButtonRelease, at, location->mapToGlobal(at.toPoint()),
			Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(location, &release);
		QApplication::processEvents();
		check(QApplication::activePopupWidget() != nullptr,
			"the location pop-up opens a menu");
		if (QWidget *popup = QApplication::activePopupWidget()) {
			screenshot(*popup, "standard-location.png");
			popup->close();
		}
	}
	open.setShowPreview(false);
	QApplication::processEvents();
	check(!open.showPreview(), "Show Preview turns the pane off");
	open.setShowPreview(true);
	open.goDesktop();
	QApplication::processEvents();
	check(open.isDesktopView(), "Desktop shows the disks");
	check(open.entryNames().contains("Macintosh HD"), "the startup disk is on the Desktop");
	screenshot(open, "standard-desktop.png");
	open.selectFile("Macintosh HD");
	open.openButton()->click();
	QApplication::processEvents();
	check(!open.isDesktopView() && open.directory() == base,
		"Open enters a disk selected on the Desktop");
	check(open.setDirectory(base + "/Home"), "return to the fixture folder");
	open.selectFile("alpha.txt");
	open.openButton()->click();
	check(open.result() == QDialog::Accepted &&
		open.selectedFiles() == QStringList{ base + "/Home/alpha.txt" },
		"Open returns the selected file's real path");

	StandardFileDialog save(StandardFileDialog::Mode::SaveFile, "Save",
		"com.example.test", locations, disk, base + "/Home", "untitled.txt",
		filters, 0);
	save.show();
	QApplication::processEvents();
	check(save.fileNameEdit()->text() == "untitled.txt", "Save starts with the suggested name");
	check(save.newFolderButton() != nullptr, "Save offers New Folder");
	screenshot(save, "standard-save.png");
	save.fileNameEdit()->setText("new.txt");
	save.fileNameEdit()->setFocus();
	QApplication::processEvents();
	check(save.openButton()->text() == "Save" && save.openButton()->isEnabled(),
		"Save is the button while the name field has focus");
	/* Losing focus without choosing a folder keeps Save available (issue 373). */
	save.fileList()->setFocus();
	QApplication::processEvents();
	check(save.openButton()->text() == "Save" && save.openButton()->isEnabled(),
		"moving focus to the empty file list keeps Save available");
	save.fileNameEdit()->setFocus();
	save.fileNameEdit()->clearFocus();
	QApplication::processEvents();
	check(save.openButton()->text() == "Save" && save.openButton()->isEnabled(),
		"losing the dialog's focus still leaves Save able to save");
	/* Choosing a folder turns the button into Open; entering returns to Save. */
	save.fileList()->setFocus();
	save.selectFile("Documents");
	QApplication::processEvents();
	check(save.openButton()->text() == "Open" && save.openButton()->isEnabled(),
		"choosing a folder offers Open");
	save.openButton()->click();
	QApplication::processEvents();
	check(save.isVisible() && save.directory() == base + "/Home/Documents",
		"Open enters the chosen folder from Save");
	check(save.openButton()->text() == "Save" && save.openButton()->isEnabled(),
		"Save is ready again after entering a folder");
	save.openButton()->click();
	check(save.result() == QDialog::Accepted &&
		save.selectedFiles() == QStringList{ base + "/Home/Documents/new.txt" },
		"Save returns the named path without creating it");
	check(!QFile::exists(base + "/Home/Documents/new.txt"), "the dialog does not create the file");

	StandardFileDialog saveEnter(StandardFileDialog::Mode::SaveFile, "Save",
		"com.example.test", locations, disk, base + "/Home", "entered.txt",
		filters, 0);
	saveEnter.show();
	QApplication::processEvents();
	saveEnter.fileList()->setFocus();
	saveEnter.selectFile("Documents");
	QApplication::processEvents();
	saveEnter.openButton()->click();
	QApplication::processEvents();
	check(saveEnter.isVisible() && saveEnter.directory() == base + "/Home/Documents",
		"Save enters a chosen folder");
	QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
	QApplication::sendEvent(saveEnter.fileList(), &enter);
	check(saveEnter.result() == QDialog::Accepted &&
		saveEnter.selectedFiles() == QStringList{ base + "/Home/Documents/entered.txt" },
		"Return in Save with no folder selected saves the named file");

	const QList<StandardFileDialog::Filter> twoFilters{
		{ "Text files", QStringList{ "*.txt" } },
		{ "Rich text", QStringList{ "*.rtf" } },
	};
	StandardFileDialog saveFormat(StandardFileDialog::Mode::SaveFile, "Save",
		"com.example.test", locations, disk, base + "/Home", "untitled.txt",
		twoFilters, 0);
	saveFormat.show();
	QApplication::processEvents();
	screenshot(saveFormat, "standard-save-format.png");
	saveFormat.reject();

	StandardFileDialog folder(StandardFileDialog::Mode::OpenDirectory, "Choose",
		"com.example.test", locations, disk, base + "/Home", {}, filters, 0);
	folder.show();
	QApplication::processEvents();
	check(folder.openButton()->text() == "Choose", "a folder chooser says Choose");
	screenshot(folder, "standard-folder.png");
	folder.selectFile("Documents");
	folder.accept();
	check(folder.result() == QDialog::Accepted &&
		folder.selectedFiles() == QStringList{ base + "/Home/Documents" },
		"Choose returns the selected folder");

	StandardFileDialog desktop(StandardFileDialog::Mode::OpenDirectory, "Choose",
		"com.example.test", locations, FileChooserLocation{}, {}, {}, {}, 0);
	desktop.show();
	QApplication::processEvents();
	check(desktop.isDesktopView(), "a folder chooser with no start folder opens on the Desktop");
	desktop.selectFile("Macintosh HD");
	desktop.accept();
	check(desktop.result() == QDialog::Accepted &&
		desktop.selectedFiles() == QStringList{ base },
		"a disk on the Desktop can be chosen as a folder");
	desktop.reject();

	/* Save can put a document on the Desktop, as Standard File did. */
	StandardFileDialog desktopSave(StandardFileDialog::Mode::SaveFile, "Save",
		"com.example.test", locations, FileChooserLocation{}, {}, "on-desktop.txt",
		filters, 0);
	desktopSave.show();
	QApplication::processEvents();
	check(desktopSave.isDesktopView() && desktopSave.openButton()->text() == "Save",
		"Save on the Desktop offers Save");
	desktopSave.accept();
	const QString desktopFile = desktopPath + "/on-desktop.txt";
	check(desktopSave.result() == QDialog::Accepted &&
		desktopSave.selectedFiles() == QStringList{ desktopFile },
		"Save on the Desktop returns the Desktop path");

	StandardFileDialog directory(StandardFileDialog::Mode::OpenFile, "Open",
		"com.example.test", locations, disk, base + "/Home", {},
		filters, 0);
	directory.show();
	QApplication::processEvents();
	directory.selectFile("Documents");
	directory.openButton()->click();
	QApplication::processEvents();
	check(directory.directory() == base + "/Home/Documents",
		"Open on a folder enters it");
	directory.reject();

	/* Multiple selection: Command-click adds a second file. */
	StandardFileDialog multi(StandardFileDialog::Mode::OpenFiles, "Open",
		"com.example.test", locations, disk, base + "/Home", {},
		filters, 0);
	multi.show();
	QApplication::processEvents();
	multi.selectFile("alpha.txt");
	const int betaRow = multi.entryNames().indexOf("beta.txt");
	check(betaRow >= 0, "the second file is listed");
	if (betaRow >= 0) {
		const QPointF at(30, 1 + betaRow * 18 + 9);
		QMouseEvent click(QEvent::MouseButtonPress, at, multi.fileList()->mapToGlobal(at.toPoint()),
			Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
		QApplication::sendEvent(multi.fileList(), &click);
		QMouseEvent release(QEvent::MouseButtonRelease, at,
			multi.fileList()->mapToGlobal(at.toPoint()),
			Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
		QApplication::sendEvent(multi.fileList(), &release);
	}
	multi.openButton()->click();
	check(multi.result() == QDialog::Accepted &&
		multi.selectedFiles() == QStringList{ base + "/Home/alpha.txt",
			base + "/Home/beta.txt" },
		"Command-click selects more than one file");

	/* Type-to-select and arrows move through the list. */
	StandardFileDialog keyboard(StandardFileDialog::Mode::OpenFile, "Open",
		"com.example.test", locations, disk, base + "/Home", {},
		filters, 0);
	keyboard.show();
	QApplication::processEvents();
	keyboard.fileList()->setFocus();
	QKeyEvent typeB(QEvent::KeyPress, Qt::Key_B, Qt::NoModifier, "b");
	QApplication::sendEvent(keyboard.fileList(), &typeB);
	QApplication::processEvents();
	keyboard.accept();
	check(keyboard.result() == QDialog::Accepted &&
		keyboard.selectedFiles() == QStringList{ base + "/Home/beta.txt" },
		"typing selects a file in the list");

	/* Double-clicking a Desktop disk enters it (not the Open button only). */
	StandardFileDialog doubleClick(StandardFileDialog::Mode::OpenFile, "Open",
		"com.example.test", locations, FileChooserLocation{}, {}, {}, filters, 0);
	doubleClick.show();
	QApplication::processEvents();
	const int diskRow = doubleClick.entryNames().indexOf("Macintosh HD");
	check(diskRow >= 0, "the Desktop lists the disk for double-click");
	if (diskRow >= 0) {
		const QPointF at(30, 1 + diskRow * 18 + 9);
		QMouseEvent dbl(QEvent::MouseButtonDblClick, at,
			doubleClick.fileList()->mapToGlobal(at.toPoint()),
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(doubleClick.fileList(), &dbl);
		QApplication::processEvents();
	}
	check(!doubleClick.isDesktopView() && doubleClick.directory() == base,
		"double-clicking a Desktop disk enters it");
	doubleClick.reject();

	/* An explicit Desktop alias may target the filesystem root. */
	FileChooserLocation whole;
	whole.name = "Filesystem";
	whole.path = "/";
	whole.folderAlias = true;
	StandardFileDialog root(StandardFileDialog::Mode::OpenFile, "Open",
		"com.example.test", locations + QList<FileChooserLocation>{ whole },
		whole, "/", {}, {}, 0);
	root.show();
	QApplication::processEvents();
	check(!root.isDesktopView() && root.entryNames().contains("etc"),
		"an explicit alias to / can be browsed");
	root.reject();

	StandardFileDialog shortcuts(StandardFileDialog::Mode::OpenFile, "Open",
		"com.example.test", locations, disk, base + "/Home", {},
		filters, 0);
	shortcuts.show();
	QApplication::processEvents();
	shortcuts.fileList()->setFocus();
	QKeyEvent showDesktop(QEvent::KeyPress, Qt::Key_D, Qt::ControlModifier);
	QApplication::sendEvent(shortcuts.fileList(), &showDesktop);
	QApplication::processEvents();
	check(shortcuts.isDesktopView(), "Command-D shows the Desktop");
	shortcuts.selectFile("Macintosh HD");
	shortcuts.openButton()->click();
	QApplication::processEvents();
	check(!shortcuts.isDesktopView(), "a disk opens from the Desktop");
	QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::ControlModifier);
	QApplication::sendEvent(shortcuts.fileList(), &up);
	QApplication::processEvents();
	check(shortcuts.isDesktopView(), "Command-Up returns a disk root to the Desktop");
	shortcuts.reject();

	return failures == 0 ? 0 : 1;
}
