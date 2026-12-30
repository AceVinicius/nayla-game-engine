/* Instance and adapter entry points of engine_gpu_none (ADR-013 Decision 3,
 * GPU-026). No instance can exist, so the rest follow their NULL rules
 * (GPU-022, GPU-023). */

#include "src/gpu/args.h"

EngineResult gpu_instance_create(GpuInstance **out, const EngineAllocator *allocator, const EngineLogger *logger, uint32_t flags) {
    if (!gpu_instance_create_args_ok(out, allocator, flags)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    (void)logger; /* ENGINE_LOG_WARN compiles away at high ENGINE_LOG_COMPILE_MIN_LEVEL */
    ENGINE_LOG_WARN(logger, "Gpu", "no GPU: the none backend is selected (GPU-021, GPU-026)");
    return ENGINE_RESULT_NOT_SUPPORTED;
}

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
