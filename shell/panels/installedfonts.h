#pragma once

#include <QList>
#include <QString>
#include <QStringList>

/*
 * Fonts installed with apt that programs don't see yet.
 * zacos9-fonts.conf hides every font but ZacOS's own families, and the
 * Sniffer accepts the ones dropped into the Fonts folder (fonts-own.conf);
 * Appearance > Fonts can accept these too, by family, in
 * ~/.config/zacos9/fonts-installed.conf.
 *
 * Only fonts the person chose count: those of packages apt marks as
 * installed by hand (apt-mark showmanual), and fonts in /usr/local/share/fonts.
 * The many families ZacOS's own dependencies bring (fonts-noto-core's
 * hundreds of scripts) stay hidden, as before.
 */
struct InstalledFont {
	QString family;
	QStringList files;
	QString package; /* empty: /usr/local/share/fonts */
};

QString installedFontsConfPath();
/* The families accepted in fonts-installed.conf so far. */
QStringList registeredInstalledFamilies();
/* Fonts of hand-installed packages that programs can't use yet. */
QList<InstalledFont> unregisteredInstalledFonts();
/* Accepts these families (with those already there); also adds their files
 * to this program's own font list, so its menus show them at once. */
bool registerInstalledFonts(const QList<InstalledFont> &fonts, QString *error);
