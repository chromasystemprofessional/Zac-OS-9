#include "burnerwindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QSet>
#include <QUrl>
#include <QWheelEvent>
#include <algorithm>
#include <signal.h>
#include <unistd.h>

#include "alert.h"
#include "items.h"
#include "localvolumes.h"
#include "mediakind.h"
#include "pixels.h"
#include "process.h"
#include "programs.h"
#include "tr.h"

static constexpr int W = 520, H = 360, MARGIN = 16;
static constexpr uint32_t FACE = GRAY(0xD);

static QString sizeText(quint64 bytes) {
	if (bytes >= 1000000000ULL) {
		return QString::number(bytes / 1000000000.0, 'f', 1) + " GB";
	}
	if (bytes >= 1000000ULL) {
		return QString::number(bytes / 1000000.0, 'f', 0) + " MB";
	}
	return QString::number(bytes) + " bytes";
}

BurnerWindow::BurnerWindow(QString image, QString device) {
	setWindowTitle(tr9("Disc Burner"));
	setFixedSize(W, H);
	setAcceptDrops(true);

	m_imageField.rect = QRect(16, 58, 398, PL_EDIT_H);
	m_imageField.enabled = false;
	m_imageField.hint = tr9("The disk image that will be written.");
	m_imageField.edited = [this] { updateButtons(); };

	m_choose = PanelButton(tr9("Choose…"), QRect(424, 58, 80, 20));
	m_choose.hint = tr9("Choose the disk image to write.");
	m_choose.clicked = [this] { chooseImage(); };
	m_refresh = PanelButton(tr9("Refresh"), QRect(424, 82, 80, 20));
	m_refresh.hint = tr9("Look for blank discs and USB disks again.");
	m_refresh.clicked = [this] { fillDestinations(); };

	m_destinations.frame = QRect(16, 104, 488, 92);
	m_destinations.hint = tr9("Where to write the image: a blank disc or a USB disk.");
	m_destinations.picked = [this](int) { updateButtons(); update(); };

	m_verify = PanelCheckbox(tr9("Verify after writing"), QPoint(16, 210));
	m_verify.on = true;
	m_verify.hint = tr9("Read the written data back and compare it with the image.");
	m_eject = PanelCheckbox(tr9("Eject when done"), QPoint(16, 230));
	m_eject.on = true;
	m_eject.hint = tr9("Eject a disc when the write is complete.");

	m_burn = PanelButton(tr9("Burn"), QRect(W - MARGIN - 80, H - 36, 80, 20), true);
	m_burn.hint = tr9("Write the image to the selected disk.");
	m_burn.clicked = [this] { startBurn(); };
	m_cancel = PanelButton(tr9("Cancel"), QRect(W - MARGIN - 80 - 88, H - 36, 80, 20));
	m_cancel.hint = tr9("Stop writing, or close this window.");
	m_cancel.clicked = [this] { cancelBurn(); };

	m_host.buttons = { &m_choose, &m_refresh, &m_burn, &m_cancel };
	m_host.checks = { &m_verify, &m_eject };
	m_host.edits = { &m_imageField };
	m_host.defaultButton = &m_burn;
	m_host.cancelButton = &m_cancel;

	m_sweepTimer.setInterval(50);
	connect(&m_sweepTimer, &QTimer::timeout, this, [this] {
		m_sweep += 0.02;
		if (m_sweep > 1) {
			m_sweep = 0;
		}
		update();
	});

	m_requestedDevice = device;
	if (!image.isEmpty()) {
		setImage(image);
	}
	fillDestinations();
}

BurnerWindow::~BurnerWindow() {
	stopInhibit();
}

void BurnerWindow::stopInhibit() {
	if (!m_inhibit) {
		return;
	}
	if (m_inhibit->state() != QProcess::NotRunning) {
		const qint64 pid = m_inhibit->processId();
		if (pid > 0) {
			::kill(-static_cast<pid_t>(pid), SIGTERM);
		}
		m_inhibit->kill();
	}
	m_inhibit->deleteLater();
	m_inhibit = nullptr;
}

void BurnerWindow::fillDestinations() {
	const int previous = selectedDestination();
	const QString wanted = previous >= 0 && previous < static_cast<int>(m_data.size())
		? m_data[static_cast<size_t>(previous)].device : m_requestedDevice;
	m_data.clear();
	QSet<QString> seen;
	for (const LocalVolume &volume : localVolumes()) {
		if (volume.kind != MediaKind::OpticalBlank || volume.device.isEmpty() ||
				seen.contains(volume.device)) {
			continue;
		}
		BurnDestination disk;
		disk.kind = BurnDestinationKind::Optical;
		disk.device = volume.device;
		disk.name = volume.name.isEmpty() ? tr9("Blank Disc") : volume.name;
		disk.detail = tr9("CD/DVD drive");
		seen.insert(disk.device);
		m_data.push_back(std::move(disk));
	}
	/* A blank disc UDisks has not given a GVolume yet still belongs in the
	 * list; the Finder draws it from the same udev tags. */
	for (const QString &name : QDir("/dev").entryList({ "sr*" }, QDir::System | QDir::Files,
			QDir::Name)) {
		const QString device = "/dev/" + name;
		if (seen.contains(device) || mediaKindForDevice(device) != MediaKind::OpticalBlank) {
			continue;
		}
		BurnDestination disk;
		disk.kind = BurnDestinationKind::Optical;
		disk.device = device;
		disk.name = tr9("Blank Disc");
		disk.detail = tr9("CD/DVD drive");
		seen.insert(device);
		m_data.push_back(std::move(disk));
	}

	HelperOptions options;
	options.asRoot = false;
	bool ok = false;
	QString error;
	const QByteArray usb = runHelper("disk", "disks", tr9("disk"),
		{ "list-erasable" }, &ok, &error, options).toUtf8();
	std::vector<BurnDestination> usbDisks;
	if (ok) {
		ok = parseUsbDisks(usb, &usbDisks, &error);
	}
	if (ok) {
		m_data.insert(m_data.end(), usbDisks.begin(), usbDisks.end());
	}

	QStringList labels;
	std::vector<int> icons;
	for (const BurnDestination &disk : m_data) {
		labels << destinationText(disk);
		icons.push_back(disk.kind == BurnDestinationKind::Optical
			? PL_ICON_OPTICAL : PL_ICON_DISK);
	}
	m_destinations.setItems(labels, icons);
	m_destinations.state.selected = -1;
	int selected = -1;
	for (int i = 0; i < static_cast<int>(m_data.size()); ++i) {
		if (!wanted.isEmpty() && m_data[static_cast<size_t>(i)].device == wanted) {
			selected = i;
			break;
		}
	}
	if (selected < 0 && !m_requestedDevice.isEmpty()) {
		for (int i = 0; i < static_cast<int>(m_data.size()); ++i) {
			if (m_data[static_cast<size_t>(i)].device == m_requestedDevice) {
				selected = i;
				break;
			}
		}
	}
	if (selected < 0 && m_requestedDevice.isEmpty() && !m_data.empty()) {
		if (!m_image.isEmpty()) {
			for (int i = 0; i < static_cast<int>(m_data.size()); ++i) {
				if (destinationAccepts(m_data[static_cast<size_t>(i)])) {
					selected = i;
					break;
				}
			}
		}
		if (selected < 0) {
			selected = 0;
		}
	}
	if (selected >= 0) {
		m_requestedDevice.clear();
	}
	m_destinations.select(selected, false);
	updateStatus();
	if (!m_requestedDevice.isEmpty() && selected < 0) {
		m_status = tr9("The selected drive or disk isn’t available for writing.");
	} else if (!ok && !error.isEmpty()) {
		m_status = tr9("USB disks couldn’t be listed: %1").arg(error);
	}
	updateButtons();
	update();
}

QString BurnerWindow::destinationText(const BurnDestination &destination) const {
	if (destination.kind == BurnDestinationKind::Optical) {
		return tr9("CD/DVD: %1 (%2)").arg(destination.name, destination.device);
	}
	return tr9("USB: %1 — %2 (%3)").arg(destination.name,
		sizeText(destination.size), destination.device);
}

int BurnerWindow::selectedDestination() const {
	const int row = m_destinations.view().selected;
	return row >= 0 && row < static_cast<int>(m_data.size()) ? row : -1;
}

void BurnerWindow::chooseImage() {
	if (m_picking) {
		return;
	}
	m_picking = true;
	updateButtons();
	chooseImageWithPortal();
}

void BurnerWindow::chooseImageWithPortal() {
	static quint64 request = 0;
	const QString handle = QStringLiteral(
		"/org/freedesktop/portal/desktop/request/zacos9_burner/%1_%2")
		.arg(QCoreApplication::applicationPid()).arg(++request);
	QVariantMap options;
	options.insert("multiple", false);
	options.insert("directory", false);
	options.insert("accept_label", tr9("Choose"));
	QDBusMessage message = QDBusMessage::createMethodCall(
		"org.freedesktop.impl.portal.desktop.zacos9",
		"/org/freedesktop/portal/desktop",
		"org.freedesktop.impl.portal.FileChooser", "OpenFile");
	message << QVariant::fromValue(QDBusObjectPath(handle))
		<< QStringLiteral("zacos9-burner")
		<< QString()
		<< tr9("Choose a disk image")
		<< options;
	auto *watcher = new QDBusPendingCallWatcher(
		QDBusConnection::sessionBus().asyncCall(message), this);
	connect(watcher, &QDBusPendingCallWatcher::finished, this,
		[this, watcher](QDBusPendingCallWatcher *call) {
			const QDBusMessage reply = call->reply();
			watcher->deleteLater();
			m_picking = false;
			if (reply.type() == QDBusMessage::ErrorMessage ||
					reply.arguments().size() != 2) {
				chooseImageFallback();
				return;
			}
			const uint response = reply.arguments().at(0).toUInt();
			const QVariantMap results = qdbus_cast<QVariantMap>(reply.arguments().at(1));
			QStringList uris;
			const QVariant value = results.value("uris");
			if (value.canConvert<QStringList>()) {
				uris = value.toStringList();
			} else {
				for (const QVariant &uri : value.toList()) {
					uris << uri.toString();
				}
			}
			if (response == 0 && !uris.isEmpty()) {
				const QUrl url(uris.first());
				if (url.isLocalFile()) {
					setImage(url.toLocalFile());
				} else {
					Alert::ask(tr9("The file chooser returned something that isn’t a local file."),
						"OK", QString());
				}
			} else if (response != 1) {
				chooseImageFallback();
				return;
			}
			updateButtons();
			update();
		});
}

void BurnerWindow::chooseImageFallback() {
	const QString file = QFileDialog::getOpenFileName(this, tr9("Choose a disk image"),
		QDir::homePath(), tr9("Disk images (*.iso *.img *.toast *.cdr *.cue *.bin);;"
			"All files (*)"));
	m_picking = false;
	updateButtons();
	if (!file.isEmpty()) {
		setImage(file);
	}
}

void BurnerWindow::setImage(const QString &path) {
	const QFileInfo info(path);
	if (!info.isFile()) {
		Alert::ask(tr9("“%1” isn’t a file.").arg(path), "OK", QString());
		return;
	}
	if (info.size() <= 0) {
		Alert::ask(tr9("“%1” is empty.").arg(path), "OK", QString());
		return;
	}
	m_image = info.absoluteFilePath();
	m_imageField.setText(m_image);
	updateStatus();
	updateButtons();
	update();
}

QString BurnerWindow::imageProblem() const {
	if (m_image.isEmpty()) {
		return tr9("Choose a disk image first.");
	}
	const QFileInfo info(m_image);
	if (!info.isFile()) {
		return tr9("The image “%1” is no longer there.").arg(m_image);
	}
	const OpticalImageKind kind = opticalImageKind(m_image);
	/* A hybrid ISO can also carry a GPT or an HFS bridge; if its optical
	 * filesystem is there, it is a disc image first. */
	if (kind == OpticalImageKind::None && isMacDiskImage(m_image)) {
		return tr9("Mac disk images are read-only and can’t be written yet.");
	}
	const bool cueSheet = info.suffix().compare("cue", Qt::CaseInsensitive) == 0;
	if (kind == OpticalImageKind::None && cueSheet) {
		return tr9("This CUE/BIN image is incomplete or unsupported.");
	}
	if (kind == OpticalImageKind::None && !isDiskImage(m_image)) {
		return tr9("“%1” isn’t a disk image.").arg(info.fileName());
	}
	return QString();
}

bool BurnerWindow::destinationAccepts(const BurnDestination &destination) const {
	const OpticalImageKind kind = opticalImageKind(m_image);
	if (destination.kind == BurnDestinationKind::Optical) {
		return kind != OpticalImageKind::None;
	}
	const bool cueSheet = QFileInfo(m_image).suffix().compare("cue", Qt::CaseInsensitive) == 0;
	const bool macOnly = kind == OpticalImageKind::None && isMacDiskImage(m_image);
	return !cueSheet && kind != OpticalImageKind::Cue && !macOnly;
}

void BurnerWindow::updateStatus() {
	if (m_image.isEmpty()) {
		m_status = tr9("Choose a disk image to burn, or drag one here.");
		return;
	}
	const QString problem = imageProblem();
	if (!problem.isEmpty()) {
		m_status = problem;
		return;
	}
	const QString name = QFileInfo(m_image).fileName();
	switch (opticalImageKind(m_image)) {
	case OpticalImageKind::Iso:
		m_status = tr9("Ready to burn “%1”.").arg(name);
		break;
	case OpticalImageKind::Cue:
		m_status = tr9("Ready to burn the CUE/BIN image “%1”.").arg(name);
		break;
	case OpticalImageKind::None:
		m_status = tr9("“%1” isn’t an ISO, UDF or CUE/BIN image. It can be written to a USB disk only.")
			.arg(name);
		break;
	}
	if (m_data.empty()) {
		m_status = tr9("Insert a blank disc or connect a USB disk.");
	}
}

void BurnerWindow::updateButtons() {
	const int row = selectedDestination();
	updateStatus();
	if (row >= 0 && !m_busy && imageProblem().isEmpty() &&
			!destinationAccepts(m_data[static_cast<size_t>(row)])) {
		m_status = m_data[static_cast<size_t>(row)].kind == BurnDestinationKind::Optical
			? tr9("This image can only be written to a USB disk.")
			: tr9("This image can only be burned to a disc.");
	}
	const bool ready = !m_busy && !m_picking && imageProblem().isEmpty() && row >= 0 &&
		destinationAccepts(m_data[static_cast<size_t>(row)]);
	m_burn.enabled = ready;
	m_choose.enabled = !m_busy && !m_picking;
	m_refresh.enabled = !m_busy && !m_picking;
	const bool optical = row >= 0 &&
		m_data[static_cast<size_t>(row)].kind == BurnDestinationKind::Optical;
	m_verify.enabled = !m_busy && !m_picking && row >= 0 && !optical;
	m_eject.enabled = !m_busy && !m_picking && optical;
	m_cancel.enabled = true;
}

void BurnerWindow::startBurn() {
	if (m_busy) {
		return;
	}
	const int row = selectedDestination();
	if (row < 0) {
		Alert::ask(tr9("Choose a blank disc or a USB disk first."), "OK", QString());
		return;
	}
	const QString problem = imageProblem();
	if (!problem.isEmpty()) {
		Alert::ask(problem, "OK", QString());
		return;
	}
	const BurnDestination destination = m_data[static_cast<size_t>(row)];
	if (!destinationAccepts(destination)) {
		Alert::ask(tr9("This image can’t be written to that kind of disk."), "OK", QString());
		return;
	}
	QString prompt;
	if (destination.kind == BurnDestinationKind::Optical) {
		prompt = tr9("Burn “%1” to the blank disc in %2? The disc will be written and this cannot be undone.")
			.arg(QFileInfo(m_image).fileName(), destination.device);
	} else {
		prompt = tr9("Erase ALL data on “%1” (%2, %3) and write “%4”? This cannot be undone.")
			.arg(destination.name, sizeText(destination.size), destination.device,
				QFileInfo(m_image).fileName());
	}
	if (Alert::choose(prompt, tr9("Cancel"), QString(),
			destination.kind == BurnDestinationKind::Optical ? tr9("Burn") : tr9("Write"))
			!= Alert::Other) {
		return;
	}

	m_busy = true;
	m_indeterminate = true;
	m_progress = 0;
	m_sweep = 0;
	m_status = destination.kind == BurnDestinationKind::Optical
		? tr9("Writing the disc…") : tr9("Writing the image…");
	m_sweepTimer.start();
	/* A burn can outlast the idle timer; hold off idle and sleep until it
	 * ends. If systemd-inhibit is unavailable the writer still runs. */
	m_inhibit = new QProcess(this);
	m_inhibit->setChildProcessModifier([] { setpgid(0, 0); });
	m_inhibit->start("systemd-inhibit", { "--what=sleep:idle", "--who=Disc Burner",
		"--why=Writing a disc", "--mode=block", "sleep", "infinity" });
	BurnRequest request;
	request.image = m_image;
	request.destination = destination;
	request.verify = m_verify.on;
	request.eject = m_eject.on;
	m_job = new BurnJob(this);
	const bool started = m_job->start(request, rootHelperPath("disk", "disks"),
		geteuid() != 0,
		[this](const QString &, double fraction, const QString &status) {
			m_progress = fraction;
			m_indeterminate = fraction < 0;
			m_status = status;
			update();
		},
		[this](bool ok, const QString &error) { finished(ok, error); });
	if (!started) {
		m_busy = false;
		m_sweepTimer.stop();
	}
	updateButtons();
	update();
}

void BurnerWindow::cancelBurn() {
	if (m_job && m_job->running()) {
		m_job->cancel();
		m_status = tr9("Stopping…");
		update();
		return;
	}
	close();
}

void BurnerWindow::finished(bool ok, const QString &error) {
	const bool optical = m_job &&
		m_job->request().destination.kind == BurnDestinationKind::Optical;
	if (m_job) {
		m_job->deleteLater();
		m_job = nullptr;
	}
	m_busy = false;
	m_indeterminate = false;
	m_progress = ok ? 1 : 0;
	m_sweepTimer.stop();
	stopInhibit();
	if (ok) {
		m_status = optical ? tr9("The disc was written.") : tr9("The image was written.");
		if (!optical && m_verify.on) {
			m_status += " " + tr9("It was verified.");
		}
		Alert::ask(m_status, "OK", QString());
		QTimer::singleShot(1000, this, &BurnerWindow::fillDestinations);
	} else {
		m_status = error;
		Alert::ask(error, "OK", QString());
	}
	updateButtons();
	update();
}

void BurnerWindow::paintEvent(QPaintEvent *) {
	Pixels pixels(W, H);
	auto *c = &pixels.c;
	pl_fill(c, 0, 0, W - 1, H - 1, FACE);
	panelText(c, tr9("Burn a disk image to a CD, DVD or USB disk."), MARGIN, 24, PL_FONT_VIEWS);
	panelText(c, tr9("Image:"), MARGIN, 52);
	panelText(c, tr9("Destination:"), MARGIN, 96);
	m_destinations.paint(c, !m_busy);
	panelText(c, m_status, MARGIN, 258, PL_FONT_SYSTEM, C_BLACK, W - 2 * MARGIN);
	if (m_busy) {
		pl_progress_paint(c, MARGIN, 266, W - 2 * MARGIN,
			m_indeterminate ? m_sweep : m_progress, pl_accent_current());
	}
	pl_fill(c, MARGIN, 306, W - MARGIN, 306, GRAY(0x9));
	m_host.paintControls(c, FACE);
	QPainter painter(this);
	pixels.blit(painter);
}

void BurnerWindow::mousePressEvent(QMouseEvent *event) {
	if (!m_busy && m_destinations.frame.contains(event->position().toPoint())) {
		if (m_destinations.press(event->position().toPoint())) {
			updateButtons();
			update();
			return;
		}
	}
	if (m_host.hostPress(event)) {
		update();
	}
}

void BurnerWindow::mouseMoveEvent(QMouseEvent *event) {
	if (!m_busy && m_destinations.frame.contains(event->position().toPoint())) {
		if (m_destinations.move(event->position().toPoint())) {
			update();
			return;
		}
	}
	if (m_host.hostMove(event)) {
		update();
	}
}

void BurnerWindow::mouseReleaseEvent(QMouseEvent *event) {
	if (!m_busy && m_destinations.frame.contains(event->position().toPoint())) {
		if (m_destinations.release()) {
			updateButtons();
			update();
			return;
		}
	}
	if (m_host.hostRelease(event)) {
		update();
	}
}

void BurnerWindow::wheelEvent(QWheelEvent *event) {
	if (m_destinations.frame.contains(event->position().toPoint()) &&
			m_destinations.wheel(event->position().toPoint(), event->angleDelta().y())) {
		update();
		return;
	}
	QWidget::wheelEvent(event);
}

void BurnerWindow::keyPressEvent(QKeyEvent *event) {
	if (!m_busy && m_destinations.key(event->key(), event->text())) {
		updateButtons();
		update();
		return;
	}
	if (!m_host.hostKey(event)) {
		QWidget::keyPressEvent(event);
	}
	update();
}

void BurnerWindow::closeEvent(QCloseEvent *event) {
	if (m_busy && m_job && m_job->running()) {
		if (Alert::choose(tr9("Stop writing and close? The disc or disk will be incomplete."),
				tr9("Keep Writing"), QString(), tr9("Stop")) != Alert::Other) {
			event->ignore();
			return;
		}
		m_job->cancel();
	}
	event->accept();
}

void BurnerWindow::dragEnterEvent(QDragEnterEvent *event) {
	if (event->mimeData()->hasUrls()) {
		for (const QUrl &url : event->mimeData()->urls()) {
			if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile()) {
				event->acceptProposedAction();
				return;
			}
		}
	}
}

void BurnerWindow::dropEvent(QDropEvent *event) {
	for (const QUrl &url : event->mimeData()->urls()) {
		if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile()) {
			setImage(url.toLocalFile());
			event->acceptProposedAction();
			return;
		}
	}
}
