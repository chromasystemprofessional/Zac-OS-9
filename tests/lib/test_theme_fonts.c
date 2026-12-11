/*
 * A theme's rasterized faces are what it draws with; its old Mac OS 9
 * bitmap strikes are only a fallback for bundles that have no rasterized
 * face. A strike must not shadow a broken rasterized file, because a
 * low-quality strike (issue 349) is worse than ZacOS's own font.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "text.h"

static void write_file(const char *path, const char *text) {
	FILE *f = fopen(path, "w");
	assert(f);
	assert(fputs(text, f) >= 0);
	fclose(f);
}

/* Every glyph 20 columns wide, so the legacy strike is easy to tell from
 * the built-in views font (whose "A" advances 6). */
static void write_legacy_views(const char *path) {
	FILE *f = fopen(path, "w");
	assert(f);
	fputs("font Legacy\nheight 16\nbaseline 12\n\n", f);
	for (const char *g = "A"; *g; g++) {
		fprintf(f, "char %c 20 -8\n", *g);
		for (int r = 0; r < 9; r++) {
			fputs("####################\n", f);
		}
		fputs("\n", f);
	}
	fclose(f);
}

int main(void) {
	char cfg[] = "/tmp/zacthemefontsXXXXXX";
	assert(mkdtemp(cfg) != NULL);
	char path[512], parent[512];
	snprintf(parent, sizeof(parent), "%s/zacos9", cfg);
	assert(mkdir(parent, 0755) == 0);
	snprintf(parent, sizeof(parent), "%s/zacos9/themes", cfg);
	assert(mkdir(parent, 0755) == 0);
	snprintf(parent, sizeof(parent), "%s/zacos9/themes/Test", cfg);
	assert(mkdir(parent, 0755) == 0);
	snprintf(path, sizeof(path), "%s/zacos9/themes/Test/fonts", cfg);
	assert(mkdir(path, 0755) == 0);

	snprintf(path, sizeof(path), "%s/zacos9/themes/Test/theme.conf", cfg);
	write_file(path, "name=Test\n");
	/* The legacy strike is valid; the rasterized face is broken. */
	snprintf(path, sizeof(path), "%s/zacos9/themes/Test/fonts/views.pfont", cfg);
	write_legacy_views(path);
	snprintf(path, sizeof(path), "%s/zacos9/themes/Test/fonts/theme-views-11.pfont", cfg);
	write_file(path, "not a font\n");
	snprintf(path, sizeof(path), "%s/zacos9/desktop.conf", cfg);
	write_file(path, "theme-bundle=Test\n");

	const char *old_cfg = getenv("XDG_CONFIG_HOME");
	const char *old_home = getenv("HOME");
	char *save_cfg = old_cfg ? strdup(old_cfg) : NULL;
	char *save_home = old_home ? strdup(old_home) : NULL;
	setenv("XDG_CONFIG_HOME", cfg, 1);
	setenv("HOME", cfg, 1);

	struct plat_text *text = text_render_font("A", 10000, PL_FONT_VIEWS);
	const bool built_in = text && text->advance == 6;
	printf("%s  a legacy strike does not shadow a broken rasterized face (adv %d)\n",
		built_in ? "ok  " : "FAIL", text ? text->advance : -1);
	text_destroy(text);

	if (save_cfg) {
		setenv("XDG_CONFIG_HOME", save_cfg, 1);
	} else {
		unsetenv("XDG_CONFIG_HOME");
	}
	if (save_home) {
		setenv("HOME", save_home, 1);
	} else {
		unsetenv("HOME");
	}
	free(save_cfg);
	free(save_home);

	snprintf(path, sizeof(path), "%s/zacos9/themes/Test/fonts/theme-views-11.pfont", cfg);
	unlink(path);
	snprintf(path, sizeof(path), "%s/zacos9/themes/Test/fonts/views.pfont", cfg);
	unlink(path);
	snprintf(path, sizeof(path), "%s/zacos9/themes/Test/fonts", cfg);
	rmdir(path);
	snprintf(path, sizeof(path), "%s/zacos9/themes/Test/theme.conf", cfg);
	unlink(path);
	snprintf(path, sizeof(path), "%s/zacos9/themes/Test", cfg);
	rmdir(path);
	snprintf(path, sizeof(path), "%s/zacos9/themes", cfg);
	rmdir(path);
	snprintf(path, sizeof(path), "%s/zacos9/desktop.conf", cfg);
	unlink(path);
	snprintf(path, sizeof(path), "%s/zacos9", cfg);
	rmdir(path);
	rmdir(cfg);
	return built_in ? 0 : 1;
}
