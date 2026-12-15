#include "fontchoice.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRawFont>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <cmath>
#include <fontconfig/fontconfig.h>

#include "process.h"

namespace {

/* What zacos9-fonts.conf accepted by family before there were choices:
 * the free fonts that stand in for Mac OS 9's, and the Noto families for
 * Japanese and Arabic (as the Fonts folder lists them: fontMacFamilies). */
const char *const SHIPPED[] = { "Nimbus Sans", "Nimbus Roman", "Nimbus Mono PS", "P052", "C059",
	"Standard Symbols PS", "Z003", "Linux Libertine O", "DejaVu Sans", "DejaVu Sans Mono",
	"Liberation Sans", "Liberation Serif", "Liberation Mono", "Comic Neue", "ZacOS 9 System",
	"ZacOS 9 Views", "Cloecoal", "Noto Sans CJK JP", "Noto Serif CJK JP", "Noto Sans Mono CJK JP",
	"Noto Sans Arabic" };

QString systemRoot() {
	const QByteArray env = qgetenv("ZACOS9_FONTS_ROOT");
	return env.isEmpty() ? QString() : QString::fromLocal8Bit(env);
}

bool systemFontFile(const QString &file) {
	const QString root = systemRoot();
	if (!root.isEmpty()) {
		return file.startsWith(root + "/");
	}
	return file.startsWith("/usr/share/fonts/") || file.startsWith("/usr/local/share/fonts/");
}

QString fcString(FcPattern *p, const char *object) {
	FcChar8 *s = nullptr;
	return FcPatternGetString(p, object, 0, &s) == FcResultMatch && s
		? QString::fromUtf8(reinterpret_cast<const char *>(s)) : QString();
}

/* A font's English family name, where it has one. A font
 * may list a Japanese name first ("VL ゴシック", then "VL Gothic"), and
 * the names the panel knows (required, shipped) are the English ones. */
QString fcFamily(FcPattern *p) {
	FcChar8 *name = nullptr, *lang = nullptr;
	for (int i = 0; FcPatternGetString(p, FC_FAMILY, i, &name) == FcResultMatch && name; i++) {
		if (FcPatternGetString(p, FC_FAMILYLANG, i, &lang) == FcResultMatch && lang &&
				QByteArray(reinterpret_cast<const char *>(lang)) == "en") {
			return QString::fromUtf8(reinterpret_cast<const char *>(name));
		}
	}
	return fcString(p, FC_FAMILY);
}

int fcInt(FcPattern *p, const char *object, int fallback) {
	int v = 0;
	return FcPatternGetInteger(p, object, 0, &v) == FcResultMatch ? v : fallback;
}

/* Monospaced as a Terminal needs: Fontconfig says so, or (Japanese fonts
 * with a few odd glyphs, which it calls neither) its Latin letters all one
 * width and its kana and kanji twice that, measured. */
bool terminalReady(const FontFace &f, int spacing) {
	if (spacing == FC_MONO || spacing == FC_DUAL || spacing == FC_CHARCELL) {
		return true;
	}
	if (f.family.contains(QLatin1String("Mono"), Qt::CaseInsensitive)) {
		return true;
	}
	if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
		return false; /* QRawFont needs one: --update, tests */
	}
	if (f.file.endsWith(QLatin1String(".ttc"), Qt::CaseInsensitive) ||
			f.file.endsWith(QLatin1String(".otc"), Qt::CaseInsensitive)) {
		return false; /* QRawFont reads a collection's first face only */
	}
	QRawFont raw(f.file, 24);
	if (!raw.isValid()) {
		return false;
	}
	auto advance = [&raw](QChar ch) -> qreal {
		const QList<quint32> glyphs = raw.glyphIndexesForString(QString(ch));
		if (glyphs.isEmpty() || glyphs.first() == 0) {
			return -1;
		}
		return raw.advancesForGlyphIndexes(glyphs).value(0).x();
	};
	const qreal cell = advance('W');
	if (cell <= 0) {
		return false;
	}
	for (const QChar ch : QStringLiteral("iMl0@_.mw")) {
		if (std::abs(advance(ch) - cell) > 0.5) {
			return false;
		}
	}
	for (const QChar ch : QStringLiteral("あア漢")) {
		const qreal a = advance(ch);
		if (a > 0 && std::abs(a - 2 * cell) > 0.75) {
			return false;
		}
	}
	return true;
}

} // namespace

bool requiredFace(const QString &family, const QString &style) {
	if (family == QLatin1String("ZacOS 9 System") || family == QLatin1String("ZacOS 9 Views") ||
			family == QLatin1String("Cloecoal")) {
		return true;
	}
	/* The system font's Japanese face (lib/text.c), Regular and Bold. */
	if (family == QLatin1String("Noto Sans CJK JP")) {
		return style == QLatin1String("Regular") || style == QLatin1String("Bold");
	}
	/* Its Latin face (lib/text.c), and Arabic's (lib/shaping.c). */
	return family == QLatin1String("DejaVu Sans") || family == QLatin1String("Noto Sans Arabic");
}

QList<FontFace> installedFaces(bool packages) {
	FcConfig *config = FcConfigCreate();
	const QByteArray conf = qgetenv("ZACOS9_FONTS_CONF");
	if (!FcConfigParseAndLoad(config, reinterpret_cast<const FcChar8 *>(
			conf.isEmpty() ? "/etc/fonts/fonts.conf" : conf.constData()), FcTrue) ||
			!FcConfigBuildFonts(config)) {
		FcConfigDestroy(config);
		return {};
	}
	FcPattern *all = FcPatternCreate();
	FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, FC_FAMILYLANG, FC_STYLE, FC_FILE, FC_INDEX, FC_WEIGHT,
		FC_SLANT, FC_SPACING, nullptr);
	FcFontSet *set = FcFontList(config, all, os);
	QList<FontFace> faces;
	QSet<QString> keys;
	for (int i = 0; set && i < set->nfont; i++) {
		FcPattern *p = set->fonts[i];
		FontFace f;
		f.file = fcString(p, FC_FILE);
		f.family = fcFamily(p);
		f.style = fcString(p, FC_STYLE);
		if (f.family.isEmpty() || f.style.isEmpty() || !systemFontFile(f.file)) {
			continue;
		}
		/* A name Debian's alternatives make for another font
		 * (fonts-japanese-gothic.ttf for VL Gothic): the font itself. */
		const QFileInfo info(f.file);
		if (info.isSymLink() && info.exists()) {
			f.file = info.canonicalFilePath();
		}
		if (keys.contains(f.key())) {
			continue; /* the same face in two files (a .otf and a .ttf) */
		}
		keys.insert(f.key());
		f.index = fcInt(p, FC_INDEX, 0);
		f.weight = fcInt(p, FC_WEIGHT, FC_WEIGHT_REGULAR);
		f.slant = fcInt(p, FC_SLANT, FC_SLANT_ROMAN) != FC_SLANT_ROMAN;
		f.mono = terminalReady(f, fcInt(p, FC_SPACING, FC_PROPORTIONAL));
		f.required = requiredFace(f.family, f.style);
		faces << f;
	}
	if (set) {
		FcFontSetDestroy(set);
	}
	FcObjectSetDestroy(os);
	FcPatternDestroy(all);
	FcConfigDestroy(config);
	/* A family is all one kind: if any face of it is monospaced, so is it. */
	QSet<QString> monoFamilies;
	for (const FontFace &f : faces) {
		if (f.mono) {
			monoFamilies.insert(f.family);
		}
	}
	for (FontFace &f : faces) {
		f.mono = monoFamilies.contains(f.family);
	}
	if (packages) {
		QStringList files;
		for (const FontFace &f : faces) {
			if (f.file.startsWith("/usr/share/fonts/") && !files.contains(f.file)) {
				files << f.file;
			}
		}
		QHash<QString, QString> owner;
		for (int i = 0; i < files.size(); i += 200) {
			const ProcessResult result = runProcess("dpkg-query",
				QStringList{ "-S" } + files.mid(i, 200), { {}, 20000 });
			for (const QString &line : QString::fromUtf8(result.out).split('\n')) {
				const int colon = line.indexOf(": /");
				if (colon > 0) {
					owner.insert(line.mid(colon + 2).trimmed(),
						line.left(colon).section(':', 0, 0).section(',', 0, 0).trimmed());
				}
			}
		}
		for (FontFace &f : faces) {
			f.set = owner.value(f.file);
			if (f.set.isEmpty()) {
				f.set = QFileInfo(f.file).absolutePath();
			}
		}
	}
	return faces;
}

QString fontChoicePath() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/zacos9/fonts-chosen.json";
}

QString fontChoiceConfPath() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/zacos9/fonts-chosen.conf";
}

/* Families Appearance's Add Installed Fonts accepted (fonts-installed.conf). */
static QStringList oldInstalledFamilies() {
	QFile f(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
		"/zacos9/fonts-installed.conf");
	QStringList families;
	if (!f.open(QIODevice::ReadOnly)) {
		return families;
	}
	static const QRegularExpression re("<string>([^<]*)</string>");
	auto it = re.globalMatch(QString::fromUtf8(f.readAll()));
	while (it.hasNext()) {
		families << it.next().captured(1).replace("&lt;", "<").replace("&gt;", ">").replace("&amp;", "&");
	}
	return families;
}

FontChoice loadFontChoice(const QList<FontFace> &installed) {
	FontChoice c;
	QFile f(fontChoicePath());
	if (f.open(QIODevice::ReadOnly)) {
		const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
		for (const QJsonValue &v : o["used"].toArray()) {
			c.used.insert(v.toString());
		}
		for (const QJsonValue &v : o["seen"].toArray()) {
			c.seen.insert(v.toString());
		}
		if (!o.isEmpty()) {
			return c;
		}
	}
	/* No choices yet: what the desktop used before. */
	QStringList families = oldInstalledFamilies();
	for (const char *family : SHIPPED) {
		families << QString::fromUtf8(family);
	}
	for (const FontFace &face : installed) {
		c.seen.insert(face.key());
		if (families.contains(face.family)) {
			c.used.insert(face.key());
		}
	}
	return c;
}

void pruneFontChoice(FontChoice *choice, const QList<FontFace> &installed) {
	QSet<QString> there;
	for (const FontFace &f : installed) {
		there.insert(f.key());
	}
	choice->used.intersect(there);
	choice->seen.intersect(there);
}

static QString xmlEscape(QString s) {
	return s.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;");
}

static bool writeFile(const QString &path, const QByteArray &data, QString *error) {
	QDir().mkpath(QFileInfo(path).path());
	QSaveFile out(path);
	if (!out.open(QIODevice::WriteOnly) || out.write(data) < 0 || !out.commit()) {
		if (error) {
			*error = out.errorString();
		}
		return false;
	}
	return true;
}

bool saveFontChoice(const FontChoice &choice, const QList<FontFace> &installed, QString *error) {
	QStringList used(choice.used.begin(), choice.used.end());
	QStringList seen(choice.seen.begin(), choice.seen.end());
	used.sort();
	seen.sort();
	QJsonObject o;
	o["used"] = QJsonArray::fromStringList(used);
	o["seen"] = QJsonArray::fromStringList(seen);
	if (!writeFile(fontChoicePath(), QJsonDocument(o).toJson(), error)) {
		return false;
	}
	QString xml = "<?xml version=\"1.0\"?>\n<!DOCTYPE fontconfig SYSTEM \"urn:fontconfig:fonts.dtd\">\n"
		"<!-- The fonts chosen in Font Manager (written from fonts-chosen.json;\n"
		"     zacos9-fonts.conf includes this file). -->\n<fontconfig>\n  <selectfont>\n    <acceptfont>\n";
	/* Each face by its file and its place in it: a face has several
	 * family and style names (Noto Sans CJK KR Thin is also "Regular"), so
	 * a family-and-style pattern would accept faces not chosen. */
	for (const FontFace &f : installed) {
		if (!choice.used.contains(f.key()) || f.required) {
			continue;
		}
		xml += "      <!-- " + xmlEscape(f.family).replace("--", "- -") + ", " +
			xmlEscape(f.style).replace("--", "- -") + " -->\n" +
			"      <pattern><patelt name=\"file\"><string>" + xmlEscape(f.file) +
			"</string></patelt><patelt name=\"index\"><int>" + QString::number(f.index) +
			"</int></patelt></pattern>\n";
	}
	xml += "    </acceptfont>\n  </selectfont>\n</fontconfig>\n";
	return writeFile(fontChoiceConfPath(), xml.toUtf8(), error);
}
