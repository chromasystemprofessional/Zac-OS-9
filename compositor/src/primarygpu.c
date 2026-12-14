/*
 * The card with the largest connected screen renders (primarygpu.h).
 *
 * Only when asked: the firmware's order is the one known to work on cards
 * whose renderers can't import each other's buffers, and rendering on the
 * wrong card for those means a screen that can't be shown at all.
 *
 * Two cards are only worth reordering when both are there. WLR_DRM_DEVICES,
 * WLR_BACKENDS and a nested session already say which cards to use, and the
 * Mac's graphics switch writes WLR_DRM_DEVICES on purpose, so those are left
 * alone.
 *
 * The card with the largest screen goes first, and the cross-GPU copy then
 * goes to the smaller screens. With two screens of the same size, the card
 * that is not the firmware's VGA device goes first: that is the card a
 * display was added to. Otherwise the kernel's order stays.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "primarygpu.h"

#define MAX_GPUS 8

struct gpu {
	char card[NAME_MAX + 1];
	char node[2 * PATH_MAX];
	long long area; /* pixels of its largest connected mode, 0 when none */
	bool boot_vga; /* the firmware's own VGA device */
};

static const char *env_or(const char *name, const char *fallback) {
	const char *v = getenv(name);
	return v && *v ? v : fallback;
}

/* "card0", but not a connector such as "card0-HDMI-A-1". */
static bool is_card(const char *name) {
	if (strncmp(name, "card", 4) != 0 || !name[4]) {
		return false;
	}
	for (const char *p = name + 4; *p; p++) {
		if (*p < '0' || *p > '9') {
			return false;
		}
	}
	return true;
}

/* The largest mode of a connector, 0 when nothing is plugged into it. */
static long long connector_area(const char *dir) {
	char path[2 * PATH_MAX], line[128];
	if (strlen(dir) + 8 > sizeof(path)) {
		return 0;
	}
	snprintf(path, sizeof(path), "%s/status", dir);
	FILE *f = fopen(path, "r");
	if (!f) {
		return 0;
	}
	const bool connected = fgets(line, sizeof(line), f) && strncmp(line, "connected", 9) == 0;
	fclose(f);
	if (!connected) {
		return 0;
	}
	if (strlen(dir) + 7 > sizeof(path)) {
		return 0;
	}
	snprintf(path, sizeof(path), "%s/modes", dir);
	f = fopen(path, "r");
	if (!f) {
		return 0;
	}
	long long best = 0;
	int w, h;
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "%dx%d", &w, &h) == 2 && (long long)w * h > best) {
			best = (long long)w * h;
		}
	}
	fclose(f);
	return best;
}

static long long card_area(const char *root, const char *card) {
	DIR *dir = opendir(root);
	if (!dir) {
		return 0;
	}
	long long best = 0;
	const size_t len = strlen(card);
	struct dirent *entry;
	while ((entry = readdir(dir))) {
		if (strncmp(entry->d_name, card, len) != 0 || entry->d_name[len] != '-') {
			continue;
		}
		char path[2 * PATH_MAX];
		snprintf(path, sizeof(path), "%s/%s", root, entry->d_name);
		const long long area = connector_area(path);
		if (area > best) {
			best = area;
		}
	}
	closedir(dir);
	return best;
}

/* Whether this is the firmware's own VGA device. With two screens of the
 * same size the copy goes to it instead: the other card is the one a display
 * was added to, and rendering there is what render-gpu=largest is for. */
static bool card_boot_vga(const char *root, const char *card) {
	char path[2 * PATH_MAX], line[8] = "";
	snprintf(path, sizeof(path), "%s/%s/device/boot_vga", root, card);
	FILE *f = fopen(path, "r");
	if (!f) {
		return false;
	}
	const bool vga = fgets(line, sizeof(line), f) && line[0] == '1';
	fclose(f);
	return vga;
}

/* Larger screen first; of equal screens the firmware's VGA card last; else
 * the kernel's own order. */
static bool comes_first(const struct gpu *a, const struct gpu *b) {
	if (a->area != b->area) {
		return a->area > b->area;
	}
	if (a->boot_vga != b->boot_vga) {
		return !a->boot_vga;
	}
	return strcmp(a->card, b->card) < 0;
}

/* The discrete (non-boot-VGA) card first, then the firmware's; the kernel's
 * order of cards that are the same kind. */
static bool comes_first_discrete(const struct gpu *a, const struct gpu *b) {
	if (a->boot_vga != b->boot_vga) {
		return !a->boot_vga;
	}
	return strcmp(a->card, b->card) < 0;
}

char *primary_gpu_devices_impl(bool largest, bool discrete) {
	if (!largest && !discrete) {
		return NULL;
	}
	if (getenv("WLR_DRM_DEVICES") || getenv("WLR_BACKENDS") ||
			getenv("WAYLAND_DISPLAY") || getenv("WAYLAND_SOCKET")) {
		return NULL;
	}
	const char *root = env_or("ZACOS9_DRM_ROOT", "/sys/class/drm");
	const char *nodes = env_or("ZACOS9_DRM_DEVICE_DIR", "/dev/dri");
	DIR *dir = opendir(root);
	if (!dir) {
		return NULL;
	}
	struct gpu gpus[MAX_GPUS];
	int n = 0;
	struct dirent *entry;
	while (n < MAX_GPUS && (entry = readdir(dir))) {
		if (!is_card(entry->d_name)) {
			continue;
		}
		snprintf(gpus[n].card, sizeof(gpus[n].card), "%s", entry->d_name);
		snprintf(gpus[n].node, sizeof(gpus[n].node), "%s/%s", nodes, entry->d_name);
		gpus[n].area = card_area(root, entry->d_name);
		gpus[n].boot_vga = card_boot_vga(root, entry->d_name);
		n++;
	}
	closedir(dir);
	if (n < 2) {
		return NULL;
	}
	/* Rendering on a card with no screen attached gives a session with no
	 * outputs at all, so a discrete card is only worth using when one of
	 * its screens is actually plugged in. */
	if (discrete) {
		bool hasScreen = false;
		for (int i = 0; i < n; i++) {
			if (!gpus[i].boot_vga && gpus[i].area > 0) {
				hasScreen = true;
				break;
			}
		}
		if (!hasScreen) {
			return NULL;
		}
	}

	for (int i = 1; i < n; i++) {
		struct gpu g = gpus[i];
		int j = i - 1;
		while (j >= 0 && (discrete ? comes_first_discrete(&g, &gpus[j]) : comes_first(&g, &gpus[j]))) {
			gpus[j + 1] = gpus[j];
			j--;
		}
		gpus[j + 1] = g;
	}

	size_t size = 1;
	for (int i = 0; i < n; i++) {
		size += strlen(gpus[i].node) + 1;
	}
	char *list = calloc(1, size);
	if (!list) {
		return NULL;
	}
	for (int i = 0; i < n; i++) {
		if (i) {
			strcat(list, ":");
		}
		strcat(list, gpus[i].node);
	}
	return list;
}


char *primary_gpu_devices(bool largest) {
	return primary_gpu_devices_impl(largest, false);
}

char *primary_gpu_devices_discrete(void) {
	return primary_gpu_devices_impl(false, true);
}

static int primary_gpu_count(void) {
	const char *root = env_or("ZACOS9_DRM_ROOT", "/sys/class/drm");
	DIR *dir = opendir(root);
	if (!dir) {
		return 0;
	}
	int count = 0;
	struct dirent *entry;
	while ((entry = readdir(dir))) {
		if (is_card(entry->d_name)) {
			count++;
		}
	}
	closedir(dir);
	return count;
}

bool primary_gpu_multiple(void) {
	return primary_gpu_count() > 1;
}

static void clear_display_env(void) {
	/* The next start must open the DRM cards, not this session's own socket
	 * or an X display it inherited. */
	unsetenv("WAYLAND_DISPLAY");
	unsetenv("WAYLAND_SOCKET");
	unsetenv("DISPLAY");
}

/* A chosen card order that leaves every screen without a swapchain used to
 * leave a session with no outputs at all. Before restarting, drop our choice
 * and the linear-buffer request so the next start uses the firmware's order;
 * the marker keeps a second all-off failure from looping. */
bool render_fallback_begin(void) {
	if (!getenv("ZACOS9_RENDER_APPLIED") || getenv("ZACOS9_RENDER_FALLBACK")) {
		return false;
	}
	if (setenv("ZACOS9_RENDER_FALLBACK", "1", 1) != 0) {
		return false;
	}
	setenv("ZACOS9_RENDER_GPU", "firmware", 1);
	unsetenv("ZACOS9_RENDER_APPLIED");
	unsetenv("WLR_DRM_DEVICES");
	clear_display_env();
	return true;
}

/* GLES2/EGL cannot import one driver's DMA-BUF into the other's renderer
 * here (Intel and NVIDIA both reject it), and pixman cannot create a
 * secondary DRM backend. The Vulkan renderers can sample the other card's
 * linear DMA-BUF, so retry the session with Vulkan and the firmware's order.
 * main.c also asks the primary allocator for linear buffers on this path. */
bool render_vulkan_begin(void) {
	if (getenv("ZACOS9_RENDER_VULKAN") || !primary_gpu_multiple()) {
		return false;
	}
	if (setenv("ZACOS9_RENDER_VULKAN", "1", 1) != 0) {
		return false;
	}
	setenv("WLR_RENDERER", "vulkan", 1);
	setenv("ZACOS9_RENDER_GPU", "firmware", 1);
	unsetenv("WLR_EGL_NO_MODIFIERS");
	unsetenv("ZACOS9_RENDER_PIXMAN");
	unsetenv("ZACOS9_RENDER_APPLIED");
	unsetenv("WLR_DRM_DEVICES");
	clear_display_env();
	return true;
}

/* Last resort when Vulkan also fails: the pixman renderer uses CPU memory
 * and DRM dumb buffers. On wlroots' multi-GPU DRM backend it cannot create
 * the secondary card, but the primary card's screens still come up. */
bool render_pixman_begin(void) {
	if (getenv("ZACOS9_RENDER_PIXMAN") || !primary_gpu_multiple()) {
		return false;
	}
	if (setenv("ZACOS9_RENDER_PIXMAN", "1", 1) != 0) {
		return false;
	}
	setenv("WLR_RENDERER", "pixman", 1);
	setenv("ZACOS9_RENDER_GPU", "firmware", 1);
	unsetenv("ZACOS9_RENDER_APPLIED");
	unsetenv("WLR_DRM_DEVICES");
	clear_display_env();
	return true;
}
