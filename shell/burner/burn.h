#pragma once

/*
 * What the Disc Burner asks a writer to do, and how it reads the writer's
 * progress: xorriso/cdrdao for an optical drive, the disk helper for a USB
 * disk. Keeping the command lines and the progress parsing here lets the
 * tests exercise them without a drive or a window.
 */

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <vector>

enum class BurnDestinationKind { Optical, Usb };

struct BurnDestination {
	BurnDestinationKind kind = BurnDestinationKind::Optical;
	QString device, name, detail, identity;
	quint64 size = 0;
};

struct BurnRequest {
	QString image;
	BurnDestination destination;
	bool verify = true;
	bool eject = true;
};

struct BurnCommand {
	QString program;
	QStringList arguments;
	/* Optical writers put their progress on stderr; the disk helper puts
	 * JSON on stdout and everything else on stderr. */
	bool mergedChannels = false;
};

enum class OpticalImageKind { None, Iso, Cue };

/* ISO 9660/UDF, a CUE sheet, or something an optical writer cannot take. */
OpticalImageKind opticalImageKind(const QString &path);

/* `helper` is zacos9-disk-helper's path; `usePkexec` is false when this
 * program is already root (and in tests). An empty program means the
 * destination and image do not go together. */
BurnCommand burnCommand(const BurnRequest &request, const QString &helper,
	bool usePkexec = true);

/* The disk helper's `list-erasable` answer: eligible USB disks only. */
bool parseUsbDisks(const QByteArray &output, std::vector<BurnDestination> *disks,
	QString *error);

/* One JSON progress line from the disk helper. `fraction` is -1 while the
 * total is unknown. False for a line that is not progress. */
bool parseHelperProgress(const QByteArray &line, QString *phase, double *fraction,
	QString *status);

/* The helper's final answer: written, and verified when it was asked to. */
bool helperFinished(const QByteArray &output, const QString &device, bool verify,
	QString *error);

/* The last "NN%" in a writer's output line, 0..1. */
bool opticalProgress(const QString &line, double *fraction);

class BurnJob : public QObject {
public:
	using Progress = std::function<void(const QString &phase, double fraction,
		const QString &status)>;
	using Finished = std::function<void(bool ok, const QString &error)>;

	explicit BurnJob(QObject *parent = nullptr);
	~BurnJob() override;

	bool start(const BurnRequest &request, const QString &helper, bool usePkexec,
		Progress progress, Finished finished);
	void cancel();
	bool running() const;
	QString commandLine() const { return m_commandLine; }
	QString errorOutput() const { return m_stderr; }
	const BurnRequest &request() const { return m_request; }

private:
	void readStandardOutput();
	void readStandardError();
	void parseOutput(bool final);
	void processFinished(int code, QProcess::ExitStatus status);
	void finish(bool ok, const QString &error);
	void setProgress(double fraction, const QString &status);
	void killGroup(int signal);

	QProcess *m_process = nullptr;
	QTimer *m_killTimer = nullptr;
	BurnRequest m_request;
	BurnCommand m_command;
	QString m_commandLine, m_phase, m_status, m_stderr;
	QByteArray m_stdout, m_line;
	Progress m_progress;
	Finished m_finished;
	double m_fraction = -1;
	bool m_cancelled = false, m_done = false;
};
