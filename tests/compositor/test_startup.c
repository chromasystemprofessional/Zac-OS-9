#include <assert.h>
#include <cairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#include <wlr/backend/headless.h>
#include <wlr/render/allocator.h>
#include <wlr/render/pixman.h>

#include "draw.h"
#include "patterns.h"
#include "pixbuf.h"
#include "server.h"
#include "settings.h"
#include "startup.h"
#include "welcome.h"
#include "widgets.h"

static void dispatch_for(struct wl_event_loop *loop, int ms) {
	struct timespec start, now;
	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		wl_event_loop_dispatch(loop, 5);
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while ((now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000 < ms);
}

/* The top-left pixel of a desktop pattern, for checking the startup
 * background. */
static uint32_t pattern_pixel(int index) {
	uint32_t pixel = 0;
	struct pl_canvas c = { .px = &pixel, .stride = 1, .width = 1, .height = 1 };
	pl_pattern_fill(&c, index, 0, 0, 0, 0);
	return pixel;
}

/* A solid PNG, standing in for a custom pattern tile or a wallpaper. */
static void write_solid_png(const char *path, int r, int g, int b) {
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4);
	assert(cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS);
	cairo_t *cr = cairo_create(surface);
	cairo_set_source_rgb(cr, r / 255.0, g / 255.0, b / 255.0);
	cairo_paint(cr);
	cairo_destroy(cr);
	assert(cairo_surface_write_to_png(surface, path) == CAIRO_STATUS_SUCCESS);
	cairo_surface_destroy(surface);
}

static void add_output(struct plat_server *server, struct plat_output *output,
		int width, int height, int x, int y, int scale) {
	output->server = server;
	output->wlr_output = wlr_headless_add_output(server->backend, width, height);
	assert(output->wlr_output);
	assert(wlr_output_init_render(output->wlr_output, server->allocator, server->renderer));
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	wlr_output_state_set_scale(&state, scale);
	assert(wlr_output_commit_state(output->wlr_output, &state));
	wlr_output_state_finish(&state);
	wl_list_insert(&server->outputs, &output->link);
	assert(wlr_output_layout_add(server->output_layout, output->wlr_output, x, y));
}

static struct plat_pixbuf *buffer(struct plat_output *output, int width, int height, int x, int y) {
	assert(output->startup_buffer);
	struct wlr_scene_buffer *scene = output->startup_buffer;
	assert(scene->node.x == x && scene->node.y == y);
	assert(!scene->node.enabled);
	struct plat_pixbuf *pixels = wl_container_of(scene->buffer, pixels, base);
	assert(pixels->width == width && pixels->height == height);
	return pixels;
}

/* Happy Zac, 32 px times the display's scale, in the middle of white. */
static void centered_logo(struct plat_pixbuf *pixels, int scale) {
	assert(pl_welcome_scale(pixels->width, pixels->height) == scale);
	const int size = 32 * scale;
	const int x0 = (pixels->width - size) / 2, y0 = (pixels->height - size) / 2;
	int painted = 0;
	for (int y = 0; y < pixels->height; y++) {
		for (int x = 0; x < pixels->width; x++) {
			if (pixels->data[y * pixels->width + x] != C_WHITE) {
				assert(x >= x0 && x < x0 + size && y >= y0 && y < y0 + size);
				painted++;
			}
		}
	}
	assert(painted > size * size / 4);
}

/* The Mac OS 9-style startup panel: 272 x 241 times the scale, where it sits
 * on the 512 x 342 stage centred on this screen; a black line round grey,
 * a white box inset in it, and the dog on white in colour. */
static void centered_startup(struct plat_pixbuf *pixels, int scale) {
	const int w = pixels->width, h = pixels->height, s = scale;
	assert(pl_welcome_scale(w, h) == s);
	const int x = (w - 512 * s) / 2 + PL_STARTUP_BOX_X * s;
	const int y = (h - 342 * s) / 2 + PL_STARTUP_BOX_Y * s;
	const int x1 = x + PL_STARTUP_BOX_W * s - 1, y1 = y + PL_STARTUP_BOX_H * s - 1;
	assert(pixels->data[y * w + x] == C_BLACK);
	assert(pixels->data[y * w + x1] == C_BLACK);
	assert(pixels->data[y1 * w + x] == C_BLACK);
	assert(pixels->data[(y + s) * w + x + 5 * s] == GRAY(0xC));
	const int wx = x + PL_STARTUP_WHITE_X * s, wy = y + PL_STARTUP_WHITE_Y * s;
	const int wx1 = wx + PL_STARTUP_WHITE_W * s - 1, wy1 = wy + PL_STARTUP_WHITE_H * s - 1;
	assert(pixels->data[wy * w + wx] == C_BLACK);
	assert(pixels->data[wy * w + wx1] == C_BLACK);
	assert(pixels->data[(wy + s) * w + wx + s] == C_WHITE);
	assert(pixels->data[(wy1 - s) * w + wx1 - s] == C_WHITE);
	/* The dog is in, in colour, at the top of the white box. */
	int colour = 0;
	for (int py = wy + PL_STARTUP_DOG_Y * s;
			py < wy + (PL_STARTUP_DOG_Y + PL_STARTUP_DOG) * s; py++) {
		for (int px = wx + (PL_STARTUP_WHITE_W - PL_STARTUP_DOG) / 2 * s;
				px < wx + (PL_STARTUP_WHITE_W + PL_STARTUP_DOG) / 2 * s; px++) {
			const uint32_t v = pixels->data[py * w + px];
			const int r = (v >> 16) & 0xFF, g = (v >> 8) & 0xFF, b = v & 0xFF;
			colour += abs(r - g) > 40 || abs(g - b) > 40;
		}
	}
	assert(colour > 20 * s * s);
	/* And the bar's pale inside is there to fill. */
	assert(pixels->data[(y + (PL_STARTUP_BAR_Y + 1) * s) * w +
		x + (PL_STARTUP_BAR_X + PL_STARTUP_BAR_W - 2) * s] == PL_ACCENT_DEFAULT.light);
	/* The startup screen wears the desktop pattern chosen in Appearance
	 * (issue 313), not the default one. */
	const int chosen = pl_pattern_find("ocean-ripple");
	assert(chosen > 0);
	assert(pixels->data[0] == pattern_pixel(chosen));
	assert(pattern_pixel(chosen) != pattern_pixel(0));
}

int main(void) {
	/* Give the test its own settings: the startup panel uses the pattern
	 * chosen in Appearance (issue 313), and the developer's own would make
	 * this vary. */
	char config[] = "/tmp/zacos9-startup-config-XXXXXX";
	assert(mkdtemp(config));
	char configDir[256], configFile[300];
	snprintf(configDir, sizeof(configDir), "%s/zacos9", config);
	assert(mkdir(configDir, 0700) == 0);
	snprintf(configFile, sizeof(configFile), "%s/desktop.conf", configDir);
	FILE *configOut = fopen(configFile, "w");
	assert(configOut);
	fputs("[General]\npattern=ocean-ripple\n", configOut);
	assert(fclose(configOut) == 0);
	setenv("XDG_CONFIG_HOME", config, 1);

	/* The compositor reads the Appearance panel's resolved background from
	 * the cache; keep the developer's own out of the test. */
	char cache[] = "/tmp/zacos9-startup-cache-XXXXXX";
	assert(mkdtemp(cache));
	char cacheDir[256], patternPath[300], wallpaperPath[300];
	snprintf(cacheDir, sizeof(cacheDir), "%s/zacos9", cache);
	assert(mkdir(cacheDir, 0700) == 0);
	snprintf(patternPath, sizeof(patternPath), "%s/startup-pattern.png", cacheDir);
	snprintf(wallpaperPath, sizeof(wallpaperPath), "%s/startup-wallpaper.png", cacheDir);
	setenv("XDG_CACHE_HOME", cache, 1);

	struct plat_server server = {0};
	server.display = wl_display_create();
	assert(server.display);
	struct wl_event_loop *loop = wl_display_get_event_loop(server.display);
	server.backend = wlr_headless_backend_create(loop);
	server.renderer = wlr_pixman_renderer_create();
	assert(server.backend && server.renderer);
	server.allocator = wlr_allocator_autocreate(server.backend, server.renderer);
	assert(server.allocator);
	server.scene = wlr_scene_create();
	server.overlay_layer = wlr_scene_tree_create(&server.scene->tree);
	server.output_layout = wlr_output_layout_create(server.display);
	assert(server.scene && server.overlay_layer && server.output_layout);
	wl_list_init(&server.outputs);
	assert(wlr_backend_start(server.backend));
	struct plat_output a = {0}, b = {0}, c = {0};
	add_output(&server, &a, 1280, 800, 0, 0, 1);
	add_output(&server, &b, 1920, 1080, -1920, 120, 1);
	startup_begin(&server);
	dispatch_for(loop, 30);
	assert(startup_active());
	centered_logo(buffer(&a, 1280, 800, 0, 0), 2);
	centered_logo(buffer(&b, 1920, 1080, -1920, 120), 3);
	puts("ok: each unequal, offset display has its own centered logo");

	/* Mirrored layouts overlap, but only the buffer for the committing output may be visible. */
	wlr_output_layout_add(server.output_layout, b.wlr_output, 0, 0);
	dispatch_for(loop, 50);
	centered_logo(buffer(&b, 1920, 1080, 0, 0), 3);
	startup_output_frame(&a, true);
	assert(a.startup_buffer->node.enabled && !b.startup_buffer->node.enabled);
	startup_output_frame(&a, false);
	startup_output_frame(&b, true);
	assert(!a.startup_buffer->node.enabled && b.startup_buffer->node.enabled);
	startup_output_frame(&b, false);
	puts("ok: unequal mirrored displays do not show each other's artwork");

	add_output(&server, &c, 1600, 1200, 1280, -100, 2);
	dispatch_for(loop, 50);
	centered_logo(buffer(&c, 800, 600, 1280, -100), 1);
	startup_output_destroy(&b);
	wl_list_remove(&b.link);
	wlr_output_destroy(b.wlr_output);
	assert(!b.startup_buffer);
	dispatch_for(loop, 500);
	centered_startup(buffer(&a, 1280, 800, 0, 0), 2);
	centered_startup(buffer(&c, 800, 600, 1280, -100), 1);
	puts("ok: hot-plug, hot-unplug and HiDPI keep each startup panel centered");

	struct wlr_output_state resized;
	wlr_output_state_init(&resized);
	wlr_output_state_set_custom_mode(&resized, 2048, 1536, 60000);
	assert(wlr_output_commit_state(c.wlr_output, &resized));
	wlr_output_state_finish(&resized);
	dispatch_for(loop, 50);
	centered_startup(buffer(&c, 1024, 768, 1280, -100), 2);
	wlr_scene_node_destroy(&a.startup_buffer->node);
	assert(!a.startup_buffer);
	dispatch_for(loop, 50);
	centered_startup(buffer(&a, 1280, 800, 0, 0), 2);
	puts("ok: mode changes and scene-node destruction refresh buffers safely");

	startup_surface_mapped("zacos9-menubar");
	startup_surface_mapped("zacos9-desktop");
	dispatch_for(loop, 2100);
	assert(!startup_active() && !a.startup_buffer && !c.startup_buffer);
	puts("ok: startup completes and removes every output's overlay");

	/* A custom pattern is a PNG in the cache, not a lib/patterns.c tile. */
	write_solid_png(patternPath, 255, 0, 0);
	startup_begin(&server);
	dispatch_for(loop, 600);
	struct plat_pixbuf *custom = buffer(&a, 1280, 800, 0, 0);
	assert(custom->data[0] == 0xFFFF0000u);
	startup_surface_mapped("zacos9-menubar");
	startup_surface_mapped("zacos9-desktop");
	dispatch_for(loop, 2100);
	assert(!startup_active());
	unlink(patternPath);
	puts("ok: a custom pattern reaches the startup screen");

	/* A wallpaper is the other cache image, placed by wallpaper-mode. */
	write_solid_png(wallpaperPath, 0, 255, 0);
	assert(pl_setting_set("background", "wallpaper"));
	assert(pl_setting_set("wallpaper-mode", "fill"));
	startup_begin(&server);
	dispatch_for(loop, 600);
	struct plat_pixbuf *wall = buffer(&a, 1280, 800, 0, 0);
	assert(wall->data[0] == 0xFF00FF00u);
	startup_surface_mapped("zacos9-menubar");
	startup_surface_mapped("zacos9-desktop");
	dispatch_for(loop, 2100);
	assert(!startup_active());
	unlink(wallpaperPath);
	assert(pl_setting_set("background", "pattern"));
	assert(pl_setting_set("wallpaper-mode", NULL));
	puts("ok: a wallpaper reaches the startup screen");

	/* Taking over from the boot splash: the startup panel at once, and the
	 * boot's own parade, live. */
	char dir[] = "/tmp/zacos9-startup-XXXXXX", handoff[64], parade[64];
	assert(mkdtemp(dir));
	snprintf(handoff, sizeof(handoff), "%s/handoff", dir);
	snprintf(parade, sizeof(parade), "%s/parade", dir);
	struct timespec boot;
	clock_gettime(CLOCK_BOOTTIME, &boot);
	FILE *f = fopen(handoff, "w");
	fprintf(f, "%.2f\n", boot.tv_sec + boot.tv_nsec / 1e9 - 1);
	fclose(f);
	f = fopen(parade, "w");
	fputs("intel-graphics\nbuilt-in-sound\n", f);
	fclose(f);
	setenv("ZACOS9_HANDOFF_FILE", handoff, 1);
	setenv("ZACOS9_PARADE_FILE", parade, 1);
	setenv("ZACOS9_PROC_MODULES", "/nonexistent", 1);
	startup_begin(&server);
	dispatch_for(loop, 30);
	struct plat_pixbuf *p = buffer(&a, 1280, 800, 0, 0);
	centered_startup(p, 2);
	puts("ok: after the splash, the startup panel is up at once, without Happy Zac first");

	/* Icon slots at 2x: 0 and 1 drawn, 2 not yet; then the next to load
	 * appears. */
	uint32_t slot2[64 * 64];
	const int sx = 32 + 2 * 80, sy = 800 - 64 - 24;
	for (int y = 0; y < 64; y++) {
		for (int x = 0; x < 64; x++) {
			slot2[y * 64 + x] = p->data[(sy + y) * 1280 + sx + x];
		}
	}
	f = fopen(parade, "a");
	fputs("bluetooth\n", f);
	fclose(f);
	dispatch_for(loop, 60);
	p = buffer(&a, 1280, 800, 0, 0);
	int changed = 0;
	for (int y = 0; y < 64; y++) {
		for (int x = 0; x < 64; x++) {
			changed += slot2[y * 64 + x] != p->data[(sy + y) * 1280 + sx + x];
		}
	}
	assert(changed > 50);
	puts("ok: extensions join the parade as the boot records them");

	startup_surface_mapped("zacos9-menubar");
	startup_surface_mapped("zacos9-desktop");
	dispatch_for(loop, 1300);
	assert(!startup_active());
	unlink(handoff);
	unlink(parade);
	rmdir(dir);
	puts("ok: after the splash, startup ends soon after the shell is up");
	unlink(configFile);
	rmdir(configDir);
	rmdir(config);
	unlink(patternPath);
	unlink(wallpaperPath);
	rmdir(cacheDir);
	rmdir(cache);
	wlr_scene_node_destroy(&server.scene->tree.node);
	wlr_output_layout_destroy(server.output_layout);
	wlr_backend_destroy(server.backend);
	wlr_allocator_destroy(server.allocator);
	wlr_renderer_destroy(server.renderer);
	wl_display_destroy(server.display);
	return 0;
}
