/*
 * Appearance layout (layo) window frames: the decoded manifest drives the
 * frame's margins, transparent pieces, title placard expansion and hit
 * boxes. Uses only synthetic art and coordinates.
 */
#include <assert.h>
#include <cairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "decor.h"
#include "window_layout.h"

static void write_file(const char *path, const char *text) {
	FILE *f = fopen(path, "w");
	assert(f);
	assert(fputs(text, f) >= 0);
	fclose(f);
}

static void write_solid_png(const char *path, int w, int h, uint32_t argb) {
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	assert(cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS);
	unsigned char *data = cairo_image_surface_get_data(surface);
	const int stride = cairo_image_surface_get_stride(surface);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			uint32_t *p = (uint32_t *)(data + y * stride + x * 4);
			*p = argb;
		}
	}
	cairo_surface_mark_dirty(surface);
	assert(cairo_surface_write_to_png(surface, path) == CAIRO_STATUS_SUCCESS);
	cairo_surface_destroy(surface);
}

static uint32_t *render(const struct decor_state *st, int *w, int *h) {
	struct decor_margins m = decor_margins(st->style);
	*w = st->width + 1;
	*h = st->height + 1;
	uint32_t *px = calloc((size_t)*w * *h, sizeof(*px));
	struct pl_canvas c = { .px = px, .stride = *w, .x = 0, .y = 0,
		.width = *w, .height = *h };
	decor_paint(&c, st);
	(void)m;
	return px;
}

int main(void) {
	char home[] = "/tmp/zacos9-layout-test-XXXXXX";
	assert(mkdtemp(home));
	char cfg[128], dir[256], themes[512], bundle[1024], chrome[2048];
	char layout[4096], conf[2048], desk[512], img[2560];
	snprintf(cfg, sizeof(cfg), "%s/config", home);
	snprintf(dir, sizeof(dir), "%s/config/zacos9", home);
	snprintf(themes, sizeof(themes), "%s/config/zacos9/themes", home);
	snprintf(bundle, sizeof(bundle), "%s/config/zacos9/themes/Layout", home);
	snprintf(chrome, sizeof(chrome), "%s/chrome", bundle);
	snprintf(conf, sizeof(conf), "%s/theme.conf", bundle);
	snprintf(desk, sizeof(desk), "%s/config/zacos9/desktop.conf", home);
	assert(mkdir(cfg, 0755) == 0);
	assert(mkdir(dir, 0755) == 0);
	assert(mkdir(themes, 0755) == 0);
	assert(mkdir(bundle, 0755) == 0);
	assert(mkdir(chrome, 0755) == 0);
	snprintf(img, sizeof(img), "%s/layout", chrome);
	assert(mkdir(img, 0755) == 0);
	char close_png[3000];
	snprintf(close_png, sizeof(close_png), "%s/close.png", img);
	write_solid_png(close_png, 16, 16, 0xFF00FF00u);
	write_file(conf,
		"name=Layout\n"
		"title-text=112233\n");
	write_file(desk, "theme-bundle=Layout\n");

	/*
	 * A miniature document layout in the manifest format the extractor
	 * writes: a 16 px close box, 4 px left/right title fields separated
	 * from it by a transparent gap, and a centred black placard whose
	 * edges and top are title-variable.
	 */
	snprintf(layout, sizeof(layout), "%s/layouts.txt", chrome);
	write_file(layout,
		"font-height 15\n"
		"margins document 16 24 7 4\n"
		"layout document active\n"
		"coord 0 -16 -1 0 0 0\n"      /* c1: top - 16 */
		"coord 2 0 -2 0 0 -4\n"       /* c2: centre x */
		"coord 0 -2 2 0 0 0\n"        /* c3: centre - 2 */
		"coord 0 2 2 0 0 0\n"         /* c4: centre + 2 */
		"coord 0 -8 -1 0 0 0\n"       /* c5: top - 8 */
		"coord 0 -5 -1 0 0 0\n"       /* c6: top - 5 */
		"coord 0 4 -2 0 0 0\n"        /* c7: left + 4 */
		"coord 0 -10 2 0 0 0\n"       /* c8: centre - 10 */
		"coord 0 10 2 0 0 0\n"        /* c9: centre + 10 */
		"coord 0 -4 -4 0 0 0\n"       /* c10: right - 4 */
		"coord 0 -16 -2 0 0 0\n"      /* c11: left - 16 */
		"slot 0x80 0x0 5 3 6 4\n"
		"box close 0x20 0x2 1 11 -1 -2\n"
		"item color #000000 0x80 0x0 1 5 3 -1 4 7\n"
		"item color #ff0000 0x80 0x0 1 1 7 -1 8 4\n"
		"item color #0000ff 0x80 0x0 1 1 9 -1 10 1\n"
		"item image chrome/layout/close.png 0x20 0x2 1 1 11 -1 -2 0\n"
		"end\n"
		"layout document inactive\n"
		"coord 0 -16 -1 0 0 0\n"
		"coord 2 0 -2 0 0 -4\n"
		"coord 0 -2 2 0 0 0\n"
		"coord 0 2 2 0 0 0\n"
		"coord 0 -8 -1 0 0 0\n"
		"coord 0 -5 -1 0 0 0\n"
		"coord 0 4 -2 0 0 0\n"
		"coord 0 -10 2 0 0 0\n"
		"coord 0 10 2 0 0 0\n"
		"coord 0 -4 -4 0 0 0\n"
		"coord 0 -16 -2 0 0 0\n"
		"slot 0x80 0x0 5 3 6 4\n"
		"item color #000000 0x80 0x0 1 5 3 -1 4 7\n"
		"item color #888888 0x80 0x0 1 1 7 -1 8 4\n"
		"item color #888888 0x80 0x0 1 1 9 -1 10 1\n"
		"end\n"
		"margins modal 3 23 3 3\n"
		"layout modal active\n"
		"coord 0 -8 -1 0 0 0\n"
		"coord 0 -5 -1 0 0 0\n"
		"coord 0 -2 2 0 0 0\n"
		"coord 0 2 2 0 0 0\n"
		"coord 2 0 -2 0 0 -4\n"
		"slot 0x80 0x0 1 3 2 4\n"
		"item color #123456 0x80 0x0 1 -1 -2 -3 -4 0\n"
		"end\n");
	setenv("XDG_CONFIG_HOME", cfg, 1);
	setenv("HOME", home, 1);

	struct decor_state st = { .style = DECOR_STYLE_DOCUMENT,
		.width = 220, .height = 140, .active = true,
		.has_close = true, .has_zoom = false, .has_collapse = true,
		.has_grow = false, .pressed = DECOR_PART_NONE };
	struct decor_margins m = decor_margins(DECOR_STYLE_DOCUMENT);
	assert(m.left == 16 && m.top == 24 && m.right == 7 && m.bottom == 4);
	assert(window_layout_for(DECOR_STYLE_DOCUMENT));
	/* Outer size for a 200x100 client surface. */
	st.width = 200 + m.left + m.right;
	st.height = 100 + m.top + m.bottom;
	struct plat_text *title = text_render("AB", 100);
	assert(title);
	st.title = title;
	int w, h;
	uint32_t *px = render(&st, &w, &h);
	/* Close box at the layout's top-left, on the transparent frame. */
	int bx, by;
	decor_box_origin(&st, DECOR_PART_CLOSE, &bx, &by);
	assert(bx == 0 && by == 8);
	assert(px[by * w + bx] == 0xFF00FF00u);
	/* The 4 px gap between close box and the red title field is clear. */
	assert(px[10 * w + 17] == 0x00000000u);
	/* The title placard grows around the title text and upward by the
	 * font's extra height (15 - 3 = 12): black from outer y 4. */
	int group_w = title->ink_r - title->ink_l + 1;
	int center = m.left + (st.width - m.left - m.right) / 2;
	int field_y = m.top - 16 + 8;
	assert(px[4 * w + center] == 0xFF000000u);
	int red_right = center - 10 - group_w / 2;
	int green_left = center + 10 + (group_w - group_w / 2);
	assert(px[field_y * w + red_right - 5] == 0xFFFF0000u);
	assert(px[field_y * w + green_left + 5] == 0xFF0000FFu);
	free(px);
	/* Hit testing follows the layout's boxes and margins. */
	assert(decor_hit(&st, bx + 3, by + 3) == DECOR_PART_CLOSE);
	assert(decor_hit(&st, m.left + 20, m.top + 20) == DECOR_PART_CLIENT);
	assert(decor_hit(&st, m.left - 4, m.top + 30) == DECOR_PART_DRAG);
	/* Inactive layout uses its own colours. */
	st.active = false;
	px = render(&st, &w, &h);
	assert(px[field_y * w + red_right - 5] == 0xFF888888u);
	free(px);
	text_destroy(title);
	st.title = NULL;
	/* A movable-modal layout uses its own margins and state. */
	struct decor_margins mm = decor_margins(DECOR_STYLE_MOVABLE_MODAL);
	assert(mm.left == 3 && mm.top == 23 && mm.right == 3 && mm.bottom == 3);
	assert(window_layout_for(DECOR_STYLE_MOVABLE_MODAL));
	st.style = DECOR_STYLE_MOVABLE_MODAL;
	st.active = true;
	st.width = 100 + mm.left + mm.right;
	st.height = 60 + mm.top + mm.bottom;
	px = render(&st, &w, &h);
	assert(px[mm.top * w + mm.left] == 0xFF123456u);
	assert(decor_hit(&st, mm.left + 10, mm.top + 10) == DECOR_PART_CLIENT);
	free(px);
	printf("window-layout: ok\n");
	return 0;
}
