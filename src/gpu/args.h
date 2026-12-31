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

/* GPU-040: the two pairs of usage and memory. */
static inline bool gpu_buffer_pair_ok(const GpuBufferDesc *desc) {
    return (desc->usage == GPU_BUFFER_USAGE_COPY_DESTINATION && desc->memory == GPU_MEMORY_READBACK) ||
           (desc->usage == GPU_BUFFER_USAGE_VERTEX && desc->memory == GPU_MEMORY_UPLOAD);
}

/* GPU-123, checks 3 and 4. vertex_count is not 0; end is at most stride, which
 * is at most GPU_VERTEX_MAX_STRIDE, so nothing overflows. */
static inline EngineResult gpu_draw_fits(uint32_t vertex_count, uint32_t stride, uint32_t end, uint64_t available) {
    const uint64_t last = (uint64_t)(vertex_count - 1) * stride + end;
    if (last > available) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    return last > UINT32_MAX ? ENGINE_RESULT_NOT_SUPPORTED : ENGINE_RESULT_SUCCESS;
}

#endif
