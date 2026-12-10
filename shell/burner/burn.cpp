#include "burn.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <algorithm>
#include <signal.h>
#include <unistd.h>

#include "cueimage.h"
#include "tr.h"

static QByteArray readAt(const QString &path, qint64 offset, int size) {
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly) || !file.seek(offset)) {
		return {};
	}
	return file.read(size);
}

OpticalImageKind opticalImageKind(const QString &path) {
	const QFileInfo info(path);
	if (info.suffix().compare("cue", Qt::CaseInsensitive) == 0) {
		const CueImage cue = cueImageInfo(path);
		return cue.hasTracks && cue.error.isEmpty()
			? OpticalImageKind::Cue : OpticalImageKind::None;
	}
	if (!info.isFile() || info.size() < 34 * 1024) {
		return OpticalImageKind::None;
	}
	if (readAt(path, 32769, 5) == "CD001") {
		return OpticalImageKind::Iso;
	}
	if (readAt(path, 32768, 5) == "BEA01" ||
			readAt(path, 34816, 5) == "NSR02" ||
			readAt(path, 34816, 5) == "NSR03") {
		return OpticalImageKind::Iso;
	}
	return OpticalImageKind::None;
}

bool parseUsbDisks(const QByteArray &output, std::vector<BurnDestination> *disks,
		QString *error) {
	QJsonParseError parseError;
	const QJsonDocument document = QJsonDocument::fromJson(output, &parseError);
	const QJsonObject root = document.object();
	if (parseError.error != QJsonParseError::NoError || !document.isObject() ||
			root.value("version").toInt() != 1 || !root.value("disks").isArray()) {
		*error = "The disk helper returned an invalid list of USB disks.";
		return false;
	}
	static const QRegularExpression devicePattern("\\A/dev/[A-Za-z0-9_-]+\\z");
	std::vector<BurnDestination> result;
	for (const QJsonValue &value : root.value("disks").toArray()) {
		const QJsonObject object = value.toObject();
		if (!value.isObject() || !object.value("eligible").toBool()) {
			continue;
		}
		BurnDestination disk;
		disk.kind = BurnDestinationKind::Usb;
		disk.device = object.value("device").toString();
		disk.identity = object.value("identity").toString();
		disk.name = object.value("name").toString();
		const double size = object.value("size").toDouble();
		if (!devicePattern.match(disk.device).hasMatch() || disk.identity.isEmpty() ||
				disk.identity.size() > 1024 || disk.name.isEmpty() || size < 0 ||
				size > 9007199254740991.0 || size != static_cast<quint64>(size)) {
			*error = "The disk helper returned an invalid USB disk.";
			return false;
		}
		disk.size = static_cast<quint64>(size);
		disk.detail = "USB disk";
		result.push_back(std::move(disk));
	}
	*disks = std::move(result);
	error->clear();
	return true;
}

BurnCommand burnCommand(const BurnRequest &request, const QString &helper, bool usePkexec) {
	BurnCommand command;
	if (request.image.isEmpty()) {
		return command;
	}
	if (request.destination.kind == BurnDestinationKind::Optical) {
		switch (opticalImageKind(request.image)) {
		case OpticalImageKind::Iso:
			command.program = "xorriso";
			command.arguments = { "-as", "cdrecord", "-v",
				"dev=" + request.destination.device };
			if (request.eject) {
				command.arguments << "-eject";
			}
			command.arguments << request.image;
			command.mergedChannels = true;
			return command;
		case OpticalImageKind::Cue:
			command.program = "cdrdao";
			command.arguments = { "write", "--device", request.destination.device };
			if (request.eject) {
				command.arguments << "--eject";
			}
			command.arguments << request.image;
			command.mergedChannels = true;
			return command;
		case OpticalImageKind::None:
			return command;
		}
	}
	if (request.destination.kind == BurnDestinationKind::Usb) {
		if (helper.isEmpty() || request.destination.identity.isEmpty() ||
				request.destination.device.isEmpty()) {
			return command;
		}
		command.program = usePkexec ? "pkexec" : helper;
		if (usePkexec) {
			command.arguments << helper;
		}
		command.arguments << "write-image" << request.destination.device
			<< request.destination.identity << request.image;
		if (request.verify) {
			command.arguments << "verify";
		}
	}
	return command;
}

bool parseHelperProgress(const QByteArray &line, QString *phase, double *fraction,
		QString *status) {
	const QJsonDocument document = QJsonDocument::fromJson(line.trimmed());
	if (!document.isObject()) {
		return false;
	}
	const QJsonObject object = document.object();
	if (object.value("version").toInt() != 1 || object.contains("written")) {
		return false;
	}
	const QString name = object.value("phase").toString();
	const double total = object.value("total").toDouble();
	const double done = object.value("done").toDouble();
	if (name.isEmpty() || total <= 0 || done < 0) {
		return false;
	}
	*phase = name;
	if (name == "syncing" || name == "finishing") {
		/* The bytes are in the block layer's cache but not yet on the
		 * medium; a determinate 100% would sit there for a long time. */
		*fraction = -1;
		*status = name == "syncing" ? tr9("Flushing to the disk…") : tr9("Finishing…");
		return true;
	}
	*fraction = std::clamp(done / total, 0.0, 1.0);
	const QString verb = name == "verifying" ? tr9("Verifying") : tr9("Writing");
	*status = tr9("%1… %2%").arg(verb).arg(static_cast<int>(*fraction * 100));
	return true;
}

bool helperFinished(const QByteArray &output, const QString &device, bool verify,
		QString *error) {
	QJsonObject finalObject;
	for (const QByteArray &raw : output.split('\n')) {
		const QJsonDocument document = QJsonDocument::fromJson(raw.trimmed());
		if (document.isObject() && document.object().contains("written")) {
			finalObject = document.object();
		}
	}
	if (finalObject.isEmpty()) {
		*error = "The disk helper did not confirm that the image was written. Check the disk before using it.";
		return false;
	}
	if (finalObject.value("version").toInt() != 1 ||
			finalObject.value("device").toString() != device ||
			finalObject.value("written").toBool() != true) {
		*error = "The disk helper reported an unexpected result. Check the disk before using it.";
		return false;
	}
	if (verify && finalObject.value("verified").toBool() != true) {
		*error = "The image was written, but it could not be verified.";
		return false;
	}
	error->clear();
	return true;
}

bool opticalProgress(const QString &line, double *fraction) {
	static const QRegularExpression percent("(\\d{1,3})%");
	QRegularExpressionMatch last;
	for (auto it = percent.globalMatch(line); it.hasNext();) {
		last = it.next();
	}
	if (!last.hasMatch()) {
		return false;
	}
	const int value = last.captured(1).toInt();
	*fraction = std::clamp(value / 100.0, 0.0, 1.0);
	return true;
}

BurnJob::BurnJob(QObject *parent) : QObject(parent) {
	m_killTimer = new QTimer(this);
	m_killTimer->setSingleShot(true);
	connect(m_killTimer, &QTimer::timeout, this, [this] {
		if (m_process && m_process->state() != QProcess::NotRunning) {
			killGroup(SIGKILL);
			m_process->kill();
		}
	});
}

BurnJob::~BurnJob() {
	if (m_process && m_process->state() != QProcess::NotRunning) {
		m_process->kill();
	}
}

bool BurnJob::start(const BurnRequest &request, const QString &helper, bool usePkexec,
		Progress progress, Finished finished) {
	m_request = request;
	m_progress = std::move(progress);
	m_finished = std::move(finished);
	m_command = burnCommand(request, helper, usePkexec);
	if (m_command.program.isEmpty()) {
		finish(false, "This image cannot be written to that disk.");
		return false;
	}
	m_commandLine = m_command.program + " " + m_command.arguments.join(' ');
	m_process = new QProcess(this);
	m_process->setProcessChannelMode(m_command.mergedChannels
		? QProcess::MergedChannels : QProcess::SeparateChannels);
	/* pkexec's child is the helper, so a cancel can reach it by killing
	 * the process group rather than only pkexec itself. */
	m_process->setChildProcessModifier([] { setpgid(0, 0); });
	connect(m_process, &QProcess::readyReadStandardOutput,
		this, &BurnJob::readStandardOutput);
	connect(m_process, &QProcess::readyReadStandardError,
		this, &BurnJob::readStandardError);
	connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
		this, &BurnJob::processFinished);
	connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
		if (error == QProcess::FailedToStart) {
			finish(false, "The writer couldn’t be started. Check that xorriso, cdrdao or the disk helper is installed.");
		}
	});
	m_process->start(m_command.program, m_command.arguments);
	return true;
}

void BurnJob::readStandardOutput() {
	if (!m_process) {
		return;
	}
	const QByteArray chunk = m_process->readAllStandardOutput();
	m_stdout += chunk;
	if (m_stdout.size() > 1024 * 1024) {
		m_stdout = m_stdout.right(512 * 1024);
	}
	if (m_command.mergedChannels) {
		parseOutput(false);
		return;
	}
	m_line += chunk;
	for (;;) {
		const int newline = m_line.indexOf('\n');
		if (newline < 0) {
			break;
		}
		const QByteArray line = m_line.left(newline);
		m_line.remove(0, newline + 1);
		QString phase, status;
		double fraction = 0;
		if (parseHelperProgress(line, &phase, &fraction, &status)) {
			m_phase = phase;
			setProgress(fraction, status);
		}
	}
}

void BurnJob::readStandardError() {
	if (!m_process) {
		return;
	}
	const QByteArray chunk = m_process->readAllStandardError();
	m_stderr += QString::fromUtf8(chunk);
	if (m_stderr.size() > 64 * 1024) {
		m_stderr = m_stderr.right(32 * 1024);
	}
	if (m_command.mergedChannels) {
		parseOutput(false);
	}
}

void BurnJob::parseOutput(bool final) {
	if (m_command.mergedChannels) {
		double fraction = 0;
		m_phase = "writing";
		if (opticalProgress(m_stdout.right(8192), &fraction)) {
			setProgress(fraction, "Writing disc…");
		} else if (!final) {
			setProgress(-1, "Writing disc…");
		}
	}
}

void BurnJob::processFinished(int code, QProcess::ExitStatus status) {
	if (!m_process || m_done) {
		return;
	}
	readStandardOutput();
	readStandardError();
	if (m_cancelled) {
		finish(false, "Writing was stopped. The disc or disk is incomplete.");
		return;
	}
	if (status == QProcess::CrashExit || code != 0) {
		QString error = m_command.mergedChannels
			? QString::fromUtf8(m_stdout).trimmed() : m_stderr.trimmed();
		error = error.section('\n', -1);
		if (error.isEmpty()) {
			error = QString("The writer stopped with status %1.").arg(code);
		}
		finish(false, error);
		return;
	}
	if (m_command.mergedChannels) {
		setProgress(1, "Disc written.");
		finish(true, QString());
		return;
	}
	QString error;
	if (!helperFinished(m_stdout, m_request.destination.device,
			m_request.verify, &error)) {
		finish(false, error);
		return;
	}
	setProgress(1, m_request.verify ? "Written and verified." : "Written.");
	finish(true, QString());
}

void BurnJob::setProgress(double fraction, const QString &status) {
	m_fraction = fraction;
	m_status = status;
	if (m_progress) {
		m_progress(m_phase, fraction, status);
	}
}

void BurnJob::finish(bool ok, const QString &error) {
	if (m_done) {
		return;
	}
	m_done = true;
	m_killTimer->stop();
	if (m_finished) {
		m_finished(ok, error);
	}
}

void BurnJob::killGroup(int signal) {
	if (!m_process) {
		return;
	}
	const qint64 pid = m_process->processId();
	if (pid > 0) {
		::kill(-static_cast<pid_t>(pid), signal);
	}
}

void BurnJob::cancel() {
	if (m_done || !m_process || m_process->state() == QProcess::NotRunning) {
		return;
	}
	m_cancelled = true;
	setProgress(-1, "Stopping…");
	/* The writer and, under pkexec, the helper are in the process group
	 * set by setChildProcessModifier(). */
	killGroup(SIGTERM);
	m_process->terminate();
	m_killTimer->start(3000);
}

bool BurnJob::running() const {
	return m_process && m_process->state() != QProcess::NotRunning && !m_done;
}
