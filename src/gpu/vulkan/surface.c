/* Surfaces (GPU-070 .. GPU-072): what does not depend on the window system. The
 * only backend file that reads the native window record, so only a program that
 * uses surfaces needs platform_window_get_native (PLATFORM-093). */

#include <string.h>

#include "src/gpu/args.h"
#include "src/gpu/vulkan/convert.h"
#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/instance.h"
#include "src/gpu/vulkan/surface.h"
#include "src/platform/native.h"

/* Fixed arrays: can_present allocates nothing (GPU-013). */
#define MAX_FORMATS 256
#define MAX_PRESENT_MODES 32

/* GPU-070: every field the PLATFORM-070 table fills for the type is set. Another
 * type passes: it is refused as unsupported instead. An XID is 32 bits wide, so a
 * larger one is no X11 window. */
static bool record_is_complete(const PlatformNativeWindow *native) {
    switch (native->type) {
    case PLATFORM_NATIVE_WINDOW_WIN32:
    case PLATFORM_NATIVE_WINDOW_WAYLAND:
        return native->display && native->window;
    case PLATFORM_NATIVE_WINDOW_COCOA:
        return native->window != NULL;
    case PLATFORM_NATIVE_WINDOW_X11:
        return native->display && native->window_id != 0 && native->window_id <= UINT32_MAX;
    default:
        return true;
    }
}

/* Whether this backend and driver can make a surface of the record's type. */
static bool type_is_usable(const GpuInstance *instance, int32_t type) {
#ifdef NAYLA_GPU_VK_LINUX_SURFACES
    return (type == PLATFORM_NATIVE_WINDOW_X11 && instance->xlib_surface) ||
           (type == PLATFORM_NATIVE_WINDOW_WAYLAND && instance->wayland_surface);
#else
    (void)instance;
    (void)type;
    return false;
#endif
}

/* Fills `surface->vk` and, on Wayland, its pacing. */
static EngineResult create_native(GpuSurface *surface, const PlatformNativeWindow *native) {
#ifdef NAYLA_GPU_VK_LINUX_SURFACES
    const GpuInstance *instance = surface->instance;
    const bool wayland = native->type == PLATFORM_NATIVE_WINDOW_WAYLAND;
    surface->type = wayland ? GPU_VK_SURFACE_WAYLAND : GPU_VK_SURFACE_X11;
    const VkResult driver =
        wayland ? gpu_vk_wayland_surface_create(instance->vk, native->display, native->window, &surface->vk)
                : gpu_vk_x11_surface_create(instance->vk, native->display, native->window_id, &surface->vk);
    if (driver != VK_SUCCESS) {
        ENGINE_LOG_ERROR(instance->logger, "Gpu", "surface creation failed: %s (%d)", gpu_vk_result_name(driver),
                         (int)driver);
        return gpu_vk_driver_result(driver);
    }
    if (wayland && !gpu_vk_wayland_pacing_init(&surface->pacing, native->display, native->window)) {
        vkDestroySurfaceKHR(instance->vk, surface->vk, NULL);
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    return ENGINE_RESULT_SUCCESS;
#else
    (void)surface;
    (void)native;
    return ENGINE_RESULT_NOT_SUPPORTED;
#endif
}

EngineResult gpu_surface_create(GpuSurface **out, GpuInstance *instance, const EngineAllocator *allocator,
                                const PlatformWindow *window) {
    GPU_RESET(out, NULL);
    if (instance) {
        gpu_vk_messages_flush(&instance->messages, instance->logger);
    }
    if (!out || !instance || !window || !gpu_allocator_is_usable(allocator)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    PlatformNativeWindow native = {0};
    EngineResult result = platform_window_get_native(window, &native);
    if (result != ENGINE_RESULT_SUCCESS) {
        return result;
    }
    if (!record_is_complete(&native)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    for (const GpuSurface *live = instance->surfaces; live; live = live->next) {
        if (live->window == window) {
            return ENGINE_RESULT_INVALID_STATE;
        }
    }
    if (!type_is_usable(instance, native.type)) {
        ENGINE_LOG_WARN(instance->logger, "Gpu", "no surface for native window type %d: the backend or driver lacks it",
                        (int)native.type);
        return ENGINE_RESULT_NOT_SUPPORTED;
    }

    GpuSurface *surface = engine_alloc(allocator, sizeof *surface, ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
    if (!surface) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    memset(surface, 0, sizeof *surface);
    surface->self = surface;
    surface->instance = instance;
    surface->allocator = allocator;
    surface->window = window;
    result = create_native(surface, &native);
    gpu_vk_messages_flush(&instance->messages, instance->logger);
    if (result != ENGINE_RESULT_SUCCESS) {
        engine_free(allocator, surface);
        return result;
    }
    surface->next = instance->surfaces;
    instance->surfaces = surface;
    ENGINE_LOG_INFO(instance->logger, "Gpu", "surface created: %s",
                    surface->type == GPU_VK_SURFACE_WAYLAND ? "WAYLAND" : "X11");
    *out = surface;
    return ENGINE_RESULT_SUCCESS;
}

void gpu_surface_destroy(GpuSurface *surface) {
    if (!surface) {
        return;
    }
    GpuInstance *instance = surface->instance;
    GpuSurface **link = &instance->surfaces;
    while (*link && *link != surface) {
        link = &(*link)->next;
    }
    if (*link) {
        *link = surface->next;
    }
#ifdef NAYLA_GPU_VK_LINUX_SURFACES
    if (surface->type == GPU_VK_SURFACE_WAYLAND) {
        gpu_vk_wayland_pacing_destroy(&surface->pacing);
    }
#endif
    vkDestroySurfaceKHR(instance->vk, surface->vk, NULL);
    gpu_vk_messages_flush(&instance->messages, instance->logger);
    engine_free(surface->allocator, surface);
}

/* GPU-010, GPU-011, GPU-072: a failed surface query. */
static EngineResult query_failure(GpuDevice *device, GpuSurface *surface, const char *what, VkResult driver) {
    const GpuInstance *instance = surface->instance;
    if (driver == VK_ERROR_DEVICE_LOST) {
        gpu_vk_device_set_lost(device, driver);
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    if (driver == VK_ERROR_SURFACE_LOST_KHR) {
        if (!surface->lost_logged) {
            surface->lost_logged = true;
            ENGINE_LOG_ERROR(instance->logger, "Gpu", "the surface is lost: %s", gpu_vk_result_name(driver));
        }
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    ENGINE_LOG_ERROR(instance->logger, "Gpu", "%s failed: %s (%d)", what, gpu_vk_result_name(driver), (int)driver);
    return gpu_vk_driver_result(driver);
}

/* GPU-071: the queue family presents, a GPU-045 format is offered and, on
 * Wayland, MAILBOX is (GPU-088). */
static EngineResult query_present(GpuDevice *device, GpuSurface *surface, bool *out) {
    VkBool32 supported = VK_FALSE;
    VkResult driver =
        vkGetPhysicalDeviceSurfaceSupportKHR(device->physical_device, device->queue_family, surface->vk, &supported);
    if (driver != VK_SUCCESS) {
        return query_failure(device, surface, "vkGetPhysicalDeviceSurfaceSupportKHR", driver);
    }
    if (!supported) {
        return ENGINE_RESULT_SUCCESS;
    }

    VkSurfaceFormatKHR formats[MAX_FORMATS];
    uint32_t count = MAX_FORMATS;
    driver = vkGetPhysicalDeviceSurfaceFormatsKHR(device->physical_device, surface->vk, &count, formats);
    if (driver != VK_SUCCESS && driver != VK_INCOMPLETE) {
        return query_failure(device, surface, "vkGetPhysicalDeviceSurfaceFormatsKHR", driver);
    }
    bool format = false;
    for (uint32_t i = 0; i < count && i < MAX_FORMATS; i++) {
        format |= (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM || formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) &&
                  formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    }
    if (!format) {
        return ENGINE_RESULT_SUCCESS;
    }

    bool mode = surface->type != GPU_VK_SURFACE_WAYLAND;
    if (!mode) {
        VkPresentModeKHR modes[MAX_PRESENT_MODES];
        count = MAX_PRESENT_MODES;
        driver = vkGetPhysicalDeviceSurfacePresentModesKHR(device->physical_device, surface->vk, &count, modes);
        if (driver != VK_SUCCESS && driver != VK_INCOMPLETE) {
            return query_failure(device, surface, "vkGetPhysicalDeviceSurfacePresentModesKHR", driver);
        }
        for (uint32_t i = 0; i < count && i < MAX_PRESENT_MODES; i++) {
            mode |= modes[i] == VK_PRESENT_MODE_MAILBOX_KHR;
        }
    }
    *out = mode;
    return ENGINE_RESULT_SUCCESS;
}

EngineResult gpu_device_can_present(const GpuDevice *device, const GpuSurface *surface, bool *out) {
    GPU_RESET(out, false);
    if (surface) {
        gpu_vk_messages_flush(&surface->instance->messages, surface->instance->logger);
    }
    if (device) {
        gpu_vk_messages_flush(&device->instance->messages, device->instance->logger);
    }
    if (!device || !surface || !out || surface->instance != device->instance) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (device->lost) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    if ((device->capabilities.flags & GPU_CAPABILITY_PRESENT) == 0) {
        return ENGINE_RESULT_SUCCESS;
    }
    /* The API takes both as const; a query changes only their loss flags. */
    const EngineResult result = query_present(device->queue.device, surface->self, out);
    gpu_vk_messages_flush(&device->instance->messages, device->instance->logger);
    return result;
}
