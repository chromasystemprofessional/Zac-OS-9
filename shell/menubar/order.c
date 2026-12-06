/* The order of the menu bar's right-side titles. The user
 * drags them (main.c: Option-drag a title with a menu, or just drag the
 * clock or Sticky Keys); desktop.conf menubar-order keeps their ids,
 * comma separated, and menus_rebuild puts them in that order. The
 * Application menu stays last. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "menubar.h"
#include "menudraw.h"
#include "settings.h"

#define ORDER_KEY "menubar-order"
#define ORDER_MAX 16

/* desktop.conf's order: up to ORDER_MAX ids. */
static int read_order(char ids[ORDER_MAX][16]) {
	char order[256];
	if (!pl_setting(ORDER_KEY, order, sizeof(order))) {
		return 0;
	}
	int n = 0;
	for (char *save = NULL, *t = strtok_r(order, ", ", &save); t && n < ORDER_MAX;
			t = strtok_r(NULL, ", ", &save)) {
		snprintf(ids[n++], sizeof(ids[0]), "%s", t);
	}
	return n;
}

static int order_place(char ids[ORDER_MAX][16], int n, const char *id) {
	for (int i = 0; id && i < n; i++) {
		if (strcmp(ids[i], id) == 0) {
			return i;
		}
	}
	return -1;
}

void menus_order_right(struct mb_menu *menus, int n) {
	char ids[ORDER_MAX][16];
	const int n_ids = read_order(ids);
	if (n_ids == 0 || n > 8) {
		return;
	}
	/* A named title ranks by its place in the list; one not named, just
	 * after the named one before it (so a new one keeps its default
	 * neighbour). The Application menu (no id) stays where it is: last. */
	double rank[8];
	double previous = -1;
	int movable = 0;
	for (int i = 0; i < n && menus[i].id; i++) {
		const int place = order_place(ids, n_ids, menus[i].id);
		rank[i] = place >= 0 ? place : previous + 0.5;
		previous = place >= 0 ? place : previous;
		movable = i + 1;
	}
	for (int i = 1; i < movable; i++) {
		for (int j = i; j > 0 && rank[j - 1] > rank[j]; j--) {
			const double r = rank[j];
			rank[j] = rank[j - 1];
			rank[j - 1] = r;
			struct mb_menu m = menus[j];
			menus[j] = menus[j - 1];
			menus[j - 1] = m;
		}
	}
}

int menus_right_index(const struct mb_bar *bar, const char *id) {
	for (int i = 0; id && i < bar->n_right; i++) {
		if (bar->right[i].id && strcmp(bar->right[i].id, id) == 0) {
			return i;
		}
	}
	return -1;
}

bool menus_movable(const struct mb_bar *bar, int i) {
	return i >= 0 && i < bar->n_right && bar->right[i].id != NULL;
}

void menus_move_right(struct mb_bar *bar, int from, int to, int screen_w) {
	if (from == to || !menus_movable(bar, from) || !menus_movable(bar, to)) {
		return;
	}
	const struct mb_menu m = bar->right[from];
	const struct mbar_title t = bar->right_titles[from];
	const int step = to > from ? 1 : -1;
	for (int i = from; i != to; i += step) {
		bar->right[i] = bar->right[i + step];
		bar->right_titles[i] = bar->right_titles[i + step];
	}
	bar->right[to] = m;
	bar->right_titles[to] = t;
	mbar_layout_right(bar->right_titles, bar->n_right, screen_w);
}

void menus_save_order(const struct mb_bar *bar) {
	char now[ORDER_MAX][16];
	int n = 0;
	for (int i = 0; i < bar->n_right && n < ORDER_MAX; i++) {
		if (bar->right[i].id && order_place(now, n, bar->right[i].id) < 0) {
			snprintf(now[n++], sizeof(now[0]), "%s", bar->right[i].id);
		}
	}
	/* Those not on the bar just now (a gauge turned off, no input
	 * method) go back after the title they followed before. */
	char was[ORDER_MAX][16];
	const int n_was = read_order(was);
	for (int i = 0; i < n_was && n < ORDER_MAX; i++) {
		if (order_place(now, n, was[i]) >= 0) {
			continue;
		}
		int at = 0;
		for (int k = i - 1; k >= 0; k--) {
			const int p = order_place(now, n, was[k]);
			if (p >= 0) {
				at = p + 1;
				break;
			}
		}
		memmove(now[at + 1], now[at], sizeof(now[0]) * (size_t)(n - at));
		memcpy(now[at], was[i], sizeof(now[0]));
		n++;
	}
	char order[ORDER_MAX * 16 + ORDER_MAX] = "";
	for (int i = 0; i < n; i++) {
		if (i) {
			strncat(order, ",", sizeof(order) - strlen(order) - 1);
		}
		strncat(order, now[i], sizeof(order) - strlen(order) - 1);
	}
	pl_setting_set(ORDER_KEY, order);
}
