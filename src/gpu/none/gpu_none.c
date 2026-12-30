/* The entry points with no object to work on: no SDK and no OS header. No object
 * but NULL can exist until a backend creates instances, so apart from the two
 * device-creating ones every function follows its NULL rule (GPU-014, GPU-015,
 * GPU-022, GPU-023, GPU-032). engine_gpu_none (ADR-013 Decision 3, GPU-026) is
 * this file and instance.c; engine_gpu_vulkan shares this file while its own are
 * stubs. */

#include "src/gpu/args.h"

void gpu_instance_destroy(GpuInstance *instance) {
    (void)instance;
}

bool gpu_instance_is_validation_active(const GpuInstance *instance) {
    (void)instance;
    return false;
}

uint32_t gpu_instance_get_adapter_count(const GpuInstance *instance) {
    (void)instance;
    return 0;
}

GpuAdapter *gpu_instance_get_adapter(GpuInstance *instance, uint32_t index) {
    (void)instance;
    (void)index;
    return NULL;
}

EngineResult gpu_adapter_get_info(const GpuAdapter *adapter, GpuAdapterInfo *out) {
    (void)adapter;
    GPU_RESET(out, (GpuAdapterInfo){0});
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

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

EngineResult gpu_device_can_present(const GpuDevice *device, const GpuSurface *surface, bool *out) {
    (void)device;
    (void)surface;
    GPU_RESET(out, false);
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

GpuQueue *gpu_device_get_queue(GpuDevice *device) {
    (void)device;
    return NULL;
}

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

EngineResult gpu_command_buffer_create(GpuCommandBuffer **out, GpuDevice *device, const EngineAllocator *allocator) {
    GPU_RESET(out, NULL);
    (void)device;
    (void)allocator;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

void gpu_command_buffer_destroy(GpuCommandBuffer *cmd) {
    (void)cmd;
}

EngineResult gpu_cmd_begin(GpuCommandBuffer *cmd) {
    (void)cmd;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_end(GpuCommandBuffer *cmd) {
    (void)cmd;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_transition_texture(GpuCommandBuffer *cmd, GpuTexture *texture, GpuTextureState before, GpuTextureState after) {
    (void)cmd;
    (void)texture;
    (void)before;
    (void)after;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_begin_render_pass(GpuCommandBuffer *cmd, const GpuRenderPassDesc *desc) {
    (void)cmd;
    (void)desc;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_end_render_pass(GpuCommandBuffer *cmd) {
    (void)cmd;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_copy_texture_to_buffer(GpuCommandBuffer *cmd, const GpuTextureToBufferCopy *copy) {
    (void)cmd;
    (void)copy;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_queue_submit(GpuQueue *queue, GpuCommandBuffer *cmd, uint64_t *out_value) {
    (void)queue;
    (void)cmd;
    GPU_RESET(out_value, 0);
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_queue_wait(GpuQueue *queue, uint64_t value, uint64_t timeout_ns, bool *out_reached) {
    (void)queue;
    (void)value;
    (void)timeout_ns;
    GPU_RESET(out_reached, false);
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
