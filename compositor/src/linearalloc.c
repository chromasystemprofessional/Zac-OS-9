#include <drm_fourcc.h>
#include <stdlib.h>
#include <wayland-util.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/types/wlr_buffer.h>

#include "linearalloc.h"

struct linear_allocator {
	struct wlr_allocator base;
	struct wlr_allocator *inner;
};

static const struct wlr_allocator_interface linear_impl;

static struct wlr_buffer *linear_create_buffer(struct wlr_allocator *alloc,
		int width, int height, const struct wlr_drm_format *format) {
	struct linear_allocator *linear = wl_container_of(alloc, linear, base);
	bool allows_linear = false;
	for (size_t i = 0; i < format->len; i++) {
		if (format->modifiers[i] == DRM_FORMAT_MOD_LINEAR) {
			allows_linear = true;
			break;
		}
	}
	if (allows_linear) {
		uint64_t modifier = DRM_FORMAT_MOD_LINEAR;
		struct wlr_drm_format chosen = *format;
		chosen.len = 1;
		chosen.modifiers = &modifier;
		return wlr_allocator_create_buffer(linear->inner, width, height, &chosen);
	}
	return wlr_allocator_create_buffer(linear->inner, width, height, format);
}

static void linear_destroy(struct wlr_allocator *alloc) {
	struct linear_allocator *linear = wl_container_of(alloc, linear, base);
	wlr_allocator_destroy(linear->inner);
	free(linear);
}

static const struct wlr_allocator_interface linear_impl = {
	.create_buffer = linear_create_buffer,
	.destroy = linear_destroy,
};

struct wlr_allocator *linear_allocator_wrap(struct wlr_allocator *inner) {
	if (!inner) {
		return NULL;
	}
	struct linear_allocator *linear = calloc(1, sizeof(*linear));
	if (!linear) {
		return NULL;
	}
	linear->inner = inner;
	wlr_allocator_init(&linear->base, &linear_impl, inner->buffer_caps);
	return &linear->base;
}
