/*
 * Draws the boot splash's pictures (boot/plymouth/zacos9.script) with the
 * same code the compositor's startup screen uses (lib/welcome.c), so the
 * splash's startup panel and the compositor's match pixel for pixel when one
 * hands over to the other.
 *
 *   make-splash DIR [ART]   writes into DIR, with the pictures from ART
 *                           (assets/boot) in the panel:
 *     startup-Nx.png       the Mac OS 9-style startup panel - grey, white
 *                          box, dog, wordmark, "Starting up..." and the empty
 *                          bar - at scale N (lib/welcome.h), N = 1..6
 *     startup-fill-Nx.png  the bar's dark part, full width, at scale N
 *     pattern.png          one tile of the default desktop pattern
 *     parade-Nx.png        every extension's icon in a row, at scale N, in
 *                          lib/extensions.c's order; boot/zacos9-parade names
 *                          them by that index
 */
#include <cairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "draw.h"
#include "extensions.h"
#include "patterns.h"
#include "text.h"
#include "welcome.h"

static uint32_t *canvas(struct pl_canvas *c, int w, int h, uint32_t fill) {
	uint32_t *px = malloc(sizeof(uint32_t) * w * h);
	for (int i = 0; i < w * h; i++) {
		px[i] = fill;
	}
	*c = (struct pl_canvas){ .px = px, .stride = w, .width = w, .height = h, .raw = true };
	return px;
}

/* Writes the part of `c` from (x, y), w x h, as a PNG. */
static void save(const char *dir, const char *name, const struct pl_canvas *c, int x, int y,
		int w, int h) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	uint32_t *out = (uint32_t *)cairo_image_surface_get_data(s);
	const int stride = cairo_image_surface_get_stride(s) / 4;
	for (int py = 0; py < h; py++) {
		for (int px = 0; px < w; px++) {
			const uint32_t v = c->px[(y + py) * c->stride + x + px];
			const uint32_t a = v >> 24;
			const uint32_t r = ((v >> 16) & 0xFF) * a / 255, g = ((v >> 8) & 0xFF) * a / 255,
				b = (v & 0xFF) * a / 255;
			out[py * stride + px] = a << 24 | r << 16 | g << 8 | b;
		}
	}
	cairo_surface_mark_dirty(s);
	char path[4096];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if (cairo_surface_write_to_png(s, path) != CAIRO_STATUS_SUCCESS) {
		fprintf(stderr, "make-splash: cannot write %s\n", path);
		exit(1);
	}
	cairo_surface_destroy(s);
}

int main(int argc, char **argv) {
	if (argc != 2 && argc != 3) {
		fprintf(stderr, "usage: make-splash DIR [ART]\n");
		return 2;
	}
	const char *dir = argv[1];
	if (argc == 3) {
		setenv("ZACOS9_BOOT_ART", argv[2], 1);
	}
	struct pl_canvas c;
	uint32_t *px;

	struct plat_text *status = text_render_font(PL_STARTUP_STATUS, 1000, PL_FONT_SYSTEM);
	for (int s = 1; s <= PL_WELCOME_MAX_SCALE; s++) {
		if (!pl_boot_art(PL_ART_LOGO, s) || !pl_boot_art(PL_ART_WORDMARK, s)) {
			fprintf(stderr, "make-splash: no startup art at scale %d\n", s);
			return 1;
		}
		px = canvas(&c, PL_STARTUP_BOX_W * s, PL_STARTUP_BOX_H * s, 0);
		pl_startup_box_paint(&c, 0, 0, s, status);
		char name[32];
		snprintf(name, sizeof(name), "startup-%dx.png", s);
		save(dir, name, &c, 0, 0, PL_STARTUP_BOX_W * s, PL_STARTUP_BOX_H * s);
		free(px);

		const int fw = (PL_STARTUP_BAR_W - 2) * s, fh = (PL_STARTUP_BAR_H - 2) * s;
		px = canvas(&c, fw, fh, GRAY(0x3));
		snprintf(name, sizeof(name), "startup-fill-%dx.png", s);
		save(dir, name, &c, 0, 0, fw, fh);
		free(px);
	}
	text_destroy(status);

	int pw, ph;
	pl_pattern_size(0, &pw, &ph);
	px = canvas(&c, pw, ph, 0);
	pl_pattern_fill(&c, 0, 0, 0, pw - 1, ph - 1);
	save(dir, "pattern.png", &c, 0, 0, pw, ph);
	free(px);

	const int n = pl_n_extensions;
	for (int s = 1; s <= PL_WELCOME_MAX_SCALE; s++) {
		const int cell = PL_PARADE_ICON * s;
		px = canvas(&c, cell * n, cell, 0);
		for (int i = 0; i < n; i++) {
			const uint32_t *icon = pl_icon(pl_extensions[i].icon, PL_PARADE_ICON);
			for (int y = 0; y < cell; y++) {
				for (int x = 0; x < cell; x++) {
					const uint32_t v = icon[(y / s) * PL_PARADE_ICON + x / s];
					if (v >> 24) {
						pl_put(&c, i * cell + x, y, v | 0xFF000000u);
					}
				}
			}
		}
		char name[32];
		snprintf(name, sizeof(name), "parade-%dx.png", s);
		save(dir, name, &c, 0, 0, cell * n, cell);
		free(px);
	}
	return 0;
}
