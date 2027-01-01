/* The Vulkan backend's device and queue objects. Internal to the backend; its
 * tests force the lost state through them. */
#ifndef NAYLA_GPU_VULKAN_DEVICE_H
#define NAYLA_GPU_VULKAN_DEVICE_H

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"

struct GpuQueue {
    GpuDevice *device;
    VkQueue vk;
    uint32_t family;
    VkSemaphore timeline; /* reaches each submission's value (GPU-060) */
    uint64_t last_value;  /* the latest returned; 0: none yet */
};

struct GpuDevice {
    const EngineAllocator *allocator;
    GpuInstance *instance; /* parent; its logger and queued messages (GPU-013) */
    VkDevice vk;
    VkPhysicalDevice physical_device; /* for surface queries */
    GpuQueue queue;
    GpuCapabilities capabilities;
    VkPhysicalDeviceMemoryProperties memory;
    uint32_t max_allocations, allocation_count; /* the driver's limit on live VkDeviceMemory */
    uint32_t child_count;                       /* live children (GPU-014) */
    GpuTexture *new_textures; /* awaiting their first transition (resource.h) */
    GpuSwapchain *swapchains; /* the live ones, whose acquires submissions carry */
    /* Presents carry a fence (gpu.md section 13). Tests force it off. */
    bool present_fences;
    bool lost; /* GPU-016: sticky, set only by gpu_vk_device_set_lost */
};

/* GPU-016: what a call does when it detects the loss. Logs once. Every entry
 * point that returns EngineResult checks `lost` after its argument and state
 * checks. */
void gpu_vk_device_set_lost(GpuDevice *device, VkResult reason);

/* A failed driver call after the device exists (GPU-011, GPU-016): logs it,
 * or records the loss, and gives the result. */
EngineResult gpu_vk_device_fail(GpuDevice *device, const char *what, VkResult driver);

/* GPU-012: logs the queued driver messages; every call on a device or its
 * children does. */
void gpu_vk_device_flush_messages(const GpuDevice *device);

#endif
