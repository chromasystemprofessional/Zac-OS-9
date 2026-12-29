#include "macinstall.h"

#include <QCloseEvent>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLocale>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>

#include "icons.h"
#include "items.h"
#include "macclassic.h"
#include "pixels.h"
#include "platinumshell.h"
#include "programs.h"
#include "tr.h"

#include <algorithm>

static constexpr int W = 460, H = 360;
static constexpr int MARGIN = 16;
static constexpr QRect WELL(MARGIN, 44, W - 2 * MARGIN, 136);
static constexpr int BTN_Y = H - MARGIN - PL_BUTTON_H;
static constexpr uint32_t FACE = GRAY(0xD);
static constexpr uint32_t RED = RGB(0x99, 0x00, 0x00);

static void centred(pl_canvas *c, const QString &s, int baseline, pl_font font = PL_FONT_SYSTEM,
		uint32_t color = C_BLACK) {
	Text t(s, W - 2 * MARGIN - 8, font);
	const int w = t.t->ink_l < 0 ? 0 : t.t->ink_r - t.t->ink_l + 1;
	pl_text(c, t.t, (W - w) / 2 - std::max(0, t.t->ink_l), baseline, color);
}

MacInstallWindow::MacInstallWindow(const QString &file) {
	setWindowTitle(tr9("Mac Classic App Installer"));
	setFixedSize(W, H);
	setAcceptDrops(true);

	m_choose = PanelButton("Choose Installer…", QRect(MARGIN, BTN_Y, 140, PL_BUTTON_H));
	m_install = PanelButton("Install", QRect(W - MARGIN - 90, BTN_Y, 90, PL_BUTTON_H), true);
	m_oldDog = PanelButton("Open in Old Dog",
		QRect(W - MARGIN - 160, BTN_Y, 160, PL_BUTTON_H), true);
	m_done = PanelButton("Done", QRect(W - MARGIN - 90, BTN_Y, 90, PL_BUTTON_H), true);
	m_another = PanelButton("Install Another",
		QRect(W - MARGIN - 90 - 12 - 130, BTN_Y, 130, PL_BUTTON_H));
	m_choose.clicked = [this] { choose(); };
	m_install.clicked = [this] { install(); };
	m_oldDog.clicked = [this] { openInOldDog(); };
	m_done.clicked = [this] { close(); };
	m_another.clicked = [this] {
		m_file.clear();
		m_message.clear();
		m_oldDogOnly = false;
		m_sourceTemp.reset();
		setState(State::Empty);
	};

	m_sweep.setInterval(30);
	m_sweep.callOnTimeout([this] {
		m_sweepPos += 0.03;
		if (m_sweepPos > 1.3) {
			m_sweepPos = -0.3;
		}
		update();
	});

	if (!file.isEmpty()) {
		setFile(file);
	} else {
		setState(State::Empty);
	}
}

MacInstallWindow::~MacInstallWindow() = default;

void MacInstallWindow::setFile(const QString &path) {
	if (path.isEmpty()) {
		return;
	}
	m_sourceTemp.reset();
	QFileInfo info(path);
	if (!info.isFile()) {
		m_file.clear();
		m_message = tr9("That isn't a classic Mac application. Drag a 68K Mac installer here, or choose one.");
		setState(State::Empty);
		return;
	}
	QString candidate = info.absoluteFilePath();
	QString image, entry;
	if (macVolumeImageForPath(candidate, &image, &entry)) {
		QString cache = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
		if (cache.isEmpty()) {
			cache = QDir::homePath() + "/.cache";
		}
		const QString importRoot = cache + "/zacos9/mac-volume-imports";
		if (!QDir().mkpath(importRoot)) {
			m_file.clear();
			m_message = tr9("The installer couldn't be read from the disk image.");
			setState(State::Empty);
			return;
		}
		auto temp = std::make_unique<QTemporaryDir>(importRoot + "/install-XXXXXX");
		QString error;
		if (!temp->isValid() || !extractMacVolumeEntry(image, entry, temp->path(), &error)) {
			m_file.clear();
			m_message = error.isEmpty() ? tr9("The installer couldn't be read from the disk image.")
				: tr9("The installer couldn't be read from the disk image. %1").arg(error);
			setState(State::Empty);
			return;
		}
		const QString extracted = temp->path() + "/" + QFileInfo(entry).fileName();
		if (!QFileInfo(extracted).isFile()) {
			m_file.clear();
			m_message = tr9("The installer couldn't be read from the disk image.");
			setState(State::Empty);
			return;
		}
		candidate = extracted;
		m_sourceTemp = std::move(temp);
		info.setFile(candidate);
	}
	if (!isClassicApplication(candidate)) {
		m_sourceTemp.reset();
		m_file.clear();
		m_message = tr9("That isn't a classic Mac application. Drag a 68K Mac installer here, or choose one.");
		setState(State::Empty);
		return;
	}
	m_file = candidate;
	m_installerName = info.fileName();
	m_message.clear();
	m_oldDogOnly = !isClassicApplication68k(m_file);
	setState(State::Ready);
}

void MacInstallWindow::setState(State state) {
	m_state = state;
	switch (state) {
	case State::Empty:
		m_host.buttons = { &m_choose };
		m_host.defaultButton = &m_choose;
		break;
	case State::Ready:
		if (m_oldDogOnly) {
			m_host.buttons = { &m_choose, &m_oldDog };
			m_host.defaultButton = &m_oldDog;
		} else {
			m_host.buttons = { &m_choose, &m_install };
			m_host.defaultButton = &m_install;
		}
		break;
	case State::Done:
		m_host.buttons = { &m_another, &m_done };
		m_host.defaultButton = &m_done;
		break;
	default:
		m_host.buttons.clear();
		m_host.defaultButton = nullptr;
		break;
	}
	if (state == State::Installing) {
		m_sweepPos = 0;
		m_sweep.start();
	} else {
		m_sweep.stop();
	}
	update();
}

void MacInstallWindow::choose() {
	const QString start = QDir(macClassicRoot()).exists() ? macClassicRoot() : QDir::homePath();
	const QString path = QFileDialog::getOpenFileName(this,
		tr9("Choose a Mac Classic Installer"), start);
	if (!path.isEmpty()) {
		setFile(path);
	}
}

void MacInstallWindow::cancelStaging() {
	if (!m_staging.isEmpty()) {
		QDir(m_staging).removeRecursively();
		m_staging.clear();
	}
}

static void ensureInstallerAliasManager(const QString &path) {
	QByteArray type, creator;
	if (!classicFileInfo(path, &type, &creator) || creator.size() != 4) {
		return;
	}
	const QString directory = QDir::homePath() + "/.executor/Configuration";
	if (!QDir().mkpath(directory)) {
		return;
	}
	const QString config = directory + "/" + QString::fromLatin1(creator.toHex()) + ".ecf";
	if (QFileInfo::exists(config)) {
		return;
	}
	QSaveFile out(config);
	if (out.open(QIODevice::WriteOnly)) {
		out.write("Options = { PretendAlias };\n");
		out.commit();
	}
}

void MacInstallWindow::install() {
	if (m_file.isEmpty()) {
		return;
	}
	m_message.clear();
	m_procErr.clear();
	m_added.clear();
	QString error;
	QString staging;
	if (!prepareMacInstallStaging(m_file, &staging, &error)) {
		m_message = error;
		setState(State::Ready);
		return;
	}
	m_staging = staging;
	m_installerName = QFileInfo(m_file).fileName();
	ensureInstallerAliasManager(m_file);
	if (!programExists("zacos9-executor")) {
		cancelStaging();
		m_message = tr9("Executor 2000 isn't installed. The ZacOS 9 ISO includes it; "
			"from a source checkout, build it with emulation/build-executor.sh.");
		setState(State::Ready);
		return;
	}
	setState(State::Installing);
	m_proc = new QProcess(this);
	QProcess *p = m_proc;
	QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
	env.insert("ZACOS9_EXECUTOR_VOLUME", m_staging);
	env.insert("ZACOS9_EXECUTOR_VOLUME_NAME", "Macintosh HD");
	/* No unrelated HFS images from ~/Classic on the installer's volume. */
	env.insert("ZACOS9_EXECUTOR_DIR", m_staging + "/Applications");
	p->setProcessEnvironment(env);
	p->setStandardOutputFile(QProcess::nullDevice());
	connect(p, &QProcess::readyReadStandardError, this, [this, p] {
		for (const QByteArray &raw : p->readAllStandardError().split('\n')) {
			if (!raw.trimmed().isEmpty()) {
				m_procErr = QString::fromUtf8(raw).trimmed();
			}
		}
	});
	connect(p, &QProcess::finished, this,
		[this, p](int code, QProcess::ExitStatus status) {
			if (m_proc == p) {
				m_proc = nullptr;
			}
			p->deleteLater();
			finished(code, status);
		});
	connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
		if (e != QProcess::FailedToStart) {
			return;
		}
		if (m_proc == p) {
			m_proc = nullptr;
		}
		p->deleteLater();
		cancelStaging();
		m_message = tr9("Executor 2000 couldn't be started.");
		setState(State::Ready);
	});
	p->start(siblingProgram("zacos9-executor"),
		{ "--open", m_staging + "/" + m_installerName });
}

void MacInstallWindow::finished(int code, QProcess::ExitStatus status) {
	QString error;
	const QStringList names = collectMacInstalledApps(m_staging, m_installerName, &error);
	m_staging.clear();
	m_added = names;
	if (!names.isEmpty()) {
		m_message.clear();
	} else if (!error.isEmpty()) {
		m_message = error;
	} else if (status != QProcess::NormalExit || code != 0) {
		m_message = m_procErr.isEmpty()
			? tr9("The installer stopped before finishing (code %1).").arg(code)
			: m_procErr;
	} else {
		m_message = tr9("The installer finished without adding a 68K application to Applications.");
	}
	setState(State::Done);
}

void MacInstallWindow::openInOldDog() {
	if (m_file.isEmpty()) {
		return;
	}
	if (!platinumStartApplication(siblingProgram("zacos9-classic"), { "--open", m_file })) {
		m_message = tr9("Old Dog could not be started.");
		update();
		return;
	}
	close();
}

/* ---- painting ---------------------------------------------------------------------- */

void MacInstallWindow::paintEvent(QPaintEvent *) {
	Pixels px(W, H);
	pl_canvas *c = &px.c;
	pl_fill(c, 0, 0, W - 1, H - 1, FACE);
	panelText(c, tr9("Install a Mac Classic App"), MARGIN, 30);

	pl_fill(c, WELL.left(), WELL.top(), WELL.right(), WELL.bottom(), C_WHITE);
	pl_hline(c, WELL.left(), WELL.right(), WELL.top(), GRAY(0x8));
	pl_vline(c, WELL.left(), WELL.top(), WELL.bottom(), GRAY(0x8));
	pl_hline(c, WELL.left(), WELL.right(), WELL.bottom(), C_WHITE);
	pl_vline(c, WELL.right(), WELL.top(), WELL.bottom(), C_WHITE);
	pl_outline(c, WELL.left() + 1, WELL.top() + 1, WELL.right() - 1, WELL.bottom() - 1, GRAY(0x5));
	if (m_dropHover) {
		for (int k = 2; k <= 3; k++) {
			pl_outline(c, WELL.left() + k, WELL.top() + k, WELL.right() - k, WELL.bottom() - k,
				pl_accent_current().dark);
		}
	}
	const int iconY = WELL.top() + 24;
	pl_image(c, (W - PL_ICON_LARGE) / 2, iconY, pl_icon(PL_ICON_CLASSIC, PL_ICON_LARGE),
		PL_ICON_LARGE, PL_ICON_LARGE);
	if (m_state == State::Empty) {
		centred(c, tr9("Drag a 68K Mac installer here"), iconY + PL_ICON_LARGE + 22);
		centred(c, tr9("or click Choose Installer…"), iconY + PL_ICON_LARGE + 40,
			PL_FONT_VIEWS, GRAY(0x5));
	} else {
		const QFileInfo info(m_file);
		centred(c, info.fileName(), iconY + PL_ICON_LARGE + 22);
		centred(c, QLocale().formattedDataSize(info.size(), 0, QLocale::DataSizeTraditionalFormat),
			iconY + PL_ICON_LARGE + 40, PL_FONT_VIEWS, GRAY(0x5));
	}

	int y = WELL.bottom() + 22;
	auto para = [&](const QString &s, pl_font font = PL_FONT_SYSTEM, uint32_t color = C_BLACK) {
		for (const QString &line : panelWrap(s, W - 2 * MARGIN, font)) {
			panelText(c, line, MARGIN, y, font, color);
			y += 16;
		}
	};
	switch (m_state) {
	case State::Empty:
		para(tr9("Install a 68K Mac application without Mac OS. The installer runs on a "
			"temporary Macintosh HD volume; choose Applications as its destination."));
		break;
	case State::Ready:
		if (m_oldDogOnly) {
			para(tr9("This is a PowerPC classic application. Old Dog can run it in Mac OS."));
			para(tr9("The Mac Classic App Installer installs 68K applications."),
				PL_FONT_VIEWS, GRAY(0x4));
		} else {
			para(tr9("Click Install to run it. In the installer, choose Applications on "
				"Macintosh HD as the destination."));
		}
		break;
	case State::Installing:
		para(tr9("Installing… In the installer, choose Applications on Macintosh HD. "
			"This window waits until the installer quits."));
		break;
	case State::Done:
		if (!m_added.isEmpty()) {
			para(tr9("Installed: %1.").arg(m_added.join(tr9(", "))));
			para(tr9("You'll find it in Applications > Mac Classic Apps."),
				PL_FONT_VIEWS, GRAY(0x4));
		} else if (m_message.isEmpty()) {
			para(tr9("The installer finished."));
		}
		break;
	}
	if (m_state == State::Installing) {
		pl_progress_paint(c, MARGIN, y + 4, W - 2 * MARGIN, m_sweepPos, pl_accent_current());
	}
	if (!m_message.isEmpty() && m_state != State::Done) {
		para(m_message, PL_FONT_SYSTEM, RED);
	} else if (!m_message.isEmpty() && m_state == State::Done) {
		para(m_message, PL_FONT_SYSTEM, m_added.isEmpty() ? RED : C_BLACK);
	}

	m_host.paintControls(c, FACE);
	QPainter p(this);
	px.blit(p);
}

/* ---- input ------------------------------------------------------------------------- */

void MacInstallWindow::mousePressEvent(QMouseEvent *e) {
	if (m_host.hostPress(e)) {
		update();
	}
}

void MacInstallWindow::mouseMoveEvent(QMouseEvent *e) {
	if (m_host.hostMove(e)) {
		update();
	}
}

void MacInstallWindow::mouseReleaseEvent(QMouseEvent *e) {
	if (m_host.hostRelease(e)) {
		update();
	}
}

void MacInstallWindow::keyPressEvent(QKeyEvent *e) {
	if ((e->modifiers() & Qt::ControlModifier) && e->key() == Qt::Key_W) {
		close();
		return;
	}
	if (m_host.hostKey(e)) {
		update();
		return;
	}
	QWidget::keyPressEvent(e);
}

static QString droppedInstaller(const QMimeData *mime) {
	for (const QUrl &url : mime->urls()) {
		if (url.isLocalFile() && isClassicApplication(url.toLocalFile())) {
			return url.toLocalFile();
		}
	}
	return QString();
}

void MacInstallWindow::dragEnterEvent(QDragEnterEvent *e) {
	const bool idle = m_state == State::Empty || m_state == State::Ready || m_state == State::Done;
	if (idle && !droppedInstaller(e->mimeData()).isEmpty()) {
		e->setDropAction(Qt::CopyAction);
		e->accept();
		m_dropHover = true;
		update();
	}
}

void MacInstallWindow::dragLeaveEvent(QDragLeaveEvent *) {
	m_dropHover = false;
	update();
}

void MacInstallWindow::dropEvent(QDropEvent *e) {
	m_dropHover = false;
	const QString path = droppedInstaller(e->mimeData());
	if (!path.isEmpty()) {
		/* Copy, not move: the installer stays where it was. */
		e->setDropAction(Qt::CopyAction);
		e->accept();
		setFile(path);
	}
	update();
}

void MacInstallWindow::closeEvent(QCloseEvent *e) {
	if (m_state == State::Installing) {
		e->ignore();
	} else {
		e->accept();
	}
}
