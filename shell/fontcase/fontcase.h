#pragma once

#include <QProcess>
#include <QPoint>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include "catalog.h"
#include "panelkit.h"

/*
 * Font Case: the fonts on a Mac font disc, read through its resource
 * forks (which a mounted HFS volume does not show) and offered for preview,
 * drag-out or installation into the user's Fonts folder.
 */
class FontCaseWindow : public QWidget {
public:
	FontCaseWindow();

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
	void fillSources();
	void chooseImage();
	void chooseFolder();
	void openPath(const QString &path, const QString &name = QString(), bool again = false);
	void scanImage(const QString &image, const QString &name, bool again);
	void scanFolder(const QString &path);
	void loadCatalog(const QString &manifest);
	void selectFamily(int row);
	void selectStyle(int row);
	void refreshStyles();
	void install(bool family);
	void installFiles(const QStringList &files);
	void refreshCache();
	void startDrag(bool family);
	QString statusLine() const;

	Catalog m_catalog;
	QString m_source, m_sourceName, m_cache;
	QString m_status;
	bool m_busy = false;

	PanelPopup m_sources;
	PanelList m_families, m_styles;
	PanelEdit m_sample;
	PanelButton m_installFamily, m_installStyle, m_refresh;
	PanelHost m_host{ this };
	QStringList m_sourcePaths;

	QProcess *m_scan = nullptr;
	int m_family = -1, m_style = -1, m_pressArea = 0, m_dragArea = 0;
	QPoint m_press;
	bool m_dragArmed = false;
};
