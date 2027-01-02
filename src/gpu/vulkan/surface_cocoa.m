/* COCOA surfaces and their CAMetalLayer (GPU-070, GPU-073). With this file's
 * headers, the only one of the backend that knows macOS (ADR-010). Manual
 * retain/release, and the platform thread only (PLATFORM-074). */

#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

#include "src/gpu/vulkan/surface.h"
#include "src/platform/native.h"

#include <vulkan/vulkan_metal.h> /* needs vulkan.h, which surface.h includes */

/* GPU-073 "Scale": nobody else sets it, and it decides the size in pixels. A view
 * without a window has no scale to take. */
static void scale_layer(CALayer *layer, NSView *view) {
    NSWindow *window = [view window];
    if (window) {
        [layer setContentsScale:[window backingScaleFactor]];
    }
}

/* GPU-073 "Install": the layer is assigned before wantsLayer, which makes the
 * view host it. The view holds it; the surface takes its own reference in
 * attach. A failure below leaves it there (PLATFORM-072 sanctions only this). */
static VkResult create(VkInstance instance, void *display, void *window, uint64_t window_id, VkSurfaceKHR *out) {
    (void)display;
    (void)window_id;
    @autoreleasepool {
        NSView *view = (NSView *)window;
        CAMetalLayer *layer = [[CAMetalLayer alloc] init];
        if (!layer) {
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        [view setLayer:layer];
        [view setWantsLayer:YES];
        scale_layer(layer, view);
        const VkMetalSurfaceCreateInfoEXT info = {.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT,
                                                  .pLayer = layer};
        const VkResult result = vkCreateMetalSurfaceEXT(instance, &info, NULL, out);
        [layer release];
        return result;
    }
}

static bool attach(GpuSurface *surface, void *display, void *window) {
    (void)display;
    @autoreleasepool {
        surface->cocoa.view = window; /* borrowed: PLATFORM-073 */
        surface->cocoa.layer = [[(NSView *)window layer] retain];
    }
    return true;
}

static void rescale(const GpuSurface *surface) {
    @autoreleasepool {
        scale_layer((CALayer *)surface->cocoa.layer, (NSView *)surface->cocoa.view);
    }
}

/* GPU-073 "Destroy": our reference only; the view keeps its layer. */
static void detach(GpuSurface *surface) {
    @autoreleasepool {
        [(CALayer *)surface->cocoa.layer release];
    }
}

const GpuVkSurfaceSystem gpu_vk_surface_cocoa = {
    .type = GPU_VK_SURFACE_COCOA,
    .window_type = PLATFORM_NATIVE_WINDOW_COCOA,
    .extension = VK_EXT_METAL_SURFACE_EXTENSION_NAME,
    .name = "COCOA",
    .create = create,
    .attach = attach,
    .rescale = rescale,
    .detach = detach,
};
