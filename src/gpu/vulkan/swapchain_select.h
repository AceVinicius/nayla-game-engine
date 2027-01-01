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

/* Present fences (gpu.md section 13). Their KHR and EXT forms share every
 * structure and value; older headers do not name the KHR ones. */
#define GPU_VK_SURFACE_MAINTENANCE_KHR "VK_KHR_surface_maintenance1"
#define GPU_VK_SURFACE_MAINTENANCE_EXT "VK_EXT_surface_maintenance1"
#define GPU_VK_SWAPCHAIN_MAINTENANCE_KHR "VK_KHR_swapchain_maintenance1"
#define GPU_VK_SWAPCHAIN_MAINTENANCE_EXT "VK_EXT_swapchain_maintenance1"

/* What the driver offers of what present fences need. */
typedef struct {
    bool surface_capabilities2, surface_khr, surface_ext; /* of the instance */
    bool swapchain, swapchain_khr, swapchain_ext, feature; /* of the device */
} GpuVkMaintenanceRecord;

typedef enum {
    GPU_VK_MAINTENANCE_NONE, /* no present fences: every other combination */
    GPU_VK_MAINTENANCE_KHR,
    GPU_VK_MAINTENANCE_EXT,
} GpuVkMaintenance;

/* Which form of swapchain maintenance to enable on the device. */
GpuVkMaintenance gpu_vk_swapchain_maintenance(const GpuVkMaintenanceRecord *record);

#endif
