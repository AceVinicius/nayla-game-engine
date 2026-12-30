/* Device and queue entry points of engine_gpu_none (ADR-013 Decision 3). No
 * device can exist, so apart from gpu_device_create every function follows its
 * NULL rule (GPU-014, GPU-015, GPU-026, GPU-032). */

#include "src/gpu/args.h"

EngineResult gpu_device_create(GpuDevice **out, GpuAdapter *adapter, const EngineAllocator *allocator) {
    GPU_RESET(out, NULL);
    if (!out || !adapter || !gpu_allocator_is_usable(allocator)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    return ENGINE_RESULT_NOT_SUPPORTED;
}

void gpu_device_destroy(GpuDevice *device) {
    (void)device;
}

EngineResult gpu_device_get_capabilities(const GpuDevice *device, GpuCapabilities *out) {
    (void)device;
    GPU_RESET(out, (GpuCapabilities){0});
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

GpuQueue *gpu_device_get_queue(GpuDevice *device) {
    (void)device;
    return NULL;
}

EngineResult gpu_queue_wait(GpuQueue *queue, uint64_t value, uint64_t timeout_ns, bool *out_reached) {
    (void)queue;
    (void)value;
    (void)timeout_ns;
    GPU_RESET(out_reached, false);
    return ENGINE_RESULT_INVALID_ARGUMENT;
}
