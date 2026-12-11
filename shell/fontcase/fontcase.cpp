#include "fontcase.h"

#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPixmap>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QUrl>
#include <QWheelEvent>
#include <algorithm>

#include "alert.h"
#include "fonts.h"
#include "localvolumes.h"
#include "pixels.h"
#include "programs.h"
#include "tr.h"
#include "vfs.h"

static constexpr int W = 660, H = 400, MARGIN = 12;
static constexpr uint32_t FACE = GRAY(0xD), PANE = GRAY(0xE);

static bool fontSuffix(const QString &path) {
	static const QStringList suffixes = { "ttf", "otf", "ttc", "otc", "pfb", "pfa" };
	return suffixes.contains(QFileInfo(path).suffix().toLower());
}

/* An optical drive with a disc in it, from the kernel's size in sectors. */
static bool driveHasMedia(const QString &name) {
	QFile size("/sys/class/block/" + name + "/size");
	return size.open(QIODevice::ReadOnly) && size.readAll().trimmed().toLongLong() > 0;
}

FontCaseWindow::FontCaseWindow() {
	setWindowTitle(tr9("Font Case"));
	setFixedSize(W, H);
	setAcceptDrops(true);
	setAttribute(Qt::WA_DeleteOnClose, false);

	m_sample.rect = QRect(76, 347, 360, PL_EDIT_H);
	m_sample.text = "Hamburgefonstiv 123";
	m_sample.hint = "The text shown in the selected font.";
	m_sample.edited = [this] { update(); };
	m_host.edits = { &m_sample };

	m_installStyle = PanelButton("Install Style", QRect(444, 347, 96, 20));
	m_installStyle.clicked = [this] { install(false); };
	m_installStyle.hint = "Copy the selected style into your Fonts folder.";
	m_installFamily = PanelButton("Install Family", QRect(548, 347, 100, 20), true);
	m_installFamily.clicked = [this] { install(true); };
	m_installFamily.hint = "Copy every style of the selected family into your Fonts folder.";
	m_refresh = PanelButton("Refresh", QRect(W - MARGIN - 70, 12, 70, 20));
	m_refresh.clicked = [this] {
		if (!m_source.isEmpty()) {
			openPath(m_source, m_sourceName, true);
		}
	};
	m_refresh.hint = "Read the disc again, in case it has changed.";
	m_host.buttons = { &m_installStyle, &m_installFamily, &m_refresh };
	m_host.defaultButton = &m_installFamily;

	m_families.frame = QRect(22, 80, 295, 251);
	m_families.hint = "The font families on the disc.";
	m_families.picked = [this](int row) { selectFamily(row); };
	m_styles.frame = QRect(344, 80, 295, 95);
	m_styles.hint = "The styles of the selected family.";
	m_styles.picked = [this](int row) { selectStyle(row); };

	m_sources.rect = QRect(76, 12, 494, PL_POPUP_H);
	m_sources.label = "Fonts on:";
	m_sources.hint = "Choose the disc or image to read.";
	m_sources.chosen = [this](int index) {
		if (index >= 0 && index < m_sourcePaths.size()) {
			openPath(m_sourcePaths[index], m_sources.items[static_cast<size_t>(index)].text);
		} else if (index == m_sourcePaths.size() + 1) {
			chooseImage();
		} else if (index == m_sourcePaths.size() + 2) {
			chooseFolder();
		}
	};
	m_host.popups = { &m_sources };

	fillSources();
	m_installFamily.enabled = false;
	m_installStyle.enabled = false;

	QStringList arguments = QCoreApplication::arguments();
	for (int i = 1; i < arguments.size(); ++i) {
		if (!arguments[i].startsWith('-')) {
			openPath(arguments[i]);
			return;
		}
	}
	/* Mac OS 9 put every disc on the desktop at startup; this opens the
	 * first disc in the drive, if there is one. */
	bool opticalPresent = false;
	for (const LocalVolume &volume : localVolumes()) {
		if (volume.kind == MediaKind::OpticalData) {
			opticalPresent = true;
			if (!volume.device.isEmpty()) {
				openPath(volume.macDevice.isEmpty() ? volume.device : volume.macDevice, volume.name);
				return;
			}
		} else if (volume.kind == MediaKind::OpticalAudio || volume.kind == MediaKind::OpticalBlank ||
				volume.kind == MediaKind::OpticalVideo) {
			opticalPresent = true;
		}
	}
	/* UDisks does not report an unmounted Mac disc as a volume; the drive
	 * still has it, and the reader opens the device directly. A disc it
	 * already knows is an audio CD or a blank must not be tried. */
	const QStringList drives = QDir("/dev").entryList({ "sr*" }, QDir::System | QDir::Files, QDir::Name);
	if (!opticalPresent) {
		for (const QString &drive : drives) {
			if (driveHasMedia(drive)) {
				openPath("/dev/" + drive, "Disc in " + drive);
				return;
			}
		}
	}
	m_status = "Insert a font disc, or choose a disc image or folder.";
}

void FontCaseWindow::fillSources() {
	m_sources.items.clear();
	m_sourcePaths.clear();
	for (const LocalVolume &volume : localVolumes()) {
		if (volume.device.isEmpty() || volume.kind == MediaKind::OpticalAudio ||
				volume.kind == MediaKind::OpticalBlank) {
			continue;
		}
		QString path = volume.macDevice.isEmpty() ? volume.device : volume.macDevice;
		if (volume.kind == MediaKind::LoopImage && !volume.backingImage.isEmpty()) {
			path = volume.backingImage;
		}
		QString name = volume.name;
		if (volume.kind == MediaKind::OpticalData) {
			name += " (CD)";
		}
		m_sourcePaths << path;
		m_sources.items.emplace_back(name);
	}
	/* An optical drive whose disc UDisks has not mounted yet (a Mac HFS
	 * disc, or one inserted after login) still belongs in the list. */
	const QStringList drives = QDir("/dev").entryList({ "sr*" }, QDir::System | QDir::Files, QDir::Name);
	for (const QString &drive : drives) {
		const QString path = "/dev/" + drive;
		if (m_sourcePaths.contains(path)) {
			continue;
		}
		m_sourcePaths << path;
		m_sources.items.emplace_back("Disc in " + drive);
	}
	if (!m_source.isEmpty() && !m_sourcePaths.contains(m_source)) {
		m_sourcePaths.prepend(m_source);
		m_sources.items.insert(m_sources.items.begin(),
			PopupItem(m_sourceName + (QFileInfo(m_source).isDir() ? " (folder)" : " (image)")));
	}
	m_sources.items.emplace_back(QString(), false, true);
	m_sources.items.emplace_back("Choose Disk Image…");
	m_sources.items.emplace_back("Choose a Folder…");
	m_sources.selected = m_source.isEmpty() && !m_sourcePaths.isEmpty() ? 0 :
		m_sources.items.size() > 2 ? static_cast<int>(m_sources.items.size()) - 2 : 0;
	for (int i = 0; i < m_sourcePaths.size(); ++i) {
		if (m_sourcePaths[i] == m_source) {
			m_sources.selected = i;
			break;
		}
	}
}

void FontCaseWindow::chooseImage() {
	const QString file = QFileDialog::getOpenFileName(this, tr9("Choose a font disc image"),
		QDir::homePath(),
		tr9("Disk images (*.dmg *.iso *.img *.toast *.cdr *.hfs);;All files (*)"));
	if (!file.isEmpty()) {
		openPath(file, QFileInfo(file).fileName());
	}
}

void FontCaseWindow::chooseFolder() {
	const QString directory = QFileDialog::getExistingDirectory(this,
		tr9("Choose a folder of fonts"), QDir::homePath());
	if (!directory.isEmpty()) {
		openPath(directory, QFileInfo(directory).fileName());
	}
}

void FontCaseWindow::openPath(const QString &path, const QString &name, bool again) {
	const QFileInfo info(path);
	if (!info.exists()) {
		Alert::ask(tr9("This font source is unavailable: %1").arg(path), "OK", QString());
		return;
	}
	m_source = info.isFile() ? info.absoluteFilePath() : path;
	m_sourceName = name.isEmpty() ? info.fileName() : name;
	if (info.isDir()) {
		const QStorageInfo storage(info.absoluteFilePath());
		const QString type = storage.fileSystemType().toLower();
		const bool mac = type == "hfs" || type == "hfsplus" || type == "hfsx" || type == "apfs";
		if (mac && storage.device().startsWith("/dev/")) {
			scanImage(storage.device(), m_sourceName, again);
		} else {
			scanFolder(info.absoluteFilePath());
		}
	} else {
		scanImage(info.absoluteFilePath(), m_sourceName, again);
	}
	fillSources();
}

void FontCaseWindow::scanImage(const QString &image, const QString &name, bool again) {
	if (m_scan) {
		m_scan->disconnect(this);
		m_scan->kill();
		m_scan->deleteLater();
		m_scan = nullptr;
	}
	m_source = image;
	m_sourceName = name;
	m_busy = true;
	m_refresh.enabled = false;
	m_catalog = Catalog();
	m_families.setItems({});
	m_styles.setItems({});
	m_family = m_style = -1;
	m_installFamily.enabled = false;
	m_installStyle.enabled = false;
	m_cache = catalogCacheDir(image, name);
	const QString manifest = m_cache + "/manifest.json";
	if (!again && QFileInfo::exists(manifest)) {
		loadCatalog(manifest);
		if (!m_catalog.fonts.empty()) {
			m_busy = false;
			m_sources.enabled = true;
			m_refresh.enabled = true;
			return;
		}
	}
	if (!QDir().mkpath(m_cache)) {
		m_busy = false;
		m_refresh.enabled = true;
		Alert::ask(tr9("The font cache folder could not be created: %1").arg(m_cache), "OK", QString());
		return;
	}
	/* A failed read must not leave an older catalog looking current. */
	QFile::remove(manifest);
	const QString tool = macFontsToolPath();
	if (tool.isEmpty()) {
		m_busy = false;
		m_refresh.enabled = true;
		Alert::ask(tr9("The Mac font reader is missing from this installation."), "OK", QString());
		return;
	}
	m_status = tr9("Reading fonts from %1…").arg(name);
	m_sources.enabled = false;
	update();
	m_scan = new QProcess(this);
	QProcess *process = m_scan;
	process->setProgram("python3");
	process->setArguments({ tool, "--image", image, "--cache", m_cache });
	process->setProcessChannelMode(QProcess::SeparateChannels);
	connect(process, &QProcess::readyReadStandardError, this, [this, process] {
		while (process->canReadLine()) {
			const QByteArray line = process->readLine().trimmed();
			if (!line.startsWith("progress ")) {
				continue;
			}
			const QList<QByteArray> parts = line.split(' ');
			if (parts.size() == 3) {
				const qlonglong done = parts[1].toLongLong();
				const qlonglong total = parts[2].toLongLong();
				const int percent = total > 0 ? static_cast<int>(done * 100 / total) : 0;
				m_status = tr9("Reading fonts from %1… %2%").arg(m_sourceName).arg(percent);
				update();
			}
		}
	});
	connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
		if (error != QProcess::FailedToStart || m_scan != process) {
			return;
		}
		m_busy = false;
		m_sources.enabled = true;
		m_refresh.enabled = true;
		m_scan = nullptr;
		Alert::ask(tr9("The Mac font reader could not be started."), "OK", QString());
		update();
	});
	connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
		[this, process](int code, QProcess::ExitStatus status) {
			if (m_scan != process) {
				return;
			}
			const QString error = QString::fromUtf8(process->readAllStandardError()).trimmed();
			m_scan = nullptr;
			m_busy = false;
			m_sources.enabled = true;
			m_refresh.enabled = true;
			if (status != QProcess::NormalExit || code != 0) {
				m_status = error.isEmpty() ? tr9("The disc could not be read.") : error;
				Alert::ask(m_status, "OK", QString());
			} else {
				loadCatalog(m_cache + "/manifest.json");
			}
			process->deleteLater();
			update();
		});
	process->start();
}

void FontCaseWindow::scanFolder(const QString &path) {
	if (m_scan) {
		m_scan->disconnect(this);
		m_scan->kill();
		m_scan->deleteLater();
		m_scan = nullptr;
	}
	m_busy = true;
	m_refresh.enabled = false;
	m_installFamily.enabled = false;
	m_installStyle.enabled = false;
	m_catalog = Catalog();
	m_families.setItems({});
	m_styles.setItems({});
	m_family = m_style = -1;
	m_source = path;
	m_status = tr9("Reading fonts from %1…").arg(QFileInfo(path).fileName());
	update();
	Catalog catalog;
	QString error;
	m_busy = false;
	m_refresh.enabled = true;
	if (!catalogScanFolder(path, &catalog, &error)) {
		m_status = error;
		Alert::ask(error, "OK", QString());
		update();
		return;
	}
	m_catalog = std::move(catalog);
	m_sourceName = m_catalog.volume;
	m_status.clear();
	m_families.setItems(m_catalog.families);
	m_installFamily.enabled = !m_catalog.families.isEmpty();
	if (!m_catalog.families.isEmpty()) {
		m_families.select(0, true);
	}
	update();
}

void FontCaseWindow::loadCatalog(const QString &manifest) {
	Catalog catalog;
	QString error;
	if (!catalogLoadManifest(manifest, &catalog, &error)) {
		m_status = error;
		update();
		return;
	}
	m_catalog = std::move(catalog);
	m_sourceName = m_catalog.volume;
	m_status.clear();
	m_busy = false;
	m_sources.enabled = true;
	m_refresh.enabled = true;
	m_families.setItems(m_catalog.families);
	m_installFamily.enabled = !m_catalog.families.isEmpty();
	m_family = m_style = -1;
	if (!m_catalog.families.isEmpty()) {
		m_families.select(0, true);
	}
	update();
}

void FontCaseWindow::selectFamily(int row) {
	m_family = row;
	m_style = 0;
	refreshStyles();
	m_installFamily.enabled = row >= 0 && !m_catalog.familyFiles(row).isEmpty();
	m_installStyle.enabled = !m_styles.items.isEmpty();
	update();
}

void FontCaseWindow::selectStyle(int row) {
	m_style = row;
	m_installStyle.enabled = m_catalog.fontAt(m_family, row) != nullptr;
	update();
}

void FontCaseWindow::refreshStyles() {
	m_styles.setItems({});
	if (m_family < 0 || m_family >= m_catalog.families.size()) {
		return;
	}
	QStringList items;
	for (int row : m_catalog.styles(m_catalog.families[m_family])) {
		const CatalogFont &font = m_catalog.fonts[static_cast<size_t>(row)];
		QString label = font.style;
		if (font.format != "Type 1" && font.format != "TrueType" && font.format != "OpenType") {
			label += "  (" + font.format + ")";
		}
		items << label;
	}
	m_styles.setItems(items);
	if (!items.isEmpty()) {
		m_styles.select(0, false);
		m_style = 0;
	}
}

void FontCaseWindow::install(bool family) {
	QStringList files;
	if (family) {
		files = m_catalog.familyFiles(m_family);
	} else if (const CatalogFont *font = m_catalog.fontAt(m_family, m_style)) {
		if (!font->file.isEmpty()) {
			files << font->file;
		}
	}
	installFiles(files);
}

void FontCaseWindow::installFiles(const QStringList &files) {
	if (files.isEmpty()) {
		m_status = "Choose a font to install.";
		update();
		return;
	}
	QStringList installed, skipped;
	QString error;
	if (!catalogInstall(files, &installed, &skipped, &error)) {
		Alert::ask(error, "OK", QString());
		m_status = error;
		update();
		return;
	}
	if (installed.isEmpty()) {
		m_status = "Those fonts are already in the Fonts folder.";
		update();
		return;
	}
	m_status = installed.size() == 1
		? tr9("Installed “%1” in the Fonts folder.").arg(installed.first())
		: tr9("Installed %1 fonts in the Fonts folder.").arg(installed.size());
	fontWriteOwnAccepts();
	refreshCache();
	update();
}

void FontCaseWindow::refreshCache() {
	auto *process = new QProcess(this);
	auto *timeout = new QTimer(process);
	timeout->setSingleShot(true);
	timeout->setInterval(30000);
	connect(timeout, &QTimer::timeout, process, &QProcess::kill);
	connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
		[this, process, timeout](int code, QProcess::ExitStatus status) {
			timeout->stop();
			vfsFontsChanged();
			if (status != QProcess::NormalExit || code != 0) {
				m_status = tr9("The fonts were installed, but the font cache could not be updated.");
			}
			process->deleteLater();
			update();
		});
	connect(process, &QProcess::errorOccurred, this, [this, process, timeout](QProcess::ProcessError error) {
		if (error != QProcess::FailedToStart) {
			return;
		}
		timeout->stop();
		vfsFontsChanged();
		process->deleteLater();
		update();
	});
	/* Type 1 fonts are in fontconfig but Pango/GTK cannot use them.
	 * The helper converts any new .pfb/.pfa in the Fonts folder to
	 * TrueType, then refreshes the cache. */
	QString type1 = QStandardPaths::findExecutable("zacos9-type1-to-ttf");
	if (type1.isEmpty()) {
		const QString installed = QStringLiteral("/usr/share/zacos9/tools/zacos9-type1-to-ttf");
		if (QFileInfo::exists(installed)) {
			type1 = installed;
		}
	}
	if (!type1.isEmpty()) {
		process->start(type1, { userFontsPath() });
	} else {
		process->start("fc-cache", { "-f", userFontsPath() });
	}
	timeout->start();
}

void FontCaseWindow::startDrag(bool family) {
	QStringList files;
	if (family) {
		files = m_catalog.familyFiles(m_family);
	} else if (const CatalogFont *font = m_catalog.fontAt(m_family, m_style)) {
		if (!font->file.isEmpty()) {
			files << font->file;
		}
	}
	if (files.isEmpty()) {
		return;
	}
	auto *mime = new QMimeData;
	QList<QUrl> urls;
	for (const QString &file : files) {
		urls << QUrl::fromLocalFile(file);
	}
	mime->setUrls(urls);
	auto *drag = new QDrag(this);
	drag->setMimeData(mime);
	Pixels icon(32, 32);
	pl_icon_paint_label(&icon.c, 0, 0, PL_ICON_FONT, 32, false, 0);
	drag->setPixmap(QPixmap::fromImage(icon.img));
	drag->setHotSpot(QPoint(16, 16));
	drag->exec(Qt::CopyAction);
}

QString FontCaseWindow::statusLine() const {
	if (!m_status.isEmpty()) {
		return m_status;
	}
	QStringList parts;
	if (m_catalog.bitmapCount) {
		parts << tr9("%1 Mac bitmap font files are not installable").arg(m_catalog.bitmapCount);
	}
	if (m_catalog.unreadable) {
		parts << tr9("%1 files could not be read").arg(m_catalog.unreadable);
	}
	if (m_catalog.readErrors) {
		parts << tr9("%1 sectors of the disc could not be read").arg(m_catalog.readErrors);
	}
	return parts.join(" · ");
}

void FontCaseWindow::paintEvent(QPaintEvent *) {
	Pixels px(W, H);
	pl_canvas *c = &px.c;
	pl_fill(c, 0, 0, W - 1, H - 1, FACE);
	panelText(c, "Fonts on:", MARGIN, 26, PL_FONT_SYSTEM, C_BLACK);
	QString info = m_catalog.volume.isEmpty() ? m_sourceName : m_catalog.volume;
	if (m_catalog.fontCount) {
		info += tr9(" — %1 %2 in %3 %4")
			.arg(m_catalog.fontCount)
			.arg(m_catalog.fontCount == 1 ? "font" : "fonts")
			.arg(m_catalog.familyCount)
			.arg(m_catalog.familyCount == 1 ? "family" : "families");
	}
	panelText(c, info, MARGIN, 52, PL_FONT_VIEWS, C_BLACK, W - 2 * MARGIN);

	panelGroup(c, 12, 64, 326, 340, "Families", FACE);
	panelGroup(c, 334, 64, 648, 184, "Styles", FACE);
	panelGroup(c, 334, 192, 648, 340, "Preview", FACE);
	m_families.paint(c, !m_busy && m_host.focus == nullptr);
	m_styles.paint(c, !m_busy && m_host.focus == nullptr);

	const int paneX = 344, paneY = 208, paneR = 638, paneB = 330;
	pl_fill(c, paneX, paneY, paneR, paneB, C_WHITE);
	pl_outline(c, paneX, paneY, paneR, paneB, C_BLACK);
	if (const CatalogFont *font = m_catalog.fontAt(m_family, m_style)) {
		panelText(c, font->fullName, paneX + 8, paneY + 18, PL_FONT_SYSTEM, C_BLACK,
			paneR - paneX - 70);
		panelLabel(c, font->format, paneR - 8, paneY + 18, GRAY(0x6));
		Text sample;
		sample.t = fontRenderName(m_sample.text, paneR - paneX - 16, font->file, font->index, 18);
		if (sample.t && sample.t->ink_r >= 0) {
			const int baseline = std::min(paneY + 52 + sample.t->baseline, paneB - 8);
			pl_text(c, sample.t, paneX + 8, baseline, C_BLACK);
		} else {
			panelText(c, "This face has no Latin characters to show.", paneX + 8, paneY + 52,
				PL_FONT_VIEWS, GRAY(0x6), paneR - paneX - 16);
		}
	} else {
		panelText(c, m_busy ? "Reading the disc…" : "No fonts to show.", paneX + 8, paneY + 24,
			PL_FONT_VIEWS, GRAY(0x6), paneR - paneX - 16);
	}

	panelText(c, "Sample:", MARGIN, 360, PL_FONT_SYSTEM, C_BLACK);
	panelText(c, statusLine(), MARGIN, 385, PL_FONT_VIEWS, C_BLACK, W - 2 * MARGIN);
	m_host.paintControls(c, FACE);
	QPainter painter(this);
	px.blit(painter);
}

void FontCaseWindow::mousePressEvent(QMouseEvent *e) {
	const QPoint pos = e->position().toPoint();
	m_dragArmed = false;
	if (!m_busy && m_families.frame.contains(pos)) {
		const bool row = pos.x() < m_families.frame.right() - SB_WIDTH + 1;
		m_families.press(pos);
		m_pressArea = 1;
		if (row) {
			m_dragArea = 1;
			m_press = pos;
			m_dragArmed = true;
		}
		m_host.setFocus(nullptr);
		update();
		return;
	}
	if (!m_busy && m_styles.frame.contains(pos)) {
		const bool row = pos.x() < m_styles.frame.right() - SB_WIDTH + 1;
		m_styles.press(pos);
		m_pressArea = 2;
		if (row) {
			m_dragArea = 2;
			m_press = pos;
			m_dragArmed = true;
		}
		m_host.setFocus(nullptr);
		update();
		return;
	}
	m_pressArea = 0;
	if (!m_busy && m_sources.rect.contains(pos)) {
		fillSources();
	}
	m_host.hostPress(e);
}

void FontCaseWindow::mouseMoveEvent(QMouseEvent *e) {
	const QPoint pos = e->position().toPoint();
	if (m_dragArmed && (e->buttons() & Qt::LeftButton) &&
			(pos - m_press).manhattanLength() >= QApplication::startDragDistance()) {
		m_dragArmed = false;
		const int area = m_dragArea;
		m_dragArea = 0;
		startDrag(area == 1);
		return;
	}
	const bool moved = m_families.move(pos) | m_styles.move(pos) | m_host.hostMove(e);
	if (moved) {
		update();
	}
}

void FontCaseWindow::mouseReleaseEvent(QMouseEvent *e) {
	m_dragArmed = false;
	m_dragArea = 0;
	if (m_families.release() | m_styles.release() | m_host.hostRelease(e)) {
		update();
	}
}

void FontCaseWindow::wheelEvent(QWheelEvent *e) {
	if (m_busy) {
		return;
	}
	const QPoint pos = e->position().toPoint();
	const int dy = e->angleDelta().y();
	if (m_families.wheel(pos, dy) || m_styles.wheel(pos, dy)) {
		update();
	}
}

void FontCaseWindow::keyPressEvent(QKeyEvent *e) {
	if (!m_host.focus && (e->key() == Qt::Key_Up || e->key() == Qt::Key_Down)) {
		PanelList &list = m_pressArea == 2 ? m_styles : m_families;
		if (list.key(e->key(), QString())) {
			update();
			return;
		}
	}
	if (m_host.hostKey(e)) {
		update();
	}
}

void FontCaseWindow::closeEvent(QCloseEvent *e) {
	if (m_scan) {
		m_scan->disconnect(this);
		m_scan->kill();
		m_scan = nullptr;
	}
	e->accept();
}

void FontCaseWindow::dragEnterEvent(QDragEnterEvent *e) {
	for (const QUrl &url : e->mimeData()->urls()) {
		if (url.isLocalFile() && QFileInfo::exists(url.toLocalFile())) {
			e->acceptProposedAction();
			return;
		}
	}
}

void FontCaseWindow::dropEvent(QDropEvent *e) {
	for (const QUrl &url : e->mimeData()->urls()) {
		if (!url.isLocalFile()) {
			continue;
		}
		const QString path = url.toLocalFile();
		if (fontSuffix(path)) {
			installFiles({ path });
		} else {
			openPath(path);
		}
		e->acceptProposedAction();
		return;
	}
}
