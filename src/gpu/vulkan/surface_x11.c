/* VK_KHR_xlib_surface (GPU-070). The one Vulkan backend file with Xlib headers
 * (ADR-010). It calls no Xlib function: the window is only read (PLATFORM-072). */

#include "src/gpu/vulkan/surface.h"
#include "src/platform/native.h"

#include <X11/Xlib.h>

#include <vulkan/vulkan_xlib.h>

static VkResult create(VkInstance instance, void *display, void *window, uint64_t window_id, VkSurfaceKHR *out) {
    (void)window;
    const VkXlibSurfaceCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
        .dpy = display,
        .window = (Window)window_id,
    };
    return vkCreateXlibSurfaceKHR(instance, &info, NULL, out);
}

const GpuVkSurfaceSystem gpu_vk_surface_x11 = {
    .type = GPU_VK_SURFACE_X11,
    .window_type = PLATFORM_NATIVE_WINDOW_X11,
    .extension = VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
    .name = "X11",
    .create = create,
};
