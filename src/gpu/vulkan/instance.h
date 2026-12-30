/* The Vulkan backend's instance and adapter objects. Internal to the backend;
 * its tests read them too. */
#ifndef NAYLA_GPU_VULKAN_INSTANCE_H
#define NAYLA_GPU_VULKAN_INSTANCE_H

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"
#include "src/gpu/vulkan/messages.h"

struct GpuAdapter {
    GpuInstance *instance; /* whose queued messages a call on this adapter logs */
    VkPhysicalDevice physical_device;
    GpuAdapterInfo info; /* read once, with the snapshot (GPU-023) */
};

struct GpuInstance {
    GpuInstance *self; /* mutable, for the calls that take it as const (GPU-012) */
    const EngineAllocator *allocator;
    const EngineLogger *logger;
    VkInstance vk;
    VkDebugUtilsMessengerEXT messenger; /* VK_NULL_HANDLE: validation not active */
    PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger;
    GpuAdapter *adapters;
    uint32_t adapter_count;
    GpuVkMessages messages;
};

#endif
