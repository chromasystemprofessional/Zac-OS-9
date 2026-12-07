#pragma once

#include <QStringList>
#include <functional>

#include "draw.h"

class QObject;
QString desktopPatternsFolder();
int desktopPatternCount();
QString desktopPatternId(int index);
QString desktopPatternName(int index);
int desktopPatternFind(const QString &id);
bool desktopPatternAvailable(const QString &id);
void desktopPatternFill(pl_canvas *canvas, int index, int x0, int y0, int x1, int y1);
/* A preview of the tile: centred when it is larger than the preview, tiled
 * when smaller. Used by the Appearance panel's swatch and theme cards. */
void desktopPatternPreview(pl_canvas *canvas, int index, int x0, int y0, int w, int h);
QStringList desktopPatternErrors();
void watchDesktopPatterns(QObject *owner, std::function<void()> changed);
QString desktopWallpaperFolder();
int desktopWallpaperCount();
QString desktopWallpaperId(int index);
QString desktopWallpaperName(int index);
int desktopWallpaperFind(const QString &id);
bool desktopWallpaperAvailable(const QString &id);
QStringList desktopWallpaperErrors();
void watchDesktopWallpaper(QObject *owner, std::function<void()> changed);
void desktopWallpaperFill(pl_canvas *canvas, int index, const QString &mode,
	int x0, int y0, int x1, int y1);
void desktopBackgroundFill(pl_canvas *canvas, int width, int height);
/* Writes the chosen desktop background to the cache for the compositor's
 * startup screen: the pattern tile or wallpaper image, so custom patterns
 * and pictures reach the boot too. Built-in patterns need no file. */
void saveStartupBackground();
