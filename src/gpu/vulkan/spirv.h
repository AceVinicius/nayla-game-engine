/* The Vulkan backend's own checks of a shader binary (GPU-102): the driver is
 * not asked to reject a bad one. Internal to the backend. */
#ifndef NAYLA_GPU_VULKAN_SPIRV_H
#define NAYLA_GPU_VULKAN_SPIRV_H

#include "src/gpu/api.h"

typedef struct {
    size_t name;         /* byte offset in the code of the entry point's name */
    size_t name_size;    /* with the terminator */
} GpuVkEntryPoint;

/* Walks the whole module once. `code` needs no alignment; `stage` is VERTEX or
 * FRAGMENT. SUCCESS fills *out; INVALID_ARGUMENT: malformed or the wrong entry
 * point; NOT_SUPPORTED: it needs what part 2 does not offer. */
EngineResult gpu_vk_spirv_check(const uint8_t *code, size_t size, int32_t stage, GpuVkEntryPoint *out);

#endif
