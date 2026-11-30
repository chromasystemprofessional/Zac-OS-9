/*
 * zacos9-classic-bridge: offer native Linux equivalents for applications
 * installed in the user's Old Dog Mac OS 9 system.
 *
 * The catalog is produced by tools/classic/classic-apps.py; this program
 * matches it against share/zacos9/classic-apps.json and runs the adapter's
 * setup script only after the user asks for it.
 */
#include <QApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "alert.h"
#include "platinumshell.h"
#include "process.h"
#include "tr.h"

static constexpr int LATER_DAYS = 14;

struct CatalogApp {
    QString name, path, version, source;
};

struct Adapter {
    QString id, matchName, matchVersion, nativeName, desktop, package, prompt, setup, ready;
    QStringList nativePaths;
};

struct Candidate {
    Adapter adapter;
    CatalogApp app;
};

static QString configDir() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/zacos9/classic-bridge";
}

static QString stateFile(const QString &id) {
    return configDir() + "/" + id;
}

static QStringList dataDirs() {
    QStringList dirs;
    for (const QString &base : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        dirs << base + "/applications";
    }
    dirs << "/usr/share/applications";
    return dirs;
}

static QString expandHome(QString path) {
    if (path.startsWith("~/")) {
        path.replace(0, 1, QDir::homePath());
    }
    return path;
}

static bool nativeInstalled(const Adapter &adapter) {
    bool entry = false;
    for (const QString &dir : dataDirs()) {
        if (QFileInfo::exists(dir + "/" + adapter.desktop + ".desktop")) {
            entry = true;
            break;
        }
    }
    if (!entry) {
        return false;
    }
    bool found = false;
    for (const QString &path : adapter.nativePaths) {
        if (QFileInfo::exists(expandHome(path))) {
            found = true;
            break;
        }
    }
    if (!found) {
        return false;
    }
    /* A package can install the application before the adapter has read
     * the user's own assets into their profile; keep offering setup until
     * the profile is ready. */
    return adapter.ready.isEmpty() || QFileInfo::exists(expandHome(adapter.ready));
}

static bool nativeApplication(const Adapter &adapter) {
    for (const QString &path : adapter.nativePaths) {
        if (QFileInfo::exists(expandHome(path))) {
            return true;
        }
    }
    return false;
}

static bool recentlyLater(const QString &id) {
    QFile f(stateFile(id));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return false;
    }
    const QString text = QString::fromUtf8(f.readAll()).trimmed();
    if (text == "never" || text == "done") {
        return true;
    }
    if (text.startsWith("later ")) {
        const QDateTime when = QDateTime::fromString(text.mid(6), Qt::ISODate);
        return when.isValid() && when.daysTo(QDateTime::currentDateTime()) < LATER_DAYS;
    }
    return false;
}

static void writeState(const QString &id, const QString &value) {
    QDir().mkpath(configDir());
    QFile f(stateFile(id));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        f.write(value.toUtf8());
    }
}

static QString readFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(f.readAll());
}

static QString registryPath() {
    const QString installed = "/usr/share/zacos9/classic-apps.json";
    if (QFileInfo::exists(installed)) {
        return installed;
    }
    return QDir::homePath() + "/Projects/ZacOS/share/zacos9/classic-apps.json";
}

static QString scannerPath() {
    const QString installed = "/usr/share/zacos9/tools/classic/classic-apps.py";
    if (QFileInfo::exists(installed)) {
        return installed;
    }
    return QDir::homePath() + "/Projects/ZacOS/tools/classic/classic-apps.py";
}

static QString cachePath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
        + "/zacos9/classic-apps.json";
}

class BridgeWindow final : public QDialog {
public:
    BridgeWindow() {
        setWindowTitle(tr9("Classic Applications"));
        setMinimumWidth(520);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(12, 12, 12, 12);
        layout->setSpacing(8);
        auto *title = new QLabel("<b>Classic Applications</b>", this);
        layout->addWidget(title);
        m_intro = new QLabel("Looking for applications installed in Old Dog…", this);
        m_intro->setWordWrap(true);
        layout->addWidget(m_intro);
        m_rows = new QWidget(this);
        m_rowsLayout = new QVBoxLayout(m_rows);
        m_rowsLayout->setContentsMargins(0, 0, 0, 0);
        m_rowsLayout->setSpacing(6);
        auto *scroll = new QScrollArea(this);
        scroll->setWidgetResizable(true);
        scroll->setWidget(m_rows);
        scroll->setFrameShape(QFrame::NoFrame);
        layout->addWidget(scroll, 1);
        auto *close = new QPushButton("Close", this);
        connect(close, &QPushButton::clicked, this, &QDialog::close);
        auto *buttons = new QHBoxLayout;
        buttons->addStretch(1);
        buttons->addWidget(close);
        layout->addLayout(buttons);
    }

    void start() {
        auto *process = new QProcess(this);
        connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                [this, process](int, QProcess::ExitStatus) {
            process->deleteLater();
            load();
        });
        connect(process, &QProcess::errorOccurred, [this, process](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                process->deleteLater();
                load();
            }
        });
        process->start("python3", { scannerPath(), "--scan", "--output", cachePath() });
    }

private:
    QLabel *m_intro = nullptr;
    QWidget *m_rows = nullptr;
    QVBoxLayout *m_rowsLayout = nullptr;
    int m_pending = 0;

    void load() {
        const QJsonDocument catalog = QJsonDocument::fromJson(readFile(cachePath()).toUtf8());
        const QJsonDocument registry = QJsonDocument::fromJson(readFile(registryPath()).toUtf8());
        QList<CatalogApp> apps;
        for (const QJsonValue &value : catalog.object().value("apps").toArray()) {
            const QJsonObject o = value.toObject();
            apps << CatalogApp{ o.value("name").toString(), o.value("path").toString(),
                                o.value("version").toString(), o.value("source").toString() };
        }
        QList<Candidate> candidates;
        for (const QJsonValue &value : registry.object().value("apps").toArray()) {
            const QJsonObject o = value.toObject();
            Adapter a;
            a.id = o.value("id").toString();
            a.matchName = o.value("match").toObject().value("name").toString();
            a.matchVersion = o.value("match").toObject().value("version").toString();
            a.nativeName = o.value("native").toObject().value("name").toString();
            a.desktop = o.value("native").toObject().value("desktop").toString();
            a.package = o.value("native").toObject().value("package").toString();
            a.ready = o.value("native").toObject().value("ready").toString();
            for (const QJsonValue &p : o.value("native").toObject().value("paths").toArray()) {
                a.nativePaths << p.toString();
            }
            a.prompt = o.value("prompt").toString();
            a.setup = o.value("setup").toString();
            if (a.id.isEmpty() || a.matchName.isEmpty() || a.setup.isEmpty()) {
                continue;
            }
            if (nativeInstalled(a) || recentlyLater(a.id)) {
                continue;
            }
            const CatalogApp *best = nullptr;
            int bestScore = -1;
            for (const CatalogApp &app : apps) {
                if (!app.name.contains(a.matchName, Qt::CaseInsensitive)) {
                    continue;
                }
                if (!a.matchVersion.isEmpty() &&
                        !app.version.startsWith(a.matchVersion) &&
                        !app.name.contains(a.matchVersion)) {
                    continue;
                }
                /* Prefer the extracted, installed application over the
                 * install source, and the more specific version (9.0 over 9). */
                int score = (app.source == "host" ? 100 : 0) + app.version.size() * 2 + app.name.size();
                if (score > bestScore) {
                    bestScore = score;
                    best = &app;
                }
            }
            if (best) {
                candidates << Candidate{a, *best};
            }
        }
        if (candidates.isEmpty()) {
            QApplication::quit();
            return;
        }
        m_intro->setText("These applications are installed in Old Dog and have native equivalents.");
        for (const Candidate &candidate : candidates) {
            addRow(candidate);
        }
        adjustSize();
        show();
        platinumSetFrameStyle(this, FrameStyle::MovableModal);
    }

    void addRow(const Candidate &candidate) {
        auto *row = new QWidget(m_rows);
        auto *layout = new QVBoxLayout(row);
        layout->setContentsMargins(6, 6, 6, 6);
        auto *text = new QLabel(QString("<b>%1</b><br>Set up <b>%2</b>")
            .arg(candidate.app.name.toHtmlEscaped(), candidate.adapter.nativeName.toHtmlEscaped()), row);
        text->setWordWrap(true);
        text->setMinimumWidth(320);
        layout->addWidget(text);
        auto *buttonRow = new QHBoxLayout;
        auto *setup = new QPushButton("Set Up", row);
        auto *later = new QPushButton("Later", row);
        auto *never = new QPushButton("Don’t Ask", row);
        buttonRow->addStretch(1);
        buttonRow->addWidget(setup);
        buttonRow->addWidget(later);
        buttonRow->addWidget(never);
        layout->addLayout(buttonRow);
        m_rowsLayout->addWidget(row);

        const Candidate c = candidate;
        connect(later, &QPushButton::clicked, [this, row, c] {
            writeState(c.adapter.id, "later " + QDateTime::currentDateTime().toString(Qt::ISODate));
            row->deleteLater();
            maybeDone();
        });
        connect(never, &QPushButton::clicked, [this, row, c] {
            writeState(c.adapter.id, "never");
            row->deleteLater();
            maybeDone();
        });
        connect(setup, &QPushButton::clicked, [this, row, setup, later, never, c] {
            setup->setEnabled(false);
            later->setEnabled(false);
            never->setEnabled(false);
            /* The workspace can be a package the adapter only sets up
             * (it reads the user's own Illustrator 9 for the artwork). */
            if (!c.adapter.package.isEmpty() && !nativeApplication(c.adapter)) {
                bool installed = false;
                QString error;
                runHelper("appstore", "appstore", "software",
                    { "install", c.adapter.package }, &installed, &error);
                if (!installed) {
                    QString text = c.adapter.nativeName + " could not be installed.";
                    if (!error.isEmpty()) {
                        text += "\n\n" + error;
                    }
                    text += "\n\nInstall it from Software ▸ Extras, then try again.";
                    Alert::ask(text, "OK", {});
                    setup->setEnabled(true);
                    later->setEnabled(true);
                    never->setEnabled(true);
                    return;
                }
            }
            auto *process = new QProcess(this);
            auto *errors = new QString;
            connect(process, &QProcess::readyReadStandardError, [process, errors] {
                errors->append(QString::fromUtf8(process->readAllStandardError()));
                if (errors->size() > 4000) {
                    errors->remove(0, errors->size() - 4000);
                }
            });
            connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                    [this, row, process, errors, c](int code, QProcess::ExitStatus status) {
                if (status == QProcess::NormalExit && code == 0) {
                    writeState(c.adapter.id, "done");
                    row->deleteLater();
                    Alert::ask(c.adapter.nativeName + " is now in your Applications folder.", "OK", {});
                    maybeDone();
                } else {
                    QString text = c.adapter.nativeName + " could not be set up.";
                    if (!errors->trimmed().isEmpty()) {
                        text += "\n\n" + errors->trimmed().right(1200);
                    }
                    Alert::ask(text, "OK", {});
                }
                delete errors;
                process->deleteLater();
            });
            connect(process, &QProcess::errorOccurred, [this, process, errors](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    Alert::ask("The setup helper could not be started.", "OK", {});
                    delete errors;
                    process->deleteLater();
                }
            });
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert("CLASSIC_APP_ID", c.adapter.id);
            env.insert("CLASSIC_APP_NAME", c.app.name);
            env.insert("CLASSIC_APP_PATH", c.app.path);
            env.insert("CLASSIC_APP_SOURCE", c.app.source);
            if (c.app.source == "host" && c.adapter.id == "illustrator-9") {
                env.insert("AI9_SOURCE", c.app.path);
            }
            if (c.app.source == "host" && c.adapter.id == "photoshop-6") {
                env.insert("PS6_SOURCE", c.app.path);
            }
            if (QFileInfo::exists("/usr/lib/zacos9/illustrator9/bin/inkscape")) {
                env.insert("PREFIX", "/usr/lib/zacos9/illustrator9");
            }
            process->setProcessEnvironment(env);
            process->start("/bin/sh", { c.adapter.setup });
        });
    }

    void maybeDone() {
        m_pending = 0;
        for (int i = 0; i < m_rowsLayout->count(); i++) {
            if (auto *item = m_rowsLayout->itemAt(i); item && item->widget() && item->widget()->isVisible()) {
                m_pending++;
            }
        }
        if (m_pending == 0) {
            close();
            QApplication::quit();
        }
    }
};

int main(int argc, char *argv[]) {
    qputenv("QT_WAYLAND_DISABLE_WINDOWDECORATION", "1");
    QApplication app(argc, argv);
    zacos9_i18n_init();
    QApplication::setApplicationName(tr9("Classic Applications"));
    QGuiApplication::setDesktopFileName("zacos9-classic-bridge");
    platinumShellInit();

    if (!qgetenv("XDG_CURRENT_DESKTOP").contains("ZacOS9")) {
        return 0;
    }
    BridgeWindow window;
    window.start();
    return app.exec();
}
