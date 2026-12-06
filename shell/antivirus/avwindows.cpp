#include "avwindows.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLocale>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextStream>
#include <QVBoxLayout>

#include "alert.h"
#include "avcore.h"
#include "platinumshell.h"
#include "process.h"
#include "tr.h"

static QString when(const QDateTime &t) {
	return QLocale::system().toString(t, QLocale::ShortFormat);
}

/* "Home ▸ Downloads" rather than /home/name/Downloads. */
static QString folderName(const QString &path) {
	const QString home = QDir::homePath();
	if (path == home) {
		return tr9("Home");
	}
	if (path.startsWith(home + "/")) {
		return tr9("Home") + " ▸ " + path.mid(home.size() + 1).replace('/', " ▸ ");
	}
	return path;
}

/* One line per file found or checked in the background, for whoever asks
 * later what happened (~/.local/state/zacos9/antivirus.log). */
static void logLine(const QString &path, const QString &result) {
	const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/zacos9";
	QDir().mkpath(dir);
	QFile f(dir + "/antivirus.log");
	if (f.open(QIODevice::Append | QIODevice::Text)) {
		QTextStream(&f) << QDateTime::currentDateTime().toString(Qt::ISODate) << '\t' << path << '\t'
			<< result << '\n';
	}
}

/* ---- the Downloads watch -------------------------------------------------------------- */

DownloadWatcher::DownloadWatcher() : m_folder(avDownloadsFolder()) {
	m_tick.setInterval(2000);
	connect(&m_tick, &QTimer::timeout, this, [this] { look(); });
	connect(&m_fs, &QFileSystemWatcher::directoryChanged, this, [this] { look(); });
}

void DownloadWatcher::start() {
	QDir().mkpath(m_folder);
	m_fs.addPath(m_folder);
	for (const QFileInfo &f : QDir(m_folder).entryInfoList(QDir::Files | QDir::Hidden)) {
		Seen s;
		s.size = f.size();
		s.mtime = f.lastModified().toMSecsSinceEpoch();
		s.done = true;
		m_seen.insert(f.fileName(), s);
	}
	m_tick.start();
}

/* A file is scanned once it stopped changing for a tick (the browser has
 * finished writing it) and has its real name. */
void DownloadWatcher::look() {
	if (!avDownloadScanOn()) {
		qApp->quit(); /* the Security panel turned it off */
		return;
	}
	QHash<QString, Seen> now;
	for (const QFileInfo &f : QDir(m_folder).entryInfoList(QDir::Files | QDir::Hidden)) {
		const QString name = f.fileName();
		Seen s = m_seen.value(name);
		const qint64 mtime = f.lastModified().toMSecsSinceEpoch();
		if (s.size != f.size() || s.mtime != mtime) {
			s.size = f.size();
			s.mtime = mtime;
			s.steady = 0;
			s.done = false; /* new, or written again */
		} else if (!s.done) {
			s.steady++;
		}
		if (!s.done && s.steady >= 1 && !avStillDownloading(name)) {
			s.done = true;
			if (!m_queue.contains(f.absoluteFilePath())) {
				m_queue << f.absoluteFilePath();
			}
		}
		now.insert(name, s);
	}
	m_seen = now;
	scanQueued();
}

void DownloadWatcher::scanQueued() {
	if (m_scan || m_queue.isEmpty() || !avDefinitionsReady()) {
		return; /* one scan at a time; none until the first definitions */
	}
	m_scanning = m_queue;
	m_queue.clear();
	m_scan = new QProcess(this);
	connect(m_scan, &QProcess::finished, this, [this] { scanned(); });
	connect(m_scan, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
		if (e == QProcess::FailedToStart) {
			scanned();
		}
	});
	/* Lower priority: a download shouldn't slow what the person is doing. */
	m_scan->start("nice", QStringList{ "-n", "10", "clamscan", "--stdout", "--no-summary", "--" } + m_scanning);
}

void DownloadWatcher::scanned() {
	QProcess *p = m_scan;
	m_scan = nullptr;
	QStringList found;
	const QString out = QString::fromUtf8(p->readAllStandardOutput());
	for (const QString &l : out.split('\n', Qt::SkipEmptyParts)) {
		const AvLine r = avParseLine(l);
		if (r.kind == AvLine::Found) {
			QString error;
			if (avQuarantine(r.path, r.virus, &error)) {
				logLine(r.path, "FOUND " + r.virus + " (quarantined)");
				found << tr9("“%1” (%2)").arg(QFileInfo(r.path).fileName(), r.virus);
			} else {
				logLine(r.path, "FOUND " + r.virus + " (" + error + ")");
				found << tr9("“%1” (%2): %3").arg(QFileInfo(r.path).fileName(), r.virus, error);
			}
		} else if (r.kind == AvLine::Clean) {
			logLine(r.path, "OK");
		}
	}
	p->deleteLater();
	if (!found.isEmpty()) {
		tell(found);
	}
	scanQueued();
}

void DownloadWatcher::tell(const QStringList &found) {
	const QString message = tr9("A virus was found in a file you downloaded, and the file was moved to the "
		"quarantine: %1. Don’t download it again unless you trust where it came from.",
		"Viruses were found in files you downloaded, and the files were moved to the quarantine: %1. "
		"Don’t download them again unless you trust where they came from.",
		static_cast<int>(found.size())).arg(found.join(tr9(", ")));
	if (!Alert::ask(message, tr9("OK"), tr9("Show Quarantine…"))) {
		auto *w = new QuarantineWindow;
		w->setAttribute(Qt::WA_DeleteOnClose);
		w->show();
	}
}

/* ---- the Scan window ------------------------------------------------------------------ */

ScanWindow::ScanWindow(const QString &folder) : m_folder(folder) {
	setWindowTitle(tr9("Virus Scan"));
	auto *layout = new QVBoxLayout(this);
	auto *row = new QHBoxLayout;
	row->addWidget(new QLabel(tr9("Folder to scan:")));
	m_where = new QLabel;
	m_where->setMinimumWidth(280);
	row->addWidget(m_where, 1);
	m_choose = new QPushButton(tr9("Choose…"));
	row->addWidget(m_choose);
	layout->addLayout(row);
	m_bar = new QProgressBar;
	m_bar->setTextVisible(false);
	layout->addWidget(m_bar);
	m_status = new QLabel;
	m_status->setWordWrap(true);
	layout->addWidget(m_status);
	layout->addWidget(new QLabel(tr9("Found:")));
	m_found = new QTreeWidget;
	m_found->setHeaderLabels({ tr9("File"), tr9("Virus"), tr9("Action Taken") });
	m_found->setRootIsDecorated(false);
	m_found->setMinimumHeight(110);
	m_found->header()->setStretchLastSection(true);
	m_found->setColumnWidth(0, 260);
	m_found->setColumnWidth(1, 160);
	layout->addWidget(m_found, 1);
	auto *buttons = new QHBoxLayout;
	/* Clear of the grow box in the window's corner. */
	buttons->setContentsMargins(0, 0, 14, 0);
	/* And clear of the window's bottom edge, which covered the bottom of
	 * the buttons. */
	layout->setContentsMargins(10, 10, 10, 18);
	auto *quarantine = new QPushButton(tr9("Show Quarantine…"));
	buttons->addWidget(quarantine);
	buttons->addStretch(1);
	auto *close = new QPushButton(tr9("Close"));
	buttons->addWidget(close);
	m_start = new QPushButton(tr9("Scan"));
	m_start->setDefault(true);
	buttons->addWidget(m_start);
	layout->addLayout(buttons);
	connect(m_choose, &QPushButton::clicked, this, [this] {
		const QString dir = QFileDialog::getExistingDirectory(this, tr9("Choose a folder to scan"), m_folder);
		if (!dir.isEmpty()) {
			m_folder = dir;
			showFolder();
		}
	});
	connect(quarantine, &QPushButton::clicked, this, [] {
		auto *w = new QuarantineWindow;
		w->setAttribute(Qt::WA_DeleteOnClose);
		w->show();
	});
	connect(close, &QPushButton::clicked, this, &QWidget::close);
	connect(m_start, &QPushButton::clicked, this, [this] { m_scan ? stop() : start(); });
	resize(560, 360);
	showFolder();
	if (!avInstalled()) {
		m_status->setText(tr9("ClamAV isn’t installed. Turn on the virus check in the Security control panel first."));
		m_start->setEnabled(false);
	} else if (!avDefinitionsReady()) {
		m_status->setText(tr9("The virus definitions are still being downloaded. Try again in a few minutes."));
		m_start->setEnabled(false);
	} else {
		m_status->setText(tr9("Definitions of %1. Scanning a large folder takes a while.").arg(when(avDefinitionsDate())));
	}
}

void ScanWindow::showFolder() {
	const QString shown = folderName(m_folder);
	m_where->setText(fontMetrics().elidedText(shown, Qt::ElideMiddle, m_where->width() > 50 ? m_where->width() : 280));
	m_where->setToolTip(m_folder);
}

void ScanWindow::start() {
	m_found->clear();
	m_total = m_done = m_hits = 0;
	m_stopped = false;
	m_bar->setRange(0, 0); /* a sweep until the files are counted */
	m_status->setText(tr9("Counting files…"));
	m_start->setText(tr9("Stop"));
	m_choose->setEnabled(false);
	/* The quarantine is never scanned: what is in it is known already. */
	const QString quarantine = avQuarantineFolder();
	m_count = new QProcess(this);
	connect(m_count, &QProcess::finished, this, [this] {
		if (!m_count) {
			return;
		}
		m_total = QString::fromUtf8(m_count->readAllStandardOutput()).count('\n');
		m_count->deleteLater();
		m_count = nullptr;
		m_bar->setRange(0, std::max(1, m_total));
		m_bar->setValue(m_done);
	});
	m_count->start("find", { m_folder, "-path", quarantine, "-prune", "-o", "-type", "f", "-print" });
	m_scan = new QProcess(this);
	connect(m_scan, &QProcess::readyReadStandardOutput, this, [this] {
		while (m_scan && m_scan->canReadLine()) {
			line(QString::fromUtf8(m_scan->readLine()).trimmed());
		}
	});
	connect(m_scan, &QProcess::finished, this, [this] { finished(); });
	m_scan->start("nice", { "-n", "10", "clamscan", "--recursive", "--stdout", "--no-summary",
		"--exclude-dir=^" + QRegularExpression::escape(quarantine), "--", m_folder });
}

void ScanWindow::line(const QString &l) {
	const AvLine r = avParseLine(l);
	if (r.path.isEmpty()) {
		return;
	}
	m_done++;
	if (m_total > 0) {
		m_bar->setValue(std::min(m_done, m_total));
	}
	const QString name = QFileInfo(r.path).fileName();
	m_status->setText(tr9("Scanning “%1”…").arg(name));
	if (r.kind == AvLine::Found) {
		m_hits++;
		QString error;
		const bool moved = avQuarantine(r.path, r.virus, &error);
		auto *item = new QTreeWidgetItem({ name, r.virus, moved ? tr9("Moved to the quarantine") : error });
		item->setToolTip(0, r.path);
		m_found->addTopLevelItem(item);
	}
}

void ScanWindow::finished() {
	if (m_scan) {
		while (m_scan->canReadLine()) {
			line(QString::fromUtf8(m_scan->readLine()).trimmed());
		}
		m_scan->deleteLater();
		m_scan = nullptr;
	}
	if (m_count) {
		m_count->kill();
	}
	m_bar->setRange(0, 1);
	m_bar->setValue(m_stopped ? 0 : 1);
	m_start->setText(tr9("Scan"));
	m_choose->setEnabled(true);
	const QString checked = tr9("%1 file was checked.", "%1 files were checked.", m_done).arg(m_done);
	if (m_stopped) {
		m_status->setText(tr9("Stopped. %1").arg(checked));
	} else if (m_hits == 0) {
		m_status->setText(tr9("No viruses were found. %1").arg(checked));
	} else {
		m_status->setText(tr9("%1 virus was found and moved to the quarantine. %2",
			"%1 viruses were found and moved to the quarantine. %2", m_hits).arg(m_hits).arg(checked));
	}
}

void ScanWindow::stop() {
	m_stopped = true;
	if (m_scan) {
		m_scan->terminate();
	}
}

void ScanWindow::closeEvent(QCloseEvent *e) {
	stop();
	if (m_scan) {
		waitForProcess(m_scan, 2000); /* not waitForFinished(): process.h */
	}
	e->accept();
}

/* ---- the Quarantine window ------------------------------------------------------------ */

QuarantineWindow::QuarantineWindow() {
	setWindowTitle(tr9("Quarantine"));
	auto *layout = new QVBoxLayout(this);
	auto *note = new QLabel(tr9("Files the virus check moved aside. They can't be opened here; "
		"put one back only if you are sure it is safe."));
	note->setWordWrap(true);
	layout->addWidget(note);
	m_list = new QTreeWidget;
	m_list->setHeaderLabels({ tr9("Name"), tr9("Virus"), tr9("Quarantined"), tr9("Was in") });
	m_list->setRootIsDecorated(false);
	m_list->setColumnWidth(0, 200);
	m_list->setColumnWidth(1, 150);
	m_list->setColumnWidth(2, 120);
	layout->addWidget(m_list, 1);
	auto *buttons = new QHBoxLayout;
	/* Clear of the grow box in the window's corner. */
	buttons->setContentsMargins(0, 0, 14, 0);
	/* And clear of the window's bottom edge, which covered the bottom of
	 * the buttons. */
	layout->setContentsMargins(10, 10, 10, 18);
	m_restore = new QPushButton(tr9("Put Back…"));
	m_delete = new QPushButton(tr9("Delete…"));
	buttons->addWidget(m_restore);
	buttons->addWidget(m_delete);
	buttons->addStretch(1);
	auto *close = new QPushButton(tr9("Close"));
	close->setDefault(true);
	buttons->addWidget(close);
	layout->addLayout(buttons);
	connect(m_restore, &QPushButton::clicked, this, [this] { restore(); });
	connect(m_delete, &QPushButton::clicked, this, [this] { remove(); });
	connect(close, &QPushButton::clicked, this, &QWidget::close);
	connect(m_list, &QTreeWidget::itemSelectionChanged, this, [this] {
		const bool one = !m_list->selectedItems().isEmpty();
		m_restore->setEnabled(one);
		m_delete->setEnabled(one);
	});
	resize(640, 300);
	reload();
}

bool QuarantineWindow::event(QEvent *e) {
	/* A scan or the Downloads watch may have added to it meanwhile. */
	if (e->type() == QEvent::WindowActivate) {
		reload();
	}
	return QWidget::event(e);
}

void QuarantineWindow::reload() {
	m_list->clear();
	for (const AvQuarantined &q : avQuarantined()) {
		const QFileInfo was(q.original);
		auto *item = new QTreeWidgetItem({ was.fileName(), q.virus, when(q.when), folderName(was.absolutePath()) });
		item->setToolTip(3, was.absolutePath());
		item->setData(0, Qt::UserRole, q.id);
		item->setData(1, Qt::UserRole, q.virus);
		m_list->addTopLevelItem(item);
	}
	if (m_list->topLevelItemCount() == 0) {
		auto *item = new QTreeWidgetItem({ tr9("Nothing is in the quarantine.") });
		item->setFlags(Qt::NoItemFlags);
		m_list->addTopLevelItem(item);
	}
	m_restore->setEnabled(false);
	m_delete->setEnabled(false);
}

void QuarantineWindow::restore() {
	const QList<QTreeWidgetItem *> chosen = m_list->selectedItems();
	if (chosen.isEmpty()) {
		return;
	}
	QTreeWidgetItem *item = chosen.first();
	if (!Alert::ask(tr9("ClamAV found a virus (%1) in “%2”. Putting it back lets it be opened again, "
			"which can harm this computer. Put it back anyway?")
			.arg(item->data(1, Qt::UserRole).toString(), item->text(0)), tr9("Put Back"), tr9("Cancel"))) {
		return;
	}
	QString to, error;
	if (!avRestore(item->data(0, Qt::UserRole).toString(), &to, &error)) {
		Alert::ask(error, tr9("OK"), QString());
	}
	reload();
}

void QuarantineWindow::remove() {
	const QList<QTreeWidgetItem *> chosen = m_list->selectedItems();
	if (chosen.isEmpty()) {
		return;
	}
	QTreeWidgetItem *item = chosen.first();
	if (!Alert::ask(tr9("Delete “%1” for good? This can’t be undone.").arg(item->text(0)),
			tr9("Delete"), tr9("Cancel"))) {
		return;
	}
	if (!avDelete(item->data(0, Qt::UserRole).toString())) {
		Alert::ask(tr9("“%1” couldn’t be deleted.").arg(item->text(0)), tr9("OK"), QString());
	}
	reload();
}
