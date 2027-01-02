/* VK_KHR_win32_surface (GPU-070). The one Vulkan backend file with Windows
 * headers (ADR-010). It calls no Windows function: the window is only read
 * (PLATFORM-072). */

#include "src/gpu/vulkan/surface.h"
#include "src/platform/native.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <vulkan/vulkan_win32.h> /* needs windows.h */

static VkResult create(VkInstance instance, void *display, void *window, uint64_t window_id, VkSurfaceKHR *out) {
    (void)window_id;
    const VkWin32SurfaceCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
        .hinstance = display,
        .hwnd = window,
    };
    return vkCreateWin32SurfaceKHR(instance, &info, NULL, out);
}

const GpuVkSurfaceSystem gpu_vk_surface_win32 = {
    .type = GPU_VK_SURFACE_WIN32,
    .window_type = PLATFORM_NATIVE_WINDOW_WIN32,
    .extension = VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
    .name = "WIN32",
    .create = create,
};
