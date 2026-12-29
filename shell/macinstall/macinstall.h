#pragma once

#include <memory>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include "panelkit.h"

class QTemporaryDir;

/*
 * Mac Classic App Installer: runs a 68K classic Mac installer on a
 * temporary Macintosh HD volume containing the installer and an empty
 * Applications folder. When the installer quits, the 68K applications it
 * put in Applications are moved to ~/Classic/Applications and registered
 * as launchers in Applications > Mac Classic Apps.
 *
 * A PowerPC-only classic installer is offered to Old Dog instead.
 */
class MacInstallWindow : public QWidget {
public:
	explicit MacInstallWindow(const QString &file = QString());
	~MacInstallWindow() override;

protected:
	void paintEvent(QPaintEvent *) override;
	void mousePressEvent(QMouseEvent *) override;
	void mouseMoveEvent(QMouseEvent *) override;
	void mouseReleaseEvent(QMouseEvent *) override;
	void keyPressEvent(QKeyEvent *) override;
	void dragEnterEvent(QDragEnterEvent *) override;
	void dragLeaveEvent(QDragLeaveEvent *) override;
	void dropEvent(QDropEvent *) override;
	void closeEvent(QCloseEvent *) override;

private:
	enum class State { Empty, Ready, Installing, Done };

	State m_state = State::Empty;
	QString m_file;
	QString m_message;
	QString m_staging;
	QString m_installerName;
	QString m_procErr;
	QStringList m_added;
	std::unique_ptr<QTemporaryDir> m_sourceTemp;
	bool m_dropHover = false;
	bool m_oldDogOnly = false;

	PanelButton m_choose, m_install, m_oldDog, m_another, m_done;
	PanelHost m_host{ this };
	QProcess *m_proc = nullptr;
	QTimer m_sweep;
	double m_sweepPos = 0;

	void setFile(const QString &path);
	void setState(State state);
	void choose();
	void install();
	void finished(int code, QProcess::ExitStatus status);
	void openInOldDog();
	void cancelStaging();
};
