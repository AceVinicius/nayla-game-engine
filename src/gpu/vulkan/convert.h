/* Driver-reported data to engine values. Internal to the Vulkan backend. Every
 * count, string and limit read here is untrusted. */
#ifndef NAYLA_GPU_VULKAN_CONVERT_H
#define NAYLA_GPU_VULKAN_CONVERT_H

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"

/* Limits on driver-reported counts, so a hostile one cannot exhaust memory. */
#define GPU_VK_MAX_ADAPTERS   256u
#define GPU_VK_MAX_PROPERTIES 4096u   /* layers or extensions */
/* How often a list that keeps changing (VK_INCOMPLETE) is read again. */
#define GPU_VK_MAX_ATTEMPTS   8u

const char *gpu_vk_result_name(VkResult result);

/* The result of a failed driver call after the instance exists: OUT_OF_MEMORY
 * or NOT_SUPPORTED (GPU-011). */
EngineResult gpu_vk_driver_result(VkResult result);

/* Whether the driver's list names the extension. */
bool gpu_vk_has_extension(const VkExtensionProperties *extensions, uint32_t count, const char *name);

/* The result of a failed (or successful) vkCreateInstance (GPU-021). */
EngineResult gpu_vk_create_result(VkResult result);

/* The result of any other failed driver call during gpu_instance_create:
 * OUT_OF_MEMORY or INVALID_STATE (GPU-021). */
EngineResult gpu_vk_failure_result(VkResult result);

/* The shape of the Vulkan two-call enumerations; items is NULL for the count. */
typedef VkResult (*GpuVkQuery)(const void *context, uint32_t *count, void *items);

/* Reads a whole driver list into an array the caller releases with engine_free.
 * *out_items is NULL when *out_count is 0 and on failure. *out_driver is the
 * driver's failure, or VK_SUCCESS when the driver was not the cause.
 * OUT_OF_MEMORY: the allocator or the driver ran out. INVALID_STATE: a driver
 * failure, a count above max_count, or a list that never stopped changing. */
EngineResult gpu_vk_list(const EngineAllocator *allocator, GpuVkQuery query, const void *context,
                         size_t item_size, uint32_t max_count, void **out_items, uint32_t *out_count,
                         VkResult *out_driver);

/* The physical devices (GPU-023). VK_ERROR_INITIALIZATION_FAILED means that
 * enumeration found none (GPU-021): SUCCESS with a count of 0. */
EngineResult gpu_vk_list_physical_devices(const EngineAllocator *allocator, PFN_vkEnumeratePhysicalDevices enumerate,
                                          VkInstance instance, VkPhysicalDevice **out_devices, uint32_t *out_count,
                                          VkResult *out_driver);

/* GPU-024. */
void gpu_vk_adapter_info(const VkPhysicalDeviceProperties *properties,
                         const VkPhysicalDeviceMemoryProperties *memory, GpuAdapterInfo *out);

#endif
