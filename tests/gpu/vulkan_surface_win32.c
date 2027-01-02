/* contract/gpu_surface on Windows: the type's name. The portable cases and main
 * are in vulkan_surface.c. */

#include "tests/gpu/gpu_test.h"
#include "tests/gpu/vulkan_surface.h"

const char *surface_test_type_name(const GpuSurface *surface) {
    return surface->type == GPU_VK_SURFACE_WIN32 ? "WIN32" : NULL;
}

int surface_test_system(Platform *platform, GpuSurface *surface) {
    (void)platform;
    /* GPU-088's pacing is Wayland's alone, and GPU-073's layer Cocoa's. */
    CHECK(surface->pacing.display == NULL && surface->pacing.queue == NULL, "pacing state on a WIN32 surface");
    CHECK(surface->cocoa.view == NULL && surface->cocoa.layer == NULL, "a layer on a WIN32 surface");
    return 0;
}
