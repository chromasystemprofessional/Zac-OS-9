#include "window_layout.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "chrome.h"
#include "draw.h"
#include "icons.h"
#include "text.h"
#include "theme.h"

#define LAYOUT_COUNT 4
#define PROXY_SIZE 16
#define PROXY_GAP 4

#define KIND_COLOR 0
#define KIND_PATTERN 1
#define KIND_IMAGE 2

struct wl_coord {
	int type, offset, ref, stip, so, sr;
};

struct wl_item {
	int kind;
	uint32_t color;
	char *path;
	uint32_t visible, invisible;
	int align;
	int t, l, b, r;
	unsigned vars;
};

struct wl_slot {
	uint32_t visible, invisible;
	int t, l, b, r;
};

struct wl_box {
	enum decor_part part;
	uint32_t visible, invisible;
	int t, l, b, r;
};

struct wl_layout {
	struct wl_coord *coords;
	int ncoords;
	struct wl_item *items;
	int nitems;
	struct wl_slot *slots;
	int nslots;
	struct wl_box *boxes;
	int nboxes;
};

static struct {
	char *path;
	struct timespec mtime;
	off_t size;
	bool tried; /* a manifest was found and parsed (possibly empty) */
	int font_height;
	bool has_margins[2]; /* document, modal */
	struct decor_margins margins[2];
	struct wl_layout layouts[LAYOUT_COUNT];
} wl;

static void layout_free(struct wl_layout *ly) {
	for (int i = 0; i < ly->nitems; i++) {
		free(ly->items[i].path);
	}
	free(ly->items);
	free(ly->coords);
	free(ly->slots);
	free(ly->boxes);
	*ly = (struct wl_layout){ 0 };
}

static void wl_clear(void) {
	free(wl.path);
	wl.path = NULL;
	wl.mtime = (struct timespec){ 0 };
	wl.size = -1;
	wl.tried = false;
	wl.font_height = 15;
	for (int i = 0; i < 2; i++) {
		wl.has_margins[i] = false;
		wl.margins[i] = (struct decor_margins){ 0 };
	}
	for (int i = 0; i < LAYOUT_COUNT; i++) {
		layout_free(&wl.layouts[i]);
	}
}

static enum decor_part box_part(const char *name) {
	if (strcmp(name, "close") == 0) {
		return DECOR_PART_CLOSE;
	}
	if (strcmp(name, "zoom") == 0) {
		return DECOR_PART_ZOOM;
	}
	if (strcmp(name, "collapse") == 0) {
		return DECOR_PART_COLLAPSE;
	}
	if (strcmp(name, "grow") == 0) {
		return DECOR_PART_GROW;
	}
	return DECOR_PART_NONE;
}

static int layout_index(const char *family, const char *state) {
	int family_i = strcmp(family, "document") == 0 ? 0 :
		strcmp(family, "modal") == 0 ? 2 : -1;
	if (family_i < 0) {
		return -1;
	}
	if (strcmp(state, "active") == 0) {
		return family_i;
	}
	if (strcmp(state, "inactive") == 0) {
		return family_i + 1;
	}
	return -1;
}

static bool parse_manifest(const char *path) {
	FILE *f = fopen(path, "r");
	if (!f) {
		return false;
	}
	char line[4096];
	struct wl_layout *cur = NULL;
	while (fgets(line, sizeof(line), f)) {
		char *p = line;
		while (*p && isspace((unsigned char)*p)) {
			p++;
		}
		if (!*p || *p == '#') {
			continue;
		}
		char word[64];
		if (sscanf(p, "%63s", word) != 1) {
			continue;
		}
		if (strcmp(word, "font-height") == 0) {
			int value;
			if (sscanf(p, "%*s %d", &value) == 1 && value > 0) {
				wl.font_height = value;
			}
		} else if (strcmp(word, "margins") == 0) {
			char family[32];
			int l, t, r, b;
			if (sscanf(p, "%*s %31s %d %d %d %d",
					family, &l, &t, &r, &b) == 5) {
				int idx = strcmp(family, "document") == 0 ? 0 :
					strcmp(family, "modal") == 0 ? 1 : -1;
				if (idx >= 0) {
					wl.has_margins[idx] = true;
					wl.margins[idx] = (struct decor_margins){
						.left = l, .top = t, .right = r, .bottom = b };
				}
			}
		} else if (strcmp(word, "layout") == 0) {
			char family[32], state[32];
			if (sscanf(p, "%*s %31s %31s", family, state) == 2) {
				int idx = layout_index(family, state);
				cur = idx >= 0 ? &wl.layouts[idx] : NULL;
			}
		} else if (strcmp(word, "end") == 0) {
			cur = NULL;
		} else if (!cur) {
			continue;
		} else if (strcmp(word, "coord") == 0) {
			struct wl_coord c;
			if (sscanf(p, "%*s %d %d %d %d %d %d", &c.type,
					&c.offset, &c.ref, &c.stip, &c.so, &c.sr) != 6) {
				continue;
			}
			struct wl_coord *grown = realloc(cur->coords,
				sizeof(*grown) * (size_t)(cur->ncoords + 1));
			if (!grown) {
				continue;
			}
			cur->coords = grown;
			cur->coords[cur->ncoords++] = c;
		} else if (strcmp(word, "slot") == 0) {
			unsigned vis, inv;
			int t, l, b, r;
			if (sscanf(p, "%*s %x %x %d %d %d %d",
					&vis, &inv, &t, &l, &b, &r) != 6) {
				continue;
			}
			struct wl_slot *grown = realloc(cur->slots,
				sizeof(*grown) * (size_t)(cur->nslots + 1));
			if (!grown) {
				continue;
			}
			cur->slots = grown;
			cur->slots[cur->nslots++] = (struct wl_slot){
				.visible = vis, .invisible = inv, .t = t, .l = l, .b = b, .r = r };
		} else if (strcmp(word, "box") == 0) {
			char role[32];
			unsigned vis, inv;
			int t, l, b, r;
			if (sscanf(p, "%*s %31s %x %x %d %d %d %d",
					role, &vis, &inv, &t, &l, &b, &r) != 7) {
				continue;
			}
			enum decor_part part = box_part(role);
			if (part == DECOR_PART_NONE) {
				continue;
			}
			struct wl_box *grown = realloc(cur->boxes,
				sizeof(*grown) * (size_t)(cur->nboxes + 1));
			if (!grown) {
				continue;
			}
			cur->boxes = grown;
			cur->boxes[cur->nboxes++] = (struct wl_box){
				.part = part, .visible = vis, .invisible = inv,
				.t = t, .l = l, .b = b, .r = r };
		} else if (strcmp(word, "item") == 0) {
			char kind[16], arg[1024];
			unsigned vis, inv, vars;
			int align, t, l, b, r;
			if (sscanf(p, "%*s %15s %1023s %x %x %d %d %d %d %d %u",
					kind, arg, &vis, &inv, &align,
					&t, &l, &b, &r, &vars) != 10) {
				continue;
			}
			struct wl_item item = {
				.visible = vis, .invisible = inv, .align = align,
				.t = t, .l = l, .b = b, .r = r, .vars = vars,
			};
			if (strcmp(kind, "color") == 0) {
				item.kind = KIND_COLOR;
				unsigned rgb = 0;
				if (arg[0] == '#') {
					rgb = (unsigned)strtoul(arg + 1, NULL, 16);
				}
				item.color = 0xFF000000u | (rgb & 0xFFFFFFu);
			} else if (strcmp(kind, "pattern") == 0) {
				item.kind = KIND_PATTERN;
				item.path = strdup(arg);
			} else if (strcmp(kind, "image") == 0) {
				item.kind = KIND_IMAGE;
				item.path = strdup(arg);
			} else {
				continue;
			}
			struct wl_item *grown = realloc(cur->items,
				sizeof(*grown) * (size_t)(cur->nitems + 1));
			if (!grown) {
				free(item.path);
				continue;
			}
			cur->items = grown;
			cur->items[cur->nitems++] = item;
		}
	}
	fclose(f);
	return true;
}

static void wl_reload(void) {
	char path[4096];
	if (!zac_theme_asset("chrome/layouts.txt", path, sizeof(path))) {
		if (wl.tried || wl.path) {
			wl_clear();
		}
		return;
	}
	struct stat st;
	if (stat(path, &st) != 0) {
		if (wl.tried || wl.path) {
			wl_clear();
		}
		return;
	}
	if (wl.path && strcmp(wl.path, path) == 0 &&
			wl.mtime.tv_sec == st.st_mtim.tv_sec &&
			wl.mtime.tv_nsec == st.st_mtim.tv_nsec &&
			wl.size == st.st_size) {
		return;
	}
	wl_clear();
	wl.path = strdup(path);
	wl.mtime = st.st_mtim;
	wl.size = st.st_size;
	wl.tried = parse_manifest(path);
	if (!wl.tried) {
		wl_clear();
	}
}

static int layout_family(enum decor_style style) {
	if (style == DECOR_STYLE_DOCUMENT) {
		return 0;
	}
	if (style == DECOR_STYLE_MOVABLE_MODAL) {
		return 1;
	}
	return -1;
}

bool window_layout_for(enum decor_style style) {
	wl_reload();
	int family = layout_family(style);
	if (family < 0) {
		return false;
	}
	if (!wl.has_margins[family]) {
		return false;
	}
	return wl.layouts[family * 2].nitems > 0 ||
		wl.layouts[family * 2 + 1].nitems > 0;
}

bool window_layout_margins(enum decor_style style, struct decor_margins *out) {
	wl_reload();
	int family = layout_family(style);
	if (family < 0 || !wl.has_margins[family]) {
		return false;
	}
	if (!wl.layouts[family * 2].nitems &&
			!wl.layouts[family * 2 + 1].nitems) {
		return false;
	}
	if (out) {
		*out = wl.margins[family];
	}
	return true;
}

int window_layout_collapsed_height(enum decor_style style) {
	struct decor_margins m;
	if (!window_layout_margins(style, &m)) {
		return 0;
	}
	return m.top;
}

static uint32_t layout_state(const struct decor_state *st) {
	uint32_t state = 0x80; /* a title is present */
	if (st->style == DECOR_STYLE_MOVABLE_MODAL) {
		/* Movable modals carry the layout's own grow box. */
		state |= 0x01;
		return state;
	}
	if (st->has_grow) {
		state |= 0x01;
	}
	if (st->has_close) {
		state |= 0x20;
	}
	if (st->has_collapse) {
		state |= 0x40;
	}
	if (st->has_zoom) {
		/* A normal zoom window can zoom in both directions; the layout
		 * selects its 32 px zoom button art by either flag. */
		state |= 0x08 | 0x10;
	}
	if (st->collapsed) {
		state |= 0x100;
	}
	return state;
}

static const struct wl_layout *layout_for(const struct decor_state *st) {
	wl_reload();
	int family = layout_family(st->style);
	if (family < 0) {
		return NULL;
	}
	const struct wl_layout *active = &wl.layouts[family * 2];
	const struct wl_layout *inactive = &wl.layouts[family * 2 + 1];
	if (st->active ? active->nitems > 0 : inactive->nitems > 0) {
		return st->active ? active : inactive;
	}
	if (active->nitems > 0) {
		return active;
	}
	if (inactive->nitems > 0) {
		return inactive;
	}
	return NULL;
}

static bool item_visible(uint32_t state, uint32_t visible, uint32_t invisible) {
	return (state & visible) == visible && (invisible & state) == 0;
}

static int floor_div2(int value) {
	return value >= 0 ? value / 2 : -((-value + 1) / 2);
}

static int layout_coord(const struct wl_layout *ly, int ref, int width,
		int height, int depth) {
	if (depth > 64) {
		return 0;
	}
	if (ref == -1 || ref == -2) {
		return 0;
	}
	if (ref == -3) {
		return height;
	}
	if (ref == -4) {
		return width;
	}
	if (ref <= 0 || ref > ly->ncoords) {
		return 0;
	}
	const struct wl_coord *c = &ly->coords[ref - 1];
	int value = layout_coord(ly, c->ref, width, height, depth + 1) + c->offset;
	if (c->type == 2) {
		int other = layout_coord(ly, c->sr, width, height,
			depth + 1) + c->so;
		value = floor_div2(value + other);
	}
	return value;
}

static void layout_size(const struct decor_state *st, int *width, int *height) {
	struct decor_margins m = { 0 };
	window_layout_margins(st->style, &m);
	*width = st->width - m.left - m.right;
	*height = st->height - m.top - m.bottom;
	if (*width < 0) {
		*width = 0;
	}
	if (*height < 0) {
		*height = 0;
	}
}

struct title_metrics {
	const struct wl_layout *ly;
	uint32_t state;
	bool have_slot;
	int center_x;
	int dy;
	int left_ext, right_ext;
	int group_w;
	int ink_w;
	int proxy_x;
	int ink_x;
	int band_top, band_bottom;
	bool have_band;
	int slot_h;
};

static bool layout_title_metrics(const struct decor_state *st,
		struct title_metrics *tm) {
	memset(tm, 0, sizeof(*tm));
	const struct wl_layout *ly = layout_for(st);
	if (!ly) {
		return false;
	}
	tm->ly = ly;
	tm->state = layout_state(st);
	int W, H;
	layout_size(st, &W, &H);
	/* The title text slot fixes the title's horizontal centre and gives
	 * the base height the theme's font line box grows beyond. */
	for (int i = 0; i < ly->nslots; i++) {
		const struct wl_slot *s = &ly->slots[i];
		if (!item_visible(tm->state, s->visible, s->invisible)) {
			continue;
		}
		int x0 = layout_coord(ly, s->l, W, H, 0);
		int x1 = layout_coord(ly, s->r, W, H, 0);
		int y0 = layout_coord(ly, s->t, W, H, 0);
		int y1 = layout_coord(ly, s->b, W, H, 0);
		tm->have_slot = true;
		tm->center_x = floor_div2(x0 + x1);
		tm->slot_h = y1 - y0;
		break;
	}
	if (!tm->have_slot) {
		tm->center_x = floor_div2(W);
		tm->slot_h = 3;
	}
	tm->dy = wl.font_height > tm->slot_h ? wl.font_height - tm->slot_h : 0;
	const struct plat_text *t = st->title;
	tm->ink_w = t && t->ink_l >= 0 ? t->ink_r - t->ink_l + 1 : 0;
	tm->group_w = tm->ink_w + (st->proxy > 0 ? PROXY_SIZE + PROXY_GAP : 0);
	tm->left_ext = floor_div2(tm->group_w);
	tm->right_ext = tm->group_w - tm->left_ext;
	tm->proxy_x = tm->center_x - tm->left_ext;
	tm->ink_x = tm->proxy_x + (st->proxy > 0 ? PROXY_SIZE + PROXY_GAP : 0);

	/* The vertical title band: the vertical extent of the selected
	 * title-group art after the font-height expansion. */
	bool any = false;
	int top = 0, bottom = 0;
	for (int i = 0; i < ly->nitems; i++) {
		const struct wl_item *it = &ly->items[i];
		if (!(it->visible & 0x80) ||
				!item_visible(tm->state, it->visible, it->invisible)) {
			continue;
		}
		int y0 = layout_coord(ly, it->t, W, H, 0);
		int y1 = layout_coord(ly, it->b, W, H, 0);
		if (it->vars & 2) {
			y0 -= tm->dy;
		}
		if (it->vars & 8) {
			y1 -= tm->dy;
		}
		if (!any) {
			top = y0;
			bottom = y1;
			any = true;
		} else {
			if (y0 < top) top = y0;
			if (y1 > bottom) bottom = y1;
		}
	}
	if (any) {
		tm->have_band = true;
		tm->band_top = top;
		tm->band_bottom = bottom;
	} else {
		tm->have_band = true;
		tm->band_top = -16;
		tm->band_bottom = 0;
	}
	return true;
}

static void layout_put(struct pl_canvas *c, int x, int y, uint32_t p) {
	const unsigned a = p >> 24;
	if (a == 0 || x < c->x || x >= c->x + c->width ||
			y < c->y || y >= c->y + c->height) {
		return;
	}
	uint32_t *dst = &c->px[(size_t)(y - c->y) * c->stride + (x - c->x)];
	if (a == 255) {
		*dst = p;
		return;
	}
	const uint32_t bg = *dst;
	const unsigned r = (((p >> 16) & 0xFF) * a + ((bg >> 16) & 0xFF) * (255 - a)) / 255;
	const unsigned g = (((p >> 8) & 0xFF) * a + ((bg >> 8) & 0xFF) * (255 - a)) / 255;
	const unsigned b = ((p & 0xFF) * a + (bg & 0xFF) * (255 - a)) / 255;
	*dst = 0xFF000000u | r << 16 | g << 8 | b;
}

static void layout_item_rect(const struct wl_layout *ly,
		const struct wl_item *it, const struct title_metrics *tm,
		int W, int H, int *x0, int *y0, int *x1, int *y1) {
	int lx0 = layout_coord(ly, it->l, W, H, 0);
	int lx1 = layout_coord(ly, it->r, W, H, 0);
	int ly0 = layout_coord(ly, it->t, W, H, 0);
	int ly1 = layout_coord(ly, it->b, W, H, 0);
	if (it->vars & 1) {
		if (lx0 < tm->center_x) lx0 -= tm->left_ext;
		else if (lx0 > tm->center_x) lx0 += tm->right_ext;
	}
	if (it->vars & 4) {
		if (lx1 < tm->center_x) lx1 -= tm->left_ext;
		else if (lx1 > tm->center_x) lx1 += tm->right_ext;
	}
	if (it->vars & 2) {
		ly0 -= tm->dy;
	}
	if (it->vars & 8) {
		ly1 -= tm->dy;
	}
	*x0 = lx0;
	*y0 = ly0;
	*x1 = lx1;
	*y1 = ly1;
}

static uint32_t layout_title_ink(bool active, uint32_t base) {
	uint32_t v;
	if (active) {
		zac_theme_ink("title-text", base, &v);
		return v;
	}
	if (zac_theme_color("title-text-inactive", &v)) {
		return v;
	}
	if (zac_theme_color("title-text", &v)) {
		return zac_blend(v, base, 35);
	}
	const uint32_t ink = zac_ink_for(base);
	return ink == C_BLACK ? GRAY(0x6) : zac_blend(ink, base, 35);
}

void window_layout_paint(struct pl_canvas *c, const struct decor_state *st) {
	struct title_metrics tm;
	if (!layout_title_metrics(st, &tm) || !tm.ly) {
		return;
	}
	const struct wl_layout *ly = tm.ly;
	struct decor_margins m = { 0 };
	window_layout_margins(st->style, &m);
	int W, H;
	layout_size(st, &W, &H);
	for (int i = 0; i < ly->nitems; i++) {
		const struct wl_item *it = &ly->items[i];
		if (!item_visible(tm.state, it->visible, it->invisible)) {
			continue;
		}
		int x0, y0, x1, y1;
		layout_item_rect(ly, it, &tm, W, H, &x0, &y0, &x1, &y1);
		if (x1 <= x0 || y1 <= y0) {
			continue;
		}
		x0 += m.left;
		y0 += m.top;
		x1 += m.left;
		y1 += m.top;
		const int rw = x1 - x0, rh = y1 - y0;
		if (it->kind == KIND_COLOR) {
			for (int y = y0; y < y1; y++) {
				for (int x = x0; x < x1; x++) {
					layout_put(c, x, y, it->color);
				}
			}
			continue;
		}
		int tw, th;
		const uint32_t *px = it->path ? chrome_file(it->path, &tw, &th) : NULL;
		if (!px || tw <= 0 || th <= 0) {
			continue;
		}
		int phase_x = 0, phase_y = 0;
		if (it->align == 4) {
			phase_x = rw > tw ? rw % tw : 0;
			phase_y = rh > th ? rh % th : 0;
		}
		for (int y = 0; y < rh; y++) {
			int sy = (phase_y + y) % th;
			for (int x = 0; x < rw; x++) {
				int sx = (phase_x + x) % tw;
				layout_put(c, x0 + x, y0 + y, px[sy * tw + sx]);
			}
		}
	}
	if (st->title || st->proxy) {
		uint32_t title_base;
		if (!zac_theme_color("title-base", &title_base)) {
			title_base = GRAY(0xC);
		}
		const uint32_t ink = layout_title_ink(st->active, title_base);
		const int line_h = st->title ? st->title->height : wl.font_height;
		const int line_base = st->title ? st->title->baseline : 12;
		const int band_top = tm.band_top + m.top;
		const int band_h = tm.band_bottom - tm.band_top;
		const int baseline = band_top + floor_div2(band_h - line_h) + line_base;
		if (st->proxy > 0) {
			const int proxy_y = band_top + floor_div2(band_h - PROXY_SIZE);
			pl_icon_paint(c, tm.proxy_x + m.left, proxy_y,
				(enum pl_icon_kind)(st->proxy - 1), PROXY_SIZE, false);
		}
		if (st->title && tm.ink_w > 0) {
			pl_text(c, st->title, tm.ink_x + m.left, baseline, ink);
		}
	}
}

bool window_layout_box(const struct decor_state *st, enum decor_part part,
		int *x0, int *y0, int *x1, int *y1) {
	const struct wl_layout *ly = layout_for(st);
	if (!ly) {
		return false;
	}
	uint32_t state = layout_state(st);
	int W, H;
	layout_size(st, &W, &H);
	struct decor_margins m = { 0 };
	window_layout_margins(st->style, &m);
	for (int i = 0; i < ly->nboxes; i++) {
		const struct wl_box *b = &ly->boxes[i];
		if (b->part != part || !item_visible(state, b->visible, b->invisible)) {
			continue;
		}
		int lx0 = layout_coord(ly, b->l, W, H, 0) + m.left;
		int lx1 = layout_coord(ly, b->r, W, H, 0) + m.left;
		int ly0 = layout_coord(ly, b->t, W, H, 0) + m.top;
		int ly1 = layout_coord(ly, b->b, W, H, 0) + m.top;
		if (x0) *x0 = lx0;
		if (y0) *y0 = ly0;
		if (x1) *x1 = lx1;
		if (y1) *y1 = ly1;
		return true;
	}
	return false;
}

bool window_layout_hit(const struct decor_state *st, int x, int y,
		enum decor_part *part) {
	const struct wl_layout *ly = layout_for(st);
	if (!ly) {
		return false;
	}
	int W, H;
	layout_size(st, &W, &H);
	struct decor_margins m = { 0 };
	window_layout_margins(st->style, &m);
	const int cx = x - m.left, cy = y - m.top;
	if (st->active) {
		const enum decor_part boxes[] = { DECOR_PART_CLOSE,
			DECOR_PART_ZOOM, DECOR_PART_COLLAPSE };
		for (int i = 0; i < 3; i++) {
			int bx0, by0, bx1, by1;
			if (window_layout_box(st, boxes[i], &bx0, &by0, &bx1, &by1) &&
					x >= bx0 && x < bx1 && y >= by0 && y < by1) {
				if (boxes[i] == DECOR_PART_CLOSE && !st->has_close &&
						st->style != DECOR_STYLE_MOVABLE_MODAL) {
					continue;
				}
				*part = boxes[i];
				return true;
			}
		}
	}
	int gx0, gy0, gx1, gy1;
	if (st->has_grow && window_layout_box(st, DECOR_PART_GROW,
			&gx0, &gy0, &gx1, &gy1) &&
			x >= gx0 && x < gx1 && y >= gy0 && y < gy1) {
		*part = DECOR_PART_GROW;
		return true;
	}
	if (cx >= 0 && cx < W && cy >= 0 && cy < H) {
		*part = DECOR_PART_CLIENT;
		return true;
	}
	/* Title overhang and the frame edges drag a document window; a
	 * movable modal's sides are inert while its title moves it. */
	if (st->style == DECOR_STYLE_MOVABLE_MODAL) {
		*part = cy < 0 ? DECOR_PART_DRAG : DECOR_PART_BORDER;
	} else {
		*part = DECOR_PART_DRAG;
	}
	return true;
}

bool window_layout_title_hit(const struct decor_state *st, int x, int y) {
	struct title_metrics tm;
	if (!layout_title_metrics(st, &tm)) {
		return false;
	}
	struct decor_margins m = { 0 };
	window_layout_margins(st->style, &m);
	const int top = tm.band_top + m.top;
	const int bottom = tm.band_bottom + m.top;
	if (y < top || y >= bottom) {
		return false;
	}
	const int ink_l = tm.ink_x + m.left;
	const int ink_r = ink_l + tm.ink_w - 1;
	if (tm.ink_w <= 0) {
		return false;
	}
	return x >= ink_l - 4 && x <= ink_r + 4;
}

bool window_layout_proxy_hit(const struct decor_state *st, int x, int y) {
	if (st->proxy <= 0) {
		return false;
	}
	struct title_metrics tm;
	if (!layout_title_metrics(st, &tm)) {
		return false;
	}
	struct decor_margins m = { 0 };
	window_layout_margins(st->style, &m);
	const int band_top = tm.band_top + m.top;
	const int band_h = tm.band_bottom - tm.band_top;
	const int px = tm.proxy_x + m.left;
	const int py = band_top + floor_div2(band_h - PROXY_SIZE);
	return x >= px - 1 && x <= px + PROXY_SIZE &&
		y >= py - 1 && y <= py + PROXY_SIZE;
}

int window_layout_title_max_width(const struct decor_state *st) {
	struct title_metrics tm;
	if (!layout_title_metrics(st, &tm) || !tm.ly) {
		return 0;
	}
	const struct wl_layout *ly = tm.ly;
	int W, H;
	layout_size(st, &W, &H);
	int left_field = 0, right_field = 0;
	for (int i = 0; i < ly->nitems; i++) {
		const struct wl_item *it = &ly->items[i];
		if (!(it->visible & 0x80) ||
				!item_visible(tm.state, it->visible, it->invisible)) {
			continue;
		}
		int x0 = layout_coord(ly, it->l, W, H, 0);
		int x1 = layout_coord(ly, it->r, W, H, 0);
		bool lv = it->vars & 1, rv = it->vars & 4;
		if (rv && !lv) {
			left_field = left_field > x1 - x0 ? left_field : x1 - x0;
		} else if (lv && !rv) {
			right_field = right_field > x1 - x0 ? right_field : x1 - x0;
		}
	}
	int available = 0;
	if (left_field > 0 && right_field > 0) {
		int each = left_field < right_field ? left_field : right_field;
		available = each * 2;
	} else {
		available = W - 40;
	}
	if (available < 0) {
		available = 0;
	}
	if (st->proxy > 0) {
		available -= PROXY_SIZE + PROXY_GAP;
	}
	return available > 0 ? available : 0;
}
