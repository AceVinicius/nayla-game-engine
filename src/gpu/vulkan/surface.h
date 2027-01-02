/* The Vulkan backend's surface objects (GPU-070, GPU-071, GPU-088). Internal to
 * the backend; its tests use them too. No OS type appears here: OS headers stay
 * in the surface_<type> files (ADR-010), which take the window system's objects
 * as void pointers. */
#ifndef NAYLA_GPU_VULKAN_SURFACE_H
#define NAYLA_GPU_VULKAN_SURFACE_H

#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"

typedef enum {
    GPU_VK_SURFACE_X11,
    GPU_VK_SURFACE_WAYLAND,
    GPU_VK_SURFACE_WIN32,
    GPU_VK_SURFACE_COCOA,
    GPU_VK_SURFACE_TYPE_COUNT
} GpuVkSurfaceType;

typedef struct GpuVkSurfaceSystem GpuVkSurfaceSystem;

/* GPU-088: frame callbacks of one wl_surface on a private event queue. All zero
 * for another surface type. */
typedef struct {
    void *display;  /* the window's wl_display, borrowed */
    void *queue;    /* ours */
    void *wrapper;  /* of the window's wl_surface, so callbacks join `queue` */
    void *callback; /* the outstanding frame callback, or NULL */
    bool broken;    /* a wait found the connection unusable */
} GpuVkWaylandPacing;

/* GPU-073: the hosting NSView, borrowed, and our reference to its CAMetalLayer.
 * All zero for another surface type. */
typedef struct {
    void *view;
    void *layer;
} GpuVkCocoaLayer;

/* GPU-070: all that shared code knows of one window system. Its surface_<type>
 * file defines one as gpu_vk_surface_<type>, and CMakeLists.txt names the types
 * that are built. */
struct GpuVkSurfaceSystem {
    GpuVkSurfaceType type;
    int32_t window_type;   /* the PlatformNativeWindowType it serves */
    const char *extension; /* the instance extension it needs */
    const char *name;      /* as logged */
    /* Takes the record's fields; each system reads the ones it has. */
    VkResult (*create)(VkInstance instance, void *display, void *window, uint64_t window_id, VkSurfaceKHR *out);
    /* What the surface holds beside `vk`; both NULL if nothing. attach false:
     * no memory, and nothing is left to detach. */
    bool (*attach)(GpuSurface *surface, void *display, void *window);
    /* Called in every configure before the surface's size is read (GPU-073);
     * NULL if nothing. */
    void (*rescale)(const GpuSurface *surface);
    void (*detach)(GpuSurface *surface);
};

struct GpuSurface {
    GpuSurface *self; /* mutable, for the calls that take it as const */
    GpuSurface *next; /* the instance's live surfaces */
    GpuInstance *instance;
    const EngineAllocator *allocator;
    const PlatformWindow *window; /* borrowed; only compared (GPU-070) */
    VkSurfaceKHR vk;
    GpuVkSurfaceType type;
    const GpuVkSurfaceSystem *system; /* of `type` */
    bool lost; /* GPU-072: sticky, logged when set */
    GpuVkWaylandPacing pacing;
    GpuVkCocoaLayer cocoa;
    GpuSwapchain *swapchain; /* the live one, or NULL (GPU-080) */
};

/* GPU-011, GPU-016, GPU-072: a failed call that names the surface. */
EngineResult gpu_vk_surface_failure(GpuDevice *device, GpuSurface *surface, const char *what, VkResult driver);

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
