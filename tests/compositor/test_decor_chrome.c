/*
 * Themed title-bar art: a bundle's chrome keys (bar-middle etc. naming
 * flat .argb tiles) replace the Platinum stripes and boxes, while the
 * box origins, the bar rows and the margins stay exactly where the
 * geometry test pins them. Bundles without chrome keys keep drawing
 * Platinum.
 */
#include <assert.h>
#include <cairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "decor.h"

static void write_argb_pixels(const char *path, int w, int h, const uint32_t *px) {
	FILE *f = fopen(path, "wb");
	assert(f);
	unsigned char head[8] = {
		(unsigned char)(w & 0xFF), (unsigned char)((w >> 8) & 0xFF),
		(unsigned char)((w >> 16) & 0xFF), (unsigned char)((w >> 24) & 0xFF),
		(unsigned char)(h & 0xFF), (unsigned char)((h >> 8) & 0xFF),
		(unsigned char)((h >> 16) & 0xFF), (unsigned char)((h >> 24) & 0xFF),
	};
	assert(fwrite(head, 1, sizeof(head), f) == sizeof(head));
	for (int i = 0; i < w * h; i++) {
		unsigned char rgba[4] = {
			(unsigned char)((px[i] >> 16) & 0xFF),
			(unsigned char)((px[i] >> 8) & 0xFF),
			(unsigned char)(px[i] & 0xFF),
			(unsigned char)((px[i] >> 24) & 0xFF),
		};
		assert(fwrite(rgba, 1, sizeof(rgba), f) == sizeof(rgba));
	}
	fclose(f);
}

static void write_argb(const char *path, int w, int h, uint32_t fill) {
	uint32_t px[256];
	assert(w * h <= (int)(sizeof(px) / sizeof(px[0])));
	for (int i = 0; i < w * h; i++) {
		px[i] = fill;
	}
	write_argb_pixels(path, w, h, px);
}

static void write_file(const char *path, const char *text) {
	FILE *f = fopen(path, "w");
	assert(f);
	assert(fputs(text, f) >= 0);
	fclose(f);
}

/* A PNG with real alpha, for frame-edge art. */
static void write_png_pixels(const char *path, int w, int h, const uint32_t *px) {
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	assert(cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS);
	unsigned char *data = cairo_image_surface_get_data(surface);
	const int stride = cairo_image_surface_get_stride(surface);
	for (int y = 0; y < h; y++) {
		memcpy(data + y * stride, px + (size_t)y * w, (size_t)w * 4);
	}
	cairo_surface_mark_dirty(surface);
	assert(cairo_surface_write_to_png(surface, path) == CAIRO_STATUS_SUCCESS);
	cairo_surface_destroy(surface);
}

/* A small opaque PNG for the frame-skin keys. */
static void write_png(const char *path, int w, int h, uint32_t argb) {
	uint32_t px[64];
	assert(w * h <= (int)(sizeof(px) / sizeof(px[0])));
	for (int i = 0; i < w * h; i++) {
		px[i] = argb;
	}
	write_png_pixels(path, w, h, px);
}

static uint32_t *render(const struct decor_state *st, int *w, int *h) {
	*w = st->width + 1;
	*h = (st->collapsed ? DECOR_COLLAPSED_H : st->height) + 1;
	uint32_t *px = calloc((size_t)*w * *h, sizeof(*px));
	struct pl_canvas c = { .px = px, .stride = *w, .x = 0, .y = 0,
		.width = *w, .height = *h };
	decor_paint(&c, st);
	return px;
}

int main(void) {
	char home[] = "/tmp/zacos9-chrome-test-XXXXXX";
	assert(mkdtemp(home));
	char cfg[4096], dir[4096], bundle[4096], chrome[4096], conf[4096], desk[4096];
	snprintf(cfg, sizeof(cfg), "%s/config", home);
	snprintf(dir, sizeof(dir), "%s/config/zacos9", home);
	snprintf(bundle, sizeof(bundle), "%s/config/zacos9/themes/Aqua", home);
	snprintf(chrome, sizeof(chrome), "%s/config/zacos9/themes/Aqua/chrome", home);
	snprintf(conf, sizeof(conf), "%s/config/zacos9/themes/Aqua/theme.conf", home);
	snprintf(desk, sizeof(desk), "%s/config/zacos9/desktop.conf", home);
	assert(mkdir(cfg, 0755) == 0);
	assert(mkdir(dir, 0755) == 0);
	char themes[4096];
	snprintf(themes, sizeof(themes), "%s/config/zacos9/themes", home);
	assert(mkdir(themes, 0755) == 0);
	assert(mkdir(bundle, 0755) == 0);
	assert(mkdir(chrome, 0755) == 0);
	/* Blue bar, gray when inactive, red/bright-red close buttons. */
	char path[8192];
	snprintf(path, sizeof(path), "%s/bar-middle.argb", chrome);
	write_argb(path, 4, 2, 0xFF0000FFu);
	snprintf(path, sizeof(path), "%s/bar-middle-inactive.argb", chrome);
	write_argb(path, 4, 2, 0xFF888888u);
	snprintf(path, sizeof(path), "%s/button-close.argb", chrome);
	write_argb(path, 3, 3, 0xFFFF0000u);
	snprintf(path, sizeof(path), "%s/button-close-pressed.argb", chrome);
	write_argb(path, 3, 3, 0xFF880000u);
	write_file(conf,
		"name=Aqua\n"
		"bar-middle=chrome/bar-middle.argb\n"
		"bar-middle-inactive=chrome/bar-middle-inactive.argb\n"
		"button-close=chrome/button-close.argb\n"
		"button-close-pressed=chrome/button-close-pressed.argb\n");
	write_file(desk, "theme-bundle=Aqua\n");
	setenv("XDG_CONFIG_HOME", cfg, 1);
	setenv("HOME", home, 1);

	struct decor_state st = { .style = DECOR_STYLE_DOCUMENT,
		.width = 300, .height = 120, .active = true,
		.has_close = true, .has_zoom = true, .has_collapse = true,
		.pressed = DECOR_PART_NONE, .title = NULL, .proxy = 0 };
	int w, h;
	uint32_t *px = render(&st, &w, &h);
	/* The themed middle replaces the stripes: solid blue. */
	assert(px[5 * w + 150] == 0xFF0000FFu);
	/* The themed close button replaces the Platinum box: solid red. */
	assert(px[10 * w + 10] == 0xFFFF0000u);
	free(px);

	/* Pressed: the pressed art shows instead. */
	st.pressed = DECOR_PART_CLOSE;
	px = render(&st, &w, &h);
	assert(px[10 * w + 10] == 0xFF880000u);
	free(px);
	st.pressed = DECOR_PART_NONE;

	/* Inactive: the gray bar, still no stripes. */
	st.active = false;
	px = render(&st, &w, &h);
	assert(px[5 * w + 150] == 0xFF888888u);
	free(px);
	st.active = true;

	/* No chrome keys: the Platinum box draws as before. */
	write_file(desk, "theme-bundle=NoSuchTheme\n");
	px = render(&st, &w, &h);
	assert(px[5 * w + 150] != 0xFF0000FFu);
	assert(px[5 * w + 4] == 0xFF888888u);
	free(px);

	/* Two-part bar with a left title cluster: the patch tiles over
	 * the title group, the span across the rest; the zoom and grow
	 * boxes move left after the title. */
	char bundle2[4096], chrome2[4096], conf2[4096];
	snprintf(bundle2, sizeof(bundle2), "%s/config/zacos9/themes/TwoPart", home);
	snprintf(chrome2, sizeof(chrome2), "%s/config/zacos9/themes/TwoPart/chrome", home);
	snprintf(conf2, sizeof(conf2), "%s/config/zacos9/themes/TwoPart/theme.conf", home);
	assert(mkdir(bundle2, 0755) == 0);
	assert(mkdir(chrome2, 0755) == 0);
	snprintf(path, sizeof(path), "%s/bar-middle.argb", chrome2);
	write_argb(path, 4, 22, 0xFFFF0000u);
	snprintf(path, sizeof(path), "%s/bar-span.argb", chrome2);
	write_argb(path, 4, 22, 0xFF0000FFu);
	snprintf(path, sizeof(path), "%s/bar-left.argb", chrome2);
	write_argb(path, 4, 22, 0xFF00FF00u);
	snprintf(path, sizeof(path), "%s/bar-right.argb", chrome2);
	write_argb(path, 4, 22, 0xFFFFFF00u);
	write_file(conf2,
		"name=TwoPart\n"
		"bar-middle=chrome/bar-middle.argb\n"
		"bar-span=chrome/bar-span.argb\n"
		"bar-left=chrome/bar-left.argb\n"
		"bar-right=chrome/bar-right.argb\n"
		"title-cluster=left\n");
	write_file(desk, "theme-bundle=TwoPart\n");
	px = render(&st, &w, &h);
	/* Raised pinstripe tab at the top-left with the end caps hugging
	 * the group (green left, yellow right of it), transparent above
	 * the 7 px window rim to the right of the tab, blue band below. */
	assert(px[5 * w + 2] == 0xFF00FF00u);
	assert(px[5 * w + 22] == 0xFFFF0000u);
	assert(px[5 * w + 38] == 0xFFFF0000u);
	assert(px[5 * w + 58] == 0xFFFFFF00u);
	assert(px[5 * w + 200] == 0x00000000u);
	assert(px[18 * w + 200] == 0xFFDADADAu);
	assert(px[30 * w + 30] == 0xFF0000FFu);
	assert(px[30 * w + 200] == 0xFF0000FFu);
	free(px);
	/* The boxes followed the cluster left: close, zoom, grow in a row
	 * from x=4; the title row past them and the whole band are drag. */
	assert(decor_hit(&st, 10, 10) == DECOR_PART_CLOSE);
	assert(decor_hit(&st, 26, 10) == DECOR_PART_ZOOM);
	assert(decor_hit(&st, 44, 10) == DECOR_PART_COLLAPSE);
	assert(decor_hit(&st, 270, 10) == DECOR_PART_DRAG);
	assert(decor_hit(&st, 200, 30) == DECOR_PART_DRAG);
	/* Collapsed (windowshade): the title row stays themed. */
	st.collapsed = true;
	px = render(&st, &w, &h);
	assert(px[5 * w + 22] == 0xFFFF0000u);
	assert(px[18 * w + 200] == 0xFFDADADAu);
	assert(decor_hit(&st, 10, 10) == DECOR_PART_CLOSE);
	free(px);
	st.collapsed = false;

	/* Older imported bundles recorded a rail's raw width, including clear
	 * columns that are really the window's shadow (iBook: one on the left,
	 * four on the right). The rail must be trimmed at draw time and its
	 * outline put on the window edge, or it steps in at every title-bar
	 * corner. This test uses the un-trimmed widths on purpose. */
	char bundle5[4096], chrome5[4096], conf5[4096];
	snprintf(bundle5, sizeof(bundle5), "%s/config/zacos9/themes/Rails", home);
	snprintf(chrome5, sizeof(chrome5), "%s/config/zacos9/themes/Rails/chrome", home);
	snprintf(conf5, sizeof(conf5), "%s/config/zacos9/themes/Rails/theme.conf", home);
	assert(mkdir(bundle5, 0755) == 0);
	assert(mkdir(chrome5, 0755) == 0);
	const uint32_t red = 0xFFFF0000u, green = 0xFF00FF00u, blue = 0xFF0000FFu;
	const uint32_t clear = 0x00000000u;
	uint32_t left_art[4 * 4], right_art[6 * 4], bottom_art[4 * 6];
	for (int y = 0; y < 4; y++) {
		left_art[y * 4 + 0] = clear;
		left_art[y * 4 + 1] = red;
		left_art[y * 4 + 2] = green;
		left_art[y * 4 + 3] = blue;
		for (int x = 0; x < 6; x++) {
			right_art[y * 6 + x] = x < 3 ? (x == 0 ? red : x == 1 ? green : blue)
				: clear;
		}
	}
	for (int y = 0; y < 6; y++) {
		for (int x = 0; x < 4; x++) {
			bottom_art[y * 4 + x] = y == 0 ? red : y == 1 ? green :
				y == 2 ? blue : clear;
		}
	}
	snprintf(path, sizeof(path), "%s/rail-left.png", chrome5);
	write_png_pixels(path, 4, 4, left_art);
	snprintf(path, sizeof(path), "%s/rail-right.png", chrome5);
	write_png_pixels(path, 6, 4, right_art);
	snprintf(path, sizeof(path), "%s/rail-bottom.png", chrome5);
	write_png_pixels(path, 4, 6, bottom_art);
	write_file(conf5,
		"name=Rails\n"
		"frame-left=4\n"
		"frame-right=6\n"
		"frame-bottom=6\n"
		"document-left=chrome/rail-left.png\n"
		"document-right=chrome/rail-right.png\n"
		"document-bottom=chrome/rail-bottom.png\n");
	write_file(desk, "theme-bundle=Rails\n");
	st.style = DECOR_STYLE_DOCUMENT;
	st.width = 300;
	st.height = 120;
	st.has_close = st.has_zoom = st.has_collapse = true;
	struct decor_margins rims = decor_margins(st.style);
	assert(rims.left == 3 && rims.right == 3 && rims.bottom == 3);
	px = render(&st, &w, &h);
	/* The left outline starts on the window edge, the right one ends on
	 * it: the clear shadow columns are gone, not a moat inside the frame. */
	assert(px[30 * w + 0] == red);
	assert(px[30 * w + 1] == green);
	assert(px[30 * w + 2] == blue);
	assert(px[60 * w + (w - 4)] == red);
	assert(px[60 * w + (w - 3)] == green);
	assert(px[60 * w + (w - 2)] == blue);
	/* Nor does the bottom rail leave its shadow rows inside the window. */
	assert(px[(h - 4) * w + 10] == red);
	assert(px[(h - 3) * w + 10] == green);
	assert(px[(h - 2) * w + 10] == blue);
	free(px);

	/* Imported bundles write the active rails only. An inactive window
	 * still gets the edge instead of losing it and leaving a blank
	 * margin. */
	st.active = false;
	px = render(&st, &w, &h);
	assert(px[30 * w + 0] == red);
	assert(px[30 * w + 1] == green);
	assert(px[30 * w + 2] == blue);
	assert(px[60 * w + (w - 4)] == red);
	assert(px[60 * w + (w - 3)] == green);
	assert(px[60 * w + (w - 2)] == blue);
	assert(px[(h - 4) * w + 10] == red);
	assert(px[(h - 3) * w + 10] == green);
	assert(px[(h - 2) * w + 10] == blue);
	free(px);
	st.active = true;

	/* The same clear outer margin can be baked into a bar cap. Old imports
	 * have it (several themes' bar-right ends with ten clear columns), so
	 * the cap is trimmed at draw time and its outer pixel lands on the
	 * window edge, meeting the frame below. */
	char bundle6[4096], chrome6[4096], conf6[4096];
	snprintf(bundle6, sizeof(bundle6), "%s/config/zacos9/themes/Caps", home);
	snprintf(chrome6, sizeof(chrome6), "%s/config/zacos9/themes/Caps/chrome", home);
	snprintf(conf6, sizeof(conf6), "%s/config/zacos9/themes/Caps/theme.conf", home);
	assert(mkdir(bundle6, 0755) == 0);
	assert(mkdir(chrome6, 0755) == 0);
	const uint32_t yellow = 0xFFFFFF00u;
	uint32_t cap_left[4 * 2], cap_mid[4 * 2], cap_right[4 * 2];
	for (int y = 0; y < 2; y++) {
		cap_left[y * 4 + 0] = clear;
		cap_left[y * 4 + 1] = red;
		cap_left[y * 4 + 2] = green;
		cap_left[y * 4 + 3] = blue;
		cap_right[y * 4 + 0] = red;
		cap_right[y * 4 + 1] = green;
		cap_right[y * 4 + 2] = blue;
		cap_right[y * 4 + 3] = clear;
		for (int x = 0; x < 4; x++) {
			cap_mid[y * 4 + x] = yellow;
		}
	}
	snprintf(path, sizeof(path), "%s/bar-left.argb", chrome6);
	write_argb_pixels(path, 4, 2, cap_left);
	snprintf(path, sizeof(path), "%s/bar-middle.argb", chrome6);
	write_argb_pixels(path, 4, 2, cap_mid);
	snprintf(path, sizeof(path), "%s/bar-right.argb", chrome6);
	write_argb_pixels(path, 4, 2, cap_right);
	write_file(conf6,
		"name=Caps\n"
		"bar-left=chrome/bar-left.argb\n"
		"bar-middle=chrome/bar-middle.argb\n"
		"bar-right=chrome/bar-right.argb\n");
	write_file(desk, "theme-bundle=Caps\n");
	/* A bar-only theme keeps Platinum's frame edges: the rail margins
	 * come from rail art or metrics, never from the title-bar tiles. */
	struct decor_margins capm = decor_margins(DECOR_STYLE_DOCUMENT);
	assert(capm.left == DECOR_LEFT && capm.right == DECOR_RIGHT &&
		capm.bottom == DECOR_BOTTOM && capm.top == DECOR_TOP);
	st.width = 300;
	st.height = 120;
	px = render(&st, &w, &h);
	assert(px[5 * w + 0] == red);
	assert(px[5 * w + 1] == green);
	assert(px[5 * w + 2] == blue);
	assert(px[5 * w + (w - 4)] == red);
	assert(px[5 * w + (w - 3)] == green);
	assert(px[5 * w + (w - 2)] == blue);
	free(px);

	/* Dialogs use their own pinstripe bar and close box, even though
	 * Platinum dialogs show none. */
	char bundle3[4096], chrome3[4096], conf3[4096];
	snprintf(bundle3, sizeof(bundle3), "%s/config/zacos9/themes/Dialog", home);
	snprintf(chrome3, sizeof(chrome3), "%s/config/zacos9/themes/Dialog/chrome", home);
	snprintf(conf3, sizeof(conf3), "%s/config/zacos9/themes/Dialog/theme.conf", home);
	assert(mkdir(bundle3, 0755) == 0);
	assert(mkdir(chrome3, 0755) == 0);
	snprintf(path, sizeof(path), "%s/bar-dialog-middle.argb", chrome3);
	write_argb(path, 4, 22, 0xFF00FF00u);
	snprintf(path, sizeof(path), "%s/button-dialog-close.argb", chrome3);
	write_argb(path, 3, 3, 0xFFFFFF00u);
	snprintf(path, sizeof(path), "%s/button-dialog-zoom.argb", chrome3);
	write_argb(path, 3, 3, 0xFF00FFFFu);
	write_file(conf3,
		"name=Dialog\n"
		"bar-dialog-middle=chrome/bar-dialog-middle.argb\n"
		"button-dialog-close=chrome/button-dialog-close.argb\n"
		"button-dialog-zoom=chrome/button-dialog-zoom.argb\n");
	write_file(desk, "theme-bundle=Dialog\n");
	st.style = DECOR_STYLE_MOVABLE_MODAL;
	st.has_close = st.has_zoom = st.has_collapse = false;
	px = render(&st, &w, &h);
	assert(px[5 * w + 200] == 0xFF00FF00u);
	assert(decor_hit(&st, 10, 10) == DECOR_PART_CLOSE);
	assert(decor_hit(&st, 270, 10) == DECOR_PART_ZOOM);
	assert(decor_hit(&st, 200, 10) == DECOR_PART_DRAG);
	free(px);

	/* A dark theme without chrome art: flat colours and readable ink. The
	 * inactive frame follows the active colour instead of Platinum grey. */
	char bundle4[4096], conf4[4096];
	snprintf(bundle4, sizeof(bundle4), "%s/config/zacos9/themes/Dark", home);
	snprintf(conf4, sizeof(conf4), "%s/config/zacos9/themes/Dark/theme.conf", home);
	assert(mkdir(bundle4, 0755) == 0);
	write_file(conf4,
		"name=Dark\n"
		"title-base=202020\n"
		"title-stripe-light=202020\n"
		"title-stripe-dark=202020\n"
		"frame-face=303030\n"
		"frame-light=404040\n"
		"frame-dark=101010\n"
		"frame-border=000000\n");
	write_file(desk, "theme-bundle=Dark\n");
	st.style = DECOR_STYLE_DOCUMENT;
	st.has_close = st.has_zoom = st.has_collapse = false;
	struct plat_text *dark_title = text_render("Aa", 100);
	st.title = dark_title;
	st.active = true;
	px = render(&st, &w, &h);
	assert(px[5 * w + 80] == 0xFF202020u);           /* title base */
	assert(px[60 * w + 2] == 0xFF303030u);           /* frame face */
	bool found_white = false;
	for (int y = 0; y < 22 && !found_white; y++) {
		for (int x = 1; x < 299; x++) {
			if (px[y * w + x] == 0xFFFFFFFFu) {
				found_white = true; /* auto-contrast title ink */
			}
		}
	}
	assert(found_white);
	st.active = false;
	px = render(&st, &w, &h);
	assert(px[60 * w + 2] == 0xFF414141u);           /* face, 8% to white */
	bool found_dim = false;
	for (int y = 0; y < 22 && !found_dim; y++) {
		for (int x = 1; x < 299; x++) {
			if (px[y * w + x] == 0xFFB1B1B1u) {
				found_dim = true; /* white ink dimmed toward the bar */
			}
		}
	}
	assert(found_dim);
	free(px);
	text_destroy(dark_title);
	st.title = NULL;
	st.active = true;

	/* Frame-skin keys: a PNG edge paints, "off" returns to the face. */
	char chrome4[4200], skin[4400];
	snprintf(chrome4, sizeof(chrome4), "%s/chrome", bundle4);
	assert(mkdir(chrome4, 0755) == 0);
	snprintf(skin, sizeof(skin), "%s/doc-left.png", chrome4);
	write_png(skin, 4, 4, 0xFF00FF00u);
	write_file(conf4,
		"name=Dark\n"
		"title-base=202020\n"
		"title-stripe-light=202020\n"
		"title-stripe-dark=202020\n"
		"frame-face=303030\n"
		"frame-light=404040\n"
		"frame-dark=101010\n"
		"frame-border=000000\n"
		"document-left=chrome/doc-left.png\n");
	px = render(&st, &w, &h);
	assert(px[60 * w + 2] == 0xFF00FF00u);
	free(px);
	write_file(conf4,
		"name=Dark\n"
		"title-base=202020\n"
		"title-stripe-light=202020\n"
		"title-stripe-dark=202020\n"
		"frame-face=303030\n"
		"frame-light=404040\n"
		"frame-dark=101010\n"
		"frame-border=000000\n"
		"document-left=off\n");
	px = render(&st, &w, &h);
	assert(px[60 * w + 2] == 0xFF303030u);
	free(px);

	printf("decor-chrome: ok\n");
	return 0;
}
