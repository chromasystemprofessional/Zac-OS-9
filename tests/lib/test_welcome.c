/*
 * The startup screen (lib/welcome.c): the scale for each display, where the
 * Mac OS 9-style panel goes, and what it paints - the grey panel, white box,
 * dog, wordmark, status line and bar - at every scale. With STARTUP_PNG=file
 * set, also writes the panel at scale 2 for a look.
 */
#include <cairo.h>
#include <stdio.h>
#include <stdlib.h>

#include "draw.h"
#include "text.h"
#include "welcome.h"

static int fails;

static void check(bool ok, const char *what) {
	printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

#define BG 0x00123456u /* nothing yet: where the pattern would show */

int main(void) {
	check(pl_welcome_scale(512, 342) == 1 && pl_welcome_scale(800, 600) == 1, "1984's size is scale 1");
	check(pl_welcome_scale(1280, 800) == 2 && pl_welcome_scale(1920, 1080) == 3 &&
		pl_welcome_scale(2560, 1440) == 4, "common displays get the largest whole scale");
	check(pl_welcome_scale(320, 200) == 1 && pl_welcome_scale(7680, 4320) == PL_WELCOME_MAX_SCALE,
		"tiny and huge displays stay within 1..PL_WELCOME_MAX_SCALE");

	int x, y;
	pl_startup_box_origin(512, 342, &x, &y);
	check(x == PL_STARTUP_BOX_X && y == PL_STARTUP_BOX_Y, "on the stage the panel is where it was measured");
	pl_startup_box_origin(1920, 1080, &x, &y);
	check(x == 192 + 3 * PL_STARTUP_BOX_X && y == 27 + 3 * PL_STARTUP_BOX_Y,
		"on 1920x1080 it is the stage tripled, centred");
	pl_happy_zac_origin(1920, 1080, &x, &y);
	check(x == (1920 - 96) / 2 && y == (1080 - 96) / 2, "Happy Zac is centred at its scale");
	pl_parade_slot(1280, 800, 2, 0, &x, &y);
	check(x == 32 && y == 712, "the extension icons grow with the stage at 2x");
	pl_parade_slot(1280, 800, 2, 15, &x, &y);
	check(x == 32 && y == 632, "the 16th icon on 1280 wide starts the row above");

	bool art = true;
	for (int s = 1; s <= PL_WELCOME_MAX_SCALE; s++) {
		art &= pl_boot_art(PL_ART_HAPPY_ZAC, s) && pl_boot_art(PL_ART_LOGO, s) &&
			pl_boot_art(PL_ART_WORDMARK, s);
	}
	check(art, "the three pictures load at every scale");
	check(!pl_boot_art(PL_ART_LOGO, 0) && !pl_boot_art(PL_ART_LOGO, PL_WELCOME_MAX_SCALE + 1),
		"there are no pictures outside those scales");

	struct plat_text *status = text_render_font(PL_STARTUP_STATUS, 1000, PL_FONT_SYSTEM);
	check(status && status->ink_r >= status->ink_l, "the status line renders");
	for (int s = 1; s <= 3; s++) {
		const int W = (PL_STARTUP_BOX_W + 4) * s, H = (PL_STARTUP_BOX_H + 4) * s;
		uint32_t *px = malloc(sizeof(uint32_t) * W * H);
		for (int i = 0; i < W * H; i++) {
			px[i] = BG;
		}
		struct pl_canvas c = { .px = px, .stride = W, .width = W, .height = H };
		const int bx = 2 * s, by = 2 * s;
		pl_startup_box_paint(&c, bx, by, s, status);
		const int x1 = bx + PL_STARTUP_BOX_W * s - 1, y1 = by + PL_STARTUP_BOX_H * s - 1;
		const int wx = bx + PL_STARTUP_WHITE_X * s, wy = by + PL_STARTUP_WHITE_Y * s;
		const int wx1 = wx + PL_STARTUP_WHITE_W * s - 1, wy1 = wy + PL_STARTUP_WHITE_H * s - 1;
		char what[96];

		check(px[by * W + bx] == C_BLACK && px[by * W + x1] == C_BLACK &&
			px[y1 * W + bx] == C_BLACK && px[y1 * W + x1] == C_BLACK,
			s == 1 ? "a 1 px black line round the grey panel" : "a black line round the grey panel");
		check(px[(by + s) * W + bx + 5 * s] == GRAY(0xC) &&
			px[(by + 5 * s) * W + bx + s] == GRAY(0xC), "light grey inside it");
		check(px[wy * W + wx] == C_BLACK && px[wy * W + wx1] == C_BLACK &&
			px[wy1 * W + wx] == C_BLACK && px[(wy + s) * W + wx + s] == C_WHITE,
			"the white box, in its black line");

		int colour = 0;
		for (int py = wy + PL_STARTUP_DOG_Y * s; py < wy + (PL_STARTUP_DOG_Y + PL_STARTUP_DOG) * s; py++) {
			for (int qx = wx + (PL_STARTUP_WHITE_W - PL_STARTUP_DOG) / 2 * s;
					qx < wx + (PL_STARTUP_WHITE_W + PL_STARTUP_DOG) / 2 * s; qx++) {
				const uint32_t v = px[py * W + qx];
				const int r = (v >> 16) & 0xFF, g = (v >> 8) & 0xFF, b = v & 0xFF;
				colour += abs(r - g) > 40 || abs(g - b) > 40;
			}
		}
		snprintf(what, sizeof(what), "scale %d: the dog, in colour, at the top", s);
		check(colour > 20 * s * s, what);

		int blue = 0, ink = 0;
		for (int py = wy + PL_STARTUP_WORDMARK_Y * s;
				py < wy + (PL_STARTUP_WORDMARK_Y + PL_STARTUP_WORDMARK_H) * s; py++) {
			for (int qx = wx + (PL_STARTUP_WHITE_W - PL_STARTUP_WORDMARK_W) / 2 * s;
					qx < wx + (PL_STARTUP_WHITE_W + PL_STARTUP_WORDMARK_W) / 2 * s; qx++) {
				const uint32_t v = px[py * W + qx];
				const int r = (v >> 16) & 0xFF, g = (v >> 8) & 0xFF, b = v & 0xFF;
				blue += b > 100 && b > r + 40 && b > g + 40;
				ink += r < 80 && g < 80 && b < 80;
			}
		}
		snprintf(what, sizeof(what), "scale %d: Zac in black, OS in blue", s);
		check(blue > 20 * s * s && ink > 20 * s * s, what);

		int st_l = W, st_r = -1, st_t = H, st_b = -1;
		for (int py = by + 185 * s; py < by + 206 * s; py++) {
			for (int qx = bx + 20 * s; qx < x1 - 20 * s; qx++) {
				if (px[py * W + qx] == C_BLACK) {
					st_l = qx < st_l ? qx : st_l;
					st_r = qx > st_r ? qx : st_r;
					st_t = py < st_t ? py : st_t;
					st_b = py > st_b ? py : st_b;
				}
			}
		}
		const int mid = (st_l + st_r + 1) / 2 - bx;
		snprintf(what, sizeof(what), "scale %d: Starting up..., centred above the bar", s);
		check(st_r > st_l && abs(mid - PL_STARTUP_BOX_W * s / 2) <= s &&
			st_b > by + PL_STARTUP_STATUS_BASELINE * s && st_b < by + 210 * s, what);

		const int barx = bx + PL_STARTUP_BAR_X * s, bary = by + PL_STARTUP_BAR_Y * s;
		const int barx1 = barx + PL_STARTUP_BAR_W * s - 1, bary1 = bary + PL_STARTUP_BAR_H * s - 1;
		snprintf(what, sizeof(what), "scale %d: the bar's line, pale inside", s);
		check(px[bary * W + barx] == C_BLACK && px[bary1 * W + barx1] == C_BLACK &&
			px[(bary + 2 * s) * W + barx + 2 * s] == PL_ACCENT_DEFAULT.light &&
			px[(bary1 - 2 * s) * W + barx1 - 2 * s] == PL_ACCENT_DEFAULT.light, what);

		pl_startup_bar_paint(&c, bx, by, s, 0.5);
		snprintf(what, sizeof(what), "scale %d: the bar fills half way, in dark grey", s);
		check(px[(bary + s) * W + barx + 2 * s] == GRAY(0x3) &&
			px[(bary + s) * W + barx1 - 2 * s] == PL_ACCENT_DEFAULT.light, what);

		const char *png = getenv("STARTUP_PNG");
		if (png && s == 2) {
			cairo_surface_t *surface = cairo_image_surface_create_for_data(
				(unsigned char *)px, CAIRO_FORMAT_RGB24, W, H, W * 4);
			cairo_surface_write_to_png(surface, png);
			cairo_surface_destroy(surface);
		}
		free(px);
	}
	text_destroy(status);
	if (fails) {
		printf("%d failed\n", fails);
		return 1;
	}
	printf("all passed\n");
	return 0;
}
