/* The surface entry points of engine_gpu_none (GPU-026): no SDK and no OS
 * header, and no surface can exist. */

#include "src/gpu/args.h"

EngineResult gpu_device_can_present(const GpuDevice *device, const GpuSurface *surface, bool *out) {
    (void)device;
    (void)surface;
    GPU_RESET(out, false);
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_surface_create(GpuSurface **out, GpuInstance *instance, const EngineAllocator *allocator, const PlatformWindow *window) {
    GPU_RESET(out, NULL);
    (void)instance;
    (void)allocator;
    (void)window;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

void gpu_surface_destroy(GpuSurface *surface) {
    (void)surface;
}
