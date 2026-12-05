#pragma once

/*
 * Which installed fonts programs may use (the Font Manager
 * control panel, zacos9-fontsettings). zacos9-fonts.conf hides every font
 * but the few the desktop can't do without; the rest are accepted face by
 * face (by file) from ~/.config/zacos9/fonts-chosen.conf, which
 * this writes from the person's choices in fonts-chosen.json:
 *
 *   used   the faces chosen ("Family\tStyle")
 *   seen   every face the panel has shown; one installed since is new,
 *          and not used until it is chosen
 *
 * A face no longer installed is forgotten, so one installed again is new.
 * Before any choice, the families ZacOS shipped accepted (and those
 * Appearance's Add Installed Fonts… accepted) are used, and every face
 * installed then counts as seen.
 */

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

struct FontFace {
	QString family, style;
	QString file;
	int index = 0;        /* the face in a collection (.ttc) */
	int weight = 80;      /* Fontconfig's: 80 regular, 200 bold */
	bool slant = false;   /* italic or oblique */
	bool mono = false;    /* monospaced or dual-width (Terminal-ready) */
	QString set;          /* the Debian package, or the folder outside one */
	bool required = false;
	QString key() const { return family + '\t' + style; }
};

/* Every face installed for the whole system (/usr/share/fonts,
 * /usr/local/share/fonts), as the system's Fontconfig sees them, not the
 * session's chosen few. ZACOS9_FONTS_CONF (a fonts.conf) and
 * ZACOS9_FONTS_ROOT (the folder counted as the system's) stand in, in tests.
 * With packages, each face's set is its package (dpkg-query). */
QList<FontFace> installedFaces(bool packages);

/* The faces ZacOS can't draw without: always used, not offered. */
bool requiredFace(const QString &family, const QString &style);

struct FontChoice {
	QSet<QString> used, seen;
};

QString fontChoicePath();     /* fonts-chosen.json */
QString fontChoiceConfPath(); /* fonts-chosen.conf */
/* The person's choices, or (none yet) the defaults described above. */
FontChoice loadFontChoice(const QList<FontFace> &installed);
/* Forgets the faces no longer installed. */
void pruneFontChoice(FontChoice *choice, const QList<FontFace> &installed);
/* Writes the choices and the Fontconfig file made from them. */
bool saveFontChoice(const FontChoice &choice, const QList<FontFace> &installed, QString *error);
