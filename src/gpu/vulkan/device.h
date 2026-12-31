/* The Vulkan backend's device and queue objects. Internal to the backend; its
 * tests force the lost state through them. */
#ifndef NAYLA_GPU_VULKAN_DEVICE_H
#define NAYLA_GPU_VULKAN_DEVICE_H

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"

struct GpuQueue {
    GpuDevice *device;
    VkQueue vk;
};

struct GpuDevice {
    const EngineAllocator *allocator;
    GpuInstance *instance; /* parent; its logger and queued messages (GPU-013) */
    VkDevice vk;
    VkPhysicalDevice physical_device; /* and the family of `queue`, for surface queries */
    uint32_t queue_family;
    GpuQueue queue;
    GpuCapabilities capabilities;
    bool lost; /* GPU-016: sticky, set only by gpu_vk_device_set_lost */
};

/* GPU-016: what a call does when it detects the loss. Logs once. Every entry
 * point that returns EngineResult checks `lost` after its argument and state
 * checks. */
void gpu_vk_device_set_lost(GpuDevice *device, VkResult reason);

#endif
