/* Argument checks every GPU backend shares. Internal to src/gpu/. */
#ifndef NAYLA_GPU_ARGS_H
#define NAYLA_GPU_ARGS_H

#include "src/gpu/api.h"

/* GPU-015: reset an out-pointer that is not NULL. */
#define GPU_RESET(out, value) \
    do { \
        if (out) { \
            *(out) = (value); \
        } \
    } while (0)

/* GPU-013 and CORE-ALLOC-070: no default substitution here. */
static inline bool gpu_allocator_is_usable(const EngineAllocator *allocator) {
    return allocator && allocator->alloc && allocator->free;
}

/* gpu_instance_create: resets *out, then checks the arguments (GPU-015, GPU-020). */
static inline bool gpu_instance_create_args_ok(GpuInstance **out, const EngineAllocator *allocator, uint32_t flags) {
    GPU_RESET(out, NULL);
    return out && gpu_allocator_is_usable(allocator) && (flags & ~GPU_INSTANCE_VALIDATION) == 0;
}

#endif
