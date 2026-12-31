/* The Vulkan backend's shader and pipeline objects. Internal to the backend. */
#ifndef NAYLA_GPU_VULKAN_PIPELINE_H
#define NAYLA_GPU_VULKAN_PIPELINE_H

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"

struct GpuShader {
    const EngineAllocator *allocator;
    GpuDevice *device;
    VkShaderModule vk;
    int32_t stage; /* GpuShaderStage */
    char entry[];  /* the module's one entry point */
};

struct GpuPipeline {
    const EngineAllocator *allocator;
    GpuDevice *device;
    VkPipeline vk;
    int32_t color_format; /* GpuFormat */
    uint32_t stride;
    uint32_t end; /* the largest offset + format size of the layout */
};

#endif
