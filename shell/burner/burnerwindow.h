#pragma once

#include <QTimer>
#include <QWidget>
#include <vector>

#include "burn.h"
#include "panelkit.h"

/*
 * Disc Burner: choose a disk image, choose a blank CD/DVD or a USB disk,
 * and write it. The image is burned with xorriso or cdrdao as the user;
 * a USB image goes through the disk helper and pkexec. A request from the
 * Finder arrives as --image and --device.
 */
class BurnerWindow : public QWidget {
public:
	explicit BurnerWindow(QString image = QString(), QString device = QString());
	~BurnerWindow() override;

protected:
	void paintEvent(QPaintEvent *) override;
	void mousePressEvent(QMouseEvent *) override;
	void mouseMoveEvent(QMouseEvent *) override;
	void mouseReleaseEvent(QMouseEvent *) override;
	void wheelEvent(QWheelEvent *) override;
	void keyPressEvent(QKeyEvent *) override;
	void closeEvent(QCloseEvent *) override;
	void dragEnterEvent(QDragEnterEvent *) override;
	void dropEvent(QDropEvent *) override;

private:
	void fillDestinations();
	void chooseImage();
	void chooseImageWithPortal();
	void chooseImageFallback();
	void setImage(const QString &path);
	void updateStatus();
	void updateButtons();
	void startBurn();
	void cancelBurn();
	void finished(bool ok, const QString &error);
	void stopInhibit();
	int selectedDestination() const;
	QString destinationText(const BurnDestination &destination) const;
	QString imageProblem() const;
	bool destinationAccepts(const BurnDestination &destination) const;

	QString m_image, m_requestedDevice, m_status;
	std::vector<BurnDestination> m_data;
	PanelEdit m_imageField;
	PanelButton m_choose, m_refresh, m_burn, m_cancel;
	PanelCheckbox m_verify, m_eject;
	PanelList m_destinations;
	PanelHost m_host{ this };
	BurnJob *m_job = nullptr;
	QProcess *m_inhibit = nullptr;
	QTimer m_sweepTimer;
	double m_progress = 0, m_sweep = 0;
	bool m_busy = false, m_picking = false, m_indeterminate = false;
};
