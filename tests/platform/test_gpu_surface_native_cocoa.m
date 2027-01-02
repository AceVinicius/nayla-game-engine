/* contract/gpu_surface_native on macOS: the CAMetalLayer of a COCOA surface
 * (GPU-073, PLATFORM-072), on a window and view that the test makes. Manual
 * retain/release. */

#import <AppKit/AppKit.h>
#import <QuartzCore/CATransaction.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/runtime.h>

#include "src/gpu/vulkan/device.h"
#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"
#include "tests/platform/test_gpu_surface_native.h"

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
        Sentinel *sentinel = [[Sentinel alloc] init];
        sentinel->gone = first_gone;
        objc_setAssociatedObject(first, &sentinel_key, sentinel, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        [sentinel release];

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

int cocoa_cases(GpuInstance *instance) {
    GpuAdapter *adapter = NULL;
    for (uint32_t i = 0; !adapter && i < gpu_instance_get_adapter_count(instance); i++) {
        bool usable = false;
        CHECK(gpu_test_probe(gpu_instance_get_adapter(instance, i), &usable) == 0, "probe");
        adapter = usable ? gpu_instance_get_adapter(instance, i) : NULL;
    }
    CHECK(adapter != NULL, "no adapter makes a device");
    GpuDevice *device = POISON(GpuDevice);
    CHECK_OK(gpu_device_create(&device, adapter, engine_default_allocator()));

    bool first_gone = false;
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
        [window close];
        [window release];
        [CATransaction flush];
    }
    gpu_device_destroy(device);
    CHECK(status == 0, "layers");
    /* Replaced on the view, so only a reference the backend kept could hold it. */
    CHECK(first_gone, "the first surface's layer is still alive");
    printf("COCOA layer: checked\n");
    return 0;
}
