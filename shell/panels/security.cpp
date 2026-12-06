/* The Security control panel (zacos9-controlpanel security): the
 * WhiteGate firewall (on or off, how it protects, ad and tracker blocking)
 * and the virus check (ClamAV: Downloads scanned as files arrive, a scan of
 * a chosen folder, the quarantine, new definitions; shell/antivirus).
 * Neither is installed with ZacOS: turning one on installs it. WhiteGate is
 * its own package (zacos9-update --whitegate, shell/update/whitegate.h);
 * this panel talks to its service, whitegated, over the system bus, and
 * opens its window for the details. */
#include "controlpanel.h"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QJsonDocument>
#include <QFileInfo>
#include <QJsonObject>

#include <functional>
#include <memory>

#include "avcore.h"

static const char WG_SERVICE[] = "org.whitegate.Daemon1";
static const char WG_PATH[] = "/org/whitegate/Daemon1";

/* whitegated's answer as JSON, or an empty object if it isn't there. */
static QJsonObject wgGet(const char *method) {
	QDBusInterface i(WG_SERVICE, WG_PATH, WG_SERVICE, QDBusConnection::systemBus());
	QDBusReply<QString> r = i.call(method);
	return r.isValid() ? QJsonDocument::fromJson(r.value().toUtf8()).object() : QJsonObject();
}

/* A change; why it couldn't be made, or empty. */
static QString wgChange(const char *method, const QVariantList &args) {
	QDBusInterface i(WG_SERVICE, WG_PATH, WG_SERVICE, QDBusConnection::systemBus());
	QDBusMessage r = i.callWithArgumentList(QDBus::Block, method, args);
	if (r.type() != QDBusMessage::ErrorMessage) {
		return QString();
	}
	return r.errorName().endsWith("NotAllowed") ? QStringLiteral("Only an administrator can change this.")
		: r.errorMessage();
}

/* The modes the panel offers, in its radio buttons' order. */
static const char *const MODES[] = { "normal", "hard", "log" };

class SecurityPanel : public ControlPanel {
public:
	static constexpr int ROW = 20;
	static constexpr int FW_H = 1 + PL_GROUP_MARGIN_TOP + 6 * ROW + 6 + PL_BUTTON_H + PL_GROUP_MARGIN;
	static constexpr int AV_H = 1 + PL_GROUP_MARGIN_TOP + 2 * ROW + 6 + PL_BUTTON_H + PL_GROUP_MARGIN;

	SecurityPanel() : ControlPanel(_("Security"), 26 + FW_H + 12 + AV_H + 40) {
		const int g1 = 26, g2 = g1 + FW_H + 12;
		m_groups = { { g1, g1 + FW_H, "Firewall (WhiteGate)" },
			{ g2, g2 + AV_H, "Virus Check" } };
		const int x = M + IN, y = g1 + 1 + PL_GROUP_MARGIN_TOP;
		m_on = PanelCheckbox("Protect this computer with WhiteGate", QPoint(x, y));
		m_on.hint = "Checks every new connection: only the apps you allowed may use the network, "
			"and nothing from outside reaches a service you didn't open. If WhiteGate isn't installed, "
			"turning this on installs it (an administrator's password is needed).";
		m_on.toggled = [this](bool on) {
			if (m_absent) {
				/* Not installed yet: Software Update gets it, after asking. */
				m_on.on = false;
				if (on) {
					QProcess::startDetached("zacos9-update", { "--whitegate" });
				}
				return;
			}
			setEnabled(on);
		};
		m_checks.push_back(&m_on);
		m_mode.add("Ask the first time an app connects", QPoint(x + 18, y + ROW));
		m_mode.add("Strict: only what is allowed, nothing asked", QPoint(x + 18, y + 2 * ROW));
		m_mode.add("Record only (nothing blocked)", QPoint(x + 18, y + 3 * ROW));
		m_mode.hint = "How WhiteGate protects. Strict never asks: an app not allowed yet can't connect "
			"until you allow it in WhiteGate.";
		m_mode.changed = [this](int i) { setMode(MODES[i]); };
		m_radios.push_back(&m_mode);
		m_ads = PanelCheckbox("Block ads and trackers", QPoint(x, y + 4 * ROW));
		m_ads.hint = "Refuses connections to the ad and tracker sites on public filter lists. "
			"Choose the lists in WhiteGate.";
		m_ads.toggled = [this](bool on) {
			report(wgChange("SetAdblock", { QStringLiteral("{\"enabled\":%1}").arg(on ? "true" : "false") }));
		};
		m_checks.push_back(&m_ads);
		m_statusY = y + 5 * ROW + 12;
		m_open = PanelButton("Open WhiteGate…", QRect(W - M - IN - 4 - 130, y + 6 * ROW + 6, 130, PL_BUTTON_H));
		m_open.hint = "Shows which apps used the network, what was blocked, and every rule.";
		m_open.clicked = [] { QProcess::startDetached("whitegate", {}); };
		m_hintRects.push_back({ &m_open.rect, m_open.hint });
		/* ZacOS Help's page on the firewall: the question, the modes,
		 * sharing and SSH, and what to do when an app can't connect. */
		m_help = PanelButton("Help…", QRect(x, m_open.rect.y(), 80, PL_BUTTON_H));
		m_help.hint = "Opens ZacOS Help at “Security and WhiteGate”.";
		m_help.clicked = [] { QProcess::startDetached("zacos9-help", { "zacos9/security.html" }); };
		m_hintRects.push_back({ &m_help.rect, m_help.hint });
		/* The virus check (ClamAV). Turning it on the first time installs
		 * ClamAV (zacos9-av-helper); then what arrives in Downloads is
		 * scanned (zacos9-antivirus --watch). */
		const int v = g2 + 1 + PL_GROUP_MARGIN_TOP;
		m_virus = PanelCheckbox("Scan downloaded files for viruses", QPoint(x, v));
		m_virus.hint = "Scans each file that arrives in Downloads with ClamAV, and moves one with a virus "
			"to the quarantine. The first time, ClamAV and its definitions are installed (about 300 MB).";
		m_virus.toggled = [this](bool on) { setVirusCheck(on); };
		m_checks.push_back(&m_virus);
		m_avStatusY = v + ROW + 12;
		const int by = v + 2 * ROW + 6;
		m_scan = PanelButton("Scan…", QRect(x, by, 76, PL_BUTTON_H));
		m_scan.hint = "Scans a folder you choose (your home folder at first) for viruses.";
		m_scan.clicked = [] { QProcess::startDetached("zacos9-antivirus", { "--scan" }); };
		m_quarantine = PanelButton("Quarantine…", QRect(x + 84, by, 118, PL_BUTTON_H));
		m_quarantine.hint = "Shows the files the virus check moved aside, to put back or delete.";
		m_quarantine.clicked = [] { QProcess::startDetached("zacos9-antivirus", { "--quarantine" }); };
		m_update = PanelButton("Update Now", QRect(W - M - IN - 4 - 96, by, 96, PL_BUTTON_H));
		m_update.hint = "Fetches new virus definitions now. They are also kept up to date by themselves.";
		m_update.clicked = [this] { updateDefinitions(); };
		for (PanelButton *b : { &m_scan, &m_quarantine, &m_update }) {
			m_hintRects.push_back({ &b->rect, b->hint });
		}
		m_notes = { "Turning protection off needs an administrator.",
			"Over SSH: sudo whitegatectl (allow, pause, answer)." };
		refresh();
		/* WhiteGate may change elsewhere (its window, whitegatectl). */
		auto *timer = new QTimer(this);
		connect(timer, &QTimer::timeout, this, [this] { refresh(); });
		timer->start(2000);
	}

protected:
	void paintExtra(pl_canvas *c) override {
		m_open.enabled = m_installed;
		m_open.paint(c);
		m_help.paint(c);
		panelText(c, m_status, M + IN, m_statusY, PL_FONT_VIEWS, m_problem ? GRAY(0x0) : GRAY(0x5),
			W - 2 * M - 2 * IN - 8);
		const bool installed = avInstalled();
		m_scan.enabled = installed && !m_avRun;
		m_update.enabled = installed && !m_avRun;
		m_scan.paint(c);
		m_quarantine.paint(c);
		m_update.paint(c);
		panelText(c, m_avStatus, M + IN, m_avStatusY, PL_FONT_VIEWS, GRAY(0x5), W - 2 * M - 2 * IN - 8);
	}

	std::vector<PanelButton *> buttons() {
		return { &m_open, &m_help, &m_scan, &m_quarantine, &m_update };
	}
	bool pressExtra(QPoint pos, bool) override {
		for (PanelButton *b : buttons()) {
			if (b->press(pos)) {
				return true;
			}
		}
		return false;
	}
	void moveExtra(QPoint pos) override {
		bool moved = false;
		for (PanelButton *b : buttons()) {
			moved = b->move(pos) || moved;
		}
		if (moved) {
			update();
		}
	}
	void releaseExtra(QPoint pos) override {
		for (PanelButton *b : buttons()) {
			b->release(pos);
		}
	}

private:
	PanelCheckbox m_on, m_ads, m_virus;
	PanelRadios m_mode;
	PanelButton m_open, m_help, m_scan, m_quarantine, m_update;
	int m_avStatusY = 0;
	QString m_avStatus;
	QString m_avDoing;  /* what the helper is doing now, shown instead */
	QString m_avResult; /* how the last turn-on or check for updates went */
	QProcess *m_avRun = nullptr;
	bool m_absent = false; /* WhiteGate isn't installed at all */
	int m_statusY = 0;

	QString m_status, m_error;
	bool m_installed = false, m_problem = false;

	void report(const QString &error) {
		m_error = error;
		refresh();
	}

	void setEnabled(bool on) {
		report(wgChange("SetEnabled", { on }));
	}

	void setMode(const char *mode) {
		/* From record only, protection starts from what was recorded. */
		const QString was = wgGet("GetStatus").value("mode").toString();
		const bool start = was == "log" && strcmp(mode, "log") != 0;
		report(wgChange(start ? "StartProtection" : "SetMode", { QString::fromUtf8(mode) }));
	}

	/* zacos9-av-helper through pkexec (no password for an administrator
	 * at the computer: 50-zacos9-antivirus.rules). */
	void runHelper(const QString &verb, std::function<void(int, const QString &)> done) {
		m_avRun = new QProcess(this);
		QProcess *p = m_avRun;
		auto out = std::make_shared<QString>();
		connect(p, &QProcess::readyReadStandardOutput, this, [this, p, out] {
			while (p->canReadLine()) {
				const QString l = QString::fromUtf8(p->readLine()).trimmed();
				*out += l + "\n";
				/* apt's progress while ClamAV is installed. */
				const QStringList f = l.split(':');
				if (f.size() >= 4 && (f[0] == "pmstatus" || f[0] == "dlstatus")) {
					m_avDoing = tr9("Installing ClamAV… %1%").arg(static_cast<int>(f[2].toDouble()));
					refreshVirus();
				}
			}
		});
		connect(p, &QProcess::finished, this, [this, p, out, done](int code, QProcess::ExitStatus status) {
			const QString err = QString::fromUtf8(p->readAllStandardError()).trimmed().section('\n', -1);
			*out += QString::fromUtf8(p->readAllStandardOutput());
			p->deleteLater();
			m_avRun = nullptr;
			m_avDoing.clear();
			done(status == QProcess::NormalExit ? code : -1, code == 0 ? *out : err);
			const QString shown = m_avResult;
			QTimer::singleShot(10000, this, [this, shown] {
				if (m_avResult == shown) {
					m_avResult.clear();
					refreshVirus();
				}
			});
			refreshVirus();
		});
		p->start("pkexec", { "/usr/libexec/zacos9/zacos9-av-helper", verb });
	}

	void setVirusCheck(bool on) {
		m_avResult.clear();
		if (!on) {
			avSetDownloadScan(false); /* the watch quits by itself */
			runHelper("disable", [](int, const QString &) {});
			return;
		}
		m_avDoing = avInstalled() ? tr9("Turning it on…")
			: tr9("Installing ClamAV… (about 300 MB)");
		runHelper("enable", [this](int code, const QString &why) {
			if (code == 0) {
				avSetDownloadScan(true);
				QProcess::startDetached("zacos9-antivirus", { "--watch" });
			} else {
				m_virus.on = false;
				m_avResult = code == 126 || code == 127
					? tr9("Turning it on needs an administrator.")
					: tr9("Couldn’t turn it on: %1").arg(why);
			}
		});
		m_virus.on = true; /* while it is being turned on */
		refreshVirus();
	}

	void updateDefinitions() {
		m_avResult.clear();
		m_avDoing = tr9("Checking for new definitions…");
		runHelper("update", [this](int code, const QString &out) {
			if (code != 0) {
				m_avResult = tr9("Couldn’t fetch new definitions: %1").arg(out.isEmpty() ? tr9("no answer") : out);
			} else if (out.contains("updated (version")) {
				m_avResult = tr9("New definitions were downloaded.");
			} else {
				m_avResult = tr9("The definitions are up to date.");
			}
		});
		refreshVirus();
	}

	void refreshVirus() {
		const QDateTime date = avDefinitionsDate();
		const QString of = date.isValid() ? QLocale::system().toString(date, QLocale::ShortFormat) : QString();
		if (!m_avRun) {
			m_virus.on = avDownloadScanOn() && avInstalled();
		}
		m_virus.enabled = !m_avRun;
		if (!m_avDoing.isEmpty()) {
			m_avStatus = m_avDoing;
		} else if (!m_avResult.isEmpty()) {
			m_avStatus = m_avResult;
		} else if (!avInstalled()) {
			m_avStatus = tr9("Turning the check on installs ClamAV.");
		} else if (!avDefinitionsReady()) {
			m_avStatus = tr9("Downloading the definitions… (a few minutes)");
		} else if (m_virus.on) {
			m_avStatus = tr9("On. Definitions of %1.").arg(of);
		} else {
			m_avStatus = tr9("Off. Definitions of %1.").arg(of);
		}
		update();
	}

	void refresh() {
		refreshVirus();
		const QJsonObject s = wgGet("GetStatus");
		m_installed = !s.isEmpty();
		m_absent = !m_installed && !QFileInfo::exists("/usr/libexec/whitegate/whitegated");
		const QString mode = s.value("mode").toString();
		const bool on = m_installed && mode != "off";
		m_on.on = on;
		m_on.enabled = m_installed || m_absent;
		m_mode.enabled = on;
		for (int i = 0; i < 3; i++) {
			if (mode == MODES[i]) {
				m_mode.selected = i;
			}
		}
		m_ads.enabled = on;
		m_ads.on = m_installed && wgGet("GetAdblock").value("enabled").toBool();
		m_problem = !m_error.isEmpty() || !on;
		if (!m_error.isEmpty()) {
			m_status = m_error;
		} else if (m_absent) {
			m_status = "WhiteGate isn't installed. Turning protection on installs it.";
		} else if (!m_installed) {
			m_status = "WhiteGate isn't running.";
		} else if (!on) {
			m_status = "Off: every app can connect anywhere.";
		} else if (s.value("paused_until").toDouble() > 0) {
			m_status = "Paused for now: nothing is blocked.";
		} else if (mode == "log") {
			m_status = "Recording only: nothing is blocked.";
		} else {
			m_status = "Protecting this computer.";
		}
		update();
	}
};

PANEL("security", N_("Security"), false, SecurityPanel);
