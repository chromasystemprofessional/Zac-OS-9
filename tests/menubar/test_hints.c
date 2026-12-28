/* Hint Bubbles over the menu bar's menus (hints.c). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "draw.h"
#include "i18n.h"
#include "menubar.h"

int main(int argc, char **argv) {
	char buf[256];
	if (argc > 1 && strcmp(argv[1], "it") == 0) {
		/* The labels and hints are translated together (hints.c): an
		 * Italian label must find the Italian hint, not a NULL. */
		zacos9_i18n_init();
		struct mb_item item = { .label = "Sposta nel Cestino", .action = ACT_FINDER };
		const char *hint = hint_text(&item, buf, sizeof(buf));
		printf("%s\n", hint ? hint : "NULL");
		return hint && strstr(hint, "Cestino") ? 0 : 1;
	}
	if (argc > 1 && strcmp(argv[1], "ru") == 0) {
		/* The same pairing in Russian. */
		zacos9_i18n_init();
		struct mb_item item = { .label = "Переместить в Корзину", .action = ACT_FINDER };
		const char *hint = hint_text(&item, buf, sizeof(buf));
		printf("%s\n", hint ? hint : "NULL");
		return hint && strstr(hint, "Корзину") ? 0 : 1;
	}
	if (argc > 1 && strcmp(argv[1], "es") == 0) {
		/* The same pairing in Spanish. */
		zacos9_i18n_init();
		struct mb_item item = { .label = "Mover a la Papelera", .action = ACT_FINDER };
		const char *hint = hint_text(&item, buf, sizeof(buf));
		printf("%s\n", hint ? hint : "NULL");
		return hint && strstr(hint, "Papelera") ? 0 : 1;
	}
	if (argc > 1 && strcmp(argv[1], "pt") == 0) {
		/* The same pairing in Brazilian Portuguese. */
		zacos9_i18n_init();
		struct mb_item item = { .label = "Mover para o Lixo", .action = ACT_FINDER };
		const char *hint = hint_text(&item, buf, sizeof(buf));
		printf("%s\n", hint ? hint : "NULL");
		return hint && strstr(hint, "Lixo") ? 0 : 1;
	}
	if (argc > 1 && strcmp(argv[1], "ja") == 0) {
		/* The same pairing in Japanese. */
		zacos9_i18n_init();
		struct mb_item item = { .label = "ゴミ箱に入れる", .action = ACT_FINDER };
		const char *hint = hint_text(&item, buf, sizeof(buf));
		printf("%s\n", hint ? hint : "NULL");
		return hint && strstr(hint, "ゴミ箱に移動") ? 0 : 1;
	}
	struct mb_item it = { .label = "Move To Trash", .action = ACT_FINDER };
	assert(strstr(hint_text(&it, buf, sizeof(buf)), "Trash"));
	it.action = ACT_DBUSMENU; /* a program's own menu: no hint */
	assert(!hint_text(&it, buf, sizeof(buf)));
	it = (struct mb_item){ .label = "Scribble", .action = ACT_ACTIVATE_APP };
	assert(strstr(hint_text(&it, buf, sizeof(buf)), "Makes Scribble the active"));
	it = (struct mb_item){ .label = "Mouse Practice", .action = ACT_LAUNCH };
	assert(strstr(hint_text(&it, buf, sizeof(buf)), "double-clicking"));
	it = (struct mb_item){ .label = "Applications", .action = ACT_NONE };
	assert(strstr(hint_text(&it, buf, sizeof(buf)), "installed on this computer"));
	it = (struct mb_item){ .label = "New Tricks", .action = ACT_LAUNCH };
	assert(strstr(hint_text(&it, buf, sizeof(buf)), "programs you can install"));
	it = (struct mb_item){ .label = "Fetch Updates", .action = ACT_LAUNCH };
	assert(strstr(hint_text(&it, buf, sizeof(buf)), "system updates"));
	it = (struct mb_item){ .label = "Mac Classic App Installer", .action = ACT_LAUNCH };
	assert(strstr(hint_text(&it, buf, sizeof(buf)), "Mac Classic Apps"));
	it = (struct mb_item){ .label = "Keep Window on Top", .action = ACT_KEEP_ON_TOP };
	assert(strstr(hint_text(&it, buf, sizeof(buf)), "above other windows"));
	it = (struct mb_item){ .label = "Bloodhound (Search)", .action = ACT_LAUNCH };
	assert(strstr(hint_text(&it, buf, sizeof(buf)), "searches the web"));
	it = (struct mb_item){ .label = "Something Unknown", .action = ACT_LAUNCH };
	assert(!hint_text(&it, buf, sizeof(buf)));

	const char *text = "Moves the selected items to the Trash. They are deleted when you empty it.";
	int w, h;
	uint32_t *px = hint_paint(text, false, &w, &h, NULL);
	assert(px && w > HINT_TAIL_W + 20 && w <= 180 + 2 * 5 + 2 + HINT_TAIL_W);
	assert(h >= 2 * 12); /* wrapped onto more than one line */
	assert(px[HINT_TIP_Y * w] == GRAY(0));             /* the tail's tip */
	assert(px[0] == 0);                                  /* outside: clear */
	assert(px[(h / 2) * w + w - 3] == RGB(0xFF, 0xFF, 0xCC)); /* inside */
	assert(px[(h / 2) * w + w - 1] == GRAY(0));        /* the frame */
	free(px);
	int lw, lh, rw, rh;
	uint32_t *left = hint_paint(text, false, &lw, &lh, NULL);
	uint32_t *right = hint_paint(text, true, &rw, &rh, NULL);
	assert(left && right && lw == rw && lh == rh);
	assert(right[HINT_TIP_Y * rw + rw - 1] == GRAY(0)); /* tail on the right */
	/* Only the bubble turns around: the body is the same shifted by the
	 * tail's width, and the text is not mirrored with it. */
	for (int y = HINT_TIP_Y + HINT_TAIL_H + 1; y < lh; y++) {
		for (int x = 0; x < lw - HINT_TAIL_W; x++) {
			assert(right[y * rw + x] == left[y * lw + x + HINT_TAIL_W]);
		}
	}
	free(left);
	free(right);
	return 0;
}
