#pragma once

#include <QDialog>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include "filechooserportal.h"

class QCheckBox;
class QLineEdit;
class QPushButton;

/*
 * Mac OS 9's Standard File Open and Save dialog: one movable window with a
 * location pop-up, a one-column file list, a Preview pane (Open), Desktop
 * and Eject, and Cancel/Open or Cancel/Save. The backend supplies the
 * Macintosh view's locations; this class only presents and navigates them.
 */
class StandardFileDialog : public QDialog {
public:
	enum class Mode {
		OpenFile,      /* one file */
		OpenFiles,     /* one or more files */
		OpenDirectory, /* a folder */
		SaveFile,      /* a name in the current folder */
		SaveFolder,    /* only the folder (portal SaveFiles) */
	};

	struct Filter {
		QString label;
		QStringList patterns; /* glob patterns, e.g. *.txt */
	};

	/* One row: a folder or file in the current folder, or a disk, alias
	 * or file on the Desktop. */
	struct Entry {
		QString name;
		QString virtualPath;
		QString realPath;
		bool dir = false;
		bool file = false;
		bool alias = false;
		bool location = false; /* a Desktop row: disk, alias or document */
		bool enabled = true;
		FileChooserLocation place;
	};

	StandardFileDialog(Mode mode, const QString &title, const QString &appId,
		const QList<FileChooserLocation> &locations,
		const FileChooserLocation &start, const QString &startFolder,
		const QString &suggestedName, const QList<Filter> &filters,
		int currentFilter, QWidget *parent = nullptr);
	~StandardFileDialog() override;

	/* The real paths chosen, as the portal returns them. */
	QStringList selectedFiles() const;

	/* Navigation and selection for tests and the portal's warm start. */
	bool isDesktopView() const;
	QString directory() const; /* real folder shown, or the desktop's label */
	QString currentFolder() const; /* the chooser's own (virtual) path */
	bool setDirectory(const QString &path);
	void selectFile(const QString &name);
	QStringList entryNames() const;
	QString errorMessage() const { return m_error; }
	void setShowPreview(bool shown);
	bool showPreview() const;
	void goDesktop();
	bool goUp();
	bool goRoot();

	QLineEdit *fileNameEdit() const { return m_name; }
	QPushButton *openButton() const { return m_open; }
	QPushButton *cancelButton() const { return m_cancel; }
	QPushButton *desktopButton() const { return m_desktopButton; }
	QPushButton *ejectButton() const { return m_eject; }
	QPushButton *newFolderButton() const { return m_newFolder; }
	QCheckBox *showPreviewBox() const { return m_previewBox; }
	QWidget *fileList() const { return m_list; }

public slots:
	void accept() override;
	void reject() override;

protected:
	void paintEvent(QPaintEvent *) override;
	void resizeEvent(QResizeEvent *) override;
	void keyPressEvent(QKeyEvent *) override;
	void mousePressEvent(QMouseEvent *) override;
	void dragEnterEvent(QDragEnterEvent *) override;
	void dropEvent(QDropEvent *) override;
	bool eventFilter(QObject *, QEvent *) override;

private:
	void buildEntries();
	void rebuildList();
	void relayout();
	void updateLocationButton();
	void updateButtons();
	void updatePreview();
	void updateStatus();
	void refresh();
	void enterEntry(int index);
	void activateEntry(int index);
	void chooseEntry(int index);
	void openSelection();
	void setDesktop(bool desktop);
	void setLocation(const FileChooserLocation &location);
	bool enterLocation(const FileChooserLocation &location);
	bool navigateTo(const QString &folder);
	void showLocationMenu();
	void showFormatMenu();
	void newFolder();
	void showError(const QString &message);
	QString currentFolderReal() const;
	QString saveFolderReal() const;
	bool folderWritable(const QString &real) const;
	bool folderReadable(const QString &real) const;
	bool folderSelectable(const QString &real) const;
	bool pathWithin(const QString &path, bool browsing) const;
	QString folderName() const;
	QString diskName() const;
	bool saveOpensSelectedFolder() const;
	int selectedIndex() const;
	void rememberFolder();
	void cycleLocation(int direction);
	void ejectSelection();
	void refreshEjectable();

	Mode m_mode;
	QString m_appId;
	QList<FileChooserLocation> m_locations;
	FileChooserLocation m_location;
	QString m_root;
	QStringList m_realRoots;
	QString m_folder;
	bool m_desktop = true;
	bool m_showPreview = true;
	QString m_error;
	QStringList m_selected;
	QList<Entry> m_entries;
	QStringList m_patterns;
	QSet<QString> m_ejectable;
	QList<Filter> m_filters;
	int m_filter = 0;

	QWidget *m_list = nullptr;
	QWidget *m_preview = nullptr;
	QWidget *m_locationButton = nullptr;
	QLineEdit *m_name = nullptr;
	QCheckBox *m_previewBox = nullptr;
	QPushButton *m_open = nullptr;
	QPushButton *m_cancel = nullptr;
	QPushButton *m_desktopButton = nullptr;
	QPushButton *m_eject = nullptr;
	QPushButton *m_newFolder = nullptr;
	QWidget *m_formatButton = nullptr;
};
