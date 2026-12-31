/* The Vulkan backend's command buffer object. Internal to the backend. */
#ifndef NAYLA_GPU_VULKAN_COMMAND_H
#define NAYLA_GPU_VULKAN_COMMAND_H

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"

/* The states of GPU-050; "recording" is split by the render pass. */
typedef enum {
    GPU_VK_COMMANDS_INITIAL,
    GPU_VK_COMMANDS_RECORDING,
    GPU_VK_COMMANDS_IN_PASS,
    GPU_VK_COMMANDS_ENDED,
    GPU_VK_COMMANDS_SUBMITTED,
} GpuVkCommandState;

/* One pool each. `prologue` carries the first layout transitions of new
 * textures and is submitted ahead of `vk`, so submitting allocates nothing. */
/* What the current pass has bound (GPU-121 .. GPU-123). Copied, so no pointer
 * to a bound object is kept. */
typedef struct {
    int32_t format;           /* of the pass's target */
    uint32_t stride, end;     /* of the pipeline; stride 0: none */
    uint64_t available;       /* bytes of the vertex buffer from its offset; 0: none */
} GpuVkBindings;

struct GpuCommandBuffer {
    const EngineAllocator *allocator;
    GpuDevice *device;
    VkCommandPool pool;
    VkCommandBuffer vk, prologue;
    uint64_t value; /* of the submission; meaningful when SUBMITTED */
    GpuVkCommandState state;
    GpuVkBindings bound;
};

/* Waits for the submission of `value`. False: it may still be pending, and what
 * it uses must not be destroyed. */
bool gpu_vk_queue_finish(GpuDevice *device, uint64_t value);

#endif
