/*
 * The order of the menu bar's right side (shell/menubar/order.c): titles
 * put in the order desktop.conf's menubar-order names, one not named after
 * the one it followed, the Application menu last; a title moved; and the
 * order written back, keeping the places of titles not on the bar.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "menubar.h"
#include "settings.h"

static int fails;
static void check(bool ok, const char *what) {
	printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

static char conf[512];

static void write_conf(const char *text) {
	FILE *f = fopen(conf, "w");
	fputs(text, f);
	fclose(f);
}

/* The bar's right side: these ids, then the Application menu (no id). */
static void fill(struct mb_bar *bar, const char *const *ids, int n) {
	memset(bar, 0, sizeof(*bar));
	for (int i = 0; i < n; i++) {
		bar->right[i].id = ids[i];
	}
	bar->n_right = n + 1;
}

static void order_of(const struct mb_bar *bar, char *out, size_t size) {
	*out = 0;
	for (int i = 0; i < bar->n_right; i++) {
		strncat(out, bar->right[i].id ? bar->right[i].id : "app", size - strlen(out) - 1);
		if (i + 1 < bar->n_right) {
			strncat(out, " ", size - strlen(out) - 1);
		}
	}
}

int main(void) {
	char dir[] = "/tmp/zacos9-order-XXXXXX";
	if (!mkdtemp(dir)) {
		return 1;
	}
	char conf_dir[256];
	snprintf(conf_dir, sizeof(conf_dir), "%s/zacos9", dir);
	mkdir(conf_dir, 0755);
	snprintf(conf, sizeof(conf), "%s/desktop.conf", conf_dir);
	setenv("XDG_CONFIG_HOME", dir, 1);

	static const char *const ids[] = { "cpu", "network", "clock", "sticky", "keyboard", "input" };
	struct mb_bar bar;
	char got[256];

	write_conf("accent=lavender\n");
	fill(&bar, ids, 6);
	menus_order_right(bar.right, bar.n_right);
	order_of(&bar, got, sizeof(got));
	check(strcmp(got, "cpu network clock sticky keyboard input app") == 0, "no order saved: as built");

	write_conf("menubar-order=sticky,clock,network\n");
	fill(&bar, ids, 6);
	menus_order_right(bar.right, bar.n_right);
	order_of(&bar, got, sizeof(got));
	printf("      %s\n", got);
	check(strcmp(got, "cpu sticky keyboard input clock network app") == 0,
		"in the saved order; those not named after the one they followed");

	check(menus_movable(&bar, 0) && !menus_movable(&bar, bar.n_right - 1),
		"the Application menu can't be moved");
	check(menus_right_index(&bar, "clock") == 4 && menus_right_index(&bar, "nothing") < 0,
		"found by id");

	fill(&bar, ids, 6);
	menus_move_right(&bar, 0, 3, 1024);
	order_of(&bar, got, sizeof(got));
	check(strcmp(got, "network clock sticky cpu keyboard input app") == 0, "moved right");
	menus_move_right(&bar, 4, 1, 1024);
	order_of(&bar, got, sizeof(got));
	check(strcmp(got, "network keyboard clock sticky cpu input app") == 0, "moved left");
	menus_move_right(&bar, 5, 6, 1024);
	order_of(&bar, got, sizeof(got));
	check(strcmp(got, "network keyboard clock sticky cpu input app") == 0,
		"not past the Application menu");

	/* Saved with the CPU gauge off just now: it keeps its place. */
	write_conf("menubar-order=cpu,network,clock,sticky,keyboard,input\n");
	static const char *const shown[] = { "network", "sticky", "clock", "keyboard", "input" };
	fill(&bar, shown, 5);
	menus_save_order(&bar);
	char v[256] = "";
	pl_setting("menubar-order", v, sizeof(v));
	printf("      %s\n", v);
	check(strcmp(v, "cpu,network,sticky,clock,keyboard,input") == 0,
		"saved, a title not on the bar kept after the one it followed");

	unlink(conf);
	rmdir(conf_dir);
	rmdir(dir);
	return fails ? 1 : 0;
}
