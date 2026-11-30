/*
 * zacos9-ai9setup: offer the native Illustrator 9 workspace when the user's
 * own Illustrator 9 is found in Old Dog.  The native workspace is a separate
 * Inkscape fork; Old Dog keeps the Classic application.
 */
#include <QApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProgressBar>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QLabel>

#include "alert.h"
#include "platinumshell.h"
#include "tr.h"

static constexpr int ASK_AGAIN_DAYS = 14;

static QString profileDir() {
    return qEnvironmentVariable("INKSCAPE_PROFILE_DIR",
        QDir::homePath() + "/.config/inkscape-ai9");
}

static QString markerFile() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + "/zacos9/ai9setup-dismissed";
}

static bool workspaceReady() {
    const QString profile = profileDir();
    bool entry = false;
    for (const QString &dir : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        if (QFileInfo::exists(dir + "/applications/illustrator9-workspace.desktop")) {
            entry = true;
            break;
        }
    }
    return QFileInfo::exists(profile + "/icons/AI9/index.theme") &&
        entry &&
        (QFileInfo::exists(QDir::homePath() + "/.local/opt/inkscape-ai9/bin/inkscape") ||
         QFileInfo::exists("/usr/lib/zacos9/illustrator9/bin/inkscape"));
}

static bool recentlyDismissed() {
    const QFileInfo marker(markerFile());
    return marker.exists() &&
        marker.lastModified().daysTo(QDateTime::currentDateTime()) < ASK_AGAIN_DAYS;
}

static void writeDismissed() {
    QDir().mkpath(QFileInfo(markerFile()).absolutePath());
    QFile f(markerFile());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QDateTime::currentDateTime().toString(Qt::ISODate).toUtf8());
    }
}

/* A local, extracted copy of AI9 is easiest; otherwise the installer reads
 * the Macintosh HD image itself. */
static QString hostAi9() {
    const QStringList candidates = {
        QDir::homePath() + "/Classic/Adobe Illustrator 9.0",
        QDir::homePath() + "/Classic/Adobe Illustrator 9",
    };
    for (const QString &dir : candidates) {
        const QDir resources(dir + "/.rsrc");
        if (resources.exists() &&
                !resources.entryList({ "Adobe Illustrator*" }, QDir::Files).isEmpty()) {
            return dir;
        }
    }
    return {};
}

static QString macHfs() {
    const QString installed = "/usr/share/zacos9/tools/mac-hfs.py";
    if (QFileInfo::exists(installed)) {
        return installed;
    }
    return QDir::homePath() + "/Projects/ZacOS/tools/mac-hfs.py";
}

static QString installer() {
    const QString installed = "/usr/share/zacos9/tools/ai9/install-illustrator9.sh";
    if (QFileInfo::exists(installed)) {
        return installed;
    }
    return QDir::homePath() + "/Projects/ZacOS/tools/ai9/install-illustrator9.sh";
}

class Progress : public QDialog {
public:
    explicit Progress(QWidget *parent = nullptr) : QDialog(parent) {
        setWindowTitle("Illustrator 9 Workspace");
        setFixedSize(360, 96);
        auto *layout = new QVBoxLayout(this);
        auto *label = new QLabel(
            "Setting up the native Illustrator 9 workspace…\n"
            "An administrator password may be requested for the native app.", this);
        label->setWordWrap(true);
        auto *bar = new QProgressBar(this);
        bar->setRange(0, 0);
        bar->setTextVisible(false);
        layout->addWidget(label);
        layout->addWidget(bar);
    }
};

static void runSetup(const QString &source, QApplication &app) {
    auto *progress = new Progress;
    platinumSetFrameStyle(progress, FrameStyle::MovableModal);
    progress->show();

    auto *process = new QProcess(&app);
    auto *errors = new QString;
    QObject::connect(process, &QProcess::readyReadStandardError, [process, errors] {
        errors->append(QString::fromUtf8(process->readAllStandardError()));
        if (errors->size() > 4000) {
            errors->remove(0, errors->size() - 4000);
        }
    });
    QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     [=, &app](int code, QProcess::ExitStatus status) {
        progress->close();
        progress->deleteLater();
        if (status == QProcess::NormalExit && code == 0) {
            Alert::ask("Illustrator 9 Workspace is now in your Applications folder.", "OK", {});
        } else {
            QString text = "The Illustrator 9 workspace could not be set up.";
            if (!errors->trimmed().isEmpty()) {
                text += "\n\n" + errors->trimmed().right(1200);
            }
            Alert::ask(text, "OK", {});
        }
        delete errors;
        app.quit();
    });
    QObject::connect(process, &QProcess::errorOccurred, [=, &app](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) {
            return;
        }
        progress->close();
        progress->deleteLater();
        Alert::ask("The Illustrator 9 setup helper could not be started.", "OK", {});
        delete errors;
        app.quit();
    });

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (!source.isEmpty()) {
        env.insert("AI9_SOURCE", source);
    }
    if (QFileInfo::exists("/usr/lib/zacos9/illustrator9/bin/inkscape")) {
        env.insert("PREFIX", "/usr/lib/zacos9/illustrator9");
    }
    process->setProcessEnvironment(env);
    process->start("/bin/sh", { installer() });
}

static bool prompt(const QString &source, QApplication &app) {
    if (Alert::ask("Illustrator 9 is installed in Old Dog.\n\n"
                   "Set up the native Illustrator 9 workspace in your Applications folder?",
                   "Set Up", "Later")) {
        runSetup(source, app);
        return true;
    }
    writeDismissed();
    return false;
}

int main(int argc, char *argv[]) {
    qputenv("QT_WAYLAND_DISABLE_WINDOWDECORATION", "1");
    QApplication app(argc, argv);
    zacos9_i18n_init();
    QApplication::setApplicationName(tr9("Illustrator 9 Workspace Setup"));
    QGuiApplication::setDesktopFileName("zacos9-ai9setup");
    platinumShellInit();

    const QByteArray desktop = qgetenv("XDG_CURRENT_DESKTOP");
    if (!desktop.contains("ZacOS9")) {
        return 0;
    }
    if (workspaceReady() || recentlyDismissed()) {
        return 0;
    }

    const QString source = hostAi9();
    if (!source.isEmpty()) {
        if (!prompt(source, app)) {
            return 0;
        }
        return app.exec();
    }

    const QString disk = QDir::homePath() + "/Classic/Macintosh HD (PPC).dsk";
    if (!QFileInfo::exists(disk)) {
        return 0;
    }

    /* No extracted copy: ask the disk's catalog whether AI9 is installed. */
    auto *check = new QProcess(&app);
    QObject::connect(check, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     [&app, check](int, QProcess::ExitStatus) {
        const QString listing = QString::fromUtf8(check->readAllStandardOutput());
        if (listing.contains("Adobe Illustrator")) {
            if (!prompt({}, app)) {
                app.quit();
            }
        } else {
            app.quit();
        }
    });
    QObject::connect(check, &QProcess::errorOccurred, [&app](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            app.quit();
        }
    });
    check->start("python3", { macHfs(), "--image", disk, "--list" });
    return app.exec();
}
