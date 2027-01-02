/* contract/gpu_surface on macOS: the type's name. The layer is checked by
 * contract/gpu_surface_native (GPU-073), which owns its view. The portable
 * cases and main are in vulkan_surface.c. */

#include "tests/gpu/gpu_test.h"
#include "tests/gpu/vulkan_surface.h"

const char *surface_test_type_name(const GpuSurface *surface) {
    return surface->type == GPU_VK_SURFACE_COCOA ? "COCOA" : NULL;
}

int surface_test_system(Platform *platform, GpuSurface *surface) {
    (void)platform;
    /* GPU-088's pacing is Wayland's alone. */
    CHECK(surface->pacing.display == NULL && surface->pacing.queue == NULL, "pacing state on a COCOA surface");
    return 0;
}
