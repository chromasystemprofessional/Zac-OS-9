#include "installedfonts.h"

#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QHash>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

namespace {

QString run(const QString &program, const QStringList &args, bool allFonts = false) {
	QProcess p;
	if (allFonts) {
		/* Fontconfig as the system has it, not the session's chosen few. */
		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.remove("FONTCONFIG_FILE");
		p.setProcessEnvironment(env);
	}
	p.start(program, args);
	if (!p.waitForFinished(20000)) {
		p.kill();
		return QString();
	}
	return QString::fromUtf8(p.readAllStandardOutput());
}

QString xmlEscape(QString s) {
	return s.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;");
}

bool systemFontFile(const QString &file) {
	return file.startsWith("/usr/share/fonts/") || file.startsWith("/usr/local/share/fonts/");
}

} // namespace

QString installedFontsConfPath() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
		"/zacos9/fonts-installed.conf";
}

QStringList registeredInstalledFamilies() {
	QFile f(installedFontsConfPath());
	QStringList families;
	if (!f.open(QIODevice::ReadOnly)) {
		return families;
	}
	static const QRegularExpression re("<string>([^<]*)</string>");
	auto it = re.globalMatch(QString::fromUtf8(f.readAll()));
	while (it.hasNext()) {
		QString family = it.next().captured(1);
		family.replace("&lt;", "<").replace("&gt;", ">").replace("&amp;", "&");
		if (!families.contains(family)) {
			families << family;
		}
	}
	return families;
}

QList<InstalledFont> unregisteredInstalledFonts() {
	/* What programs see now (this session's fontconfig). */
	QSet<QString> visible;
	for (const QString &line : run("fc-list", { "--format", "%{family[0]}\\n" }).split('\n')) {
		if (!line.trimmed().isEmpty()) {
			visible.insert(line.trimmed());
		}
	}
	/* Everything installed for the whole system. */
	QHash<QString, InstalledFont> hidden;
	QStringList order;
	for (const QString &line : run("fc-list", { "--format", "%{file}\\t%{family[0]}\\n" }, true).split('\n')) {
		const QString file = line.section('\t', 0, 0);
		const QString family = line.section('\t', 1).trimmed();
		if (family.isEmpty() || !systemFontFile(file) || visible.contains(family)) {
			continue;
		}
		if (!hidden.contains(family)) {
			hidden.insert(family, InstalledFont{ family, {}, {} });
			order << family;
		}
		hidden[family].files << file;
	}
	if (hidden.isEmpty()) {
		return {};
	}
	/* Which package each file came with, and whether it was chosen by hand. */
	QStringList packaged;
	for (const InstalledFont &f : hidden) {
		for (const QString &file : f.files) {
			if (file.startsWith("/usr/share/fonts/")) {
				packaged << file;
			}
		}
	}
	QHash<QString, QString> owner;
	for (int i = 0; i < packaged.size(); i += 200) {
		const QString out = run("dpkg-query", QStringList{ "-S" } + packaged.mid(i, 200));
		for (const QString &line : out.split('\n')) {
			const int colon = line.indexOf(": /");
			if (colon > 0) {
				owner.insert(line.mid(colon + 2).trimmed(), line.left(colon).section(':', 0, 0).section(',', 0, 0).trimmed());
			}
		}
	}
	const QSet<QString> manual = [] {
		QSet<QString> set;
		for (const QString &p : run("apt-mark", { "showmanual" }).split('\n')) {
			if (!p.trimmed().isEmpty()) {
				set.insert(p.trimmed().section(':', 0, 0));
			}
		}
		return set;
	}();
	QList<InstalledFont> out;
	for (const QString &family : order) {
		InstalledFont f = hidden.value(family);
		bool chosen = false;
		for (const QString &file : f.files) {
			if (file.startsWith("/usr/local/share/fonts/")) {
				chosen = true;
				break;
			}
			const QString pkg = owner.value(file);
			if (!pkg.isEmpty() && manual.contains(pkg) && !pkg.startsWith("zacos9")) {
				f.package = pkg;
				chosen = true;
				break;
			}
		}
		if (chosen) {
			out << f;
		}
	}
	std::sort(out.begin(), out.end(), [](const InstalledFont &a, const InstalledFont &b) {
		return a.family.localeAwareCompare(b.family) < 0;
	});
	return out;
}

bool registerInstalledFonts(const QList<InstalledFont> &fonts, QString *error) {
	QStringList families = registeredInstalledFamilies();
	for (const InstalledFont &f : fonts) {
		if (!families.contains(f.family)) {
			families << f.family;
		}
	}
	QString xml = "<?xml version=\"1.0\"?>\n<!DOCTYPE fontconfig SYSTEM \"urn:fontconfig:fonts.dtd\">\n"
		"<!-- Fonts installed with apt that the Appearance control panel lets\n"
		"     programs use (Fonts > Add Installed Fonts). zacos9-fonts.conf\n"
		"     includes this file. -->\n<fontconfig>\n  <selectfont>\n    <acceptfont>\n";
	for (const QString &family : families) {
		xml += "      <pattern><patelt name=\"family\"><string>" + xmlEscape(family) +
			"</string></patelt></pattern>\n";
	}
	xml += "    </acceptfont>\n  </selectfont>\n</fontconfig>\n";
	QDir().mkpath(QFileInfo(installedFontsConfPath()).path());
	QSaveFile out(installedFontsConfPath());
	if (!out.open(QIODevice::WriteOnly) || out.write(xml.toUtf8()) < 0 || !out.commit()) {
		if (error) {
			*error = out.errorString();
		}
		return false;
	}
	for (const InstalledFont &f : fonts) {
		for (const QString &file : f.files) {
			QFontDatabase::addApplicationFont(file);
		}
	}
	return true;
}
