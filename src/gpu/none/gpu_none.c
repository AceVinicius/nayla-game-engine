/* The surface and swapchain entry points, and gpu_device_can_present: no SDK
 * and no OS header. Without a device or a surface every function follows its
 * NULL rule (GPU-014, GPU-015). engine_gpu_none (ADR-013 Decision 3, GPU-026)
 * has this file; engine_gpu_vulkan shares it while these are stubs. */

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

EngineResult gpu_swapchain_create(GpuSwapchain **out, GpuDevice *device, const EngineAllocator *allocator, GpuSurface *surface) {
    GPU_RESET(out, NULL);
    (void)device;
    (void)allocator;
    (void)surface;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

void gpu_swapchain_destroy(GpuSwapchain *swapchain) {
    (void)swapchain;
}

EngineResult gpu_swapchain_configure(GpuSwapchain *swapchain, uint32_t width, uint32_t height) {
    (void)swapchain;
    (void)width;
    (void)height;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_swapchain_get_info(const GpuSwapchain *swapchain, GpuSwapchainInfo *out) {
    (void)swapchain;
    GPU_RESET(out, (GpuSwapchainInfo){0});
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_swapchain_acquire(GpuSwapchain *swapchain, GpuTexture **out, GpuSwapchainStatus *out_status) {
    (void)swapchain;
    GPU_RESET(out, NULL);
    GPU_RESET(out_status, GPU_SWAPCHAIN_STATUS_NONE);
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_swapchain_present(GpuSwapchain *swapchain, GpuSwapchainStatus *out_status) {
    (void)swapchain;
    GPU_RESET(out_status, GPU_SWAPCHAIN_STATUS_NONE);
    return ENGINE_RESULT_INVALID_ARGUMENT;
}
