#include "fontsettings.h"

#include <QCloseEvent>
#include <QFont>
#include <algorithm>
#include <QCollator>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMap>
#include <QProcess>
#include <QPushButton>
#include <QVBoxLayout>

#include "alert.h"
#include "tr.h"

/* Item data: the face's key on a style row; a family or a set otherwise. */
enum { KeyRole = Qt::UserRole, FileRole, IndexRole };

FontSettingsWindow::FontSettingsWindow() {
	setWindowTitle(tr9("Font Manager"));
	m_faces = installedFaces(true);
	m_choice = loadFontChoice(m_faces);
	pruneFontChoice(&m_choice, m_faces);
	for (const FontFace &f : m_faces) {
		if (!m_choice.seen.contains(f.key()) && !f.required) {
			m_new.insert(f.key());
		}
	}

	auto *layout = new QVBoxLayout(this);
	auto *intro = new QLabel(tr9("Only the checked fonts are listed in Appearance and in programs. A font "
		"installed later is off until you check it here."));
	intro->setWordWrap(true);
	layout->addWidget(intro);
	m_tabs = new QTabWidget;
	const char *const names[] = { "Regular Fonts", "Monospaced Fonts" };
	for (int i = 0; i < 2; i++) {
		m_lists[i] = new QTreeWidget;
		m_lists[i]->setHeaderLabels({ tr9("Font"), tr9("Note") });
		m_lists[i]->header()->setStretchLastSection(false);
		m_lists[i]->header()->setSectionResizeMode(0, QHeaderView::Stretch);
		m_lists[i]->setColumnWidth(1, 90);
		fill(m_lists[i], i == 1);
		connect(m_lists[i], &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item) { changed(item); });
		connect(m_lists[i], &QTreeWidget::currentItemChanged, this,
			[this](QTreeWidgetItem *item) { previewFor(item); });
		m_tabs->addTab(m_lists[i], tr9(names[i]));
	}
	layout->addWidget(m_tabs, 1);
	m_preview = new QLabel;
	m_preview->setMinimumHeight(44);
	m_preview->setFrameShape(QFrame::StyledPanel);
	m_preview->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
	layout->addWidget(m_preview);
	m_status = new QLabel;
	m_status->setWordWrap(true);
	layout->addWidget(m_status);
	auto *buttons = new QHBoxLayout;
	/* Clear of the grow box in the window's corner. */
	buttons->setContentsMargins(0, 0, 14, 0);
	/* And clear of the window's bottom edge, which covered the bottom of
	 * the buttons. */
	layout->setContentsMargins(10, 10, 10, 18);
	auto *help = new QPushButton(tr9("Help…"));
	buttons->addWidget(help);
	buttons->addStretch(1);
	auto *close = new QPushButton(tr9("Close"));
	close->setDefault(true);
	buttons->addWidget(close);
	layout->addLayout(buttons);
	connect(help, &QPushButton::clicked, this, [] {
		QProcess::startDetached("zacos9-help", { "zacos9/control-panels.html" });
	});
	connect(close, &QPushButton::clicked, this, &QWidget::close);
	resize(560, 520);
	previewFor(nullptr);
	showCounts();
}

/* Sets (packages) > families > styles, sorted by name; a set or family
 * with a new face comes first and open. */
void FontSettingsWindow::fill(QTreeWidget *list, bool mono) {
	m_filling = true;
	QMap<QString, QMap<QString, QList<const FontFace *>>> tree;
	for (const FontFace &f : m_faces) {
		if (f.mono == mono) {
			tree[f.set][f.family] << &f;
		}
	}
	QStringList sets = tree.keys();
	QCollator collator;
	collator.setNumericMode(true);
	auto hasNew = [this, &tree](const QString &set) {
		for (const auto &faces : tree[set]) {
			for (const FontFace *f : faces) {
				if (m_new.contains(f->key())) {
					return true;
				}
			}
		}
		return false;
	};
	std::sort(sets.begin(), sets.end(), [&](const QString &a, const QString &b) {
		const bool na = hasNew(a), nb = hasNew(b);
		return na != nb ? na : collator.compare(a, b) < 0;
	});
	for (const QString &set : sets) {
		auto *setItem = new QTreeWidgetItem(list, { set });
		setItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate | Qt::ItemIsSelectable);
		bool open = false;
		QStringList families = tree[set].keys();
		std::sort(families.begin(), families.end(), [&](const QString &a, const QString &b) {
			return collator.compare(a, b) < 0;
		});
		for (const QString &family : families) {
			auto *familyItem = new QTreeWidgetItem(setItem, { family });
			familyItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate |
				Qt::ItemIsSelectable);
			QList<const FontFace *> faces = tree[set][family];
			/* Lightest to heaviest, upright before italic. */
			std::sort(faces.begin(), faces.end(), [](const FontFace *a, const FontFace *b) {
				return a->weight != b->weight ? a->weight < b->weight : a->slant < b->slant;
			});
			bool familyNew = false;
			for (const FontFace *f : faces) {
				const bool isNew = m_new.contains(f->key());
				familyNew = familyNew || isNew;
				auto *styleItem = new QTreeWidgetItem(familyItem,
					{ f->style, f->required ? tr9("Needed") : isNew ? tr9("New") : QString() });
				styleItem->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsSelectable | Qt::ItemIsEnabled);
				styleItem->setCheckState(0, f->required || m_choice.used.contains(f->key()) ? Qt::Checked : Qt::Unchecked);
				styleItem->setData(0, KeyRole, f->key());
				styleItem->setData(0, FileRole, f->file);
				styleItem->setData(0, IndexRole, f->index);
				styleItem->setToolTip(0, f->file);
			}
			if (familyNew) {
				familyItem->setText(1, tr9("New"));
				open = true;
			}
		}
		setItem->setExpanded(open);
		for (int i = 0; i < setItem->childCount(); i++) {
			QTreeWidgetItem *familyItem = setItem->child(i);
			familyItem->setExpanded(!familyItem->text(1).isEmpty());
		}
	}
	m_filling = false;
}

void FontSettingsWindow::changed(QTreeWidgetItem *item) {
	if (m_filling) {
		return;
	}
	const QString key = item->data(0, KeyRole).toString();
	if (key.isEmpty()) {
		return; /* a family or set: Qt sets its styles, each comes here */
	}
	if (requiredFace(key.section('\t', 0, 0), key.section('\t', 1))) {
		/* The desktop draws with it: it stays on, even when its family's
		 * or package's box is cleared. */
		if (item->checkState(0) != Qt::Checked) {
			m_filling = true;
			item->setCheckState(0, Qt::Checked);
			m_filling = false;
		}
		return;
	}
	if (item->checkState(0) == Qt::Checked) {
		m_choice.used.insert(key);
	} else {
		m_choice.used.remove(key);
	}
	save();
}

void FontSettingsWindow::previewFor(QTreeWidgetItem *item) {
	/* A family shows its first style. */
	while (item && item->data(0, KeyRole).toString().isEmpty() && item->childCount() > 0) {
		item = item->child(0);
	}
	if (!item || item->data(0, FileRole).toString().isEmpty()) {
		m_preview->setText(tr9("Choose a font to see it here."));
		m_preview->setFont(font());
		return;
	}
	/* A hidden font isn't in this program's list: add its file for the
	 * preview (that changes nothing for other programs). */
	const QString file = item->data(0, FileRole).toString();
	if (!m_loaded.contains(file)) {
		m_loaded.insert(file, QFontDatabase::addApplicationFont(file));
	}
	const QString key = item->data(0, KeyRole).toString();
	QFont f;
	f.setFamily(key.section('\t', 0, 0));
	f.setStyleName(key.section('\t', 1));
	f.setPixelSize(20);
	m_preview->setFont(f);
	m_preview->setText(tr9("The quick brown fox jumps over the lazy dog 0123"));
}

void FontSettingsWindow::save() {
	QString error;
	if (!saveFontChoice(m_choice, m_faces, &error)) {
		m_status->setText(tr9("The choice couldn’t be saved: %1").arg(error));
		return;
	}
	showCounts();
}

void FontSettingsWindow::showCounts() {
	int used = 0;
	for (const FontFace &f : m_faces) {
		used += f.required || m_choice.used.contains(f.key());
	}
	m_status->setText(tr9("%1 of %2 fonts in use. Programs opened from now on see the change.")
		.arg(used).arg(m_faces.size()));
}

/* What was shown is no longer new. */
void FontSettingsWindow::closeEvent(QCloseEvent *e) {
	for (const FontFace &f : m_faces) {
		m_choice.seen.insert(f.key());
	}
	save();
	e->accept();
}
