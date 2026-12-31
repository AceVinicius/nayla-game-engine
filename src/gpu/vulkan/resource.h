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
    bool coherent;   /* false: flushed at unmap, invalidated at map (GPU-062) */
    bool mapped;     /* GPU-041: one mapping at a time */
};

struct GpuTexture {
    const EngineAllocator *allocator;
    GpuDevice *device;
    VkImage vk;
    VkDeviceMemory memory;
    VkImageView view; /* what a render pass clears */
    GpuTextureDesc desc;
    GpuTexture *next_new; /* in the device's new_textures until a submission */
    uint64_t first_use;   /* value of that submission; 0: none yet */
};

#endif
