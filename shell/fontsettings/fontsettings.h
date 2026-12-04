#pragma once

#include <QLabel>
#include <QTabWidget>
#include <QTreeWidget>
#include <QWidget>

#include "fontchoice.h"

/* The Font Manager control panel: the installed fonts, regular and
 * monospaced on two tabs, as package > family > style with checkboxes. */
class FontSettingsWindow : public QWidget {
public:
	FontSettingsWindow();

protected:
	void closeEvent(QCloseEvent *e) override;

private:
	QList<FontFace> m_faces;
	FontChoice m_choice;
	QSet<QString> m_new; /* not seen before this window */
	QTabWidget *m_tabs;
	QTreeWidget *m_lists[2];
	QLabel *m_preview, *m_status;
	bool m_filling = false;
	QHash<QString, int> m_loaded; /* files added for the preview */

	void fill(QTreeWidget *list, bool mono);
	void changed(QTreeWidgetItem *item);
	void previewFor(QTreeWidgetItem *item);
	void save();
	void showCounts();
};
