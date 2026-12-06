#pragma once

/*
 * zacos9-antivirus's parts that do something over time: the watch on the
 * Downloads folder, the Scan window and the Quarantine window. Ordinary Qt
 * widgets, drawn in Platinum by the zacos9 style.
 */

#include <QFileSystemWatcher>
#include <QHash>
#include <QLabel>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QWidget>

/* Scans what arrives in Downloads once it is whole, and quarantines what
 * ClamAV finds. Quits when the Security panel turns the check off. */
class DownloadWatcher : public QObject {
public:
	DownloadWatcher();
	/* Files there now count as seen; only new or changed ones are scanned. */
	void start();

private:
	struct Seen {
		qint64 size = -1;
		qint64 mtime = 0;
		int steady = 0;   /* ticks unchanged */
		bool done = false;
	};
	QString m_folder;
	QFileSystemWatcher m_fs;
	QTimer m_tick;
	QHash<QString, Seen> m_seen;
	QStringList m_queue;
	QProcess *m_scan = nullptr;
	QStringList m_scanning;
	void look();
	void scanQueued();
	void scanned();
	void tell(const QStringList &found);
};

/* A folder (the home folder unless another is chosen) scanned through. */
class ScanWindow : public QWidget {
public:
	explicit ScanWindow(const QString &folder);

protected:
	void closeEvent(QCloseEvent *e) override;

private:
	QString m_folder;
	QLabel *m_where, *m_status;
	QProgressBar *m_bar;
	QTreeWidget *m_found;
	QPushButton *m_choose, *m_start;
	QProcess *m_count = nullptr, *m_scan = nullptr;
	int m_total = 0, m_done = 0, m_hits = 0;
	bool m_stopped = false;
	void start();
	void stop();
	void line(const QString &l);
	void finished();
	void showFolder();
};

/* What the check moved aside: put back or deleted for good. */
class QuarantineWindow : public QWidget {
public:
	QuarantineWindow();

protected:
	bool event(QEvent *e) override;

private:
	QTreeWidget *m_list;
	QPushButton *m_restore, *m_delete;
	void reload();
	void restore();
	void remove();
};
