#define _GNU_SOURCE
/* linearalloc: buffers that allow LINEAR are allocated linear, others keep
 * their modifiers. */
#include <drm_fourcc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/types/wlr_buffer.h>

#include "linearalloc.h"

static int fails;

struct fake_alloc {
	struct wlr_allocator base;
	uint64_t modifier;
	size_t modifiers;
	int destroyed;
};

struct fake_buffer {
	struct wlr_buffer base;
};

static void fake_buffer_destroy(struct wlr_buffer *buffer) {
	struct fake_buffer *fake = wl_container_of(buffer, fake, base);
	free(fake);
}

static bool fake_buffer_get_dmabuf(struct wlr_buffer *buffer,
		struct wlr_dmabuf_attributes *attrs) {
	(void)buffer;
	memset(attrs, 0, sizeof(*attrs));
	return true;
}

static const struct wlr_buffer_impl fake_buffer_impl = {
	.destroy = fake_buffer_destroy,
	.get_dmabuf = fake_buffer_get_dmabuf,
};

static struct wlr_buffer *fake_create_buffer(struct wlr_allocator *alloc,
		int width, int height, const struct wlr_drm_format *format) {
	struct fake_alloc *fake = wl_container_of(alloc, fake, base);
	fake->modifiers = format->len;
	fake->modifier = format->len ? format->modifiers[0] : 0;
	struct fake_buffer *buffer = calloc(1, sizeof(*buffer));
	if (!buffer) {
		return NULL;
	}
	wlr_buffer_init(&buffer->base, &fake_buffer_impl, width, height);
	return &buffer->base;
}

static void fake_destroy(struct wlr_allocator *alloc) {
	struct fake_alloc *fake = wl_container_of(alloc, fake, base);
	fake->destroyed = 1;
}

static const struct wlr_allocator_interface fake_impl = {
	.create_buffer = fake_create_buffer,
	.destroy = fake_destroy,
};

static void check(bool ok, const char *what) {
	printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

int main(void) {
	struct fake_alloc inner = {0};
	wlr_allocator_init(&inner.base, &fake_impl, WLR_BUFFER_CAP_DMABUF);
	struct wlr_allocator *wrapped = linear_allocator_wrap(&inner.base);
	check(wrapped != NULL && wrapped != &inner.base,
		"the linear wrapper covers the inner allocator");

	uint64_t both[] = { DRM_FORMAT_MOD_LINEAR, DRM_FORMAT_MOD_INVALID };
	struct wlr_drm_format allows_linear = {
		.format = DRM_FORMAT_XRGB8888,
		.len = 2,
		.modifiers = both,
	};
	struct wlr_buffer *buffer = wlr_allocator_create_buffer(wrapped, 64, 64,
		&allows_linear);
	check(buffer != NULL && inner.modifiers == 1 &&
		inner.modifier == DRM_FORMAT_MOD_LINEAR,
		"a format that allows LINEAR gets a linear buffer");
	wlr_buffer_drop(buffer);

	uint64_t tiled[] = { DRM_FORMAT_MOD_INVALID };
	struct wlr_drm_format no_linear = {
		.format = DRM_FORMAT_XRGB8888,
		.len = 1,
		.modifiers = tiled,
	};
	buffer = wlr_allocator_create_buffer(wrapped, 64, 64, &no_linear);
	check(buffer != NULL && inner.modifiers == 1 &&
		inner.modifier == DRM_FORMAT_MOD_INVALID,
		"a format without LINEAR keeps the original modifiers");
	wlr_buffer_drop(buffer);

	wlr_allocator_destroy(wrapped);
	check(inner.destroyed, "destroying the wrapper destroys the inner allocator");
	return fails ? 1 : 0;
}
