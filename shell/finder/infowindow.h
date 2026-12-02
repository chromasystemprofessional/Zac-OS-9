#pragma once

#include <QDateTime>
#include <QRect>
#include <QThread>
#include <QTimer>
#include <QVariant>
#include <QWidget>

#include "panelkit.h"
#include "pixels.h"
#include "resources.h"

class QInputMethodEvent;

/*
 * "<name> Info": what Get Info shows for a file, folder or disk, chosen
 * with the Show pop-up as in Mac OS 8.5 and later.
 *   General Information  kind, size, where, dates, comments. Folder sizes
 *                        are added up in the background, as the Finder did.
 *   Sharing (folders)    "Share this item and its contents", and the
 *                        Owner, User/Group and Everyone privileges: the
 *                        folder's Unix owner, group and permissions, which
 *                        is what Netatalk and Samba go by. Changes are made
 *                        when the window closes, through
 *                        zacos9-sharing-helper; Copy works at once.
 * The window and the Sharing view are measured from Mac OS 9's Get Info
 * (running in Classic); General Information's rows are estimates.
 */
class InfoWindow : public QWidget {
public:
	enum View { General, Sharing };
	/* One Info window per item; brings back an open one, showing `view`
	 * (if the item has it). */
	static void open(const QString &path, pl_icon_kind kind, const QString &name, int view = General);
	/* `iconPath` is the item whose icon this window edits when `path` is
	 * virtual (an application's desktop entry); empty when there is none. */
	static void openVirtual(const QString &path, pl_icon_kind kind, const QString &name,
		const ResourceDetails &details, const QString &iconPath = QString());
	~InfoWindow() override;

protected:
	void paintEvent(QPaintEvent *) override;
	void keyPressEvent(QKeyEvent *) override;
	void mousePressEvent(QMouseEvent *) override;
	void mouseMoveEvent(QMouseEvent *) override;
	void mouseReleaseEvent(QMouseEvent *) override;
	void dragEnterEvent(QDragEnterEvent *) override;
	void dropEvent(QDropEvent *) override;
	void closeEvent(QCloseEvent *) override;
	void inputMethodEvent(QInputMethodEvent *) override;
	QVariant inputMethodQuery(Qt::InputMethodQuery) const override;

private:
	InfoWindow(const QString &path, pl_icon_kind kind, const QString &name,
		const ResourceDetails *details = nullptr, const QString &iconPath = QString());
	void setEditingComment(bool editing);
	QStringList commentLines() const;
	QPoint commentPreeditOrigin() const;
	QPoint commentCaretPos() const;
	QRect commentCursorRect() const;
	void saveComment();
	bool showView(int view);
	bool canChangeIcon() const;
	void addIconHint();
	pl_icon_kind shownKind() const;
	QImage currentIconImage() const;
	void refreshIconFolder();
	void paintHeader(pl_canvas *c);
	void paintGeneral(pl_canvas *c);
	void paintSharing(pl_canvas *c);

	PanelHost m_host{ this };
	PanelPopup m_show;
	int m_view = 0; /* 0 General Information, 1 Sharing */

	/* Sharing: as found, and as chosen. */
	void loadSharing();
	void layoutSharing();
	void privilegeChosen(int who, int choice);
	bool applyPrivileges(bool all);
	bool saveSharing();
	QString sharingNote() const;
	bool m_mine = false;     /* we own the folder, so we may change it */
	QString m_sharedAs;      /* its name on the network, if shared */
	QString m_enclosingShare;/* the shared folder it is inside */
	QString m_sharedInside;  /* a shared folder inside it */
	bool m_share = false;
	QString m_owner, m_group, m_origOwner, m_origGroup;
	int m_mode = 0, m_origMode = 0; /* rwx bits for owner, group, others */
	PanelCheckbox m_shareBox;

	/* The Trash's Get Info: Warn before emptying (Mac OS 9's, under
	 * its comments), the "trash-warn" setting. */
	bool m_isTrash = false;
	PanelCheckbox m_trashWarn;
	PanelPopup m_ownerPopup, m_groupPopup, m_privilege[3];
	PanelButton m_copy;

	/* Comments live in the file's "user.xdg.comment" extended attribute
	 * (the freedesktop convention), at most 200 characters like the Mac's. */
	QString m_comment;
	QString m_commentPreedit;
	int m_commentPreeditCursor = 0;
	bool m_editingComment = false;
	bool m_iconFocused = false;
	QPoint m_iconPressPos;
	QRect m_iconHintArea;
	bool m_caretOn = true;
	QRect m_commentBox;
	QTimer m_caretTimer;

	QString m_path, m_name;
	QString m_iconPath; /* m_path, or a virtual item's real icon file */
	pl_icon_kind m_kind;
	bool m_network = false;
	QString m_kindText, m_where, m_created, m_modified, m_size, m_original;
	QString m_available;
	ResourceDetails m_resourceDetails;
	bool m_isResourceInfo = false;
	bool m_isVolumeInfo = false;
	QThread *m_sizer = nullptr;
};

/* About This Computer: a readable, compact overview of this computer. */
class AboutWindow : public QWidget {
public:
	static void open();

protected:
	void paintEvent(QPaintEvent *) override;
	void keyPressEvent(QKeyEvent *) override;
	void mousePressEvent(QMouseEvent *) override;
	void mouseMoveEvent(QMouseEvent *) override;
	void mouseReleaseEvent(QMouseEvent *) override;

private:
	AboutWindow();
	QString m_version;
	QStringList m_lines;
	PanelHost m_host{ this };
	PanelButton m_credits;
};

/* Mac-style time stamp: "Thu, Oct 1, 2026, 9:41 AM". */
QString finderDate(const QDateTime &t);
QString finderDateIn(const QDateTime &t, const char *pattern);
/* "Zacintosh HD:home:root:" as the Mac wrote paths. */
QString macPath(const QString &dir);
/* "12K", "1.4 MB", "2.3 GB" */
QString finderSize(qint64 bytes);
