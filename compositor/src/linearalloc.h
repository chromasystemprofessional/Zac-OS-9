#ifndef ZACOS9_LINEARALLOC_H
#define ZACOS9_LINEARALLOC_H

struct wlr_allocator;

/* Wrap an allocator so buffers whose format allows DRM_FORMAT_MOD_LINEAR
 * are always allocated linear. GBM otherwise chooses a driver-tiled layout
 * even when linear is first in the modifier list, and another GPU's Vulkan
 * renderer can only sample the linear layout across drivers. */
struct wlr_allocator *linear_allocator_wrap(struct wlr_allocator *inner);

#endif
