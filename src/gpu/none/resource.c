/* Buffers and textures of engine_gpu_none: without a device there are none, so
 * each function follows its NULL rule (GPU-014, GPU-015, GPU-026). */

#include "src/gpu/args.h"

EngineResult gpu_buffer_create(GpuBuffer **out, GpuDevice *device, const EngineAllocator *allocator, const GpuBufferDesc *desc) {
    GPU_RESET(out, NULL);
    (void)device;
    (void)allocator;
    (void)desc;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

void gpu_buffer_destroy(GpuBuffer *buffer) {
    (void)buffer;
}

EngineResult gpu_buffer_map(GpuBuffer *buffer, uint64_t offset, uint64_t size, uint8_t **out) {
    (void)buffer;
    (void)offset;
    (void)size;
    GPU_RESET(out, NULL);
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

void gpu_buffer_unmap(GpuBuffer *buffer) {
    (void)buffer;
}

EngineResult gpu_texture_create(GpuTexture **out, GpuDevice *device, const EngineAllocator *allocator, const GpuTextureDesc *desc) {
    GPU_RESET(out, NULL);
    (void)device;
    (void)allocator;
    (void)desc;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

void gpu_texture_destroy(GpuTexture *texture) {
    (void)texture;
}
