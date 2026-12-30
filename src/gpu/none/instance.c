/* gpu_instance_create of engine_gpu_none (ADR-013 Decision 3, GPU-026). */

#include "src/gpu/args.h"

EngineResult gpu_instance_create(GpuInstance **out, const EngineAllocator *allocator, const EngineLogger *logger, uint32_t flags) {
    if (!gpu_instance_create_args_ok(out, allocator, flags)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    (void)logger; /* ENGINE_LOG_WARN compiles away at high ENGINE_LOG_COMPILE_MIN_LEVEL */
    ENGINE_LOG_WARN(logger, "Gpu", "no GPU: the none backend is selected (GPU-021, GPU-026)");
    return ENGINE_RESULT_NOT_SUPPORTED;
}
