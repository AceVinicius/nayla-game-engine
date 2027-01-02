/* contract/gpu_surface_native on macOS: the CAMetalLayer of a COCOA surface
 * (GPU-073, PLATFORM-072), on a window and view that the test makes. Manual
 * retain/release. */

#import <AppKit/AppKit.h>
#import <QuartzCore/CATransaction.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/runtime.h>

#include <dlfcn.h>

#include "src/gpu/vulkan/device.h"
#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"
#include "tests/platform/test_gpu_surface_native.h"

#include <vulkan/vulkan_metal.h> /* needs vulkan.h */

/* Not VK_SUCCESS: what the next vkCreateMetalSurfaceEXT reports instead of
 * reaching the driver. The backend is linked statically, so its calls come here,
 * as in tests/gpu/vulkan_present_linux.c. */
static VkResult forced_create;

VKAPI_ATTR VkResult VKAPI_CALL vkCreateMetalSurfaceEXT(VkInstance instance, const VkMetalSurfaceCreateInfoEXT *info,
                                                       const VkAllocationCallbacks *allocator,
                                                       VkSurfaceKHR *surface) {
    if (forced_create != VK_SUCCESS) {
        const VkResult result = forced_create;
        forced_create = VK_SUCCESS;
        return result;
    }
    void *const symbol = dlsym(RTLD_NEXT, "vkCreateMetalSurfaceEXT");
    PFN_vkCreateMetalSurfaceEXT next = NULL;
    memcpy(&next, &symbol, sizeof next); /* ISO C has no such conversion */
    return next ? next(instance, info, allocator, surface) : VK_ERROR_INITIALIZATION_FAILED;
}

/* Attached to a layer, so that its dealloc can be seen. */
@interface Sentinel : NSObject {
  @public
    bool *gone;
}
@end

@implementation Sentinel
- (void)dealloc {
    *gone = true;
    [super dealloc];
}
@end

static const char sentinel_key;

static int configured_at_view_size(GpuSwapchain *swapchain, NSView *view) {
    CHECK_OK(gpu_swapchain_configure(swapchain, 64, 64));
    const NSSize pixels = [view convertRectToBacking:[view bounds]].size;
    GpuSwapchainInfo info = {0};
    CHECK_OK(gpu_swapchain_get_info(swapchain, &info));
    CHECK(info.width == (uint32_t)lround(pixels.width) && info.height == (uint32_t)lround(pixels.height),
          "images of %ux%u for a view of %gx%g pixels", info.width, info.height, pixels.width, pixels.height);
    return 0;
}

static void watch(CALayer *layer, bool *gone) {
    Sentinel *sentinel = [[Sentinel alloc] init];
    sentinel->gone = gone;
    objc_setAssociatedObject(layer, &sentinel_key, sentinel, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    [sentinel release];
}

/* GPU-073 "Destroy", last sentence: a create that fails after installing leaves
 * its layer on the view, and the backend keeps no reference to it. A later
 * create replaces it. */
static int failed_create(GpuInstance *instance, GpuTestLog *log, NSView *view, bool *failed_gone) {
    Tracker tracker = {0};
    const EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    CALayer *failed = nil;
    @autoreleasepool {
        CALayer *const before = [view layer];
        [before retain]; /* alive, so that a new layer cannot take its address */
        forced_create = VK_ERROR_OUT_OF_HOST_MEMORY;
        GpuSurface *surface = POISON(GpuSurface);
        EXPECT(gpu_surface_create(&surface, instance, &allocator, WINDOW), ENGINE_RESULT_OUT_OF_MEMORY);
        CHECK(forced_create == VK_SUCCESS, "the driver was not asked");
        CHECK(surface == NULL, "out not reset");
        CHECK(tracker.allocs > 0 && tracker.live_count == 0 && tracker.foreign_frees == 0,
              "%u allocations, %u live, %u foreign frees", (unsigned)tracker.allocs, (unsigned)tracker.live_count,
              (unsigned)tracker.foreign_frees);
        CHECK(log->errors == GPU_TEST_ERROR_RECORDS, "%u errors logged: %s", (unsigned)log->errors, log->last);
        log->errors = 0;
        failed = [view layer];
        CHECK(failed != before && [failed isKindOfClass:[CAMetalLayer class]], "the view lost its new layer");
        [before release];
        watch(failed, failed_gone);
    }
    CHECK(!*failed_gone, "the view does not hold the layer");
    @autoreleasepool {
        [failed retain];
        GpuSurface *surface = POISON(GpuSurface);
        CHECK_OK(gpu_surface_create(&surface, instance, &allocator, WINDOW));
        CHECK([view layer] != failed && [[view layer] isKindOfClass:[CAMetalLayer class]], "no new layer");
        [failed release];
        gpu_surface_destroy(surface);
        CHECK(tracker.live_count == 0, "the surface leaks");
    }
    return 0;
}

static int layers(GpuInstance *instance, GpuDevice *device, NSWindow *window, bool *first_gone) {
    const EngineAllocator *allocator = engine_default_allocator();
    NSView *view = [window contentView];
    const CGFloat scale = [window backingScaleFactor];
    const NSRect frame = [window frame];
    const NSWindowStyleMask style = [window styleMask];
    record = (PlatformNativeWindow){PLATFORM_NATIVE_WINDOW_COCOA, NULL, (PlatformNativeObject *)(void *)view, 0};

    /* The layers are only compared and asked from here: the test holds no
     * reference that could keep one alive. */
    CAMetalLayer *first = nil;
    @autoreleasepool {
        GpuSurface *surface = POISON(GpuSurface);
        CHECK_OK(gpu_surface_create(&surface, instance, allocator, WINDOW));
        first = (CAMetalLayer *)[view layer];
        CHECK([first isKindOfClass:[CAMetalLayer class]] && [view wantsLayer], "no hosted CAMetalLayer");
        CHECK([first contentsScale] == scale, "created at scale %g, window's %g", [first contentsScale], scale);
        watch(first, first_gone);

        GpuSwapchain *swapchain = POISON(GpuSwapchain);
        CHECK_OK(gpu_swapchain_create(&swapchain, device, allocator, surface));
        /* Only this can fail on a display of scale 1.0, as CI's is. */
        [first setContentsScale:3];
        CHECK(configured_at_view_size(swapchain, view) == 0, "with a wrong scale");
        CHECK([first contentsScale] == scale, "scale %g after configure, window's %g", [first contentsScale], scale);
        gpu_swapchain_destroy(swapchain);
        gpu_surface_destroy(surface);
        CHECK([view layer] == first, "destroy changed the view's layer");
    }
    @autoreleasepool {
        GpuSurface *surface = POISON(GpuSurface);
        [first retain]; /* alive, so that a new layer cannot take its address */
        CHECK_OK(gpu_surface_create(&surface, instance, allocator, WINDOW));
        CHECK([view layer] != first && [[view layer] isKindOfClass:[CAMetalLayer class]], "no new layer");
        [first release];
        GpuSwapchain *swapchain = POISON(GpuSwapchain);
        CHECK_OK(gpu_swapchain_create(&swapchain, device, allocator, surface));
        CHECK(configured_at_view_size(swapchain, view) == 0, "on the second surface");
        gpu_swapchain_destroy(swapchain);
        gpu_surface_destroy(surface);
    }
    CHECK(NSEqualRects([window frame], frame) && [window styleMask] == style, "the window changed");
    return 0;
}

int cocoa_cases(GpuInstance *instance, GpuTestLog *log) {
    GpuAdapter *adapter = NULL;
    for (uint32_t i = 0; !adapter && i < gpu_instance_get_adapter_count(instance); i++) {
        bool usable = false;
        CHECK(gpu_test_probe(gpu_instance_get_adapter(instance, i), &usable) == 0, "probe");
        adapter = usable ? gpu_instance_get_adapter(instance, i) : NULL;
    }
    CHECK(adapter != NULL, "no adapter makes a device");
    GpuDevice *device = POISON(GpuDevice);
    CHECK_OK(gpu_device_create(&device, adapter, engine_default_allocator()));

    bool first_gone = false, failed_gone = false;
    int status = 0;
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 320, 240)
                                                       styleMask:NSWindowStyleMaskTitled
                                                         backing:NSBackingStoreBuffered
                                                           defer:NO];
        [window setReleasedWhenClosed:NO];
        [window orderFront:nil];
        status = layers(instance, device, window, &first_gone);
        if (status == 0) {
            status = failed_create(instance, log, [window contentView], &failed_gone);
        }
        [window close];
        [window release];
        [CATransaction flush];
    }
    gpu_device_destroy(device);
    CHECK(status == 0, "layers");
    /* Replaced on the view, so only a reference the backend kept could hold it. */
    CHECK(first_gone, "the first surface's layer is still alive");
    CHECK(failed_gone, "the failed create's layer is still alive");
    printf("COCOA layer: checked\n");
    return 0;
}
