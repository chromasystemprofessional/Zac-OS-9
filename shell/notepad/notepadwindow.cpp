#include "notepadwindow.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include "tr.h"

namespace {

constexpr int PAGE_COUNT = 8;

QString settingsPath() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
		"/zacos9/notepad.ini";
}

} // namespace

NotepadWindow::NotepadWindow(int page) {
	setAttribute(Qt::WA_DeleteOnClose);
	m_edit = new QPlainTextEdit(this);
	m_edit->setFrameShape(QFrame::NoFrame);
	setCentralWidget(m_edit);
	m_saveTimer = new QTimer(this);
	m_saveTimer->setSingleShot(true);
	m_saveTimer->setInterval(250);
	connect(m_saveTimer, &QTimer::timeout, this, [this] { savePage(); });
	resize(420, 520);

	QMenu *file = menuBar()->addMenu(tr9("File"));
	file->addAction(tr9("Close"), QKeySequence::Close, this, &QWidget::close);
	file->addSeparator();
	file->addAction(tr9("Quit"), QKeySequence::Quit, qApp, &QApplication::quit)
		->setMenuRole(QAction::NoRole);
	QMenu *edit = menuBar()->addMenu(tr9("Edit"));
	edit->addAction(tr9("Undo"), QKeySequence::Undo, m_edit, &QPlainTextEdit::undo);
	edit->addAction(tr9("Cut"), QKeySequence::Cut, m_edit, &QPlainTextEdit::cut);
	edit->addAction(tr9("Copy"), QKeySequence::Copy, m_edit, &QPlainTextEdit::copy);
	edit->addAction(tr9("Paste"), QKeySequence::Paste, m_edit, &QPlainTextEdit::paste);
	edit->addAction(tr9("Select All"), QKeySequence::SelectAll, m_edit, &QPlainTextEdit::selectAll);

	QMenu *pageMenu = menuBar()->addMenu(tr9("Page"));
	pageMenu->addAction(tr9("Previous Page"), QKeySequence(Qt::CTRL | Qt::Key_Up), this, [this] {
		showPage(m_page - 1);
	});
	pageMenu->addAction(tr9("Next Page"), QKeySequence(Qt::CTRL | Qt::Key_Down), this, [this] {
		showPage(m_page + 1);
	});

	connect(m_edit, &QPlainTextEdit::textChanged, this, [this] {
		if (!m_loading) {
			m_saveTimer->start();
		}
	});
	showPage(page);
}

QString NotepadWindow::pageText(int page) const {
	if (page < 0 || page >= PAGE_COUNT) {
		return {};
	}
	QSettings s(settingsPath(), QSettings::IniFormat);
	return s.value(QString("page/%1").arg(page)).toString();
}

void NotepadWindow::setPageText(int page, const QString &text) {
	if (page < 0 || page >= PAGE_COUNT) {
		return;
	}
	QSettings s(settingsPath(), QSettings::IniFormat);
	s.setValue(QString("page/%1").arg(page), text);
	s.sync();
	if (s.status() != QSettings::NoError) {
		qWarning("Notepad: could not save page %d", page + 1);
	}
}

void NotepadWindow::savePage() {
	setPageText(m_page, m_edit->toPlainText());
}

void NotepadWindow::showPage(int page) {
	if (page < 0 || page >= PAGE_COUNT || (page == m_page && !windowTitle().isEmpty())) {
		return;
	}
	if (!windowTitle().isEmpty()) {
		m_saveTimer->stop();
		savePage();
	}
	m_page = page;
	m_loading = true;
	m_edit->setPlainText(pageText(page));
	m_loading = false;
	updateTitle();
}

void NotepadWindow::updateTitle() {
	setWindowTitle(tr9("Notepad - Page %1 of %2").arg(m_page + 1).arg(PAGE_COUNT));
}

void NotepadWindow::closeEvent(QCloseEvent *event) {
	m_saveTimer->stop();
	savePage();
	event->accept();
}
