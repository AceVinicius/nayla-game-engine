/* The Vulkan backend's surface objects (GPU-070, GPU-071, GPU-088). Internal to
 * the backend; its tests use them too. No OS type appears here: OS headers stay
 * in surface_x11.c and surface_wayland.c (ADR-010), which take and return the
 * window system's objects as void pointers. */
#ifndef NAYLA_GPU_VULKAN_SURFACE_H
#define NAYLA_GPU_VULKAN_SURFACE_H

#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"

/* Named here because the headers that define the names include OS headers. */
#define GPU_VK_XLIB_SURFACE_EXTENSION "VK_KHR_xlib_surface"
#define GPU_VK_WAYLAND_SURFACE_EXTENSION "VK_KHR_wayland_surface"

typedef enum {
    GPU_VK_SURFACE_X11,
    GPU_VK_SURFACE_WAYLAND
} GpuVkSurfaceType;

/* GPU-088: frame callbacks of one wl_surface on a private event queue. All zero
 * for another surface type. */
typedef struct {
    void *display;  /* the window's wl_display, borrowed */
    void *queue;    /* ours */
    void *wrapper;  /* of the window's wl_surface, so callbacks join `queue` */
    void *callback; /* the outstanding frame callback, or NULL */
    bool broken;    /* a wait found the connection unusable */
} GpuVkWaylandPacing;

struct GpuSurface {
    GpuSurface *self; /* mutable, for the calls that take it as const */
    GpuSurface *next; /* the instance's live surfaces */
    GpuInstance *instance;
    const EngineAllocator *allocator;
    const PlatformWindow *window; /* borrowed; only compared (GPU-070) */
    VkSurfaceKHR vk;
    GpuVkSurfaceType type;
    bool lost; /* GPU-072: sticky, logged when set */
    GpuVkWaylandPacing pacing;
    GpuSwapchain *swapchain; /* the live one, or NULL (GPU-080) */
};

/* GPU-011, GPU-016, GPU-072: a failed call that names the surface. */
EngineResult gpu_vk_surface_failure(GpuDevice *device, GpuSurface *surface, const char *what, VkResult driver);

/* Defined on Linux only. */
VkResult gpu_vk_x11_surface_create(VkInstance instance, void *display, uint64_t window_id, VkSurfaceKHR *out);
VkResult gpu_vk_wayland_surface_create(VkInstance instance, void *display, void *surface, VkSurfaceKHR *out);

/* `pacing` must stay at one address until destroy. False: no memory, and
 * nothing is left to destroy. */
bool gpu_vk_wayland_pacing_init(GpuVkWaylandPacing *pacing, void *display, void *surface);
/* Drops the outstanding callback and frees the queue. */
void gpu_vk_wayland_pacing_destroy(GpuVkWaylandPacing *pacing);
/* Requests wl_surface.frame, replacing an outstanding request. It takes effect
 * with the next commit, which only presentation makes. False: no memory. */
bool gpu_vk_wayland_pacing_request(GpuVkWaylandPacing *pacing);
/* True: a frame is due (the callback fired, or none is outstanding). False: not
 * due within `timeout_ns`, or the connection failed. A callback that is not due
 * stays outstanding. Only the private queue is dispatched. */
bool gpu_vk_wayland_pacing_wait(GpuVkWaylandPacing *pacing, uint64_t timeout_ns);
void gpu_vk_wayland_pacing_drop(GpuVkWaylandPacing *pacing);
/* Whether the display connection has failed (GPU-072). */
bool gpu_vk_wayland_pacing_broken(const GpuVkWaylandPacing *pacing);

#endif
