#include <cairo.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

#include "welcome.h"
#include "settings.h"
#include "theme.h"

int pl_welcome_scale(int w, int h) {
	int s = w / PL_WELCOME_SCREEN_W;
	if (h / PL_WELCOME_SCREEN_H < s) {
		s = h / PL_WELCOME_SCREEN_H;
	}
	if (s > PL_WELCOME_MAX_SCALE) {
		s = PL_WELCOME_MAX_SCALE;
	}
	return s < 1 ? 1 : s;
}

/* Loads a PNG at exactly w x h, scaling a theme override that is a different
 * size (an older bundle's 32 px logo, say) to fit. Nearest-neighbour keeps
 * the boot art's hard pixels hard. */
static uint32_t *load_png(const char *path, int w, int h) {
	cairo_surface_t *loaded = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(loaded) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(loaded);
		return NULL;
	}
	const int lw = cairo_image_surface_get_width(loaded);
	const int lh = cairo_image_surface_get_height(loaded);
	cairo_surface_t *s = loaded;
	if (lw != w || lh != h) {
		s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
		cairo_t *cr = cairo_create(s);
		cairo_scale(cr, (double)w / lw, (double)h / lh);
		cairo_set_source_surface(cr, loaded, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
		cairo_paint(cr);
		cairo_destroy(cr);
		cairo_surface_flush(s);
	}
	cairo_surface_flush(s);
	const uint32_t *in = (const uint32_t *)cairo_image_surface_get_data(s);
	const int stride = cairo_image_surface_get_stride(s) / 4;
	const cairo_format_t format = cairo_image_surface_get_format(s);
	uint32_t *px = malloc(sizeof(uint32_t) * w * h);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			uint32_t v = in[y * stride + x];
			if (format != CAIRO_FORMAT_ARGB32) {
				v |= 0xFF000000u;
			}
			/* Cairo's pixels are premultiplied; the canvas's are not. */
			const uint32_t a = v >> 24;
			if (a && a < 255) {
				const uint32_t r = (((v >> 16) & 0xFF) * 255 + a / 2) / a;
				const uint32_t g = (((v >> 8) & 0xFF) * 255 + a / 2) / a;
				const uint32_t b = ((v & 0xFF) * 255 + a / 2) / a;
				v = a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 |
					(b > 255 ? 255 : b);
			}
			px[y * w + x] = v;
		}
	}
	if (s != loaded) {
		cairo_surface_destroy(s);
	}
	cairo_surface_destroy(loaded);
	return px;
}

const uint32_t *pl_boot_art(enum pl_boot_art art, int scale) {
	static const struct {
		const char *name;
		int width, height;
	} arts[] = {
		[PL_ART_HAPPY_ZAC] = { "happy-zac", PL_WELCOME_ICON, PL_WELCOME_ICON },
		[PL_ART_LOGO] = { "zacos-logo", PL_STARTUP_DOG, PL_STARTUP_DOG },
		[PL_ART_WORDMARK] = { "zacos-wordmark", PL_STARTUP_WORDMARK_W, PL_STARTUP_WORDMARK_H },
	};
	static uint32_t *cache[sizeof(arts) / sizeof(arts[0])][PL_WELCOME_MAX_SCALE + 1];
	static bool tried[sizeof(arts) / sizeof(arts[0])][PL_WELCOME_MAX_SCALE + 1];
	if ((unsigned)art >= sizeof(arts) / sizeof(arts[0]) || scale < 1 ||
			scale > PL_WELCOME_MAX_SCALE) {
		return NULL;
	}
	if (tried[art][scale]) {
		return cache[art][scale];
	}
	tried[art][scale] = true;
	const int w = arts[art].width * scale, h = arts[art].height * scale;
	char themepath[4096];
	snprintf(themepath, sizeof(themepath), "boot/%s-%dx.png", arts[art].name, scale);
	if (zac_theme_asset(themepath, themepath, sizeof(themepath))) {
		cache[art][scale] = load_png(themepath, w, h);
	}
	char source_boot[4096];
	snprintf(source_boot, sizeof(source_boot), "%s/assets/boot", pl_source_dir());
	const char *env = getenv("ZACOS9_BOOT_ART");
	const char *dirs[] = { env && *env ? env : NULL, ZACOS9_DATA_DIR "/boot",
		source_boot };
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]) && !cache[art][scale]; i++) {
		if (!dirs[i]) {
			continue;
		}
		char path[4096];
		snprintf(path, sizeof(path), "%s/%s-%dx.png", dirs[i], arts[art].name, scale);
		if (access(path, R_OK) == 0) {
			cache[art][scale] = load_png(path, w, h);
		}
	}
	return cache[art][scale];
}

void pl_happy_zac_origin(int w, int h, int *x, int *y) {
	const int size = PL_WELCOME_ICON * pl_welcome_scale(w, h);
	*x = (w - size) / 2;
	*y = (h - size) / 2;
}

void pl_happy_zac_paint(struct pl_canvas *c, int w, int h) {
	pl_fill(c, 0, 0, w - 1, h - 1, C_WHITE);
	const int s = pl_welcome_scale(w, h), size = PL_WELCOME_ICON * s;
	const uint32_t *art = pl_boot_art(PL_ART_HAPPY_ZAC, s);
	if (art) {
		int x, y;
		pl_happy_zac_origin(w, h, &x, &y);
		pl_image_blend(c, x, y, art, size, size, false);
	}
}

void pl_startup_box_origin(int w, int h, int *x, int *y) {
	const int s = pl_welcome_scale(w, h);
	*x = (w - PL_WELCOME_SCREEN_W * s) / 2 + PL_STARTUP_BOX_X * s;
	*y = (h - PL_WELCOME_SCREEN_H * s) / 2 + PL_STARTUP_BOX_Y * s;
}

/* The 1-bit status line, each of its pixels a scale x scale square. */
static void text_scaled(struct pl_canvas *c, const struct plat_text *t, int ink_x, int baseline_y,
		int scale, uint32_t color) {
	if (t->ink_l < 0) {
		return;
	}
	for (int my = 0; my < t->height; my++) {
		for (int mx = t->ink_l; mx <= t->ink_r; mx++) {
			if (t->mask[my * t->stride + mx]) {
				const int x = ink_x + (mx - t->ink_l) * scale;
				const int y = baseline_y + (my - t->baseline) * scale;
				pl_fill(c, x, y, x + scale - 1, y + scale - 1, color);
			}
		}
	}
}

void pl_startup_box_paint(struct pl_canvas *c, int bx, int by, int scale,
		const struct plat_text *status) {
	const bool was_raw = c->raw;
	c->raw = true; /* the startup panel is light even in a dark program theme */
	const int s = scale;
	const int x1 = bx + PL_STARTUP_BOX_W * s - 1, y1 = by + PL_STARTUP_BOX_H * s - 1;
	pl_fill(c, bx, by, x1, y1, C_BLACK);
	pl_fill(c, bx + s, by + s, x1 - s, y1 - s, GRAY(0xC));

	const int wx = bx + PL_STARTUP_WHITE_X * s, wy = by + PL_STARTUP_WHITE_Y * s;
	const int wx1 = wx + PL_STARTUP_WHITE_W * s - 1, wy1 = wy + PL_STARTUP_WHITE_H * s - 1;
	pl_fill(c, wx, wy, wx1, wy1, C_BLACK);
	pl_fill(c, wx + s, wy + s, wx1 - s, wy1 - s, C_WHITE);

	const uint32_t *dog = pl_boot_art(PL_ART_LOGO, s);
	if (dog) {
		pl_image_blend(c, wx + (PL_STARTUP_WHITE_W - PL_STARTUP_DOG) / 2 * s,
			wy + PL_STARTUP_DOG_Y * s, dog, PL_STARTUP_DOG * s, PL_STARTUP_DOG * s, false);
	}
	const uint32_t *wordmark = pl_boot_art(PL_ART_WORDMARK, s);
	if (wordmark) {
		pl_image_blend(c, wx + (PL_STARTUP_WHITE_W - PL_STARTUP_WORDMARK_W) / 2 * s,
			wy + PL_STARTUP_WORDMARK_Y * s, wordmark, PL_STARTUP_WORDMARK_W * s,
			PL_STARTUP_WORDMARK_H * s, false);
	}
	if (status) {
		const int tw = (status->ink_r - status->ink_l + 1) * s;
		text_scaled(c, status, bx + PL_STARTUP_BOX_W * s / 2 - tw / 2,
			by + PL_STARTUP_STATUS_BASELINE * s, s, C_BLACK);
	}

	const int barx = bx + PL_STARTUP_BAR_X * s, bary = by + PL_STARTUP_BAR_Y * s;
	const int barx1 = barx + PL_STARTUP_BAR_W * s - 1, bary1 = bary + PL_STARTUP_BAR_H * s - 1;
	pl_fill(c, barx, bary, barx1, bary1, C_BLACK);
	pl_fill(c, barx + s, bary + s, barx1 - s, bary1 - s, PL_ACCENT_DEFAULT.light);
	c->raw = was_raw;
}

void pl_startup_bar_paint(struct pl_canvas *c, int bx, int by, int scale,
		double fraction) {
	if (fraction < 0) {
		fraction = 0;
	}
	if (fraction > 1) {
		fraction = 1;
	}
	const bool was_raw = c->raw;
	c->raw = true;
	const int s = scale;
	const int x = bx + (PL_STARTUP_BAR_X + 1) * s, y = by + (PL_STARTUP_BAR_Y + 1) * s;
	const int w = (PL_STARTUP_BAR_W - 2) * s, h = (PL_STARTUP_BAR_H - 2) * s;
	const int fill = (int)(fraction * w + 0.5);
	if (fill > 0) {
		pl_fill(c, x, y, x + fill - 1, y + h - 1, GRAY(0x3));
	}
	c->raw = was_raw;
}

void pl_parade_slot(int w, int h, int scale, int i, int *x, int *y) {
	const int size = PL_PARADE_ICON * scale, gap = PL_PARADE_GAP * scale;
	const int step = size + gap, left = PL_PARADE_LEFT * scale;
	int per_row = (w - 2 * left + gap) / step;
	if (per_row < 1) {
		per_row = 1;
	}
	*x = left + (i % per_row) * step;
	*y = h - size - PL_PARADE_BOTTOM * scale - (i / per_row) * step;
}

void pl_parade_paint(struct pl_canvas *c, int w, int h, int scale,
		const enum pl_icon_kind *icons, int n) {
	const int size = PL_PARADE_ICON * scale;
	for (int i = 0; i < n; i++) {
		int x, y;
		pl_parade_slot(w, h, scale, i, &x, &y);
		const uint32_t *px = pl_icon(icons[i], PL_PARADE_ICON);
		for (int py = 0; py < size; py++) {
			for (int ix = 0; ix < size; ix++) {
				const uint32_t v = px[(py / scale) * PL_PARADE_ICON + ix / scale];
				if (v >> 24) {
					pl_put(c, x + ix, y + py, v);
				}
			}
		}
	}
}
