#ifndef ZACOS9_PRIMARYGPU_H
#define ZACOS9_PRIMARYGPU_H

#include <stdbool.h>

/*
 * Which GPU renders. wlroots renders on the boot VGA device, whatever it is;
 * with a display on the motherboard's HDMI port the firmware makes the
 * integrated GPU the boot VGA device, so the discrete card's screens are fed
 * by a copy of every frame across GPUs (and lose their hardware cursor).
 *
 * primary_gpu_devices(largest) with largest false leaves that order alone and
 * returns NULL. With it true, the KMS devices are returned largest connected
 * screen first, as the colon-separated list WLR_DRM_DEVICES takes, so the
 * copy goes to the smaller screens; NULL when that is better left alone (one
 * card, or one already chosen). The copy only works between cards whose
 * renderers can import the other's buffers, which is why main.c asks for
 * linear buffers with it (see docs/hardware.md).
 */
char *primary_gpu_devices(bool largest);
char *primary_gpu_devices_discrete(void);

/* True after a chosen order failed and the environment now asks the next
 * zacos9-wm start to use the firmware's order instead. It also drops the
 * session's WAYLAND_DISPLAY/DISPLAY so the next start opens the DRM cards.
 * False when no choice was ours to undo, or when this already happened. */
bool render_fallback_begin(void);

/* True with more than one /dev/dri card (the sysfs ZACOS9_DRM_ROOT is for
 * tests). */
bool primary_gpu_multiple(void);

/* True after a multi-GPU screen failed and the environment now asks the next
 * zacos9-wm start to use the Vulkan renderer. Its drivers can sample the
 * other card's linear DMA-BUF where EGL's can't. False on one GPU or when
 * already tried. */
bool render_vulkan_begin(void);

/* Last resort: the pixman software renderer (primary card's screens only on
 * wlroots' multi-GPU DRM backend). False on one GPU or when already tried. */
bool render_pixman_begin(void);

#endif
