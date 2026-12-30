/* Which adapter can be a device, and what it can then do (GPU-030, GPU-031).
 * Pure functions of driver-reported data, which is untrusted. Internal to the
 * Vulkan backend. */
#ifndef NAYLA_GPU_VULKAN_SELECT_H
#define NAYLA_GPU_VULKAN_SELECT_H

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"

/* More families than any driver has; those beyond it are not looked at. */
#define GPU_VK_MAX_QUEUE_FAMILIES 64u

/* Below Vulkan 1.3 only api_version is read from the driver; the rest is 0. */
typedef struct {
    uint32_t api_version;
    bool dynamic_rendering, synchronization2, timeline_semaphore;
    const VkQueueFamilyProperties *families;
    uint32_t family_count;
    uint64_t max_buffer_size;
    uint32_t max_image_dimension_2d;
} GpuVkAdapterRecord;

/* SUCCESS: *out_family is the first graphics queue family. NOT_SUPPORTED: the
 * adapter is below the minimum and *out_missing says what it lacks. */
EngineResult gpu_vk_select(const GpuVkAdapterRecord *record, uint32_t *out_family, const char **out_missing);

/* Only for a record that gpu_vk_select accepted. `present`: the swapchain
 * extension is enabled. */
GpuCapabilities gpu_vk_capabilities(const GpuVkAdapterRecord *record, bool present);

#endif
