/* The Vulkan backend's buffer and texture objects. Internal to the backend. */
#ifndef NAYLA_GPU_VULKAN_RESOURCE_H
#define NAYLA_GPU_VULKAN_RESOURCE_H

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"

/* Each resource owns one device-memory allocation; there is no sub-allocator. */
struct GpuBuffer {
    const EngineAllocator *allocator;
    GpuDevice *device;
    VkBuffer vk;
    VkDeviceMemory memory;
    uint64_t size;   /* the caller's */
    uint32_t usage;  /* GPU_BUFFER_USAGE_*, one of them */
    bool coherent;   /* false: flushed at unmap, invalidated at map (GPU-062) */
    bool mapped;     /* GPU-041: one mapping at a time */
};

/* `format` is one of the two of GpuFormat that exist. */
static inline VkFormat gpu_vk_format(int32_t format) {
    return format == GPU_FORMAT_RGBA8_UNORM ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
}

struct GpuTexture {
    const EngineAllocator *allocator;
    GpuDevice *device;
    VkImage vk;
    VkDeviceMemory memory;
    VkImageView view; /* what a render pass clears */
    GpuTextureDesc desc;
    GpuTexture *next_new; /* in the device's new_textures until a submission */
    uint64_t first_use;   /* value of that submission; 0: none yet */
    bool swapchain_image; /* embedded in a swapchain, which owns everything (GPU-084) */
};

#endif
