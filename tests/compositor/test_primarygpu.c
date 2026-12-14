#define _GNU_SOURCE
/* Which card renders (src/primarygpu.c): only when asked (render-gpu=largest)
 * the one with the largest connected screen goes first, so the cross-GPU copy
 * wlroots makes for the other card carries the smaller screens. Left alone by
 * default, which is the firmware's (boot VGA) order; equal screens put the
 * other card first, since that is the one a display was added to. */
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "primarygpu.h"

static int fails;
static const char *root;

/* One path below another; the test's names are short, but say so if not. */
static void join(char *out, size_t len, const char *dir, const char *name) {
	const int n = snprintf(out, len, "%s/%s", dir, name);
	if (n < 0 || (size_t)n >= len) {
		fprintf(stderr, "path too long: %s/%s\n", dir, name);
		exit(1);
	}
}

static void write_file(const char *path, const char *text) {
	FILE *f = fopen(path, "w");
	if (!f) {
		perror(path);
		exit(1);
	}
	fputs(text, f);
	fclose(f);
}

static void card(const char *name) {
	char dir[2 * PATH_MAX];
	join(dir, sizeof(dir), root, name);
	mkdir(dir, 0755);
}

/* The firmware's VGA device, as the kernel reports it. */
static void boot_vga(const char *card_name, const char *value) {
	char dir[2 * PATH_MAX], device[2 * PATH_MAX], path[2 * PATH_MAX];
	join(dir, sizeof(dir), root, card_name);
	join(device, sizeof(device), dir, "device");
	mkdir(device, 0755);
	join(path, sizeof(path), device, "boot_vga");
	char line[8];
	snprintf(line, sizeof(line), "%s\n", value);
	write_file(path, line);
}

static void connector(const char *card_name, const char *name, const char *status,
		const char *modes) {
	char label[2 * NAME_MAX], dir[2 * PATH_MAX], path[2 * PATH_MAX];
	snprintf(label, sizeof(label), "%s-%s", card_name, name);
	join(dir, sizeof(dir), root, label);
	mkdir(dir, 0755);
	join(path, sizeof(path), dir, "status");
	char line[64];
	snprintf(line, sizeof(line), "%s\n", status);
	write_file(path, line);
	join(path, sizeof(path), dir, "modes");
	write_file(path, modes);
}

/* A fresh fake /sys/class/drm and /dev/dri for one case. */
static void new_root(void) {
	char template[] = "/tmp/zacos9-primarygpu-XXXXXX";
	char *dir = mkdtemp(template);
	if (!dir) {
		perror("mkdtemp");
		exit(1);
	}
	static char kept[PATH_MAX];
	snprintf(kept, sizeof(kept), "%s", dir);
	root = kept;
	setenv("ZACOS9_DRM_ROOT", kept, 1);
	setenv("ZACOS9_DRM_DEVICE_DIR", "/dev/zacos9-test", 1);
	unsetenv("WLR_DRM_DEVICES");
	unsetenv("WLR_BACKENDS");
	unsetenv("WAYLAND_DISPLAY");
	unsetenv("WAYLAND_SOCKET");
	unsetenv("ZACOS9_RENDER_APPLIED");
	unsetenv("ZACOS9_RENDER_FALLBACK");
	unsetenv("ZACOS9_RENDER_GPU");
	unsetenv("ZACOS9_RENDER_PIXMAN");
	unsetenv("ZACOS9_RENDER_VULKAN");
	unsetenv("WLR_EGL_NO_MODIFIERS");
	unsetenv("WLR_RENDERER");
}

static void expect_multiple(bool want, const char *what) {
	const bool got = primary_gpu_multiple();
	printf("%s  %s\n", got == want ? "ok  " : "FAIL", what);
	fails += got != want;
}

static void expect_pixman(bool want, const char *what) {
	const bool got = render_pixman_begin();
	bool same = got == want;
	if (want) {
		const char *renderer = getenv("WLR_RENDERER");
		same = same && getenv("ZACOS9_RENDER_PIXMAN") &&
			getenv("ZACOS9_RENDER_GPU") && renderer &&
			strcmp(renderer, "pixman") == 0 &&
			!getenv("ZACOS9_RENDER_APPLIED") && !getenv("WLR_DRM_DEVICES") &&
			!getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY");
	}
	printf("%s  %s\n", same ? "ok  " : "FAIL", what);
	fails += !same;
}

static void expect_vulkan(bool want, const char *what) {
	const bool got = render_vulkan_begin();
	bool same = got == want;
	if (want) {
		const char *renderer = getenv("WLR_RENDERER");
		same = same && getenv("ZACOS9_RENDER_VULKAN") &&
			getenv("ZACOS9_RENDER_GPU") && renderer &&
			strcmp(renderer, "vulkan") == 0 &&
			!getenv("WLR_EGL_NO_MODIFIERS") &&
			!getenv("ZACOS9_RENDER_APPLIED") && !getenv("WLR_DRM_DEVICES") &&
			!getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY");
	}
	printf("%s  %s\n", same ? "ok  " : "FAIL", what);
	fails += !same;
}

static void expect_fallback(bool want, const char *what) {
	const bool got = render_fallback_begin();
	bool same = got == want;
	if (want) {
		same = same && getenv("ZACOS9_RENDER_FALLBACK") &&
			getenv("ZACOS9_RENDER_GPU") &&
			!getenv("ZACOS9_RENDER_APPLIED") && !getenv("WLR_DRM_DEVICES") &&
			!getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY");
	}
	printf("%s  %s\n", same ? "ok  " : "FAIL", what);
	fails += !same;
}

static void expect(bool largest, const char *want, const char *what) {
	char *got = primary_gpu_devices(largest);
	const bool same = (got == NULL) == (want == NULL) && (!want || strcmp(got, want) == 0);
	printf("%s  %s (%s)\n", same ? "ok  " : "FAIL", what, got ? got : "left alone");
	fails += !same;
	free(got);
}

int main(void) {
	new_root();
	card("card0");
	connector("card0", "HDMI-A-1", "connected", "1920x1080\n1280x720\n");
	card("card1");
	connector("card1", "HDMI-A-1", "connected", "3840x2160\n1920x1080\n");
	expect(true, "/dev/zacos9-test/card1:/dev/zacos9-test/card0",
		"asked for, the card with the largest screen renders");
	expect(false, NULL, "not asked for, the firmware's order is left alone");

	new_root();
	card("card0");
	connector("card0", "DP-1", "connected", "1920x1080\n");
	card("card1");
	connector("card1", "HDMI-A-1", "connected", "1920x1080\n");
	expect(true, "/dev/zacos9-test/card0:/dev/zacos9-test/card1",
		"equal screens keep the kernel's order");

	new_root();
	card("card0");
	connector("card0", "HDMI-A-3", "connected", "3840x2160\n");
	boot_vga("card0", "1");
	card("card1");
	connector("card1", "HDMI-A-1", "connected", "3840x2160\n");
	expect(true, "/dev/zacos9-test/card1:/dev/zacos9-test/card0",
		"equal screens render on the card that is not the firmware's");

	new_root();
	card("card0");
	connector("card0", "HDMI-A-1", "connected", "1920x1080\n");
	card("card1");
	connector("card1", "HDMI-A-1", "disconnected", "3840x2160\n");
	expect(true, "/dev/zacos9-test/card0:/dev/zacos9-test/card1",
		"a card with nothing plugged in does not win");

	new_root();
	card("card0");
	connector("card0", "DP-1", "connected", "1280x720\n");
	connector("card0", "HDMI-A-1", "connected", "2560x1440\n");
	card("card1");
	connector("card1", "DP-1", "connected", "1920x1080\n");
	expect(true, "/dev/zacos9-test/card0:/dev/zacos9-test/card1",
		"a card's largest of several screens counts");

	new_root();
	card("card0");
	connector("card0", "HDMI-A-1", "connected", "1920x1080\n");
	expect(true, NULL, "one card is left as it is");

	new_root();
	card("card0");
	connector("card0", "HDMI-A-1", "connected", "1920x1080\n");
	card("card1");
	connector("card1", "HDMI-A-1", "connected", "3840x2160\n");
	setenv("WLR_DRM_DEVICES", "/dev/dri/card1", 1);
	expect(true, NULL, "a choice already made is left alone");

	new_root();
	card("card0");
	connector("card0", "HDMI-A-1", "connected", "1920x1080\n");
	card("card1");
	connector("card1", "HDMI-A-1", "connected", "3840x2160\n");
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
	expect(true, NULL, "a nested session leaves the host's cards alone");

	new_root();
	setenv("ZACOS9_RENDER_APPLIED", "1", 1);
	setenv("WLR_DRM_DEVICES", "/dev/dri/card1:/dev/dri/card0", 1);
	setenv("WAYLAND_DISPLAY", "wayland-9", 1);
	setenv("DISPLAY", ":9", 1);
	expect_fallback(true, "a chosen order that left no screen asks for the firmware's");
	expect_fallback(false, "the fallback is attempted only once");

	new_root();
	setenv("WLR_DRM_DEVICES", "/dev/dri/card1", 1);
	expect_fallback(false, "a card order that wasn't ours is left alone");

	new_root();
	expect_fallback(false, "an ordinary start has no fallback");

	new_root();
	card("card0");
	expect_multiple(false, "one card is not a multi-GPU session");
	card("card1");
	expect_multiple(true, "two cards are a multi-GPU session");

	new_root();
	card("card0");
	card("card1");
	setenv("ZACOS9_RENDER_APPLIED", "1", 1);
	setenv("WLR_DRM_DEVICES", "/dev/dri/card1:/dev/dri/card0", 1);
	setenv("WLR_EGL_NO_MODIFIERS", "1", 1);
	setenv("WAYLAND_DISPLAY", "wayland-9", 1);
	setenv("DISPLAY", ":9", 1);
	expect_vulkan(true, "a failed multi-GPU frame asks for the Vulkan renderer");
	expect_vulkan(false, "the Vulkan fallback is attempted only once");

	new_root();
	card("card0");
	expect_vulkan(false, "one card never falls back to Vulkan");

	new_root();
	card("card0");
	card("card1");
	setenv("WLR_DRM_DEVICES", "/dev/dri/card1:/dev/dri/card0", 1);
	setenv("WAYLAND_DISPLAY", "wayland-9", 1);
	setenv("DISPLAY", ":9", 1);
	expect_pixman(true, "a failed multi-GPU frame can fall back to pixman last");
	expect_pixman(false, "the pixman fallback is attempted only once");

	new_root();
	card("card0");
	expect_pixman(false, "one card never falls back to pixman");

	return fails ? 1 : 0;
}
