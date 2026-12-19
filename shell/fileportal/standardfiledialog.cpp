#include "standardfiledialog.h"

#include "localvolumes.h"
#include "netvolumes.h"
#include "pixels.h"
#include "menudraw.h"
#include "settings.h"
#include "theme.h"
#include "widgets.h"
#include "fileassoc.h"
#include "items.h"
#include "pictimage.h"
#include "tr.h"

#include <QApplication>
#include <QCheckBox>
#include <QKeySequence>
#include <QSet>
#include <QSignalBlocker>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMimeDatabase>
#include <QMimeData>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QStandardPaths>
#include <QRegularExpression>
#include <QShortcut>
#include <QStyle>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace {

constexpr int ROW_H = 18;
constexpr int RIGHT_W = 96;
constexpr int MARGIN = 10;
constexpr int PREVIEW_W = 150;

bool isSaveMode(StandardFileDialog::Mode mode) {
	return mode == StandardFileDialog::Mode::SaveFile ||
		mode == StandardFileDialog::Mode::SaveFolder;
}

bool isOpenDirectory(StandardFileDialog::Mode mode) {
	return mode == StandardFileDialog::Mode::OpenDirectory;
}

bool isMultiple(StandardFileDialog::Mode mode) {
	return mode == StandardFileDialog::Mode::OpenFiles;
}

bool wantsPreview(StandardFileDialog::Mode mode) {
	return mode == StandardFileDialog::Mode::OpenFile ||
		mode == StandardFileDialog::Mode::OpenFiles;
}

bool matchesPatterns(const QString &name, const QStringList &patterns) {
	if (patterns.isEmpty()) {
		return true;
	}
	for (const QString &pattern : patterns) {
		QRegularExpression expression(
			QRegularExpression::wildcardToRegularExpression(pattern),
			QRegularExpression::CaseInsensitiveOption);
		if (expression.match(name).hasMatch()) {
			return true;
		}
	}
	return false;
}

/* The standard file dialog's geometry, in 1x pixels. One place so painting
 * and the child widgets agree. */
struct Layout {
	int width = 560;
	int height = 240;
	QRect preview;
	QRect location;
	QRect list;
	QRect showPreview;
	QRect nameLabel;
	QRect name;
	QRect formatLabel;
	QRect format;
	QRect newFolder;
	QRect eject;
	QRect desktop;
	QRect divider;
	QRect cancel;
	QRect open;
	QRect disk;
	QRect error;
};

Layout layoutFor(StandardFileDialog::Mode mode, bool preview, int width, int height) {
	Layout l;
	l.width = width;
	l.height = height;
	const int rightX = width - MARGIN - RIGHT_W;
	const bool save = isSaveMode(mode);
	const bool filename = mode == StandardFileDialog::Mode::SaveFile;
	const int left = (wantsPreview(mode) && preview) ? MARGIN + PREVIEW_W + 12 : MARGIN;
	const int centerW = rightX - left - MARGIN;
	if (wantsPreview(mode) && preview) {
		l.preview = QRect(MARGIN, 8, PREVIEW_W, height - 16);
	}
	l.location = QRect(left, 8, centerW, 20);
	const int listBottom = filename ? height - 86 : save ? height - 40 : height - 34;
	l.list = QRect(left, 34, centerW, listBottom - 34);
	if (wantsPreview(mode)) {
		l.showPreview = QRect(left + (centerW - 120) / 2, height - 25, 120, 16);
	}
	if (filename) {
		l.nameLabel = QRect(left, height - 78, centerW, 16);
		l.name = QRect(left, height - 66, centerW, 20);
		l.formatLabel = QRect(left + 100, height - 39, 56, 16);
		l.format = QRect(left + 158, height - 45, centerW - 158, 20);
	}
	if (save) {
		l.newFolder = QRect(MARGIN, filename ? height - 45 : height - 30, 90, 20);
	}
	l.eject = QRect(rightX, height - 124, RIGHT_W, 20);
	l.desktop = QRect(rightX, height - 98, RIGHT_W, 20);
	l.divider = QRect(rightX, height - 72, RIGHT_W, 2);
	l.cancel = QRect(rightX, height - 62, RIGHT_W, 20);
	l.open = QRect(rightX, height - 36, RIGHT_W, 26);
	l.disk = QRect(rightX, 10, RIGHT_W, 18);
	l.error = QRect(MARGIN, height - 9, width - 2 * MARGIN, 10);
	return l;
}

/* A flat Platinum pull-down menu, for the location and format pop-ups.
 * It is a Qt pop-up window so a click outside closes it, but it is drawn
 * with lib/menudraw, not Qt's Fusion menus. */
class PlatinumMenu : public QWidget {
public:
	struct Item {
		QString label;
		bool enabled = true;
		bool checked = false;
		bool separator = false;
		int id = -1;
	};

	PlatinumMenu(QList<Item> items, QWidget *parent)
		: QWidget(parent, Qt::Popup | Qt::FramelessWindowHint), m_items(std::move(items)) {
		setAttribute(Qt::WA_DeleteOnClose);
		setAttribute(Qt::WA_TranslucentBackground);
		setFocusPolicy(Qt::StrongFocus);
		build();
	}

	std::function<void(int)> triggered;

protected:
	void paintEvent(QPaintEvent *) override {
		Pixels page(m_rows.empty() ? 1 : m_width + 1,
			m_rows.empty() ? 1 : m_height + 1);
		page.c.raw = true;
		if (!m_rows.empty()) {
			menu_paint(&page.c, m_rows.data(), int(m_rows.size()), m_width, m_height,
				m_selected, pl_accent_current());
		}
		QPainter painter(this);
		page.blit(painter);
	}

	void mouseMoveEvent(QMouseEvent *event) override {
		const int item = itemAt(event->pos());
		if (item != m_selected) {
			m_selected = item;
			update();
		}
	}

	void mousePressEvent(QMouseEvent *event) override {
		if (event->button() != Qt::LeftButton) {
			close();
			return;
		}
		const int item = itemAt(event->pos());
		if (item >= 0) {
			activate(item);
		} else {
			close();
		}
	}

	void keyPressEvent(QKeyEvent *event) override {
		switch (event->key()) {
		case Qt::Key_Escape:
			close();
			return;
		case Qt::Key_Up:
			moveSelection(-1);
			return;
		case Qt::Key_Down:
			moveSelection(1);
			return;
		case Qt::Key_Return:
		case Qt::Key_Enter:
			if (m_selected >= 0) {
				activate(m_selected);
			}
			return;
		default:
			break;
		}
		QWidget::keyPressEvent(event);
	}

	void showEvent(QShowEvent *event) override {
		QWidget::showEvent(event);
		setFocus();
	}

private:
	void build() {
		m_texts.clear();
		m_rows.clear();
		m_width = 1;
		m_height = 1;
		QList<menu_item> rows;
		for (const Item &item : m_items) {
			m_texts.emplace_back(item.label, 100000, PL_FONT_SYSTEM);
		}
		for (int i = 0; i < m_items.size(); ++i) {
			menu_item row{};
			if (m_items[i].separator) {
				row.label = nullptr;
			} else {
				row.label = m_texts[size_t(i)].t;
				row.enabled = m_items[i].enabled;
				row.checked = m_items[i].checked;
			}
			rows << row;
		}
		menu_measure(rows.constData(), rows.size(), &m_width, &m_height);
		for (const menu_item &row : rows) {
			m_rows.push_back(row);
		}
		resize(m_width + MENU_SHADOW, m_height + MENU_SHADOW);
	}

	int itemAt(QPoint point) const {
		if (point.x() < 0 || point.x() >= m_width ||
				point.y() < 0 || point.y() >= m_height) {
			return -1;
		}
		const int item = menu_item_at(m_rows.data(), int(m_rows.size()), m_height, point.y());
		return item >= 0 && item < m_items.size() && !m_items[item].separator &&
			m_items[item].enabled ? item : -1;
	}

	void moveSelection(int direction) {
		if (m_items.isEmpty()) {
			return;
		}
		int item = m_selected;
		for (int tries = 0; tries < m_items.size(); ++tries) {
			item += direction;
			if (item < 0) {
				item = int(m_items.size()) - 1;
			} else if (item >= m_items.size()) {
				item = 0;
			}
			if (!m_items[item].separator && m_items[item].enabled) {
				m_selected = item;
				update();
				return;
			}
		}
	}

	void activate(int item) {
		if (item < 0 || item >= m_items.size() || !m_items[item].enabled) {
			return;
		}
		const int id = m_items[item].id;
		close();
		if (triggered) {
			triggered(id);
		}
	}

	QList<Item> m_items;
	std::vector<Text> m_texts;
	std::vector<menu_item> m_rows;
	int m_width = 1;
	int m_height = 1;
	int m_selected = -1;
};

class PopupButton : public QWidget {
public:
	explicit PopupButton(QWidget *parent) : QWidget(parent) {
		setCursor(Qt::PointingHandCursor);
		setFocusPolicy(Qt::NoFocus);
	}

	void setLabel(const QString &label, pl_icon_kind icon) {
		m_label = label;
		m_icon = icon;
		update();
	}

	std::function<void()> clicked;

protected:
	void paintEvent(QPaintEvent *) override {
		Pixels page(width(), height());
		page.c.raw = true;
		pl_fill(&page.c, 0, 0, width() - 1, height() - 1, GRAY(0xD));
		pl_popup_button_paint(&page.c, 0, 0, width(), height(), nullptr, true);
		pl_icon_paint(&page.c, 4, (height() - PL_ICON_SMALL) / 2, m_icon,
			PL_ICON_SMALL, false);
		const int textX = 4 + PL_ICON_SMALL + 4;
		Text label(m_label, width() - textX - PL_POPUP_ARROWS_W - 3, PL_FONT_SYSTEM);
		pl_text(&page.c, label.t, textX, PL_POPUP_BASELINE(height()), C_BLACK);
		QPainter painter(this);
		page.blit(painter);
	}

	void mousePressEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton && rect().contains(event->pos())) {
			m_pressed = true;
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent *event) override {
		if (event->button() != Qt::LeftButton || !m_pressed) {
			return;
		}
		m_pressed = false;
		update();
		if (rect().contains(event->pos()) && clicked) {
			clicked();
		}
	}

private:
	QString m_label;
	pl_icon_kind m_icon = PL_ICON_FOLDER;
	bool m_pressed = false;
};

/* The Preview pane: a picture scaled to fit, or the first lines of a text
 * file, as QuickTime's preview did on the Mac. */
class PreviewPane : public QWidget {
public:
	explicit PreviewPane(QWidget *parent) : QWidget(parent) {
		setAttribute(Qt::WA_OpaquePaintEvent);
	}

	void setEntry(const StandardFileDialog::Entry *entry) {
		if (!entry) {
			m_name.clear();
			m_image = QImage();
			m_lines.clear();
			m_icon = PL_ICON_DOCUMENT;
			update();
			return;
		}
		m_name = entry->name;
		m_image = QImage();
		m_lines.clear();
		m_icon = entry->dir ? PL_ICON_FOLDER : PL_ICON_DOCUMENT;
		if (entry->file) {
			const QFileInfo info(entry->realPath);
			const qint64 size = info.size();
			const QString mimeName = fileMimeType(entry->realPath);
			const QMimeType mime = QMimeDatabase().mimeTypeForName(mimeName);
			if (mimeName.startsWith("image/") && size < 32 * 1024 * 1024) {
				m_image = loadPictureFile(entry->realPath, nullptr);
			} else if ((mimeName.startsWith("text/") || mimeName == "application/json") &&
					size < 512 * 1024) {
				QFile file(entry->realPath);
				if (file.open(QIODevice::ReadOnly)) {
					const QString text = QString::fromUtf8(file.read(4096));
					for (const QString &line : text.split('\n')) {
						m_lines << line;
						if (m_lines.size() >= 40) {
							break;
						}
					}
				}
			}
		}
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter painter(this);
		painter.fillRect(rect(), QColor(0xDD, 0xDD, 0xDD));
		/* "Preview", bold: draw it twice, one pixel apart. */
		const QFont oldFont = painter.font();
		QFont bold = oldFont;
		bold.setBold(true);
		bold.setPointSizeF(9);
		painter.setFont(bold);
		painter.setPen(Qt::black);
		painter.drawText(6, 18, tr9("Preview"));
		painter.setFont(oldFont);

		const QRect area(6, 28, width() - 12, height() - 34);
		if (area.width() <= 0 || area.height() <= 0) {
			return;
		}
		if (!m_image.isNull()) {
			const QSize scaled = m_image.size().scaled(area.size(), Qt::KeepAspectRatio);
			const QRect target(area.center() - QPoint(scaled.width() / 2, scaled.height() / 2),
				scaled);
			painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
			painter.drawImage(target, m_image);
			return;
		}
		if (!m_lines.isEmpty()) {
			QFont small = oldFont;
			small.setPointSizeF(9);
			painter.setFont(small);
			painter.setPen(Qt::black);
			int y = area.top() + painter.fontMetrics().ascent();
			for (const QString &line : m_lines) {
				if (y > area.bottom()) {
					break;
				}
				painter.drawText(area.left(), y, line);
				y += painter.fontMetrics().lineSpacing();
			}
			return;
		}
		if (!m_name.isEmpty()) {
			painter.setPen(Qt::black);
			const int icon = 32;
			const int x = area.center().x() - icon / 2;
			Pixels picture(icon, icon);
			picture.c.raw = true;
			pl_icon_paint(&picture.c, 0, 0, m_icon, icon, false);
			picture.blit(painter, x, area.top() + 8);
			painter.drawText(QRect(area.left(), area.top() + 8 + icon + 6, area.width(), 36),
				Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, m_name);
		}
	}

private:
	QString m_name;
	QImage m_image;
	QStringList m_lines;
	pl_icon_kind m_icon = PL_ICON_DOCUMENT;
};

/* The one-column file list: small icons and names, 18-pixel rows, a
 * Platinum scroll bar, and the Finder's focus ring. */
class FileListView : public QWidget {
public:
	explicit FileListView(QWidget *parent) : QWidget(parent) {
		setFocusPolicy(Qt::StrongFocus);
		setMouseTracking(true);
		setAttribute(Qt::WA_OpaquePaintEvent);
	}

	void setEntries(const QList<StandardFileDialog::Entry> *entries) {
		m_entries = entries;
		m_selected.clear();
		m_top = 0;
		m_anchor = -1;
		update();
	}

	void setMode(bool save, bool multiple, bool directory) {
		m_save = save;
		m_multiple = multiple;
		m_directory = directory;
	}

	void reload() {
		m_selected.clear();
		m_top = 0;
		m_anchor = -1;
		update();
	}

	void selectIndex(int index, bool additive = false, bool range = false) {
		if (!m_entries || index < 0 || index >= m_entries->size()) {
			return;
		}
		if (range && m_anchor >= 0) {
			m_selected.clear();
			const int first = std::min(m_anchor, index);
			const int last = std::max(m_anchor, index);
			for (int i = first; i <= last; ++i) {
				m_selected.insert(i);
			}
		} else if (additive && m_multiple) {
			if (m_selected.contains(index)) {
				m_selected.remove(index);
			} else {
				m_selected.insert(index);
				m_anchor = index;
			}
		} else {
			m_selected.clear();
			m_selected.insert(index);
			m_anchor = index;
		}
		ensureVisible(index);
		update();
		if (selectionChanged) {
			selectionChanged();
		}
	}

	void selectName(const QString &name) {
		if (!m_entries) {
			return;
		}
		for (int i = 0; i < m_entries->size(); ++i) {
			if (m_entries->at(i).name == name) {
				selectIndex(i);
				return;
			}
		}
	}

	void clearSelection() {
		m_selected.clear();
		m_anchor = -1;
		update();
		if (selectionChanged) {
			selectionChanged();
		}
	}

	QList<int> selectedIndexes() const {
		QList<int> indexes;
		for (int index : m_selected) {
			indexes << index;
		}
		std::sort(indexes.begin(), indexes.end());
		return indexes;
	}

	int selectedIndex() const {
		const QList<int> indexes = selectedIndexes();
		return indexes.isEmpty() ? -1 : indexes.front();
	}

	QStringList entryNames() const {
		QStringList names;
		if (m_entries) {
			for (const auto &entry : *m_entries) {
				names << entry.name;
			}
		}
		return names;
	}

	std::function<void()> selectionChanged;
	std::function<void(int)> activated;
	std::function<void()> focusChanged;
	std::function<void()> defaultAction;

protected:
	void paintEvent(QPaintEvent *) override {
		Pixels page(width(), height());
		page.c.raw = true;
		const uint32_t face = GRAY(0xD);
		const uint32_t highlight = pl_highlight_current();
		const struct pl_accent accent = pl_accent_current();
		pl_fill(&page.c, 0, 0, width() - 1, height() - 1, face);
		pl_fill(&page.c, 1, 1, width() - SB_WIDTH - 1, height() - 2, C_WHITE);
		pl_outline(&page.c, 0, 0, width() - 1, height() - 1, C_BLACK);

		const int visible = visibleRows();
		const int count = m_entries ? int(m_entries->size()) : 0;
		const int maxTop = std::max(0, count - visible);
		m_top = std::clamp(m_top, 0, maxTop);
		for (int row = 0; row < visible && m_top + row < count; ++row) {
			const int index = m_top + row;
			const auto &entry = m_entries->at(index);
			const int top = 1 + row * ROW_H;
			const bool selected = m_selected.contains(index);
			if (selected) {
				pl_fill(&page.c, 1, top, width() - SB_WIDTH - 1, top + ROW_H - 1,
					highlight);
			} else {
				pl_hline(&page.c, 1, width() - SB_WIDTH - 1, top + ROW_H - 1,
					GRAY(0xE));
			}
			const bool dim = !entry.enabled || ((m_save || m_directory) && !entry.dir);
			const uint32_t ink = selected ? zac_ink_for(highlight) :
				(dim ? GRAY(0x8) : C_BLACK);
			pl_icon_kind icon = entry.dir ? PL_ICON_FOLDER : PL_ICON_DOCUMENT;
			if (entry.location) {
				icon = entry.file ? PL_ICON_DOCUMENT :
					(entry.alias ? PL_ICON_FOLDER : PL_ICON_DISK);
			} else if (entry.dir) {
				icon = iconKindFor(entry.realPath);
				if (icon == PL_ICON_DOCUMENT) {
					icon = PL_ICON_FOLDER;
				}
			} else if (!entry.realPath.isEmpty()) {
				icon = iconKindFor(entry.realPath);
			}
			pl_icon_paint(&page.c, 3, top + 1, icon, PL_ICON_SMALL, selected);
			Text name(entry.name, width() - 24 - SB_WIDTH - 2,
				entry.alias ? PL_FONT_VIEWS_ITALIC : PL_FONT_VIEWS);
			pl_text(&page.c, name.t, 22, top + 12, ink);
		}
		pl_scrollbar bar{};
		bar.vertical = true;
		bar.length = height();
		bar.enabled = count > visible;
		bar.together = false;
		bar.thumb_len = SB_THUMB;
		if (bar.enabled) {
			sb_smart(&bar, visible, count);
			bar.thumb = maxTop > 0 ? m_top * sb_thumb_span(&bar) / maxTop : 0;
		}
		pl_scrollbar_paint(&page.c, width() - SB_WIDTH, 0, &bar, accent);
		if (hasFocus()) {
			pl_focus_ring_paint(&page.c, 0, 0, width() - 1, height() - 1, accent, face);
		}
		QPainter painter(this);
		page.blit(painter);
	}

	void resizeEvent(QResizeEvent *) override {
		m_top = std::clamp(m_top, 0, std::max(0, (m_entries ? int(m_entries->size()) : 0) -
			visibleRows()));
	}

	void mousePressEvent(QMouseEvent *event) override {
		setFocus();
		if (event->button() != Qt::LeftButton) {
			return;
		}
		const int x = event->pos().x();
		if (x >= width() - SB_WIDTH) {
			if (const int y = event->pos().y(); m_entries) {
				const int count = int(m_entries->size());
				const int visible = visibleRows();
				pl_scrollbar bar{};
				bar.vertical = true;
				bar.length = height();
				bar.enabled = count > visible;
				bar.thumb_len = SB_THUMB;
				if (bar.enabled) {
					sb_smart(&bar, visible, count);
					bar.thumb = count > visible ?
						m_top * sb_thumb_span(&bar) / (count - visible) : 0;
					if (sb_hit(&bar, y) == SB_THUMB_PART) {
						m_draggingThumb = true;
						m_dragStartY = y;
						m_dragStartTop = m_top;
						return;
					}
				}
			}
			scrollBarPress(event->pos().y());
			return;
		}
		const int index = rowAt(event->pos().y());
		if (index < 0) {
			clearSelection();
			return;
		}
		const bool additive = event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier);
		const bool range = event->modifiers() & Qt::ShiftModifier;
		selectIndex(index, additive, range);
	}

	void mouseMoveEvent(QMouseEvent *event) override {
		if (!m_draggingThumb || !m_entries) {
			return;
		}
		const int count = int(m_entries->size());
		const int visible = visibleRows();
		const int maxTop = std::max(0, count - visible);
		if (maxTop == 0) {
			return;
		}
		pl_scrollbar bar{};
		bar.vertical = true;
		bar.length = height();
		bar.enabled = true;
		bar.thumb_len = SB_THUMB;
		sb_smart(&bar, visible, count);
		const int span = sb_thumb_span(&bar);
		if (span <= 0) {
			return;
		}
		const int delta = event->pos().y() - m_dragStartY;
		m_top = std::clamp(m_dragStartTop + delta * maxTop / span, 0, maxTop);
		update();
	}

	void mouseReleaseEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton) {
			m_draggingThumb = false;
		}
	}

	void mouseDoubleClickEvent(QMouseEvent *event) override {
		if (event->button() != Qt::LeftButton ||
				event->pos().x() >= width() - SB_WIDTH) {
			return;
		}
		const int index = rowAt(event->pos().y());
		if (index >= 0) {
			selectIndex(index);
			if (activated) {
				activated(index);
			}
		}
	}

	void wheelEvent(QWheelEvent *event) override {
		const int rows = event->angleDelta().y() / 120 * 3;
		scrollBy(-rows);
	}

	void keyPressEvent(QKeyEvent *event) override {
		if (!m_entries || m_entries->isEmpty()) {
			QWidget::keyPressEvent(event);
			return;
		}
		const int count = int(m_entries->size());
		int current = selectedIndex();
		switch (event->key()) {
		case Qt::Key_Up:
			selectIndex(std::max(0, current < 0 ? 0 : current - 1));
			return;
		case Qt::Key_Down:
			selectIndex(std::min(count - 1, current < 0 ? 0 : current + 1));
			return;
		case Qt::Key_Home:
			selectIndex(0);
			return;
		case Qt::Key_End:
			selectIndex(count - 1);
			return;
		case Qt::Key_PageUp:
			selectIndex(std::max(0, (current < 0 ? 0 : current) - visibleRows()));
			return;
		case Qt::Key_PageDown:
			selectIndex(std::min(count - 1,
				(current < 0 ? 0 : current) + visibleRows()));
			return;
		case Qt::Key_Return:
		case Qt::Key_Enter:
			if (current >= 0 && activated) {
				activated(current);
			} else if (defaultAction) {
				defaultAction();
			}
			return;
		default:
			break;
		}
		if (event->text().isEmpty() ||
				event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
			QWidget::keyPressEvent(event);
			return;
		}
		if (!m_typeTimer.isValid() || m_typeTimer.elapsed() > 800) {
			m_typed.clear();
		}
		m_typeTimer.restart();
		m_typed += event->text();
		for (int i = 0; i < count; ++i) {
			if (m_entries->at(i).name.startsWith(m_typed, Qt::CaseInsensitive)) {
				selectIndex(i);
				return;
			}
		}
	}

	void focusInEvent(QFocusEvent *event) override {
		QWidget::focusInEvent(event);
		update();
		if (focusChanged) {
			focusChanged();
		}
	}

	void focusOutEvent(QFocusEvent *event) override {
		QWidget::focusOutEvent(event);
		update();
		if (focusChanged) {
			focusChanged();
		}
	}

private:
	int visibleRows() const {
		return std::max(1, (height() - 2) / ROW_H);
	}

	int rowAt(int y) const {
		if (!m_entries || y < 1 || y >= height() - 1) {
			return -1;
		}
		const int row = (y - 1) / ROW_H;
		const int index = m_top + row;
		return index >= 0 && index < m_entries->size() ? index : -1;
	}

	void ensureVisible(int index) {
		const int visible = visibleRows();
		if (index < m_top) {
			m_top = index;
		} else if (index >= m_top + visible) {
			m_top = index - visible + 1;
		}
	}

	void scrollBy(int rows) {
		if (!m_entries) {
			return;
		}
		const int maxTop = std::max(0, int(m_entries->size()) - visibleRows());
		m_top = std::clamp(m_top + rows, 0, maxTop);
		update();
	}

	void scrollBarPress(int y) {
		if (!m_entries) {
			return;
		}
		const int count = int(m_entries->size());
		const int visible = visibleRows();
		pl_scrollbar bar{};
		bar.vertical = true;
		bar.length = height();
		bar.enabled = count > visible;
		bar.thumb_len = SB_THUMB;
		if (!bar.enabled) {
			return;
		}
		sb_smart(&bar, visible, count);
		const int maxTop = std::max(0, count - visible);
		bar.thumb = maxTop > 0 ? m_top * sb_thumb_span(&bar) / maxTop : 0;
		switch (sb_hit(&bar, y)) {
		case SB_DEC_ARROW:
			scrollBy(-1);
			break;
		case SB_INC_ARROW:
			scrollBy(1);
			break;
		case SB_DEC_PAGE:
			scrollBy(-visible);
			break;
		case SB_INC_PAGE:
			scrollBy(visible);
			break;
		default:
			break;
		}
	}

	const QList<StandardFileDialog::Entry> *m_entries = nullptr;
	QSet<int> m_selected;
	int m_top = 0;
	int m_anchor = -1;
	bool m_save = false;
	bool m_multiple = false;
	bool m_directory = false;
	QString m_typed;
	QElapsedTimer m_typeTimer;
	bool m_draggingThumb = false;
	int m_dragStartY = 0;
	int m_dragStartTop = 0;
};

} // namespace

StandardFileDialog::StandardFileDialog(Mode mode, const QString &title,
		const QString &appId, const QList<FileChooserLocation> &locations,
		const FileChooserLocation &start, const QString &startFolder,
		const QString &suggestedName, const QList<Filter> &filters,
		int currentFilter, QWidget *parent)
	: QDialog(parent), m_mode(mode), m_appId(appId), m_locations(locations),
	  m_filters(filters), m_filter(currentFilter) {
	setWindowTitle(title.isEmpty() ?
		(mode == Mode::SaveFile ? tr9("Save") :
		 mode == Mode::SaveFolder || mode == Mode::OpenDirectory ? tr9("Choose") :
		 tr9("Open")) : title);
	setModal(true);
	setWindowFlag(Qt::WindowContextHelpButtonHint, false);
	setFocusPolicy(Qt::StrongFocus);
	setAcceptDrops(true);
	setProperty("zacos9-standard-file-dialog", true);

	QPalette light = palette();
	light.setColor(QPalette::Window, QColor(0xDD, 0xDD, 0xDD));
	light.setColor(QPalette::WindowText, Qt::black);
	light.setColor(QPalette::Base, Qt::white);
	light.setColor(QPalette::Text, Qt::black);
	light.setColor(QPalette::Button, QColor(0xDD, 0xDD, 0xDD));
	light.setColor(QPalette::ButtonText, Qt::black);
	setPalette(light);
	QFont dialogFont = font();
	dialogFont.setPointSizeF(9);
	setFont(dialogFont);

	m_patterns.clear();
	if (m_filter < 0 || m_filter >= m_filters.size()) {
		m_filter = 0;
	}
	if (m_filter >= 0 && m_filter < m_filters.size()) {
		m_patterns = m_filters[m_filter].patterns;
	} else {
		for (const Filter &filter : m_filters) {
			m_patterns += filter.patterns;
		}
	}
	m_patterns.removeDuplicates();

	auto *list = new FileListView(this);
	list->setObjectName("fileList");
	list->setMode(isSaveMode(mode), isMultiple(mode), isOpenDirectory(mode));
	m_list = list;

	auto *preview = new PreviewPane(this);
	preview->setObjectName("previewPane");
	m_preview = preview;

	auto *location = new PopupButton(this);
	location->setObjectName("locationButton");
	m_locationButton = location;

	m_name = new QLineEdit(this);
	m_name->setObjectName("fileNameEdit");
	m_name->installEventFilter(this);
	m_name->setMaxLength(255);

	m_previewBox = new QCheckBox(tr9("Show Preview"), this);
	m_previewBox->setObjectName("showPreview");
	m_previewBox->setChecked(true);
	m_previewBox->setFocusPolicy(Qt::NoFocus);

	m_open = new QPushButton(this);
	m_open->setObjectName("openButton");
	m_open->setDefault(true);
	m_open->setAutoDefault(false);
	m_open->setFocusPolicy(Qt::NoFocus);

	m_cancel = new QPushButton(tr9("Cancel"), this);
	m_cancel->setObjectName("cancelButton");
	m_cancel->setAutoDefault(false);
	m_cancel->setFocusPolicy(Qt::NoFocus);

	m_desktopButton = new QPushButton(tr9("Desktop"), this);
	m_desktopButton->setObjectName("desktopButton");
	m_desktopButton->setAutoDefault(false);
	m_desktopButton->setFocusPolicy(Qt::NoFocus);

	m_eject = new QPushButton(tr9("Eject"), this);
	m_eject->setObjectName("ejectButton");
	m_eject->setAutoDefault(false);
	m_eject->setFocusPolicy(Qt::NoFocus);

	m_newFolder = new QPushButton(tr9("New Folder"), this);
	m_newFolder->setObjectName("newFolderButton");
	m_newFolder->setAutoDefault(false);
	m_newFolder->setFocusPolicy(Qt::NoFocus);

	auto *format = new PopupButton(this);
	format->setObjectName("formatButton");
	m_formatButton = format;

	list->selectionChanged = [this] {
		m_error.clear();
		if (m_mode == Mode::SaveFile) {
			const int index = selectedIndex();
			if (index >= 0 && m_entries.at(index).file) {
				m_name->setText(m_entries.at(index).name);
			}
		}
		updatePreview();
		updateButtons();
		update();
	};
	list->activated = [this](int index) { activateEntry(index); };
	list->focusChanged = [this] { updateButtons(); };
	list->defaultAction = [this] { openSelection(); };
	static_cast<PopupButton *>(m_locationButton)->clicked = [this] { showLocationMenu(); };
	connect(m_previewBox, &QCheckBox::toggled, this,
		[this](bool checked) { setShowPreview(checked); });
	connect(m_name, &QLineEdit::textChanged, this, [this] {
		m_error.clear();
		updateButtons();
	});
	connect(m_name, &QLineEdit::returnPressed, this, [this] {
		if (m_mode == Mode::SaveFile) {
			accept();
		}
	});
	connect(m_open, &QPushButton::clicked, this, [this] { openSelection(); });
	connect(m_cancel, &QPushButton::clicked, this, &StandardFileDialog::reject);
	connect(m_desktopButton, &QPushButton::clicked, this, [this] { goDesktop(); });
	connect(m_eject, &QPushButton::clicked, this, [this] { ejectSelection(); });
	connect(m_newFolder, &QPushButton::clicked, this, [this] { newFolder(); });
	static_cast<PopupButton *>(m_formatButton)->clicked = [this] { showFormatMenu(); };

	auto shortcut = [this](const QKeySequence &key, const std::function<void()> &action) {
		auto *shortcut = new QShortcut(key, this);
		shortcut->setContext(Qt::WidgetWithChildrenShortcut);
		connect(shortcut, &QShortcut::activated, this, action);
	};
	shortcut(QKeySequence(QStringLiteral("Ctrl+D")), [this] { goDesktop(); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+Up")), [this] { goUp(); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+Down")), [this] { openSelection(); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+O")), [this] { openSelection(); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+S")), [this] {
		if (isSaveMode(m_mode)) {
			accept();
		}
	});
	shortcut(QKeySequence(QStringLiteral("Ctrl+N")), [this] {
		if (isSaveMode(m_mode)) {
			newFolder();
		}
	});
	shortcut(QKeySequence(QStringLiteral("Ctrl+Left")), [this] { cycleLocation(-1); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+Right")), [this] { cycleLocation(1); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+E")), [this] { ejectSelection(); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+Period")), [this] { reject(); });

	if (isSaveMode(m_mode)) {
		m_previewBox->hide();
		m_preview->hide();
		m_showPreview = false;
	} else {
		m_name->hide();
	}
	m_newFolder->setVisible(isSaveMode(m_mode));
	m_formatButton->setVisible(m_mode == Mode::SaveFile && m_filters.size() > 1);

	if (!start.path.isEmpty()) {
		if (!enterLocation(start)) {
			setDesktop(true);
		} else if (!startFolder.isEmpty()) {
			navigateTo(startFolder);
		}
	} else {
		setDesktop(true);
	}

	if (m_mode == Mode::SaveFile && !suggestedName.isEmpty()) {
		m_name->setText(suggestedName);
		m_name->selectAll();
	} else if (!suggestedName.isEmpty()) {
		selectFile(suggestedName);
	}
	if (isSaveMode(m_mode) && m_mode == Mode::SaveFile) {
		m_name->setFocus();
	} else {
		static_cast<FileListView *>(m_list)->setFocus();
	}
	relayout();
	refreshEjectable();
	updateLocationButton();
	updateButtons();
	updatePreview();
}

StandardFileDialog::~StandardFileDialog() = default;

QStringList StandardFileDialog::selectedFiles() const {
	return m_selected;
}

bool StandardFileDialog::isDesktopView() const {
	return m_desktop;
}

QString StandardFileDialog::currentFolder() const {
	return m_desktop ? QStringLiteral("Desktop") : m_folder;
}

QString StandardFileDialog::directory() const {
	return m_desktop ? QStringLiteral("Desktop") : currentFolderReal();
}

QString StandardFileDialog::currentFolderReal() const {
	if (m_desktop) {
		return {};
	}
	QString real = m_realRoots.isEmpty() ? m_folder : fileChooserRealPath(m_folder);
	if (real.isEmpty()) {
		real = m_folder;
	}
	const QString canonical = QFileInfo(real).canonicalFilePath();
	return canonical.isEmpty() ? QDir::cleanPath(real) : canonical;
}

QString StandardFileDialog::saveFolderReal() const {
	if (m_desktop && m_mode == Mode::SaveFile) {
		return QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
	}
	return currentFolderReal();
}

bool StandardFileDialog::folderWritable(const QString &real) const {
	const QString folder = (m_desktop && m_mode == Mode::SaveFile) ?
		saveFolderReal() : real;
	if (folder.isEmpty() || !QFileInfo(folder).isDir()) {
		return false;
	}
	if (!m_realRoots.isEmpty() &&
			!fileChooserPathWithinDisk(m_folder, m_root, m_realRoots, false)) {
		return false;
	}
	return QFileInfo(folder).isWritable();
}

bool StandardFileDialog::folderReadable(const QString &real) const {
	return !real.isEmpty() && QFileInfo(real).isDir() && QFileInfo(real).isReadable();
}

bool StandardFileDialog::folderSelectable(const QString &real) const {
	if (!folderReadable(real)) {
		return false;
	}
	if (!m_realRoots.isEmpty() &&
			!fileChooserPathWithinDisk(m_folder, m_root, m_realRoots, false)) {
		return false;
	}
	return true;
}

bool StandardFileDialog::pathWithin(const QString &path, bool browsing) const {
	/* An explicit Desktop alias may target the filesystem root; the
	 * chooser's general rule refuses "/" as a root, but the user asked
	 * for this one. */
	if (m_root == QLatin1String("/") && m_location.folderAlias) {
		return QFileInfo(path).isAbsolute();
	}
	return fileChooserPathWithinDisk(path, m_root, m_realRoots, browsing);
}

bool StandardFileDialog::setDirectory(const QString &path) {
	if (path.isEmpty() || path == QLatin1String("Desktop")) {
		goDesktop();
		return true;
	}
	if (!m_desktop && navigateTo(path)) {
		return true;
	}
	QString browse;
	const FileChooserLocation location =
		fileChooserLocationFor(m_locations, path, &browse);
	if (!location.path.isEmpty() && enterLocation(location)) {
		if (browse.isEmpty() || browse == location.path) {
			return true;
		}
		return navigateTo(browse);
	}
	if (QFileInfo(path).isDir()) {
		FileChooserLocation extra;
		extra.name = QFileInfo(path).fileName();
		if (extra.name.isEmpty()) {
			extra.name = path;
		}
		extra.path = QFileInfo(path).canonicalFilePath();
		if (!extra.path.isEmpty()) {
			m_locations.prepend(extra);
			if (enterLocation(extra)) {
				return true;
			}
		}
	}
	return false;
}

void StandardFileDialog::selectFile(const QString &name) {
	if (name.contains(QLatin1Char('/'))) {
		const QFileInfo info(name);
		setDirectory(info.absolutePath());
		static_cast<FileListView *>(m_list)->selectName(info.fileName());
		if (m_mode == Mode::SaveFile) {
			m_name->setText(info.fileName());
		}
		return;
	}
	static_cast<FileListView *>(m_list)->selectName(name);
	if (m_mode == Mode::SaveFile) {
		const int index = selectedIndex();
		if (index >= 0 && m_entries.at(index).file) {
			m_name->setText(name);
		}
	}
}

QStringList StandardFileDialog::entryNames() const {
	return static_cast<FileListView *>(m_list)->entryNames();
}

void StandardFileDialog::setShowPreview(bool shown) {
	if (!wantsPreview(m_mode)) {
		return;
	}
	if (m_showPreview == shown) {
		return;
	}
	m_showPreview = shown;
	if (m_previewBox->isChecked() != shown) {
		QSignalBlocker blocker(m_previewBox);
		m_previewBox->setChecked(shown);
	}
	relayout();
	updatePreview();
}

bool StandardFileDialog::showPreview() const {
	return m_showPreview && wantsPreview(m_mode);
}

void StandardFileDialog::goDesktop() {
	setDesktop(true);
}

void StandardFileDialog::setDesktop(bool desktop) {
	m_desktop = desktop;
	if (desktop) {
		m_location = {};
		m_root.clear();
		m_realRoots.clear();
		m_folder.clear();
	}
	m_error.clear();
	buildEntries();
	rebuildList();
	updateLocationButton();
	updateButtons();
	updatePreview();
	update();
}

void StandardFileDialog::setLocation(const FileChooserLocation &location) {
	m_location = location;
	m_desktop = false;
	if (location.folderAlias) {
		m_root = QFileInfo(location.path).canonicalFilePath();
		m_realRoots.clear();
	} else {
		m_root = QFileInfo(location.path).canonicalFilePath();
		if (m_root.isEmpty()) {
			m_root = QDir::cleanPath(location.path);
		}
		m_realRoots = location.realRoots;
	}
	m_folder = m_root;
}

bool StandardFileDialog::enterLocation(const FileChooserLocation &location) {
	if (location.file) {
		const QFileInfo info(location.path);
		if (!info.exists()) {
			showError(tr9("That document is no longer available."));
			return false;
		}
		if (m_mode == Mode::SaveFile) {
			const QFileInfo parent(info.absolutePath());
			const QString real = parent.canonicalFilePath();
			if (!real.isEmpty()) {
				FileChooserLocation folder = location;
				folder.file = false;
				folder.path = real;
				folder.name = parent.fileName();
				if (enterLocation(folder)) {
					m_name->setText(info.fileName());
				}
			}
			return true;
		}
		m_selected = QStringList{ info.canonicalFilePath() };
		rememberFolder();
		QDialog::accept();
		return true;
	}
	if (!location.error.isEmpty()) {
		showError(location.error + QLatin1Char(' ') +
			tr9("Reconnect the server or use Finder's Fix Alias."));
		return false;
	}
	QString root;
	if (location.folderAlias) {
		root = QFileInfo(location.path).canonicalFilePath();
	} else {
		root = QFileInfo(location.path).canonicalFilePath();
		if (root.isEmpty()) {
			root = QDir::cleanPath(location.path);
		}
	}
	if (root.isEmpty() || (root == QLatin1String("/") && !location.folderAlias) ||
			!QFileInfo(root).isDir() || !QFileInfo(root).isReadable()) {
		showError(tr9("This location is not available. Reconnect it or choose another one."));
		return false;
	}
	if (!location.folderAlias) {
		for (const FileChooserLocation &candidate : m_locations) {
			if (!candidate.folderAlias && !candidate.file &&
					QFileInfo(candidate.path).canonicalFilePath() == root) {
				m_location = candidate;
				m_realRoots = candidate.realRoots;
				m_root = root;
				m_folder = root;
				m_desktop = false;
				m_error.clear();
				buildEntries();
				rebuildList();
				updateLocationButton();
				updateButtons();
				updatePreview();
				update();
				return true;
			}
		}
	}
	setLocation(location);
	m_root = root;
	m_folder = root;
	m_error.clear();
	buildEntries();
	rebuildList();
	updateLocationButton();
	updateButtons();
	updatePreview();
	update();
	return true;
}

bool StandardFileDialog::navigateTo(const QString &folder) {
	if (m_desktop) {
		return setDirectory(folder);
	}
	if (folder.isEmpty()) {
		return false;
	}
	if (folder == m_folder) {
		return true;
	}
	if (!pathWithin(folder, true) || !QFileInfo(folder).isDir()) {
		showError(tr9("Choose a folder inside this location."));
		return false;
	}
	m_folder = QDir::cleanPath(folder);
	m_error.clear();
	buildEntries();
	rebuildList();
	updateLocationButton();
	updateButtons();
	updatePreview();
	update();
	return true;
}

bool StandardFileDialog::goUp() {
	if (m_desktop) {
		return false;
	}
	if (m_folder == m_root || QFileInfo(m_folder).absolutePath() == m_folder) {
		goDesktop();
		return true;
	}
	return navigateTo(QFileInfo(m_folder).absolutePath());
}

bool StandardFileDialog::goRoot() {
	if (m_desktop) {
		return false;
	}
	return navigateTo(m_root);
}

void StandardFileDialog::buildEntries() {
	m_entries.clear();
	if (m_desktop) {
		for (const FileChooserLocation &location : m_locations) {
			Entry entry;
			entry.name = location.name;
			entry.virtualPath = location.path;
			entry.realPath = location.path;
			entry.location = true;
			entry.file = location.file;
			entry.dir = !location.file;
			entry.alias = location.folderAlias;
			entry.place = location;
			entry.enabled = true;
			if (entry.alias) {
				const QString target = QFileInfo(location.path).canonicalFilePath();
				if (!target.isEmpty()) {
					entry.realPath = target;
				}
			}
			if (entry.file && (m_mode == Mode::OpenFile || m_mode == Mode::OpenFiles) &&
					!matchesPatterns(entry.name, m_patterns)) {
				continue;
			}
			m_entries << entry;
		}
		return;
	}
	const QDir directory(m_folder);
	const QFileInfoList entries = directory.entryInfoList(
		QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
	for (const QFileInfo &info : entries) {
		const QString path = info.absoluteFilePath();
		if (!pathWithin(path, true)) {
			continue;
		}
		const QString real = fileChooserRealPath(path);
		if (real.isEmpty()) {
			continue;
		}
		const QFileInfo target(real);
		const bool isDir = target.isDir();
		if (!isDir && (m_mode == Mode::OpenFile || m_mode == Mode::OpenFiles) &&
				!matchesPatterns(info.fileName(), m_patterns)) {
			continue;
		}
		Entry entry;
		entry.name = info.fileName();
		entry.virtualPath = path;
		entry.realPath = real;
		entry.dir = isDir;
		entry.file = !isDir;
		entry.alias = info.isSymLink();
		entry.enabled = true;
		m_entries << entry;
	}
	std::stable_sort(m_entries.begin(), m_entries.end(),
		[](const Entry &a, const Entry &b) {
			if (a.dir != b.dir) {
				return a.dir;
			}
			return QString::compare(a.name, b.name, Qt::CaseInsensitive) < 0;
		});
}

void StandardFileDialog::rebuildList() {
	auto *list = static_cast<FileListView *>(m_list);
	list->setEntries(&m_entries);
	list->setMode(isSaveMode(m_mode), isMultiple(m_mode), isOpenDirectory(m_mode));
	updateLocationButton();
	updateButtons();
	updatePreview();
	update();
}

void StandardFileDialog::refresh() {
	buildEntries();
	rebuildList();
}

void StandardFileDialog::updateLocationButton() {
	auto *button = static_cast<PopupButton *>(m_locationButton);
	pl_icon_kind icon = PL_ICON_FOLDER;
	if (!m_desktop) {
		icon = iconKindFor(currentFolderReal());
		if (icon == PL_ICON_DOCUMENT) {
			icon = PL_ICON_FOLDER;
		}
	}
	button->setLabel(folderName(), icon);
}

QString StandardFileDialog::folderName() const {
	if (m_desktop) {
		return tr9("Desktop");
	}
	const QString name = QFileInfo(m_folder).fileName();
	return name.isEmpty() ? m_location.name : name;
}

QString StandardFileDialog::diskName() const {
	return m_desktop ? tr9("Desktop") : m_location.name;
}

/* In Save, the button says Open only when a folder is actually selected for
 * navigation. Losing focus from the name field by itself (to another window,
 * a screenshot) must leave Save able to save the named file. */
bool StandardFileDialog::saveOpensSelectedFolder() const {
	if (m_mode != Mode::SaveFile || m_name->hasFocus()) {
		return false;
	}
	const int index = selectedIndex();
	return index >= 0 && index < m_entries.size() && m_entries.at(index).dir;
}

void StandardFileDialog::updateButtons() {
	const bool saveFile = m_mode == Mode::SaveFile;
	const bool saveFolder = m_mode == Mode::SaveFolder;
	const bool openDirectory = m_mode == Mode::OpenDirectory;
	const int index = selectedIndex();
	const bool openFolder = saveFile && saveOpensSelectedFolder();
	bool can = false;
	if (saveFile) {
		const QString name = m_name->text().trimmed();
		if (openFolder) {
			can = true;
		} else {
			can = !name.isEmpty() && name != "." && name != ".." &&
				!name.contains(QLatin1Char('/')) && folderWritable(saveFolderReal());
		}
	} else if (saveFolder) {
		if (index >= 0 && m_entries.at(index).dir) {
			can = folderWritable(m_entries.at(index).realPath);
		} else {
			can = folderWritable(currentFolderReal());
		}
	} else if (openDirectory) {
		if (index >= 0 && m_entries.at(index).dir) {
			can = folderSelectable(m_entries.at(index).realPath);
		} else {
			can = folderSelectable(currentFolderReal());
		}
	} else {
		can = index >= 0;
	}
	m_open->setEnabled(can);
	m_open->setText(openFolder ? tr9("Open") :
		saveFile ? tr9("Save") :
		saveFolder || openDirectory ? tr9("Choose") : tr9("Open"));
	m_newFolder->setEnabled(m_mode == Mode::SaveFile ? folderWritable(saveFolderReal()) :
		(!m_desktop && folderWritable(currentFolderReal())));
	QString eject;
	if (index >= 0 && m_entries.at(index).location) {
		eject = m_entries.at(index).realPath;
	} else if (!m_desktop) {
		eject = m_location.path;
	}
	const bool ejectable = !eject.isEmpty() &&
		m_ejectable.contains(QFileInfo(eject).canonicalFilePath());
	m_eject->setEnabled(ejectable);
	if (m_formatButton && m_mode == Mode::SaveFile && m_filters.size() > 1 &&
			m_filter >= 0 && m_filter < m_filters.size()) {
		static_cast<PopupButton *>(m_formatButton)->setLabel(
			m_filters[m_filter].label, PL_ICON_DOCUMENT);
	}
}

void StandardFileDialog::updatePreview() {
	if (!wantsPreview(m_mode) || !m_showPreview) {
		m_preview->hide();
		return;
	}
	m_preview->show();
	const int index = selectedIndex();
	static_cast<PreviewPane *>(m_preview)->setEntry(
		index >= 0 ? &m_entries[index] : nullptr);
}

void StandardFileDialog::updateStatus() {
	update();
}

int StandardFileDialog::selectedIndex() const {
	return static_cast<FileListView *>(m_list)->selectedIndex();
}

void StandardFileDialog::rememberFolder() {
	const QString folder = m_mode == Mode::SaveFile ? saveFolderReal() : currentFolderReal();
	if (folder.isEmpty() || !QFileInfo(folder).isDir()) {
		return;
	}
	fileChooserRememberFolder(m_appId, folder);
	fileChooserRememberRecentFolder(folder);
}

void StandardFileDialog::enterEntry(int index) {
	if (index < 0 || index >= m_entries.size()) {
		return;
	}
	const Entry &entry = m_entries.at(index);
	if (entry.location) {
		if (entry.file) {
			if (m_mode == Mode::SaveFile) {
				enterLocation(entry.place);
				return;
			}
			m_selected = QStringList{ entry.realPath };
			rememberFolder();
			QDialog::accept();
			return;
		}
		enterLocation(entry.place);
		return;
	}
	if (entry.dir) {
		navigateTo(entry.virtualPath);
		return;
	}
	if (m_mode == Mode::SaveFile) {
		m_name->setText(entry.name);
		m_name->setFocus();
		m_name->selectAll();
		return;
	}
	if (isOpenDirectory(m_mode) || m_mode == Mode::SaveFolder) {
		return;
	}
	m_selected = QStringList{ entry.realPath };
	rememberFolder();
	QDialog::accept();
}

void StandardFileDialog::activateEntry(int index) {
	if (index < 0 || index >= m_entries.size()) {
		return;
	}
	const Entry &entry = m_entries.at(index);
	if (entry.location) {
		if (entry.file) {
			if (isOpenDirectory(m_mode)) {
				return;
			}
			enterEntry(index);
			return;
		}
		enterLocation(entry.place);
		return;
	}
	if (entry.dir) {
		navigateTo(entry.virtualPath);
		return;
	}
	if (isOpenDirectory(m_mode) || m_mode == Mode::SaveFolder) {
		return;
	}
	if (m_mode == Mode::SaveFile) {
		m_name->setText(entry.name);
		m_name->setFocus();
		m_name->selectAll();
		return;
	}
	enterEntry(index);
}

void StandardFileDialog::chooseEntry(int index) {
	if (index < 0 || index >= m_entries.size()) {
		return;
	}
	const Entry &entry = m_entries.at(index);
	if (entry.location) {
		if (entry.file) {
			enterEntry(index);
			return;
		}
		const bool virtualRoot = !entry.place.realRoots.isEmpty();
		if (!virtualRoot &&
				((isOpenDirectory(m_mode) && folderSelectable(entry.realPath)) ||
				 (m_mode == Mode::SaveFolder && folderWritable(entry.realPath)))) {
			m_selected = QStringList{ entry.realPath };
			rememberFolder();
			QDialog::accept();
			return;
		}
		enterLocation(entry.place);
		return;
	}
	if (entry.dir) {
		if (isOpenDirectory(m_mode)) {
			m_selected = QStringList{ entry.realPath };
			rememberFolder();
			QDialog::accept();
		} else {
			navigateTo(entry.virtualPath);
		}
		return;
	}
	if (m_mode == Mode::SaveFile) {
		m_name->setText(entry.name);
		m_name->setFocus();
		m_name->selectAll();
		return;
	}
	if (m_mode == Mode::SaveFolder) {
		return;
	}
	enterEntry(index);
}

void StandardFileDialog::openSelection() {
	const int index = selectedIndex();
	if (isOpenDirectory(m_mode)) {
		if (index >= 0 && m_entries.at(index).dir) {
			chooseEntry(index);
		} else if (folderSelectable(currentFolderReal())) {
			m_selected = QStringList{ currentFolderReal() };
			rememberFolder();
			QDialog::accept();
		} else {
			showError(tr9("Choose a folder to open."));
		}
		return;
	}
	if (isSaveMode(m_mode)) {
		if (m_mode == Mode::SaveFile && saveOpensSelectedFolder()) {
			chooseEntry(index);
		} else {
			accept();
		}
		return;
	}
	if (index < 0) {
		showError(tr9("Select a file to open."));
		return;
	}
	if (m_entries.at(index).dir) {
		chooseEntry(index);
	} else {
		accept();
	}
}

void StandardFileDialog::accept() {
	if (m_mode == Mode::SaveFile) {
		const QString name = m_name->text().trimmed();
		if (name.isEmpty() || name == "." || name == ".." ||
				name.contains(QLatin1Char('/'))) {
			showError(tr9("Type a name for the document."));
			m_name->setFocus();
			return;
		}
		if (!folderWritable(saveFolderReal())) {
			showError(tr9("Choose a folder this document can be saved in."));
			return;
		}
		const QString target = QDir(saveFolderReal()).filePath(name);
		if (QFileInfo::exists(target)) {
			QMessageBox box(QMessageBox::Warning, tr9("Save"),
				tr9("An item named “%1” already exists. Do you want to replace it?").arg(name),
				QMessageBox::NoButton, this);
			QPushButton *replace = box.addButton(tr9("Replace"), QMessageBox::AcceptRole);
			QPushButton *cancel = box.addButton(tr9("Cancel"), QMessageBox::RejectRole);
			box.setDefaultButton(cancel);
			box.exec();
			if (box.clickedButton() != replace) {
				return;
			}
		}
		m_selected = QStringList{ target };
		rememberFolder();
		QDialog::accept();
		return;
	}
	if (m_mode == Mode::SaveFolder) {
		QString folder;
		const int index = selectedIndex();
		if (index >= 0 && m_entries.at(index).dir) {
			if (m_entries.at(index).location &&
					!m_entries.at(index).place.realRoots.isEmpty()) {
				showError(tr9("Choose a folder inside this disk."));
				return;
			}
			folder = m_entries.at(index).realPath;
		} else if (!m_desktop) {
			folder = currentFolderReal();
		}
		if (folder.isEmpty() || !folderWritable(folder)) {
			showError(tr9("Choose a folder you can write in."));
			return;
		}
		m_selected = QStringList{ folder };
		rememberFolder();
		QDialog::accept();
		return;
	}
	if (m_mode == Mode::OpenDirectory) {
		const int index = selectedIndex();
		if (index >= 0 && m_entries.at(index).dir && m_entries.at(index).location &&
				!m_entries.at(index).place.realRoots.isEmpty()) {
			showError(tr9("Choose a folder inside this disk."));
			return;
		}
		const QString folder = index >= 0 && m_entries.at(index).dir ?
			m_entries.at(index).realPath : currentFolderReal();
		if (folder.isEmpty() || !folderSelectable(folder)) {
			showError(tr9("Choose a folder."));
			return;
		}
		m_selected = QStringList{ folder };
		rememberFolder();
		QDialog::accept();
		return;
	}
	QStringList files;
	for (int index : static_cast<FileListView *>(m_list)->selectedIndexes()) {
		if (index >= 0 && index < m_entries.size() && m_entries.at(index).file &&
				!m_entries.at(index).dir) {
			files << m_entries.at(index).realPath;
		}
	}
	if (files.isEmpty()) {
		const int index = selectedIndex();
		if (index >= 0 && m_entries.at(index).dir) {
			chooseEntry(index);
		} else {
			showError(tr9("Select a file to open."));
		}
		return;
	}
	m_selected = files;
	rememberFolder();
	QDialog::accept();
}

void StandardFileDialog::reject() {
	QDialog::reject();
}

void StandardFileDialog::showLocationMenu() {
	QList<PlatinumMenu::Item> items;
	QStringList targets;
	if (m_desktop) {
		items << PlatinumMenu::Item{ tr9("Desktop"), true, true, false, 0 };
		targets << QString();
	} else {
		const QString relative = QDir(m_root).relativeFilePath(m_folder);
		const QStringList parts = relative.split(QLatin1Char('/'), Qt::SkipEmptyParts);
		QStringList names;
		QStringList paths;
		QString path = m_folder;
		names << (parts.isEmpty() ? m_location.name : parts.last());
		paths << path;
		for (int i = parts.size() - 2; i >= 0; --i) {
			path = QFileInfo(path).absolutePath();
			names << parts.at(i);
			paths << path;
		}
		if (!parts.isEmpty()) {
			names << m_location.name;
			paths << m_root;
		}
		names << tr9("Desktop");
		paths << QString();
		for (int i = 0; i < names.size(); ++i) {
			items << PlatinumMenu::Item{ names.at(i), true, i == 0, false, i };
			targets << paths.at(i);
		}
	}
	auto *menu = new PlatinumMenu(items, this);
	menu->triggered = [this, targets](int id) {
		if (id < 0 || id >= targets.size()) {
			return;
		}
		if (targets.at(id).isEmpty()) {
			goDesktop();
		} else {
			navigateTo(targets.at(id));
		}
	};
	menu->move(static_cast<PopupButton *>(m_locationButton)->mapToGlobal(
		QPoint(0, m_locationButton->height())));
	menu->show();
}

void StandardFileDialog::showFormatMenu() {
	if (m_filters.size() < 2) {
		return;
	}
	QList<PlatinumMenu::Item> items;
	for (int i = 0; i < m_filters.size(); ++i) {
		items << PlatinumMenu::Item{ m_filters.at(i).label, true, i == m_filter, false, i };
	}
	auto *menu = new PlatinumMenu(items, this);
	menu->triggered = [this](int id) {
		if (id < 0 || id >= m_filters.size()) {
			return;
		}
		m_filter = id;
		m_patterns = m_filters.at(id).patterns;
		buildEntries();
		rebuildList();
		updateButtons();
	};
	menu->move(static_cast<PopupButton *>(m_formatButton)->mapToGlobal(
		QPoint(0, m_formatButton->height())));
	menu->show();
}

void StandardFileDialog::newFolder() {
	const QString folder = m_mode == Mode::SaveFile ? saveFolderReal() : currentFolderReal();
	if (folder.isEmpty() || !folderWritable(folder)) {
		showError(tr9("Choose a folder you can write in first."));
		return;
	}
	bool ok = false;
	const QString name = QInputDialog::getText(this, tr9("New Folder"), tr9("Name:"),
		QLineEdit::Normal, tr9("untitled folder"), &ok);
	if (!ok) {
		return;
	}
	const QString trimmed = name.trimmed();
	if (trimmed.isEmpty() || trimmed == "." || trimmed == ".." ||
			trimmed.contains(QLatin1Char('/'))) {
		showError(tr9("That is not a valid folder name."));
		return;
	}
	const QDir directory(folder);
	if (!directory.mkdir(trimmed)) {
		showError(tr9("A folder with that name already exists."));
		return;
	}
	if (m_desktop) {
		FileChooserLocation created;
		created.name = trimmed;
		created.path = directory.filePath(trimmed);
		m_locations << created;
	}
	buildEntries();
	rebuildList();
	static_cast<FileListView *>(m_list)->selectName(trimmed);
}

void StandardFileDialog::refreshEjectable() {
	m_ejectable.clear();
	for (const LocalVolume &volume : localVolumes()) {
		if (volume.ejectable) {
			m_ejectable.insert(QFileInfo(volume.path).canonicalFilePath());
		}
	}
	for (const NetVolume &volume : netVolumes()) {
		m_ejectable.insert(QFileInfo(volume.path).canonicalFilePath());
	}
}

void StandardFileDialog::ejectSelection() {
	QString path;
	QString name;
	if (m_desktop) {
		const int index = selectedIndex();
		if (index >= 0 && m_entries.at(index).location &&
				!m_entries.at(index).file) {
			path = m_entries.at(index).realPath;
			name = m_entries.at(index).name;
		}
	} else {
		path = m_location.path;
		name = m_location.name;
	}
	if (path.isEmpty()) {
		showError(tr9("Select an ejectable disk."));
		return;
	}
	for (const LocalVolume &volume : localVolumes()) {
		if (volume.path == path && volume.ejectable) {
			if (!localVolumeEject(volume)) {
				showError(tr9("The disk could not be ejected."));
				return;
			}
			for (int i = 0; i < m_locations.size(); ++i) {
				if (m_locations.at(i).path == path) {
					m_locations.removeAt(i);
					break;
				}
			}
			m_ejectable.remove(QFileInfo(path).canonicalFilePath());
			if (!m_desktop && m_location.path == path) {
				goDesktop();
			} else {
				refresh();
			}
			return;
		}
	}
	for (const NetVolume &volume : netVolumes()) {
		if (volume.path == path) {
			QString error;
			if (!netVolumeEject(volume, &error)) {
				showError(error.isEmpty() ? tr9("The disk could not be ejected.") : error);
				return;
			}
			for (int i = 0; i < m_locations.size(); ++i) {
				if (m_locations.at(i).path == path) {
					m_locations.removeAt(i);
					break;
				}
			}
			m_ejectable.remove(QFileInfo(path).canonicalFilePath());
			if (!m_desktop && m_location.path == path) {
				goDesktop();
			} else {
				refresh();
			}
			return;
		}
	}
	showError(tr9("“%1” is not an ejectable disk.").arg(name));
}

void StandardFileDialog::cycleLocation(int direction) {
	QList<int> disks;
	for (int i = 0; i < m_locations.size(); ++i) {
		if (!m_locations.at(i).file) {
			disks << i;
		}
	}
	if (disks.isEmpty()) {
		return;
	}
	int current = -1;
	if (!m_desktop) {
		for (int i = 0; i < m_locations.size(); ++i) {
			if (!m_locations.at(i).file &&
					QFileInfo(m_locations.at(i).path).canonicalFilePath() == m_root) {
				current = disks.indexOf(i);
				break;
			}
		}
	}
	const int next = current < 0 ? 0 :
		(current + direction + disks.size()) % disks.size();
	enterLocation(m_locations.at(disks.at(next)));
}

void StandardFileDialog::showError(const QString &message) {
	m_error = message;
	QApplication::beep();
	updateStatus();
}

void StandardFileDialog::relayout() {
	const bool preview = m_showPreview && wantsPreview(m_mode);
	const int width = (preview || m_mode == Mode::SaveFile) ? 560 : 400;
	const int height = m_mode == Mode::SaveFile ? 260 : 240;
	const Layout l = layoutFor(m_mode, preview, width, height);
	setFixedSize(width, height);
	m_preview->setGeometry(l.preview);
	m_preview->setVisible(preview);
	m_locationButton->setGeometry(l.location);
	m_list->setGeometry(l.list);
	m_previewBox->setGeometry(l.showPreview);
	m_previewBox->setVisible(wantsPreview(m_mode));
	m_name->setGeometry(l.name);
	m_name->setVisible(m_mode == Mode::SaveFile);
	m_newFolder->setGeometry(l.newFolder);
	m_newFolder->setVisible(isSaveMode(m_mode));
	m_formatButton->setGeometry(l.format);
	m_formatButton->setVisible(m_mode == Mode::SaveFile && m_filters.size() > 1);
	m_eject->setGeometry(l.eject);
	m_desktopButton->setGeometry(l.desktop);
	m_cancel->setGeometry(l.cancel);
	m_open->setGeometry(l.open);
	if (m_mode == Mode::SaveFile) {
		setTabOrder(m_name, m_list);
		setTabOrder(m_list, m_name);
	}
}

void StandardFileDialog::paintEvent(QPaintEvent *) {
	const Layout l = layoutFor(m_mode, showPreview(), width(), height());
	Pixels page(width(), height());
	page.c.raw = true;
	pl_fill(&page.c, 0, 0, width() - 1, height() - 1, GRAY(0xD));

	if (!m_desktop) {
		pl_icon_paint(&page.c, l.disk.left(), l.disk.top(),
			PL_ICON_DISK, PL_ICON_SMALL, false);
		Text disk(diskName(), l.disk.width() - 20, PL_FONT_VIEWS);
		pl_text(&page.c, disk.t, l.disk.left() + 20, l.disk.top() + 12, C_BLACK);
	} else {
		pl_icon_paint(&page.c, l.disk.left(), l.disk.top(),
			PL_ICON_FOLDER, PL_ICON_SMALL, false);
		Text disk(tr9("Desktop"), l.disk.width() - 20, PL_FONT_VIEWS);
		pl_text(&page.c, disk.t, l.disk.left() + 20, l.disk.top() + 12, C_BLACK);
	}

	pl_hline(&page.c, l.divider.left(), l.divider.right(), l.divider.top(), GRAY(0x7));
	pl_hline(&page.c, l.divider.left(), l.divider.right(), l.divider.top() + 1, GRAY(0xF));

	if (m_mode == Mode::SaveFile) {
		Text label(tr9("Save this document as:"), l.nameLabel.width(), PL_FONT_SYSTEM);
		pl_text(&page.c, label.t, l.nameLabel.left(), l.nameLabel.top() + 11, C_BLACK);
		if (m_filters.size() > 1) {
			Text format(tr9("Format:"), l.formatLabel.width(), PL_FONT_SYSTEM);
			pl_text(&page.c, format.t, l.formatLabel.left(),
				l.formatLabel.top() + 11, C_BLACK);
		}
	}

	if (!m_error.isEmpty()) {
		Text error(m_error, l.error.width(), PL_FONT_SYSTEM);
		pl_text(&page.c, error.t, l.error.left(), l.error.top() + 9, RGB(0x99, 0, 0));
	}

	QPainter painter(this);
	page.blit(painter);
}

void StandardFileDialog::dragEnterEvent(QDragEnterEvent *event) {
	if (event->mimeData()->hasUrls() &&
			event->mimeData()->urls().size() == 1 &&
			event->mimeData()->urls().front().isLocalFile() &&
			QFileInfo(event->mimeData()->urls().front().toLocalFile()).isDir()) {
		event->acceptProposedAction();
	}
}

void StandardFileDialog::dropEvent(QDropEvent *event) {
	if (event->mimeData()->urls().size() != 1 ||
			!event->mimeData()->urls().front().isLocalFile()) {
		return;
	}
	const QString folder = QFileInfo(
		event->mimeData()->urls().front().toLocalFile()).canonicalFilePath();
	if (folder.isEmpty() || !QFileInfo(folder).isDir()) {
		return;
	}
	if (m_desktop) {
		if (setDirectory(folder)) {
			event->acceptProposedAction();
		}
		return;
	}
	if (pathWithin(folder, true)) {
		if (navigateTo(folder)) {
			event->acceptProposedAction();
		}
		return;
	}
	QString browse;
	const FileChooserLocation location =
		fileChooserLocationFor(m_locations, folder, &browse);
	if (!location.path.isEmpty() && !browse.isEmpty() &&
			QFileInfo(location.path).canonicalFilePath() ==
				QFileInfo(m_location.path).canonicalFilePath() &&
			navigateTo(browse)) {
		event->acceptProposedAction();
	}
}

void StandardFileDialog::resizeEvent(QResizeEvent *event) {
	QDialog::resizeEvent(event);
}

void StandardFileDialog::keyPressEvent(QKeyEvent *event) {
	if (event->key() == Qt::Key_Escape) {
		reject();
		return;
	}
	if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
		if (m_mode == Mode::SaveFile && m_name->hasFocus()) {
			accept();
		} else {
			openSelection();
		}
		return;
	}
	QDialog::keyPressEvent(event);
}

void StandardFileDialog::mousePressEvent(QMouseEvent *event) {
	const Layout l = layoutFor(m_mode, showPreview(), width(), height());
	if (event->button() == Qt::LeftButton && l.disk.contains(event->pos())) {
		goUp();
		return;
	}
	QDialog::mousePressEvent(event);
}

bool StandardFileDialog::eventFilter(QObject *object, QEvent *event) {
	if (object == m_name && (event->type() == QEvent::FocusIn ||
			event->type() == QEvent::FocusOut)) {
		updateButtons();
	}
	return QDialog::eventFilter(object, event);
}
