/* VK_KHR_xlib_surface (GPU-070). The one Vulkan backend file with Xlib headers
 * (ADR-010). It calls no Xlib function: the window is only read (PLATFORM-072). */

#include "src/gpu/vulkan/surface.h"

#include <X11/Xlib.h>

#include <vulkan/vulkan_xlib.h>

VkResult gpu_vk_x11_surface_create(VkInstance instance, void *display, uint64_t window_id, VkSurfaceKHR *out) {
    const VkXlibSurfaceCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
        .dpy = display,
        .window = (Window)window_id,
    };
    return vkCreateXlibSurfaceKHR(instance, &info, NULL, out);
}
