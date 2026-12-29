#include "update.h"
#include "platinumshell.h"
#include <cstring>
#include <QApplication>

#include <QCloseEvent>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QRegularExpression>
#include <QStandardPaths>
#include <memory>

#include "icons.h"
#include "pixels.h"
#include "settings.h"
#include "storeclient.h"
#include "tr.h"
#include "whitegate.h"

static constexpr int W = 420, H = 150;
static constexpr int TEXT_X = 60, TEXT_W = W - TEXT_X - 14;
static constexpr int BUTTON_W = 96; /* room for longer words, such as Japanese, inside the default ring */
static constexpr uint32_t FACE = GRAY(0xD);
static const QString PACKAGE = QStringLiteral("zacos9");
static const QString WHITEGATE = QStringLiteral("whitegate");

/* Why a GitHub request failed, in words for the window. Qt's own message
 * stops at "server replied: " for an HTTP error over HTTP/2, which says
 * nothing about what happened. */
static QString replyProblem(QNetworkReply *reply) {
	const QString problem = githubProblem(
		reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
		reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toByteArray(),
		reply->rawHeader("X-RateLimit-Remaining"));
	return problem.isEmpty() ? reply->errorString() : problem;
}

/* What's New: the release notes in a scrolling list, Platinum style.
 * `actions` adds the post-restart buttons that open Theme Files and the
 * Appearance panel's Themes tab. */
class NotesDialog : public QDialog {
public:
	NotesDialog(QWidget *parent, const QString &title, const QString &notes, bool actions)
		: QDialog(parent), m_title(title) {
		setWindowTitle(title);
		setFixedSize(NW, NH);
		m_list.frame = QRect(14, 36, NW - 28, 13 * PL_LIST_ROW_H + 2);
		m_host.hintAreas.push_back({ &m_list.frame, tr9("What changed in this version. Arrow keys scroll.") });
		/* The notes are prose, not a menu: draw and measure them in the
		 * views font. A blank line between paragraphs stays a blank row. */
		m_list.font = PL_FONT_VIEWS;
		m_list.setItems(panelWrap(notes.trimmed(), NW - 28 - SB_WIDTH - 8, PL_FONT_VIEWS));
		m_list.state.selected = -1;
		const int by = NH - 14 - PL_BUTTON_H;
		m_ok = PanelButton("OK", QRect(NW - 14 - BUTTON_W, by, BUTTON_W, PL_BUTTON_H), true);
		m_ok.hint = tr9("Closes this window.");
		m_ok.clicked = [this] { accept(); };
		m_host.buttons.push_back(&m_ok);
		m_host.defaultButton = &m_ok;
		m_host.cancelButton = &m_ok;
		if (actions) {
			m_files = PanelButton(tr9("Open Theme Files"),
				QRect(NW - 14 - BUTTON_W - 12 - 130, by, 130, PL_BUTTON_H));
			m_files.hint = tr9("Opens Appearance's Theme Files folder in the Sniffer.");
			m_files.clicked = [] {
				QProcess::startDetached("zacos9-finder", { "--open", appearanceThemesDir() });
			};
			m_appearance = PanelButton(tr9("Appearance…"),
				QRect(NW - 14 - BUTTON_W - 12 - 130 - 12 - 110, by, 110, PL_BUTTON_H));
			m_appearance.hint = tr9("Opens the Appearance control panel on its Themes tab.");
			m_appearance.clicked = [] {
				QProcess::startDetached("zacos9-appearance", { "themes" });
			};
			m_host.buttons.push_back(&m_files);
			m_host.buttons.push_back(&m_appearance);
		}
	}

	static QString appearanceThemesDir() {
		return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
			"/zacos9/appearance/Theme Files";
	}

protected:
	void showEvent(QShowEvent *e) override {
		QDialog::showEvent(e);
		platinumSetFrameStyle(this, FrameStyle::MovableModal);
	}
	void paintEvent(QPaintEvent *) override {
		Pixels px(NW, NH);
		pl_canvas *c = &px.c;
		pl_fill(c, 0, 0, NW - 1, NH - 1, FACE);
		panelText(c, m_title, 14, 26, PL_FONT_SYSTEM, C_BLACK, NW - 28);
		m_list.paint(c, true);
		m_host.paintControls(c, FACE);
		QPainter p(this);
		px.blit(p);
	}
	void mousePressEvent(QMouseEvent *e) override {
		if (!m_list.press(e->position().toPoint())) {
			m_host.hostPress(e);
		}
		update();
	}
	void mouseMoveEvent(QMouseEvent *e) override {
		m_list.move(e->position().toPoint());
		m_host.hostMove(e);
		update();
	}
	void mouseReleaseEvent(QMouseEvent *e) override {
		m_list.release();
		m_host.hostRelease(e);
		update();
	}
	void wheelEvent(QWheelEvent *e) override {
		m_list.wheel(e->position().toPoint(), e->angleDelta().y());
		update();
	}
	void keyPressEvent(QKeyEvent *e) override {
		if (!m_list.key(e->key(), e->text()) && !m_host.hostKey(e)) {
			QDialog::keyPressEvent(e);
		}
		update();
	}

private:
	QString m_title;
	static constexpr int NW = 480, NH = 320;
	PanelList m_list;
	PanelButton m_ok, m_files, m_appearance;
	PanelHost m_host{ this };

public:
	static void show(QWidget *parent, const QString &title, const QString &notes, bool actions) {
		NotesDialog dlg(parent, title, notes, actions);
		dlg.exec();
	}
};

void showWhatsNew(QWidget *parent, const QString &version, const QString &notes) {
	NotesDialog::show(parent, tr9("What's New in ZacOS 9 %1").arg(version), notes, true);
}

/* zacos9-update --whatsnew: the post-restart window, once per version.
 * The notes ship in the package (/usr/share/zacos9/whatsnew/<version>.txt);
 * the seen version lives in ~/.config/zacos9/whatsnew-seen. */
int whatsnewRun() {
	/* The autostart entry is installed for every desktop and LXQt may
	 * ignore OnlyShowIn; never show ZacOS's notes in another session. */
	if (!zacosSessionAllowed(qgetenv("XDG_CURRENT_DESKTOP"))) {
		return 0;
	}
	const QString installed = installedVersion(PACKAGE);
	QString seen;
	QFile seenRead(whatsnewSeenFile());
	if (seenRead.open(QIODevice::ReadOnly | QIODevice::Text)) {
		seen = QString::fromUtf8(seenRead.readAll()).trimmed();
		seenRead.close();
	}
	if (!whatsnewShouldShow(installed, seen)) {
		return 0;
	}
	/* Record the version before showing the modal window: closing the
	 * session with it open must not queue it again at every login. The
	 * old code reopened the same still-open QFile for writing, which
	 * always failed, so the seen file never advanced. */
	QDir().mkpath(QFileInfo(whatsnewSeenFile()).absolutePath());
	QFile seenWrite(whatsnewSeenFile());
	if (seenWrite.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
		seenWrite.write(installed.toUtf8());
		seenWrite.close();
	}
	QFile notes(whatsnewNotesFile(installed));
	if (notes.open(QIODevice::ReadOnly | QIODevice::Text)) {
		showWhatsNew(nullptr, installed, QString::fromUtf8(notes.readAll()));
	}
	return 0;
}

UpdateWindow::UpdateWindow() {
	setWindowTitle(_("Software Update"));
	setFixedSize(W, H);
	m_daily = PanelCheckbox(tr9("Check daily"), QPoint(14, H - 14 - PL_BUTTON_H + 4));
	char v[16];
	m_daily.on = !(pl_setting("update-check", v, sizeof(v)) && strcmp(v, "never") == 0);
	m_daily.hint = tr9("Looks for updates every day, and shows this window only if there are some.");
	m_daily.toggled = [](bool on) { pl_setting_set("update-check", on ? nullptr : "never"); };
	m_host.checks = { &m_daily };
	m_sweep.setInterval(30);
	m_sweep.callOnTimeout([this] {
		m_sweepPos += 0.03;
		if (m_sweepPos > 1.3) {
			m_sweepPos = -0.3;
		}
		update();
	});
}

void UpdateWindow::setText(const QString &headline, const QString &detail) {
	m_headline = headline;
	m_lines = panelWrap(detail, TEXT_W, PL_FONT_VIEWS);
	update();
}

/* The default button at the right (Return), the other beside it (Escape);
 * an empty label leaves that button out. */
void UpdateWindow::setButtons(const QString &primary, const QString &secondary) {
	const int y = H - 14 - PL_BUTTON_H;
	const QRect right(W - 14 - BUTTON_W, y, BUTTON_W, PL_BUTTON_H);
	const QRect left(right.x() - 12 - BUTTON_W, y, BUTTON_W, PL_BUTTON_H);
	m_host.buttons.clear();
	m_host.defaultButton = m_host.cancelButton = nullptr;
	if (!primary.isEmpty()) {
		m_primary = PanelButton(tr9(primary.toUtf8().constData()), right, true);
		m_primary.clicked = [this] { primaryClicked(); };
		m_host.buttons.push_back(&m_primary);
		m_host.defaultButton = &m_primary;
	}
	if (!secondary.isEmpty()) {
		m_secondary = PanelButton(tr9(secondary.toUtf8().constData()), primary.isEmpty() ? right : left);
		m_secondary.clicked = [this] { secondaryClicked(); };
		m_host.buttons.push_back(&m_secondary);
		m_host.cancelButton = &m_secondary;
	}
	update();
}

void UpdateWindow::showNotes() {
	if (!m_release.valid || m_release.notes.trimmed().isEmpty()) {
		return;
	}
	NotesDialog::show(this, tr9("What's New in ZacOS 9 %1").arg(m_release.version), m_release.notes, false);
}

/* ---- running the helper and dpkg ----------------------------------------------------- */

void UpdateWindow::run(const QString &program, const QStringList &args,
		std::function<void(int)> done, std::function<void(const QString &)> line) {
	m_procErr.clear();
	m_proc = new QProcess(this);
	QProcess *p = m_proc;
	connect(p, &QProcess::readyReadStandardOutput, this, [p, line] {
		while (p->canReadLine()) {
			const QString l = QString::fromUtf8(p->readLine()).trimmed();
			if (line && !l.isEmpty()) {
				line(l);
			}
		}
	});
	connect(p, &QProcess::readyReadStandardError, this, [this, p] {
		for (const QByteArray &raw : p->readAllStandardError().split('\n')) {
			const QString l = QString::fromUtf8(raw).trimmed();
			/* apt's warnings about third-party repositories aren't why it failed. */
			if (!l.isEmpty() && !l.startsWith("W:") && !l.startsWith("N:")) {
				m_procErr = l;
			}
		}
	});
	connect(p, &QProcess::finished, this, [this, p, done](int code, QProcess::ExitStatus status) {
		if (m_proc == p) {
			m_proc = nullptr;
		}
		p->deleteLater();
		done(status == QProcess::NormalExit ? code : -1);
	});
	connect(p, &QProcess::errorOccurred, this, [this, p, done](QProcess::ProcessError e) {
		if (e != QProcess::FailedToStart) {
			return;
		}
		if (m_proc == p) {
			m_proc = nullptr;
		}
		p->deleteLater();
		done(-1);
	});
	if (program.isEmpty()) {
		appstoreHelperCommand(p, args); /* as root, through pkexec */
	} else {
		p->start(program, args);
	}
}

std::function<void(const QString &)> UpdateWindow::aptProgress(double from, double to) {
	auto dl = std::make_shared<double>(-1), pm = std::make_shared<double>(-1);
	return [this, from, to, dl, pm](const QString &l) {
		/* APT::Status-Fd: "dlstatus:N:PERCENT:MESSAGE", "pmstatus:PKG:PERCENT:MESSAGE". */
		const QStringList f = l.split(':');
		if (f.size() < 4) {
			return;
		}
		const double pct = f[2].toDouble();
		const QString msg = f.mid(3).join(':');
		if (f[0] == "dlstatus") {
			*dl = pct;
			m_doing = msg;
		} else if (f[0] == "pmstatus") {
			*pm = pct;
			m_doing = msg;
		} else if (f[0] == "pmerror") {
			m_procErr = msg;
		}
		double frac = -1;
		if (*pm >= 0) {
			frac = *dl >= 0 ? 0.4 + *pm / 100 * 0.6 : *pm / 100;
		} else if (*dl >= 0) {
			frac = *dl / 100 * 0.4;
		}
		if (frac >= 0) {
			m_progress = from + (to - from) * frac;
		}
		update();
	};
}

/* ---- checking ------------------------------------------------------------------------- */

void UpdateWindow::check() {
	m_state = State::Checking;
	m_progress = -1;
	m_sweep.start();
	m_release = Release();
	m_releaseSameVersion = false;
	m_missingPackages.clear();
	m_installingMissing = false;
	m_missingInstalled = false;
	m_releaseError.clear();
	m_missingError.clear();
	m_debian.clear();
	m_debianProblem.clear();
	m_installedExtras = installedExtras();
	m_extras.clear();
	m_extrasError.clear();
	m_current = installedVersion(PACKAGE);
	if (whitegateOnly) {
		m_host.checks.clear(); /* Check daily is about ZacOS updates */
		setText(tr9("Looking for WhiteGate…"),
			tr9("Checking WhiteGate %1 on its GitHub page before it is downloaded.").arg(whitegate::VERSION));
		setButtons(QString(), "Cancel");
		m_pendingChecks = 1;
		checkWhiteGate();
		return;
	}
	const QStringList repos = extraReleaseRepos();
	QString looking = tr9("Looking for a new version of ZacOS 9 and for updates to the Debian software it runs on.");
	if (!repos.isEmpty()) {
		looking += tr9(" It also looks for new versions of your ZacOS Extras.");
	}
	setText(tr9("Checking for updates…"), looking);
	setButtons(QString(), "Cancel");
	/* One reply for ZacOS, one for Debian, one per extras repository. */
	m_pendingChecks = 2 + static_cast<int>(repos.size());
	checkGitHub();
	checkDebian();
	if (!repos.isEmpty()) {
		checkExtras();
	}
}

void UpdateWindow::checkGitHub() {
	QNetworkRequest req{ QUrl(updateReleaseUrl()) };
	req.setRawHeader("Accept", "application/vnd.github+json");
	req.setRawHeader("User-Agent", "zacos9-update");
	req.setTransferTimeout(20000);
	m_reply = m_net.get(req);
	QNetworkReply *reply = m_reply;
	connect(reply, &QNetworkReply::finished, this, [this, reply] {
		reply->deleteLater();
		if (m_reply != reply) {
			return; /* cancelled */
		}
		m_reply = nullptr;
		const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (status == 404) {
			/* No release published yet: nothing newer, not a failure. */
		} else if (reply->error() != QNetworkReply::NoError) {
			if (status >= 400) {
				/* GitHub's API has an error to give, but it is not
				 * about the release: a rate limit for this network's
				 * address, or a refusal. github.com may still answer. */
				checkGitHubPage(replyProblem(reply));
				return;
			}
			m_releaseError = replyProblem(reply);
		} else {
			const Release r = parseRelease(reply->readAll(), debArchitecture());
			if (!r.valid) {
				m_releaseError = "the newest release has no ZacOS 9 package for this computer";
			} else if (versionNewer(r.version, m_current)) {
				m_release = r;
			} else if (r.version == m_current) {
				m_missingPackages = missingReleasePackages(r, m_current,
					installedVersion(QStringLiteral("zacos9-executor")));
			}
		}
		checkDone();
	});
}

/* The same check through github.com, which has no API quota: the
 * repository's release feed gives the newest tag and notes, and the
 * release's own asset page gives the packages. */
void UpdateWindow::checkGitHubPage(const QString &apiWhy) {
	QNetworkRequest req{ QUrl(updateAtomUrl()) };
	req.setRawHeader("User-Agent", "zacos9-update");
	req.setTransferTimeout(20000);
	m_reply = m_net.get(req);
	QNetworkReply *reply = m_reply;
	connect(reply, &QNetworkReply::finished, this, [this, reply, apiWhy] {
		reply->deleteLater();
		if (m_reply != reply) {
			return; /* cancelled */
		}
		m_reply = nullptr;
		if (reply->error() != QNetworkReply::NoError) {
			m_releaseError = tr9("%1, and the release page couldn’t be read either: %2")
				.arg(apiWhy, replyProblem(reply));
			checkDone();
			return;
		}
		const Release r = parseReleaseAtom(reply->readAll());
		if (!r.valid) {
			m_releaseError = tr9("%1, and the release page couldn’t be read").arg(apiWhy);
			checkDone();
			return;
		}
		/* The feed is the same list, newest first: when it has nothing
		 * newer, "up to date" is a real answer, not a failed check.
		 * For the installed version, still look for a missing optional
		 * package (Executor 2000) from that release. */
		if (versionNewer(r.version, m_current)) {
			m_release = r;
			m_releaseSameVersion = false;
			checkGitHubAssets();
			return;
		}
		if (r.version == m_current &&
				installedVersion(QStringLiteral("zacos9-executor")).isEmpty()) {
			m_release = r;
			m_releaseSameVersion = true;
			checkGitHubAssets();
			return;
		}
		checkDone();
	});
}

void UpdateWindow::checkGitHubAssets() {
	const bool sameVersion = m_releaseSameVersion;
	QNetworkRequest req{ QUrl(updateAssetsUrl(m_release.tag)) };
	req.setRawHeader("User-Agent", "zacos9-update");
	req.setTransferTimeout(20000);
	m_reply = m_net.get(req);
	QNetworkReply *reply = m_reply;
	connect(reply, &QNetworkReply::finished, this, [this, reply, sameVersion] {
		reply->deleteLater();
		if (m_reply != reply) {
			return; /* cancelled */
		}
		m_reply = nullptr;
		if (reply->error() != QNetworkReply::NoError) {
			if (sameVersion) {
				m_missingError = tr9("Couldn’t check for Executor 2000: %1")
					.arg(replyProblem(reply));
			} else {
				m_releaseError = tr9("ZacOS 9 %1 is available, but its packages couldn’t be listed: %2")
					.arg(m_release.version, replyProblem(reply));
			}
			m_release = Release();
			m_releaseSameVersion = false;
			checkDone();
			return;
		}
		m_release.packages = parseReleaseAssets(reply->readAll(), debArchitecture());
		if (m_release.packages.empty()) {
			if (sameVersion) {
				m_missingError = tr9("Couldn’t check for Executor 2000: the release’s packages couldn’t be listed");
			} else {
				m_releaseError = tr9("ZacOS 9 %1 is available, but its packages couldn’t be listed")
					.arg(m_release.version);
			}
			m_release = Release();
			m_releaseSameVersion = false;
			checkDone();
			return;
		}
		/* SHA256SUMS is a convenience: without it the download still
		 * checks that the .deb is the catalog's package and version. */
		const QString tag = m_release.tag;
		QNetworkRequest sumsReq{ QUrl(updateSumsUrl(tag)) };
		sumsReq.setRawHeader("User-Agent", "zacos9-update");
		sumsReq.setTransferTimeout(20000);
		m_reply = m_net.get(sumsReq);
		QNetworkReply *sums = m_reply;
		connect(sums, &QNetworkReply::finished, this, [this, sums] {
			sums->deleteLater();
			if (m_reply != sums) {
				return; /* cancelled */
			}
			m_reply = nullptr;
			if (sums->error() == QNetworkReply::NoError) {
				const QByteArray data = sums->readAll();
				for (ReleasePackage &package : m_release.packages) {
					package.sha256 = releaseSha256(data, package.name);
				}
			}
			if (m_releaseSameVersion) {
				m_missingPackages = missingReleasePackages(m_release, m_current,
					installedVersion(QStringLiteral("zacos9-executor")));
				m_release = Release();
				m_releaseSameVersion = false;
			}
			checkDone();
		});
	});
}

QStringList UpdateWindow::extraReleaseRepos() const {
	QStringList repos;
	for (const StoreItem &item : storeItems()) {
		if (item.source != "extra" || item.packages.size() != 1) {
			continue;
		}
		bool installed = false;
		for (const InstalledExtra &extra : m_installedExtras) {
			if (extra.package == item.packages.first()) {
				installed = true;
				break;
			}
		}
		if (installed && !repos.contains(item.extraRepo)) {
			repos << item.extraRepo;
		}
	}
	return repos;
}

void UpdateWindow::addExtrasProblem(const QString &repo, const QString &why) {
	/* An official-extras failure needs no repository name; a third-party
	 * extra's does, since several may be checked. */
	if (!m_extrasError.isEmpty()) {
		m_extrasError += "; ";
	}
	if (!repo.isEmpty()) {
		m_extrasError += repo + ": ";
	}
	m_extrasError += why;
}

void UpdateWindow::checkExtras() {
	for (const QString &repo : extraReleaseRepos()) {
		checkExtraRepo(repo);
	}
}

void UpdateWindow::checkExtraRepo(const QString &repo) {
	QNetworkRequest req{ QUrl(extrasReleasesUrl(repo)) };
	req.setRawHeader("Accept", "application/vnd.github+json");
	req.setRawHeader("User-Agent", "zacos9-update");
	req.setTransferTimeout(20000);
	QNetworkReply *reply = m_net.get(req);
	m_extrasReplies << reply;
	connect(reply, &QNetworkReply::finished, this, [this, reply, repo] {
		if (!m_extrasReplies.removeOne(reply)) {
			reply->deleteLater();
			return; /* cancelled */
		}
		reply->deleteLater();
		const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (status == 404) {
			/* This repository has no releases: nothing to update. */
		} else if (reply->error() != QNetworkReply::NoError) {
			if (status >= 400) {
				checkExtraRepoPage(repo, replyProblem(reply));
				return;
			}
			addExtrasProblem(repo, replyProblem(reply));
		} else {
			const QByteArray json = reply->readAll();
			if (!QJsonDocument::fromJson(json).isArray()) {
				addExtrasProblem(repo, "the list of releases couldn’t be read");
			} else {
				readExtraReleases(repo, json);
			}
		}
		checkDone();
	});
}

/* The same repository through its release feed, for when GitHub's API
 * refuses this computer. See checkGitHubPage(). */
void UpdateWindow::checkExtraRepoPage(const QString &repo, const QString &apiWhy) {
	QNetworkRequest req{ QUrl(extrasAtomUrl(repo)) };
	req.setRawHeader("User-Agent", "zacos9-update");
	req.setTransferTimeout(20000);
	QNetworkReply *reply = m_net.get(req);
	m_extrasReplies << reply;
	connect(reply, &QNetworkReply::finished, this, [this, reply, repo, apiWhy] {
		if (!m_extrasReplies.removeOne(reply)) {
			reply->deleteLater();
			return; /* cancelled */
		}
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError) {
			addExtrasProblem(repo, tr9("%1, and the release page couldn’t be read either: %2")
				.arg(apiWhy, replyProblem(reply)));
		} else {
			readExtraReleasesAtom(repo, reply->readAll());
		}
		checkDone();
	});
}

static void addExtraUpdate(std::vector<ExtraUpdate> &updates, const StoreItem &item,
		const ExtraRelease &release, const QString &from) {
	if (!release.valid || !versionNewer(release.version, from)) {
		return;
	}
	ExtraUpdate u;
	u.package = item.packages.first();
	u.extra = item.extra;
	u.name = item.name;
	u.start = item.extraStart;
	u.aliasName = item.extraAliasName;
	u.aliasApp = item.extraAliasApp;
	u.from = from;
	u.to = release.version;
	u.debName = QFileInfo(QUrl(release.debUrl).path()).fileName();
	u.debUrl = release.debUrl;
	u.sha256 = release.sha256;
	updates.push_back(u);
}

void UpdateWindow::readExtraReleases(const QString &repo, const QByteArray &json) {
	/* Only extras the catalog still offers are updated: one removed from
	 * it (Night Mode) is left alone. */
	const bool testing = !qEnvironmentVariableIsEmpty("ZACOS9_EXTRAS_URL");
	const QString arch = debArchitecture();
	for (const StoreItem &item : storeItems()) {
		if (item.source != "extra" || item.packages.size() != 1 || item.extraRepo != repo) {
			continue;
		}
		const QString package = item.packages.first();
		QString from;
		for (const InstalledExtra &installed : m_installedExtras) {
			if (installed.package == package) {
				from = installed.version;
			}
		}
		if (from.isEmpty()) {
			continue;
		}
		addExtraUpdate(m_extras, item, parseExtraReleases(json, item.extraTag, package, arch, testing), from);
	}
}

void UpdateWindow::readExtraReleasesAtom(const QString &repo, const QByteArray &xml) {
	if (!xml.contains("<entry")) {
		addExtrasProblem(repo, tr9("its release feed couldn’t be read"));
		return;
	}
	const QString arch = debArchitecture();
	QStringList unreached;
	for (const StoreItem &item : storeItems()) {
		if (item.source != "extra" || item.packages.size() != 1 || item.extraRepo != repo) {
			continue;
		}
		const QString package = item.packages.first();
		QString from;
		for (const InstalledExtra &installed : m_installedExtras) {
			if (installed.package == package) {
				from = installed.version;
			}
		}
		if (from.isEmpty()) {
			continue;
		}
		const ExtraRelease release =
			parseExtraReleasesAtom(xml, repo, item.extraTag, package, arch);
		addExtraUpdate(m_extras, item, release, from);
		if (!release.valid) {
			/* The feed is the ten newest releases of the whole
			 * repository, so an older extra's latest may be outside it:
			 * that is "couldn't check", not "up to date". */
			unreached << item.name;
		}
	}
	if (!unreached.isEmpty()) {
		addExtrasProblem(repo, tr9("its release feed didn’t reach %1").arg(unreached.join(", ")));
	}
}

void UpdateWindow::checkDebian() {
	/* apt-get update needs root; without it (not an administrator) the
	 * simulation still reads the lists from the last time. */
	run(QString(), { "refresh" }, [this](int refreshed) {
		run("apt-get", { "-s", "-o", "Debug::NoLocking=1", "--with-new-pkgs", "upgrade" },
			[this, refreshed](int code) {
				m_debianProblem = debianCheckProblem(refreshed, code, m_procErr);
				checkDone();
			},
			[this](const QString &l) {
				for (const DebianUpdate &u : parseAptSimulation(l)) {
					m_debian.push_back(u);
				}
			});
	});
}

/* The package must be listed in the release's SHA256SUMS with the very
 * checksum written in whitegate.cpp; downloadDeb() checks the package
 * against it. */
void UpdateWindow::checkWhiteGate() {
	const QString arch = debArchitecture();
	const QString name = whitegate::debName(arch);
	if (name.isEmpty()) {
		m_releaseError = tr9("WhiteGate %1 has no package for this computer (%2)").arg(whitegate::VERSION, arch);
		checkDone();
		return;
	}
	const QString base = QString::fromLatin1(whitegate::RELEASE_URL);
	QNetworkRequest req{ QUrl(base + whitegate::SUMS_NAME) };
	req.setRawHeader("User-Agent", "zacos9-update");
	req.setTransferTimeout(20000);
	m_reply = m_net.get(req);
	QNetworkReply *reply = m_reply;
	connect(reply, &QNetworkReply::finished, this, [this, reply, arch, name, base] {
		reply->deleteLater();
		if (m_reply != reply) {
			return; /* cancelled */
		}
		m_reply = nullptr;
		if (reply->error() != QNetworkReply::NoError) {
			m_releaseError = reply->errorString();
		} else {
			const QString sum = whitegate::sumFor(reply->readAll(), name);
			if (sum.isEmpty()) {
				m_releaseError = tr9("WhiteGate’s release doesn’t list %1").arg(name);
			} else if (sum != whitegate::expectedSha256(arch)) {
				m_releaseError = tr9("WhiteGate’s release lists a different checksum for %1 than this "
					"version of ZacOS 9 expects").arg(name);
			} else {
				ReleasePackage package;
				package.name = name;
				package.url = base + name;
				package.sha256 = sum;
				m_release.valid = true;
				m_release.version = whitegate::VERSION;
				m_release.packages = { package };
			}
		}
		checkDone();
	});
}

void UpdateWindow::checkDone() {
	if (--m_pendingChecks > 0 || m_state != State::Checking) {
		return;
	}
	m_sweep.stop();
	showResults();
}

void UpdateWindow::showResults() {
	if (whitegateOnly) {
		if (m_release.valid) {
			m_state = State::Available;
			setText(tr9("WhiteGate %1 can be installed.").arg(m_release.version),
				tr9("WhiteGate is a firewall: the first time an app connects, it asks you. It is "
				"downloaded from github.com/wainohito/whitegate, and installed only if its checksum "
				"matches."));
			setButtons("Install", "Cancel");
		} else {
			m_state = State::Failed;
			setText(tr9("WhiteGate can’t be installed."), m_releaseError + ".");
			setButtons("OK", QString());
		}
		return;
	}
	const bool zacos = m_release.valid;
	const bool missing = !m_missingPackages.empty();
	const bool extras = !m_extras.empty();
	const int n = static_cast<int>(m_debian.size());
	QString detail;
	if (zacos) {
		detail += tr9("ZacOS 9 %1 is available (this computer has %2). ").arg(m_release.version,
			m_current.isEmpty() ? tr9("an unknown version") : m_current);
	}
	if (missing) {
		detail += tr9("Executor 2000 is missing and can be installed. ");
	}
	if (extras) {
		QStringList names;
		const int count = static_cast<int>(m_extras.size());
		for (int i = 0; i < count && i < 4; i++) {
			names << m_extras[i].name + " " + m_extras[i].to;
		}
		detail += tr9("%1 ZacOS Extra update: %2%3. ", "%1 ZacOS Extra updates: %2%3. ", count).arg(count)
			.arg(names.join(", ")).arg(count > 4 ? ", …" : "");
	}
	if (n > 0) {
		QStringList names;
		for (int i = 0; i < n && i < 4; i++) {
			names << m_debian[i].package;
		}
		detail += tr9("%1 Debian update: %2%3. ", "%1 Debian updates: %2%3. ", n).arg(n)
			.arg(names.join(", ")).arg(n > 4 ? ", …" : "");
	}
	if (!m_releaseError.isEmpty()) {
		detail += tr9("Couldn’t look for a new ZacOS 9: %1. ").arg(m_releaseError);
	}
	if (!m_missingError.isEmpty()) {
		detail += m_missingError + ". ";
	}
	if (!m_extrasError.isEmpty()) {
		detail += tr9("Couldn’t look for ZacOS Extras updates: %1. ").arg(m_extrasError);
	}
	if (!m_debianProblem.isEmpty()) {
		detail += m_debianProblem;
	}
	if (zacos || missing || extras || n > 0) {
		m_state = State::Available;
		setText(tr9("Updates are available for this computer."), detail.trimmed());
		setButtons("Update", "Later");
		if (zacos && !m_release.notes.trimmed().isEmpty()) {
			const int y = H - 14 - PL_BUTTON_H;
			m_notes = PanelButton(tr9("What's New…"), QRect(14, y, 110, PL_BUTTON_H));
			m_notes.hint = tr9("Shows what changed in ZacOS 9 %1.").arg(m_release.version);
			m_notes.clicked = [this] { showNotes(); };
			m_host.buttons.push_back(&m_notes);
			update();
		}
		if (background && !isVisible()) {
			show();
			platinumSetFrameStyle(this, FrameStyle::MovableModal);
		}
	} else {
		if (background) {
			qApp->quit(); /* nothing to install: nothing to say */
			return;
		}
		/* Up to date only if every check really worked. */
		const bool sure = m_releaseError.isEmpty() && m_missingError.isEmpty() &&
			m_extrasError.isEmpty() && m_debianProblem.isEmpty();
		QString upToDate = tr9("ZacOS 9 %1 is the newest version, and Debian has no updates for it.").arg(m_current);
		if (!m_installedExtras.empty()) {
			upToDate += tr9(" Your ZacOS Extras are up to date.");
		}
		m_state = State::UpToDate;
		setText(sure ? tr9("Your software is up to date.") : tr9("No updates were found."),
			sure ? upToDate : detail.trimmed());
		setButtons("OK", QString());
	}
}

/* ---- installing ------------------------------------------------------------------------ */

void UpdateWindow::install() {
	m_state = State::Working;
	m_progress = 0;
	m_zacosUpdated = false;
	m_missingInstalled = false;
	m_installingMissing = false;
	m_debPaths.clear();
	m_debIndex = 0;
	setText(tr9("Installing updates…"), QString());
	setButtons(QString(), QString());
	/* Each part gets an equal share of the bar: the new ZacOS 9 (or its
	 * missing Executor 2000), the extras, then Debian's updates. */
	const bool releaseOrMissing = m_release.valid || !m_missingPackages.empty();
	const int phases = (releaseOrMissing ? 1 : 0) + (m_extras.empty() ? 0 : 1) +
		(m_debian.empty() ? 0 : 1);
	const double span = phases > 0 ? 1.0 / phases : 1.0;
	int at = 0;
	m_zacosFrom = at * span;
	m_zacosSpan = span;
	if (releaseOrMissing) {
		at++;
	}
	m_extrasFrom = at * span;
	m_extrasSpan = span;
	if (!m_extras.empty()) {
		at++;
	}
	m_debianFrom = at * span;
	if (m_release.valid) {
		downloadDeb();
	} else if (!m_missingPackages.empty()) {
		m_installingMissing = true;
		downloadDeb();
	} else if (!m_extras.empty()) {
		installExtras();
	} else {
		upgradeDebian();
	}
}

/* A release is a set: on 1.18.28 and later the zacos9 metapackage needs
 * zacos9-session and zacos9-greeter of the same version. Download every
 * package before asking apt to install them together, so the update does
 * not depend on the signed repository having caught up yet. */
void UpdateWindow::downloadDeb() {
	const std::vector<ReleasePackage> &packages =
		m_installingMissing ? m_missingPackages : m_release.packages;
	if (m_debIndex >= static_cast<int>(packages.size())) {
		installDeb();
		return;
	}
	const ReleasePackage package = packages[m_debIndex];
	const double share = m_zacosSpan;
	const double per = share * 0.4 / packages.size();
	const double from = m_zacosFrom + per * m_debIndex;
	const QString dir =
		QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/zacos9/updates";
	QDir().mkpath(dir);
	m_debPath = dir + "/" + QFileInfo(QUrl(package.url).path()).fileName();
	m_doing = whitegateOnly ? tr9("Downloading WhiteGate %1").arg(m_release.version)
		: m_installingMissing
		? tr9("Downloading %1").arg(package.package)
		: tr9("Downloading ZacOS 9 %1 (%2 of %3)")
		.arg(m_release.version).arg(m_debIndex + 1).arg(packages.size());
	QNetworkRequest req{ QUrl(package.url) };
	req.setRawHeader("User-Agent", "zacos9-update");
	req.setTransferTimeout(60000);
	m_reply = m_net.get(req);
	QNetworkReply *reply = m_reply;
	connect(reply, &QNetworkReply::downloadProgress, this, [this, from, per](qint64 got, qint64 total) {
		if (total > 0) {
			m_progress = from + per * got / total;
			update();
		}
	});
	connect(reply, &QNetworkReply::finished, this, [this, reply, package] {
		reply->deleteLater();
		if (m_reply != reply) {
			return;
		}
		m_reply = nullptr;
		if (reply->error() != QNetworkReply::NoError) {
			if (m_installingMissing) {
				failed(tr9("%1 couldn’t be downloaded: %2.")
					.arg(package.package, reply->errorString()));
			} else {
				failed((whitegateOnly ? tr9("WhiteGate %1 couldn’t be downloaded: %2.")
					: tr9("ZacOS 9 %1 couldn’t be downloaded: %2.")).arg(m_release.version, reply->errorString()));
			}
			return;
		}
		const QByteArray data = reply->readAll();
		if ((whitegateOnly || !package.sha256.isEmpty()) &&
				QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != package.sha256.toLatin1()) {
			failed(m_installingMissing
				? tr9("The downloaded %1 package is damaged (its checksum doesn’t match). Nothing was installed.").arg(package.package)
				: whitegateOnly
				? tr9("The downloaded WhiteGate package doesn’t match its checksum. Nothing was installed.")
				: tr9("The downloaded ZacOS 9 package is damaged (its checksum doesn’t match). Nothing was installed."));
			return;
		}
		QFile f(m_debPath);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(data) != data.size()) {
			failed(tr9("The downloaded package couldn’t be saved in %1.").arg(QFileInfo(m_debPath).path()));
			return;
		}
		f.close();
		m_debPaths << m_debPath;
		m_debIndex++;
		downloadDeb();
	});
}

void UpdateWindow::installDeb() {
	if (m_debPaths.isEmpty()) {
		failed(m_installingMissing
			? tr9("The package couldn’t be downloaded. Nothing was installed.")
			: tr9("The ZacOS 9 packages couldn’t be downloaded. Nothing was installed."));
		return;
	}
	/* It must really be the release we offered, not some other package.
	 * The metapackage is first; apt checks the others' names and versions
	 * in the same transaction. */
	const QString expected = m_installingMissing ? m_missingPackages.front().package
		: (whitegateOnly ? WHITEGATE : PACKAGE);
	auto fields = std::make_shared<QStringList>();
	run("dpkg-deb", { "-f", m_debPaths.first(), "Package", "Version" }, [this, fields, expected](int code) {
		QString pkg, version;
		for (const QString &l : *fields) {
			if (l.startsWith("Package:")) {
				pkg = l.section(':', 1).trimmed();
			} else if (l.startsWith("Version:")) {
				version = l.section(':', 1).trimmed();
			}
		}
		const bool versionOk = m_installingMissing ? !version.isEmpty()
			: version == m_release.version;
		if (code != 0 || pkg != expected || !versionOk) {
			if (m_installingMissing) {
				failed(tr9("The downloaded file isn’t %1. Nothing was installed.").arg(expected));
			} else {
				failed(whitegateOnly
					? tr9("The downloaded file isn’t WhiteGate %1. Nothing was installed.").arg(m_release.version)
					: tr9("The downloaded file isn’t ZacOS 9 %1. Nothing was installed.").arg(m_release.version));
			}
			return;
		}
		m_doing = m_installingMissing ? tr9("Installing %1").arg(expected)
			: whitegateOnly ? tr9("Installing WhiteGate %1").arg(m_release.version)
			: tr9("Installing ZacOS 9 %1").arg(m_release.version);
		update();
		QStringList args{ "install-deb" };
		args << m_debPaths;
		run(QString(), args, [this, expected](int code) {
			if (code != 0) {
				if (m_installingMissing) {
					failed(tr9("%1 couldn’t be installed").arg(expected) +
						(m_procErr.isEmpty() ? QString(".") : ": " + m_procErr));
				} else {
					failed((whitegateOnly ? tr9("WhiteGate %1 couldn’t be installed").arg(m_release.version)
						: tr9("ZacOS 9 %1 couldn’t be installed").arg(m_release.version)) +
						(m_procErr.isEmpty() ? QString(".") : ": " + m_procErr));
				}
				return;
			}
			for (const QString &path : m_debPaths) {
				QFile::remove(path);
			}
			m_debPaths.clear();
			if (m_installingMissing) {
				m_installingMissing = false;
				m_missingInstalled = true;
			} else {
				m_zacosUpdated = true;
			}
			afterZacos();
		}, aptProgress(m_zacosFrom + m_zacosSpan * 0.4, m_zacosFrom + m_zacosSpan));
	}, [fields](const QString &l) { *fields << l; });
}

void UpdateWindow::installExtras() {
	m_extraIndex = 0;
	installNextExtra();
}

void UpdateWindow::installNextExtra() {
	if (m_extraIndex >= static_cast<int>(m_extras.size())) {
		restartExtras([this] {
			if (m_debian.empty()) {
				finished();
			} else {
				upgradeDebian();
			}
		});
		return;
	}
	const ExtraUpdate u = m_extras[m_extraIndex];
	const double per = m_extrasSpan / m_extras.size();
	const double from = m_extrasFrom + per * m_extraIndex;
	const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
		"/zacos9/updates";
	QDir().mkpath(dir);
	m_extraPath = dir + "/" + QFileInfo(u.debName).fileName();
	m_doing = tr9("Downloading %1 %2").arg(u.name, u.to);
	update();
	QNetworkRequest req{ QUrl(u.debUrl) };
	req.setRawHeader("User-Agent", "zacos9-update");
	req.setTransferTimeout(60000);
	m_reply = m_net.get(req);
	QNetworkReply *reply = m_reply;
	connect(reply, &QNetworkReply::downloadProgress, this, [this, from, per](qint64 got, qint64 total) {
		if (total > 0) {
			m_progress = from + per * 0.4 * got / total;
			update();
		}
	});
	connect(reply, &QNetworkReply::finished, this, [this, reply, u, from, per] {
		reply->deleteLater();
		if (m_reply != reply) {
			return;
		}
		m_reply = nullptr;
		if (reply->error() != QNetworkReply::NoError) {
			failed(tr9("“%1” %2 couldn’t be downloaded: %3.").arg(u.name, u.to, reply->errorString()));
			return;
		}
		const QByteArray data = reply->readAll();
		if (!u.sha256.isEmpty() &&
				QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != u.sha256.toLatin1()) {
			failed(tr9("The download of “%1” is damaged (its checksum doesn’t match). "
				"Nothing was installed.").arg(u.name));
			return;
		}
		QFile f(m_extraPath);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(data) != data.size()) {
			failed(tr9("The download of “%1” couldn’t be saved in %2.").arg(u.name,
				QFileInfo(m_extraPath).path()));
			return;
		}
		f.close();
		auto fields = std::make_shared<QStringList>();
		run("dpkg-deb", { "-f", m_extraPath, "Package", "Version" }, [this, fields, u, from, per](int code) {
			QString pkg, version;
			for (const QString &l : *fields) {
				if (l.startsWith("Package:")) {
					pkg = l.section(':', 1).trimmed();
				} else if (l.startsWith("Version:")) {
					version = l.section(':', 1).trimmed();
				}
			}
			if (code != 0 || pkg != u.package || version != u.to) {
				failed(tr9("The downloaded file isn’t “%1” %2. Nothing was installed.").arg(u.name, u.to));
				return;
			}
			m_doing = tr9("Installing %1 %2").arg(u.name, u.to);
			update();
			run(QString(), { "install-deb", m_extraPath }, [this, u](int code) {
				if (code != 0) {
					failed(tr9("“%1” %2 couldn’t be installed").arg(u.name, u.to) +
						(m_procErr.isEmpty() ? QString(".") : ": " + m_procErr));
					return;
				}
				/* The update keeps the alias; put it back if an older
				 * install never had one, or the user removed it. */
				if (!u.aliasName.isEmpty()) {
					StoreItem item;
					item.name = u.name;
					item.extraAliasName = u.aliasName;
					item.extraAliasApp = u.aliasApp;
					QString aliasError;
					createExtraDesktopAlias(item, &aliasError);
				}
				QFile::remove(m_extraPath);
				m_extraIndex++;
				installNextExtra();
			}, aptProgress(from + per * 0.4, from + per));
		}, [fields](const QString &l) { *fields << l; });
	});
}

void UpdateWindow::afterZacos() {
	if (!m_extras.empty()) {
		installExtras();
	} else if (!m_debian.empty()) {
		upgradeDebian();
	} else {
		finished();
	}
}

/* An extra's package can't restart a program that an update replaces
 * (its prerm only stops it on removal), so stop the old copies and start
 * the installed ones once pkill has finished. */
void UpdateWindow::restartExtras(std::function<void()> done) {
	QStringList starts;
	for (const ExtraUpdate &u : m_extras) {
		if (!u.start.isEmpty() && !starts.contains(u.start)) {
			starts << u.start;
		}
	}
	if (starts.isEmpty()) {
		done();
		return;
	}
	QString pattern;
	for (const QString &start : starts) {
		if (!pattern.isEmpty()) {
			pattern += '|';
		}
		pattern += "(/usr/bin/)?" + QRegularExpression::escape(start);
	}
	run("pkill", { "-x", "-f", pattern }, [starts, done](int) {
		for (const QString &start : starts) {
			QProcess::startDetached(start, QStringList());
		}
		done();
	});
}

void UpdateWindow::upgradeDebian() {
	m_doing = tr9("Installing Debian updates");
	update();
	run(QString(), { "upgrade" }, [this](int code) {
		if (code != 0) {
			failed((m_zacosUpdated ? tr9("ZacOS 9 was updated, but the Debian updates couldn’t be installed")
					: tr9("The Debian updates couldn’t be installed")) +
				(m_procErr.isEmpty() ? QString(".") : ": " + m_procErr));
			return;
		}
		finished();
	}, aptProgress(m_debianFrom, 1.0));
}

void UpdateWindow::finished() {
	m_state = State::Done;
	m_progress = 1;
	if (whitegateOnly) {
		/* Its questions come from an agent each login starts; start it
		 * now, or a new connection would wait unanswered until the next
		 * login. */
		QProcess::startDetached("whitegate", { "--agent" });
		m_zacosUpdated = false;
		setText(tr9("WhiteGate %1 is installed.").arg(m_release.version),
			tr9("It is protecting this computer now. Change how it protects in the Security "
			"control panel."));
		setButtons("OK", QString());
		return;
	}
	if (m_zacosUpdated) {
		setText(tr9("ZacOS 9 %1 is installed.").arg(m_release.version),
			tr9("Restart the computer to start using it. Programs that are open keep running the "
			"old version until then."));
		setButtons("Restart", "Later");
	} else if (m_missingInstalled) {
		setText(tr9("Executor 2000 is installed."),
			tr9("Classic Mac apps can now open natively in Executor 2000."));
		setButtons("OK", QString());
	} else {
		QString detail = tr9("Some programs may need to be quit and opened again before they use "
			"the new versions.");
		bool restarted = false;
		for (const ExtraUpdate &u : m_extras) {
			restarted = restarted || !u.start.isEmpty();
		}
		if (restarted) {
			detail = tr9("Your ZacOS Extras were restarted so they use their new versions. ") + detail;
		}
		setText(tr9("The updates are installed."), detail);
		setButtons("OK", QString());
	}
}

void UpdateWindow::failed(const QString &why) {
	m_state = State::Failed;
	m_sweep.stop();
	setText(whitegateOnly ? tr9("WhiteGate wasn’t installed.") : tr9("The update didn’t finish."), why);
	setButtons("OK", QString());
}

/* ---- buttons and the window ------------------------------------------------------------ */

void UpdateWindow::primaryClicked() {
	switch (m_state) {
	case State::Available:
		install();
		break;
	case State::Done:
		if (m_zacosUpdated) {
			QProcess::startDetached("systemctl", { "reboot" });
		}
		close();
		break;
	default:
		close();
		break;
	}
}

void UpdateWindow::secondaryClicked() {
	close(); /* Cancel while checking, Later */
}

void UpdateWindow::paintEvent(QPaintEvent *) {
	Pixels px(W, H);
	pl_canvas *c = &px.c;
	pl_fill(c, 0, 0, W - 1, H - 1, FACE);
	pl_image(c, 14, 16, pl_icon(PL_ICON_SYSTEM_FOLDER, PL_ICON_LARGE), PL_ICON_LARGE, PL_ICON_LARGE);
	panelText(c, m_headline, TEXT_X, 26, PL_FONT_SYSTEM, C_BLACK, TEXT_W);
	int y = 44;
	if (m_state == State::Checking || m_state == State::Working) {
		if (m_state == State::Working) {
			panelText(c, m_doing, TEXT_X, y, PL_FONT_VIEWS, C_BLACK, TEXT_W);
			y += 14;
		} else {
			for (const QString &l : m_lines) {
				panelText(c, l, TEXT_X, y, PL_FONT_VIEWS);
				y += 13;
			}
		}
		pl_progress_paint(c, TEXT_X, y - 4, TEXT_W, m_progress < 0 ? m_sweepPos : m_progress,
			pl_accent_current());
	} else {
		for (const QString &l : m_lines) {
			if (y > H - 14 - PL_BUTTON_H - 6) {
				break;
			}
			panelText(c, l, TEXT_X, y, PL_FONT_VIEWS);
			y += 13;
		}
	}
	m_host.paintControls(c, FACE);
	QPainter p(this);
	px.blit(p);
}

void UpdateWindow::mousePressEvent(QMouseEvent *e) {
	if (m_host.hostPress(e)) {
		update();
	}
}

void UpdateWindow::mouseMoveEvent(QMouseEvent *e) {
	if (m_host.hostMove(e)) {
		update();
	}
}

void UpdateWindow::mouseReleaseEvent(QMouseEvent *e) {
	if (m_host.hostRelease(e)) {
		update();
	}
}

void UpdateWindow::keyPressEvent(QKeyEvent *e) {
	if (m_host.hostKey(e)) {
		update();
		return;
	}
	QWidget::keyPressEvent(e);
}

/* apt can't be stopped part way through: no closing while installing. */
void UpdateWindow::closeEvent(QCloseEvent *e) {
	if (busy()) {
		e->ignore();
		return;
	}
	if (m_reply) {
		QNetworkReply *r = m_reply;
		m_reply = nullptr;
		r->abort();
	}
	const QList<QNetworkReply *> extraReplies = m_extrasReplies;
	m_extrasReplies.clear();
	for (QNetworkReply *r : extraReplies) {
		r->abort();
	}
	if (m_proc) {
		m_proc->disconnect();
		m_proc->kill(); /* apt-get update or the simulation: safe to stop */
		m_proc = nullptr;
	}
	e->accept();
}
