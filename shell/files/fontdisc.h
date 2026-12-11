#pragma once

#include <QString>

/*
 * A disc or image that looks like a font collection, for the desktop's
 * insertion prompt. A Mac font disc keeps its fonts in resource forks, so
 * it is recognised by its HFS volume name; a data disc by the font files
 * it shows.
 */
struct FontDisc {
	QString name;      /* the disc's label, or its mount point's name */
	QString path;      /* the mount point, when it has one */
	QString device;    /* /dev/sr0, /dev/loop0, … for a Mac disc */
	int fontCount = 0; /* font files found, at most 10; 0 when only the label knew */
	bool mac = false;  /* resource forks need the device, not the mount */

	/* What to give zacos9-fontcase: the device for a Mac disc, else the
	 * mounted folder. */
	QString openPath() const;
};

/* Whether `mountPath` (or, unmounted, `device`) looks like a font disc.
 * Cheap enough to run when a volume appears: it stops after ten fonts, and
 * an unmounted Mac disc needs only its volume header. */
bool fontDiscLook(const QString &mountPath, const QString &device, FontDisc *disc);
