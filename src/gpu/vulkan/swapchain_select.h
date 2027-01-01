/* What the Vulkan swapchain chooses from the driver's surface records (GPU-080,
 * GPU-081). Pure: no driver is called. */
#ifndef NAYLA_GPU_VULKAN_SWAPCHAIN_SELECT_H
#define NAYLA_GPU_VULKAN_SWAPCHAIN_SELECT_H

#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan.h>

/* Bounds the fixed arrays, so a driver's count cannot exhaust memory. */
#define GPU_VK_MAX_SWAPCHAIN_IMAGES 16u

typedef struct {
    VkExtent2D extent; /* 0x0: the surface has no area, make no swapchain */
    uint32_t image_count;
    VkSurfaceTransformFlagBitsKHR transform;
    VkCompositeAlphaFlagBitsKHR alpha;
} GpuVkSwapchainChoice;

/* The GPU-045 format to present with, BGRA8 before RGBA8, both with the sRGB
 * non-linear colour space. False: none is offered. */
bool gpu_vk_swapchain_format(const VkSurfaceFormatKHR *formats, uint32_t count, VkFormat *out);

/* GPU-081: `width` and `height` are nonzero. False: the record contradicts
 * itself or needs more images than the backend holds. */
bool gpu_vk_swapchain_choose(const VkSurfaceCapabilitiesKHR *capabilities, uint32_t width, uint32_t height,
                             GpuVkSwapchainChoice *out);

#endif
