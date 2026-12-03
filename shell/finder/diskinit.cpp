#include "diskinit.h"
#include "tr.h"

#include <QApplication>
#include <QDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QDebug>
#include <QCloseEvent>
#include <QKeyEvent>
#include <QMouseEvent>

#include "alert.h"
#include "localvolumes.h"
#include "pixels.h"
#include "platinumshell.h"
#include "panelkit.h"

bool validDiskLabel(const QString &label) {
	static const QRegularExpression pattern("\\A[A-Za-z0-9 _-]{1,11}\\z");
	return pattern.match(label).hasMatch() && label == label.trimmed() &&
		label.toUpper() != "NO NAME";
}

#ifndef ZACOS9_DISK_HELPER
#define ZACOS9_DISK_HELPER "/usr/libexec/zacos9/zacos9-disk-helper"
#endif

bool parseInitializationDisks(const QByteArray &data,
		std::vector<InitializationDisk> *disks, QString *error) {
	QJsonParseError parseError;
	const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
	const QJsonObject root = document.object();
	if (parseError.error != QJsonParseError::NoError || !document.isObject() ||
			root.value("version").toInt() != 1 || !root.value("disks").isArray()) {
		*error = "Invalid disk helper response: " + parseError.errorString();
		return false;
	}
	std::vector<InitializationDisk> result;
	QSet<QString> devices;
	const QRegularExpression devicePattern("\\A/dev/[A-Za-z0-9_-]+\\z");
	for (const QJsonValue &value : root.value("disks").toArray()) {
		const QJsonObject object = value.toObject();
		InitializationDisk disk;
		disk.device = object.value("device").toString();
		disk.identity = object.value("identity").toString();
		disk.name = object.value("name").toString();
		const double size = object.value("size").toDouble();
		if (!value.isObject() || !devicePattern.match(disk.device).hasMatch() ||
				devices.contains(disk.device) ||
				(object.value("eligible").toBool() && disk.identity.isEmpty()) ||
				disk.identity.size() > 1024 || disk.name.isEmpty() || size < 0 ||
				size > 9007199254740991.0 || size != static_cast<quint64>(size) ||
				!object.value("unreadable").isBool() || !object.value("eligible").isBool() ||
				!object.value("children").isArray()) {
			*error = "Invalid disk identity or properties in disk helper response.";
			return false;
		}
		disk.size = static_cast<quint64>(size);
		disk.unreadable = object.value("unreadable").toBool();
		disk.eligible = object.value("eligible").toBool();
		for (const QJsonValue &child : object.value("children").toArray()) {
			if (!child.isString() || !devicePattern.match(child.toString()).hasMatch()) {
				*error = "Invalid disk child in disk helper response.";
				return false;
			}
			disk.children << child.toString();
		}
		devices.insert(disk.device);
		result.push_back(std::move(disk));
	}
	*disks = std::move(result);
	return true;
}

DiskInitialization::DiskInitialization(Interface interface, QString helper,
		QString authorizer, QString ejector, QObject *parent)
	: QObject(parent), m_interface(std::move(interface)), m_helper(std::move(helper)),
	m_authorizer(std::move(authorizer)), m_ejector(std::move(ejector)) {
	m_scanTimer.setInterval(3000);
	connect(&m_scanTimer, &QTimer::timeout, this, &DiskInitialization::scan);
}

void DiskInitialization::start() {
	m_scanTimer.start();
	QTimer::singleShot(3000, this, &DiskInitialization::scan);
}

void DiskInitialization::mountFailed(const QString &device) {
	m_failed.insert(device);
	QTimer::singleShot(500, this, &DiskInitialization::scan);
}

void DiskInitialization::eraseDevice(const QString &device, const QString &volumeName) {
	if (m_scanning || m_presenting || m_operating) {
		report(tr9("A disk check or operation is already in progress. Please try again."));
		return;
	}
	m_operating = true;
	run(m_helper, { "list-erasable" }, 15000,
		[this, device, volumeName](const QByteArray &out, const QString &failure) {
			QString error = failure;
			std::vector<InitializationDisk> disks;
			if (error.isEmpty()) {
				parseInitializationDisks(out, &disks, &error);
			}
			for (InitializationDisk disk : disks) {
				if (disk.device != device && !disk.children.contains(device)) {
					continue;
				}
				if (!disk.eligible) {
					break;
				}
				disk.name = tr9("%1 on %2").arg(volumeName.left(80), disk.name);
				m_presenting = true;
				const bool confirmed = confirmFormat(disk);
				m_presenting = false;
				if (confirmed) {
					revalidate(disk, Erase);
				} else {
					m_operating = false;
				}
				return;
			}
			m_operating = false;
			report(error.isEmpty() ? tr9("This disk cannot be erased. Select a writable USB disk that is not system, encrypted, or otherwise protected storage.") : error);
		});
}

void DiskInitialization::report(const QString &message) {
	qWarning().noquote() << "zacos9-finder:" << message;
	m_interface.error(message);
}

bool DiskInitialization::confirmFormat(InitializationDisk &disk) {
	const auto label = m_interface.label(disk);
	if (!label) {
		return false;
	}
	if (!validDiskLabel(*label)) {
		report(tr9("Invalid disk name. Use 1-11 ASCII letters, numbers, spaces, hyphens or underscores, without surrounding spaces. NO NAME is reserved."));
		return false;
	}
	disk.label = *label;
	return m_interface.confirm(disk);
}

void DiskInitialization::run(const QString &program, const QStringList &args, int timeout,
		std::function<void(const QByteArray &, const QString &)> finished) {
	auto *process = new QProcess(this);
	auto *timer = new QTimer(process);
	timer->setSingleShot(true);
	connect(timer, &QTimer::timeout, process, [process] {
		process->setProperty("timedOut", true);
		process->kill();
	});
	connect(process, &QProcess::errorOccurred, this,
		[process, finished](QProcess::ProcessError error) {
			if (error == QProcess::FailedToStart) {
				finished({}, tr9("Could not start disk operation: %1").arg(process->errorString()));
				process->deleteLater();
			}
		});
	connect(process, &QProcess::finished, this,
		[process, finished](int code, QProcess::ExitStatus status) {
			QString error = QString::fromUtf8(process->readAllStandardError()).trimmed();
			if (process->property("timedOut").toBool()) {
				error = tr9("The disk operation timed out. The disk may be partially initialized.");
			} else if (status != QProcess::NormalExit || code != 0) {
				if (error.isEmpty()) {
					error = tr9("The disk operation failed (exit %1).").arg(code);
				}
			} else {
				error.clear();
			}
			finished(process->readAllStandardOutput(), error);
			process->deleteLater();
		});
	process->start(program, args);
	timer->start(timeout);
}

void DiskInitialization::scan() {
	if (m_scanning || m_presenting || m_operating) {
		return;
	}
	m_scanning = true;
	run(m_helper, { "list" }, 15000, [this](const QByteArray &out, const QString &failure) {
		QString error = failure;
		std::vector<InitializationDisk> disks;
		if (error.isEmpty()) {
			parseInitializationDisks(out, &disks, &error);
		}
		if (!error.isEmpty()) {
			m_scanning = false;
			if (error != m_lastEraseError) {
				qWarning().noquote() << "zacos9-finder: Could not check inserted USB disks:" << error;
			}
			m_lastScanError = error;
			return;
		}
		m_lastScanError.clear();
		run(m_helper, { "list-erasable" }, 15000,
			[this, disks](const QByteArray &catalog, const QString &failure) {
				m_scanning = false;
				QString error = failure;
				std::vector<InitializationDisk> candidates;
				if (error.isEmpty()) {
					parseInitializationDisks(catalog, &candidates, &error);
				}
				QSet<QString> available;
				if (!error.isEmpty()) {
					if (error != m_lastScanError) {
						qWarning().noquote() << "zacos9-finder: Could not check erasable USB disks:" << error;
					}
					m_lastEraseError = error;
				} else {
					m_lastEraseError.clear();
					for (const auto &disk : candidates) {
						if (disk.eligible) {
							available.insert(disk.device);
							for (const QString &child : disk.children) {
								available.insert(child);
							}
						}
					}
				}
				if (available != m_erasable) {
					m_erasable = available;
					m_interface.availabilityChanged();
				}
				acceptDisks(disks);
			});
	});
}

void DiskInitialization::acceptDisks(const std::vector<InitializationDisk> &disks) {
	QSet<QString> present, devices;
	for (const InitializationDisk &disk : disks) {
		if (!disk.identity.isEmpty()) {
			present.insert(disk.identity);
		}
		devices.insert(disk.device);
		for (const QString &child : disk.children) {
			devices.insert(child);
		}
	}
	m_seen.intersect(present);
	m_failed.intersect(devices);
	for (InitializationDisk disk : disks) {
		bool failed = m_failed.contains(disk.device);
		for (const QString &child : disk.children) {
			failed = failed || m_failed.contains(child);
		}
		if (!disk.eligible || (!disk.unreadable && !failed) || m_seen.contains(disk.identity)) {
			continue;
		}
		m_seen.insert(disk.identity);
		m_presenting = true;
		const Choice choice = m_interface.choose(disk);
		bool confirmed = choice != Initialize || confirmFormat(disk);
		m_presenting = false;
		if (choice != Ignore && confirmed) {
			revalidate(disk, choice);
			return;
		}
	}
}

void DiskInitialization::revalidate(const InitializationDisk &disk, Choice choice) {
	m_operating = true;
	run(m_helper, { choice == Erase ? "list-erasable" : "list" }, 15000,
		[this, disk, choice](const QByteArray &out, const QString &failure) {
			QString error = failure;
			std::vector<InitializationDisk> disks;
			if (error.isEmpty()) {
				parseInitializationDisks(out, &disks, &error);
			}
			for (const InitializationDisk &current : disks) {
				if (current.device == disk.device && current.identity == disk.identity && current.eligible) {
					operate(disk, choice);
					return;
				}
			}
			m_operating = false;
			report(error.isEmpty() ? tr9("The disk was removed, changed, or is now in use. Nothing was erased.") : error);
		});
}

void DiskInitialization::operate(const InitializationDisk &disk, Choice choice) {
	if (choice == Erase) {
		m_interface.inhibitMount(disk.device, true);
	}
	m_interface.busy(true);
	const bool format = choice == Initialize || choice == Erase;
	const QString program = format ? m_authorizer : m_ejector;
	const QStringList args = format
		? QStringList{ m_helper, choice == Erase ? "erase" : "initialize", disk.device, disk.identity, disk.label }
		: QStringList{ "power-off", "--block-device", disk.device };
	run(program, args, 300000,
		[this, choice, disk](const QByteArray &out, const QString &failure) {
			if (choice == Erase) {
				m_interface.inhibitMount(disk.device, false);
			}
			m_interface.busy(false);
			m_operating = false;
			QString error = failure;
			if (error.isEmpty() && (choice == Initialize || choice == Erase)) {
				const QJsonDocument response = QJsonDocument::fromJson(out);
				const QJsonObject object = response.object();
				if (!response.isObject() || object.value("version").toInt() != 1 ||
						object.value("device").toString() != disk.device ||
						object.value("initialized") != QJsonValue(true)) {
					error = tr9("The disk helper did not confirm successful initialization. Check the disk before using it.");
				}
			}
			if (!error.isEmpty()) {
				report(error);
			} else if (choice == Initialize || choice == Erase) {
				m_failed.clear();
				m_interface.initialized(disk.device);
			}
		});
}

namespace {
DiskInitialization *diskController = nullptr;

class DiskLabelDialog : public QDialog {
public:
	explicit DiskLabelDialog(const InitializationDisk &disk) {
		setWindowTitle(tr9("Name the Disk"));
		setFixedSize(420, 178);
		m_name.rect = QRect(90, 49, 305, PL_EDIT_H);
		m_name.setText(disk.label);
		m_name.selectAll();
		m_cancel = PanelButton("Cancel", QRect(225, 140, 80, PL_BUTTON_H));
		m_continue = PanelButton("Continue", QRect(317, 140, 80, PL_BUTTON_H), true);
		m_cancel.clicked = [this] { reject(); };
		m_continue.clicked = [this] {
			if (validDiskLabel(m_name.text)) {
				accept();
			}
		};
		m_name.edited = [this] {
			m_continue.enabled = validDiskLabel(m_name.text);
			update();
		};
		m_host.buttons = { &m_cancel, &m_continue };
		m_host.edits = { &m_name };
		m_host.defaultButton = &m_continue;
		m_host.cancelButton = &m_cancel;
		m_host.setFocus(&m_name);
	}
	QString label() const { return m_name.text; }
protected:
	void showEvent(QShowEvent *event) override {
		QDialog::showEvent(event);
		platinumSetFrameStyle(this, FrameStyle::MovableModal);
	}
	void paintEvent(QPaintEvent *) override {
		Pixels px(width(), height());
		pl_fill(&px.c, 0, 0, width() - 1, height() - 1, GRAY(0xD));
		panelText(&px.c, tr9("Enter a name for the new FAT32 disk:"), 16, 28);
		panelLabel(&px.c, "Name:", 82, 64);
		panelText(&px.c, "1-11 ASCII letters, numbers, spaces, - or _.", 16, 95, PL_FONT_VIEWS);
		panelText(&px.c, tr9("No surrounding spaces. NO NAME is reserved."), 16, 111, PL_FONT_VIEWS);
		if (!validDiskLabel(m_name.text)) {
			panelText(&px.c, tr9("Please enter a valid disk name."), 16, 127, PL_FONT_VIEWS, RGB(0x99, 0, 0));
		}
		m_host.paintControls(&px.c, GRAY(0xD));
		QPainter painter(this);
		px.blit(painter);
	}
	void mousePressEvent(QMouseEvent *event) override { m_host.hostPress(event); update(); }
	void mouseMoveEvent(QMouseEvent *event) override { m_host.hostMove(event); update(); }
	void mouseReleaseEvent(QMouseEvent *event) override { m_host.hostRelease(event); update(); }
	void keyPressEvent(QKeyEvent *event) override {
		if (!m_host.hostKey(event)) {
			QDialog::keyPressEvent(event);
		}
		update();
	}
private:
	PanelEdit m_name;
	PanelButton m_cancel, m_continue;
	PanelHost m_host{ this };
};

class DiskBusy : public QDialog {
public:
	DiskBusy() {
		setWindowTitle(tr9("Disk Initialization"));
		setFixedSize(390, 90);
		setWindowModality(Qt::ApplicationModal);
	}
protected:
	void reject() override {}
	void closeEvent(QCloseEvent *event) override;
	void showEvent(QShowEvent *event) override {
		QDialog::showEvent(event);
		platinumSetFrameStyle(this, FrameStyle::MovableModal);
	}
	void paintEvent(QPaintEvent *) override {
		Pixels pixels(width(), height());
		pl_fill(&pixels.c, 0, 0, width() - 1, height() - 1, GRAY(0xD));
		Text message(tr9("Working on the disk. Please do not remove it."), 370, PL_FONT_SYSTEM);
		pl_text(&pixels.c, message.t, 10, 35, C_BLACK);
		QPainter painter(this);
		pixels.blit(painter);
	}
};
}

void DiskBusy::closeEvent(QCloseEvent *event) {
	event->ignore();
}

std::optional<QString> diskLabelPrompt(const InitializationDisk &disk) {
	DiskLabelDialog dialog(disk);
	return dialog.exec() == QDialog::Accepted ? std::optional<QString>(dialog.label()) : std::nullopt;
}

void diskInitializationStart(std::function<void()> availabilityChanged) {
	/* Tests run on a developer's machine too: an empty helper turns the
	 * host's USB disks off instead of offering to erase one over the
	 * window under test. */
	const QString helper = qEnvironmentVariableIsSet("ZACOS9_DISK_HELPER")
		? qEnvironmentVariable("ZACOS9_DISK_HELPER")
		: QStringLiteral(ZACOS9_DISK_HELPER);
	if (helper.isEmpty()) {
		return;
	}
	auto *busy = new DiskBusy;
	busy->setParent(nullptr);
	DiskInitialization::Interface interface;
	interface.choose = [](const InitializationDisk &disk) {
		const QString size = QString::number(disk.size / 1000000000.0, 'f', 1) + " GB";
		const auto choice = Alert::choose(
			tr9("This USB disk cannot be read: %1 (%2, %3). Initialize will erase the entire disk and "
				"format it as FAT32.").arg(disk.name.left(80), size, disk.device),
			tr9("Eject"), tr9("Ignore"), tr9("Initialize"));
		return choice == Alert::Ok ? DiskInitialization::Eject :
			choice == Alert::Other ? DiskInitialization::Initialize : DiskInitialization::Ignore;
	};
	interface.confirm = [](const InitializationDisk &disk) {
		return Alert::choose(tr9("Erase ALL files and partitions on %1 (%2 GB, %3)? This cannot be undone. "
			"Every volume on this USB disk will be erased, not just the selected volume. The disk will "
			"become %4 (FAT32). Close files on it before continuing.")
			.arg(disk.name.left(80), QString::number(disk.size / 1000000000.0, 'f', 1), disk.device, disk.label),
			tr9("Cancel"), QString(), tr9("Erase")) == Alert::Other;
	};
	interface.error = [](const QString &error) { Alert::ask(error, "OK", QString()); };
	interface.busy = [busy](bool active) { active ? busy->show() : busy->hide(); };
	interface.initialized = [](const QString &device) {
		localVolumeMountDevice(device);
		QTimer::singleShot(1500, qApp, [device] { localVolumeMountDevice(device); });
		Alert::ask(tr9("The disk has been initialized as FAT32 with the name you entered. It will appear on the desktop when mounted."),
			"OK", QString());
	};
	interface.availabilityChanged = std::move(availabilityChanged);
	interface.inhibitMount = localVolumeInhibitMount;
	interface.label = diskLabelPrompt;
	auto *controller = new DiskInitialization(std::move(interface),
		helper, "pkexec", "udisksctl", qApp);
	diskController = controller;
	localVolumesOnMountFailed([controller](const QString &device) { controller->mountFailed(device); });
	controller->start();
	QObject::connect(qApp, &QCoreApplication::aboutToQuit, busy, &QObject::deleteLater);
}

bool diskCanEraseVolume(const QString &mountPath) {
	return diskController && diskController->canEraseDevice(localVolumeUsbDevice(mountPath));
}

void diskEraseVolume(const QString &mountPath, const QString &volumeName) {
	const QString device = localVolumeUsbDevice(mountPath);
	if (device.isEmpty() || !diskController) {
		Alert::ask(tr9("Select a mounted USB disk to erase. Internal and system disks cannot be erased here."),
			"OK", QString());
		return;
	}
	diskController->eraseDevice(device, volumeName);
}
