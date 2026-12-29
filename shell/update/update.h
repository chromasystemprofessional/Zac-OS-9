#pragma once

#include <QList>
#include <QNetworkAccessManager>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <vector>

#include "panelkit.h"
#include "updatecheck.h"

/* An installed ZacOS Extra with a newer release, from its catalog entry
 * and its release repository (the official extras one, or its own). */
struct ExtraUpdate {
	QString package; /* zacos9-extra-steam */
	QString extra;   /* steam */
	QString name;    /* "Steam" from the catalog */
	QString start;   /* the program to start again after updating */
	QString aliasName, aliasApp; /* its catalog Desktop alias, if any */
	QString from, to;/* installed and available versions */
	QString debName, debUrl, sha256;
};

class QNetworkReply;

class UpdateWindow;
/* The post-restart What's New window (zacos9-update --whatsnew): the
 * release notes with buttons that open Theme Files and Appearance. */
void showWhatsNew(QWidget *parent, const QString &version, const QString &notes);
/* The --whatsnew mode: show the installed version's notes once, then
 * record it as seen. No window when there is nothing new to show. */
int whatsnewRun();

/*
 * Software Update, from the Apple menu: one window that checks for a new
 * ZacOS 9 (the newest GitHub release's package set) and for Debian's own
 * updates (apt), lists what it found, and installs it all with one
 * button - the debs through zacos9-appstore-helper install-deb, then
 * Debian's through its upgrade command. See docs/updates.md.
 */
class UpdateWindow : public QWidget {
public:
	UpdateWindow();
	/* Begins checking, once the window is up. */
	void start() { QTimer::singleShot(0, this, [this] { check(); }); }
	/* The daily check (zacos9-update --background, from a user timer): no
	 * window unless there's something to install. */
	bool background = false;
	/* zacos9-update --whitegate: install the WhiteGate firewall, nothing
	 * else (the Security control panel). The release it comes from is
	 * pinned in whitegate.h. */
	bool whitegateOnly = false;

protected:
	void paintEvent(QPaintEvent *) override;
	void mousePressEvent(QMouseEvent *) override;
	void mouseMoveEvent(QMouseEvent *) override;
	void mouseReleaseEvent(QMouseEvent *) override;
	void keyPressEvent(QKeyEvent *) override;
	void closeEvent(QCloseEvent *) override;

private:
	enum class State { Checking, Available, UpToDate, Working, Done, Failed };
	State m_state = State::Checking;

	QString m_headline;
	QStringList m_lines;     /* wrapped detail text */
	QString m_doing;         /* while working: what apt or the download is doing */
	double m_progress = -1;  /* 0..1, or < 0 for a sweep */
	double m_sweepPos = 0;

	/* What the check found. */
	QString m_current;       /* installed zacos9 version */
	Release m_release;       /* valid only if newer than m_current */
	bool m_releaseSameVersion = false; /* m_release is being checked for missing packages */
	std::vector<ReleasePackage> m_missingPackages; /* available from the installed release */
	bool m_installingMissing = false;
	bool m_missingInstalled = false;
	QString m_releaseError;  /* why GitHub couldn't be asked, if it couldn't */
	QString m_missingError;  /* why Executor 2000 couldn't be checked, if it couldn't */
	std::vector<DebianUpdate> m_debian;
	QString m_debianProblem; /* debianCheckProblem(): why "no updates" may be wrong */
	std::vector<InstalledExtra> m_installedExtras;
	std::vector<ExtraUpdate> m_extras;
	QString m_extrasError;
	int m_pendingChecks = 0;
	bool m_zacosUpdated = false;
	QString m_debPath;       /* the release package being downloaded */
	QStringList m_debPaths;  /* the downloaded release set, in package order */
	int m_debIndex = 0;
	QString m_extraPath;     /* the extra being installed */
	int m_extraIndex = 0;
	/* The phases' shares of the progress bar (ZacOS, extras, Debian). */
	double m_zacosFrom = 0, m_zacosSpan = 1;
	double m_extrasFrom = 0, m_extrasSpan = 1;
	double m_debianFrom = 0;

	PanelButton m_primary, m_secondary, m_notes;
	PanelCheckbox m_daily; /* "update-check": daily, unless "never" */
	PanelHost m_host{ this };
	QTimer m_sweep;
	QNetworkAccessManager m_net;
	QNetworkReply *m_reply = nullptr;
	QList<QNetworkReply *> m_extrasReplies;
	QProcess *m_proc = nullptr;
	QString m_procErr;

	void check();
	void checkGitHub();
	/* github.com's release feed and asset page: the way to the same
	 * release when the API refuses this computer (its hourly limit, or a
	 * network that blocks api.github.com). `apiWhy` is what it said. */
	void checkGitHubPage(const QString &apiWhy);
	void checkGitHubAssets();
	/* --whitegate: the pinned release's SHA256SUMS. */
	void checkWhiteGate();
	/* The release repositories of installed extras the catalog still
	 * offers, each once; empty means the official ZacOS Extras one. */
	QStringList extraReleaseRepos() const;
	void checkExtras();
	void checkExtraRepo(const QString &repo);
	void checkExtraRepoPage(const QString &repo, const QString &apiWhy);
	void readExtraReleases(const QString &repo, const QByteArray &json);
	void readExtraReleasesAtom(const QString &repo, const QByteArray &xml);
	void addExtrasProblem(const QString &repo, const QString &why);
	void checkDebian();
	void checkDone();
	void showResults();

	void install();
	void downloadDeb();
	void installDeb();
	void installExtras();
	void installNextExtra();
	void afterZacos();
	void restartExtras(std::function<void()> done);
	void upgradeDebian();
	void finished();
	void failed(const QString &why);

	void setText(const QString &headline, const QString &detail);
	void setButtons(const QString &primary, const QString &secondary);
	void showNotes();	/* Runs a program; `done` gets its exit code, stdout lines go to `line`. */
	void run(const QString &program, const QStringList &args, std::function<void(int)> done,
		std::function<void(const QString &)> line = {});
	/* apt's APT::Status-Fd progress, mapped into [from, to] of the bar. */
	std::function<void(const QString &)> aptProgress(double from, double to);
	void primaryClicked();
	void secondaryClicked();
	bool busy() const { return m_state == State::Working; }
};
