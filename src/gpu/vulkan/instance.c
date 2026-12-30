/* gpu_instance_create of engine_gpu_vulkan: a stub until #107. */

#include <vulkan/vulkan.h>

#include "src/gpu/args.h"

EngineResult gpu_instance_create(GpuInstance **out, const EngineAllocator *allocator, const EngineLogger *logger, uint32_t flags) {
    if (!gpu_instance_create_args_ok(out, allocator, flags)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    /* Proves the loader link (ADR-013 Decision 1); creates nothing. */
    (void)vkGetInstanceProcAddr(NULL, "vkCreateInstance");
    (void)logger; /* ENGINE_LOG_WARN compiles away at high ENGINE_LOG_COMPILE_MIN_LEVEL */
    ENGINE_LOG_WARN(logger, "Gpu", "no GPU: the vulkan backend creates no instance yet (#107)");
    return ENGINE_RESULT_NOT_SUPPORTED;
}
#include <X11/Xlib.h>
