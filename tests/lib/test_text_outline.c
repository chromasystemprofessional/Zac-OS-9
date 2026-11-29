/*
 * ui-text=outline (lib/text.c): off by default, the bitmap letters and the
 * 1x picture enlarged at whole scales, as ZacOS 9 has always drawn; on,
 * every letter from the outline face, redrawn at the screen's own pixels
 * at 2x and 3x as well. ZACOS9_UI_TEXT stands in for desktop.conf here.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "text.h"

static int fails;

static void check(bool ok, const char *what) {
	printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

static int ink_width(const struct plat_text *t) {
	return t && t->ink_l >= 0 ? t->ink_r - t->ink_l + 1 : 0;
}

int main(void) {
	/* No setting: the bitmap letters, as before. */
	unsetenv("ZACOS9_UI_TEXT");
	check(!pl_text_hires(), "bitmap letters by default");
	check(pl_redraw_quarters(8) == 0 && pl_redraw_quarters(12) == 0,
		"2x and 3x enlarge the 1x picture by default");
	check(pl_redraw_quarters(6) == 6, "1.5x is redrawn at the screen's pixels either way");
	check(pl_redraw_quarters(4) == 0, "1x is drawn as it is");
	struct plat_text *bitmap = text_render("File", 10000);
	check(ink_width(bitmap) == 21, "the bitmap File is the HIG's 21 px");

	setenv("ZACOS9_UI_TEXT", "bitmap", 1);
	check(!pl_text_hires(), "ui-text=bitmap is the default too");

	/* ui-text=outline. */
	setenv("ZACOS9_UI_TEXT", "outline", 1);
	check(pl_text_hires(), "ui-text=outline turns outline text on");
	check(pl_redraw_quarters(8) == 8 && pl_redraw_quarters(12) == 12,
		"2x and 3x are redrawn at the screen's pixels");
	check(pl_redraw_quarters(4) == 0, "1x is still drawn as it is");
	struct plat_text *outline = text_render("File", 10000);
	check(ink_width(outline) > 0, "outline text has ink");
	struct plat_text *twice = text_render_scaled(outline, 8);
	check(twice != NULL, "outline text can be drawn again at 2x");
	if (twice) {
		const int w1 = ink_width(outline), w2 = ink_width(twice);
		check(w2 >= 2 * w1 - 3 && w2 <= 2 * w1 + 3, "at 2x it is about twice as wide");
		text_destroy(twice);
	}
	struct plat_text *kana = text_render("ファイル", 10000);
	check(ink_width(kana) > 0, "kana are drawn");

	text_destroy(kana);
	text_destroy(outline);
	text_destroy(bitmap);
	return fails ? 1 : 0;
}
