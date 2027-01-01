#include "src/gpu/vulkan/swapchain_select.h"

bool gpu_vk_swapchain_format(const VkSurfaceFormatKHR *formats, uint32_t count, VkFormat *out) {
    static const VkFormat wanted[] = {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM};
    for (uint32_t w = 0; w < 2; w++) {
        for (uint32_t i = 0; i < count; i++) {
            if (formats[i].format == wanted[w] && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                *out = wanted[w];
                return true;
            }
        }
    }
    return false;
}

static uint32_t clamp(uint32_t value, uint32_t low, uint32_t high) {
    return value < low ? low : value > high ? high : value;
}

bool gpu_vk_swapchain_choose(const VkSurfaceCapabilitiesKHR *capabilities, uint32_t width, uint32_t height,
                             GpuVkSwapchainChoice *out) {
    const VkExtent2D current = capabilities->currentExtent;
    const VkExtent2D min = capabilities->minImageExtent, max = capabilities->maxImageExtent;
    /* The special value: the swapchain decides the window's size (Wayland). */
    const bool undefined = current.width == UINT32_MAX && current.height == UINT32_MAX;
    if ((current.width == UINT32_MAX) != (current.height == UINT32_MAX)) {
        return false; /* the special value is both axes or neither */
    }
    VkExtent2D extent = current;
    if (max.width == 0 || max.height == 0 || (!undefined && (current.width == 0 || current.height == 0))) {
        extent = (VkExtent2D){0, 0};
    } else if (undefined) {
        if (min.width > max.width || min.height > max.height) {
            return false;
        }
        extent = (VkExtent2D){clamp(width, min.width, max.width), clamp(height, min.height, max.height)};
        if (extent.width == 0 || extent.height == 0) {
            return false;
        }
    } else if (current.width < min.width || current.width > max.width || current.height < min.height ||
               current.height > max.height) {
        return false;
    }

    const uint32_t least = capabilities->minImageCount, most = capabilities->maxImageCount; /* 0: no limit */
    if (least > GPU_VK_MAX_SWAPCHAIN_IMAGES || (most != 0 && most < least)) {
        return false;
    }
    /* One more than the minimum, so acquiring need not wait on the driver. */
    uint32_t count = least < GPU_VK_MAX_SWAPCHAIN_IMAGES ? least + 1 : least;
    if (most != 0 && count > most) {
        count = most;
    }

    /* The lowest supported bit; OPAQUE is the lowest of all. */
    const VkCompositeAlphaFlagsKHR alphas = capabilities->supportedCompositeAlpha;
    if (alphas == 0) {
        return false;
    }

    *out = (GpuVkSwapchainChoice){.extent = extent,
                                  .image_count = count,
                                  .transform = capabilities->currentTransform,
                                  .alpha = (VkCompositeAlphaFlagBitsKHR)(alphas & (~alphas + 1u))};
    return true;
}

GpuVkMaintenance gpu_vk_swapchain_maintenance(const GpuVkMaintenanceRecord *record) {
    if (!record->surface_capabilities2 || !record->swapchain || !record->feature) {
        return GPU_VK_MAINTENANCE_NONE;
    }
    /* EXT first: drivers and validation layers older than the KHR form know it. */
    if (record->surface_ext && record->swapchain_ext) {
        return GPU_VK_MAINTENANCE_EXT;
    }
    return record->surface_khr && record->swapchain_khr ? GPU_VK_MAINTENANCE_KHR : GPU_VK_MAINTENANCE_NONE;
}
