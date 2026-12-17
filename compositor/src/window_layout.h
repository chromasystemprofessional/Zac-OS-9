#ifndef ZACOS9_WINDOW_LAYOUT_H
#define ZACOS9_WINDOW_LAYOUT_H

#include <stdbool.h>

#include "decor.h"

/*
 * Appearance layout (layo) window frames decoded by the Theme Installer into
 * a bundle's chrome/layouts.txt. A layout drives every visible piece of a
 * document or movable-modal frame: item order, clipping, transparent gaps,
 * the title text's variable-width placard and the box metrics. Bundles
 * without a layout keep the older chrome-skin path in decor.c.
 */

bool window_layout_for(enum decor_style style);
bool window_layout_margins(enum decor_style style, struct decor_margins *out);
int window_layout_collapsed_height(enum decor_style style);
void window_layout_paint(struct pl_canvas *c, const struct decor_state *st);
bool window_layout_hit(const struct decor_state *st, int x, int y,
		enum decor_part *part);
bool window_layout_box(const struct decor_state *st, enum decor_part part,
		int *x0, int *y0, int *x1, int *y1);
bool window_layout_title_hit(const struct decor_state *st, int x, int y);
bool window_layout_proxy_hit(const struct decor_state *st, int x, int y);
int window_layout_title_max_width(const struct decor_state *st);

#endif
