#ifndef ZACOS9_WELCOME_H
#define ZACOS9_WELCOME_H

#include "draw.h"
#include "icons.h"
#include "text.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The startup screen, after Mac OS 9's "Starting up..." screen (measured
 * from a screenshot of it; nothing of Apple's is used): a light grey panel
 * with a black line round it, a white box inset in it, the ZacOS dog at the
 * top of the white box, "Zac OS 9" (Zac black, OS 9 blue) under it, and below
 * the white box "Starting up..." and a progress bar. It sits on the desktop
 * pattern, with the extensions' icons along the bottom, and is drawn by the
 * compositor (compositor/src/startup.c) and, ahead of time into pictures,
 * by the boot splash (boot/make-splash.c, boot/plymouth/zacos9.script).
 *
 * Everything is laid out on the 1984 Macintosh's 512x342 screen, scaled by
 * a whole number for the display (pl_welcome_scale), so the compositor and
 * the splash match pixel for pixel. The 1984 screen is only the stage: the
 * panel keeps the Mac OS 9 screen's proportions (272 x 241, the same
 * 856:759 as the original's).
 */
#define PL_WELCOME_SCREEN_W 512 /* the stage */
#define PL_WELCOME_SCREEN_H 342
#define PL_WELCOME_MAX_SCALE 6 /* the largest scale there are pictures for */
#define PL_WELCOME_ICON 32     /* Happy Zac, square */

/* The grey panel, its 1 px black line included. */
#define PL_STARTUP_BOX_X 120
#define PL_STARTUP_BOX_Y 20
#define PL_STARTUP_BOX_W 272
#define PL_STARTUP_BOX_H 241
/* The white box inside it, from the panel's top-left. */
#define PL_STARTUP_WHITE_X 22
#define PL_STARTUP_WHITE_Y 17
#define PL_STARTUP_WHITE_W 228
#define PL_STARTUP_WHITE_H 166
/* The dog and the wordmark in the white box, from its top-left. */
#define PL_STARTUP_DOG 72
#define PL_STARTUP_DOG_Y 22
#define PL_STARTUP_WORDMARK_W 156
#define PL_STARTUP_WORDMARK_H 44
#define PL_STARTUP_WORDMARK_Y 104
/* "Starting up..." and the bar below the white box, from the panel's top-left. */
#define PL_STARTUP_STATUS_BASELINE 202
#define PL_STARTUP_STATUS "Starting up..."
#define PL_STARTUP_BAR_X 84
#define PL_STARTUP_BAR_Y 212
#define PL_STARTUP_BAR_W 104
#define PL_STARTUP_BAR_H 9

/* The scale for a w x h display: the largest whole number the stage fits
 * in that many times, from 1 to PL_WELCOME_MAX_SCALE. */
int pl_welcome_scale(int w, int h);

/* The pictures (assets/boot), at PL_WELCOME_MAX_SCALE sizes, ARGB with
 * straight alpha; NULL if missing. Loaded once from $ZACOS9_BOOT_ART, the
 * installed /usr/share/zacos9/boot or the source tree. */
enum pl_boot_art { PL_ART_HAPPY_ZAC, PL_ART_LOGO, PL_ART_WORDMARK };
const uint32_t *pl_boot_art(enum pl_boot_art art, int scale);

/* Happy Zac's top-left, centred on a w x h display; and Happy Zac itself on
 * white, filling the canvas. */
void pl_happy_zac_origin(int w, int h, int *x, int *y);
void pl_happy_zac_paint(struct pl_canvas *c, int w, int h);

/* Top-left of the grey panel on a w x h display: where it sits on the stage,
 * the stage centred on this display. */
void pl_startup_box_origin(int w, int h, int *x, int *y);
/* The panel, white box, dog, wordmark, status line and empty bar, at
 * `scale`, its corner at (bx, by). The bar fills with
 * pl_startup_bar_paint. */
void pl_startup_box_paint(struct pl_canvas *c, int bx, int by, int scale,
	const struct plat_text *status);
/* The bar's dark part, `fraction` (0 to 1) of its inside. */
void pl_startup_bar_paint(struct pl_canvas *c, int bx, int by, int scale,
	double fraction);

/* The extensions' icons along the bottom of the screen, left to right,
 * starting a new row above when one is full, as Mac OS did. The numbers are
 * at scale 1; the icons grow with the stage, as the splash's do. */
#define PL_PARADE_ICON   32
#define PL_PARADE_GAP    8   /* pixels between icons */
#define PL_PARADE_BOTTOM 12  /* gap from the screen's bottom */
#define PL_PARADE_LEFT   16  /* gap from the screen's left */
void pl_parade_slot(int w, int h, int scale, int i, int *x, int *y);
void pl_parade_paint(struct pl_canvas *c, int w, int h, int scale,
	const enum pl_icon_kind *icons, int n);

#ifdef __cplusplus
}
#endif

#endif
