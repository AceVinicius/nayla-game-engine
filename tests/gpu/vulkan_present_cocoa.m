/* contract/gpu_present on macOS: GPU-086's resize, minimized and hidden window,
 * with every acquire, submit and present timed. The window is the platform's,
 * found by its title and driven through AppKit: no native record and no new
 * Platform API. The portable cases and main are in vulkan_present.c. Manual
 * retain/release. */

#import <AppKit/AppKit.h>

#include "tests/gpu/vulkan_present.h"

#define HIDDEN_FRAMES 30

static const char *type_name(const GpuSurface *surface) {
    return surface->type == GPU_VK_SURFACE_COCOA ? "COCOA" : NULL;
}

static NSWindow *test_window(void) {
    for (NSWindow *window in [NSApp windows]) {
        if ([[window title] isEqualToString:@"gpu_present"]) {
            return window;
        }
    }
    return nil;
}

/* Pumps until the framebuffer size is `width`x`height`, or for 10 seconds. */
static int size_becomes(Rig *rig, uint32_t width, uint32_t height) {
    const uint64_t deadline = now_ns() + 10 * SECOND_NS;
    uint32_t w = 0, h = 0;
    do {
        pump(rig);
        CHECK_OK(platform_window_get_framebuffer_size(rig->window, &w, &h));
        if (w == width && h == height) {
            return 0;
        }
        [NSThread sleepForTimeInterval:0.01];
    } while (now_ns() < deadline);
    CHECK(false, "the framebuffer stayed %ux%u, not %ux%u", w, h, width, height);
    return 0;
}

/* One iteration with whatever the window is now: each call within GPU-086's
 * bound, and only a listed result. *presented counts the presents. */
static int timed_frame(Rig *rig, uint32_t *presented) {
    pump(rig);
    GpuTexture *image = NULL;
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_NONE;
    uint64_t start = now_ns();
    CHECK_OK(gpu_swapchain_acquire(rig->swapchain, &image, &status));
    CHECK(now_ns() - start < ACQUIRE_LIMIT_NS, "acquire took too long");
    CHECK(status == GPU_SWAPCHAIN_STATUS_READY || status == GPU_SWAPCHAIN_STATUS_SKIPPED ||
              status == GPU_SWAPCHAIN_STATUS_RECONFIGURE,
          "acquire reported %d", (int)status);
    if (status != GPU_SWAPCHAIN_STATUS_READY) {
        return 0;
    }
    CHECK(submit(rig, image) == 0, "submit");
    CHECK(rig->submit_ns < ACQUIRE_LIMIT_NS, "submit took too long");
    start = now_ns();
    CHECK_OK(gpu_swapchain_present(rig->swapchain, &status));
    CHECK(now_ns() - start < ACQUIRE_LIMIT_NS, "present took too long");
    CHECK(status == GPU_SWAPCHAIN_STATUS_READY || status == GPU_SWAPCHAIN_STATUS_RECONFIGURE,
          "present reported %d", (int)status);
    (*presented)++;
    return 0;
}

static int timed_frames(Rig *rig, uint32_t *presented) {
    *presented = 0;
    for (int i = 0; i < HIDDEN_FRAMES; i++) {
        CHECK(timed_frame(rig, presented) == 0, "frame %d", i);
    }
    return 0;
}

/* Configures at the framebuffer's size, which the images must then have. */
static int configured_at(Rig *rig, uint32_t width, uint32_t height) {
    CHECK(configure(rig, width, height) == 0, "configure");
    GpuSwapchainInfo info = {0};
    CHECK_OK(gpu_swapchain_get_info(rig->swapchain, &info));
    CHECK(info.width == width && info.height == height, "%ux%u images for a %ux%u framebuffer", info.width,
          info.height, width, height);
    return 0;
}

static int resized(Rig *rig, NSWindow *window) {
    const NSSize size = [[window contentView] bounds].size;
    uint32_t presented = 0;
    [window setContentSize:NSMakeSize(size.width / 2, size.height / 2)];
    CHECK(size_becomes(rig, rig->width / 2, rig->height / 2) == 0, "resize");
    /* Still configured at the old size. */
    CHECK(timed_frames(rig, &presented) == 0, "before configure");
    CHECK(configured_at(rig, rig->width / 2, rig->height / 2) == 0, "at the new size");
    CHECK(timed_frames(rig, &presented) == 0 && presented > 0, "after configure: %u presented", presented);
    [window setContentSize:size];
    CHECK(size_becomes(rig, rig->width, rig->height) == 0, "resize back");
    return configured_at(rig, rig->width, rig->height);
}

static int minimized(Rig *rig, NSWindow *window) {
    uint32_t presented = 0;
    [window miniaturize:nil];
    CHECK(size_becomes(rig, 0, 0) == 0, "minimize");
    CHECK([window isMiniaturized], "not minimized");
    CHECK(timed_frames(rig, &presented) == 0, "minimized");
    GpuSwapchainInfo info = {0};
    CHECK_OK(gpu_swapchain_get_info(rig->swapchain, &info)); /* still configured */
    printf("minimized window: %u presented\n", presented);
    [window deminiaturize:nil];
    CHECK(size_becomes(rig, rig->width, rig->height) == 0, "restore");
    return configured_at(rig, rig->width, rig->height);
}

static int hidden(Rig *rig, NSWindow *window) {
    uint32_t presented = 0;
    [window orderOut:nil];
    pump(rig);
    CHECK(![window isVisible], "not hidden");
    CHECK(timed_frames(rig, &presented) == 0, "hidden");
    CHECK(![window isVisible], "shown again");
    CHECK(presented > 0, "nothing was presented on the hidden window");
    printf("hidden window: %u presented\n", presented);
    [window orderFront:nil];
    pump(rig);
    return configured_at(rig, rig->width, rig->height);
}

static int window_cases(Rig *rig) {
    @autoreleasepool {
        NSWindow *window = test_window();
        CHECK(window != nil, "the test's window was not found");
        CHECK(resized(rig, window) == 0, "resized");
        CHECK(minimized(rig, window) == 0, "minimized");
        CHECK(hidden(rig, window) == 0, "hidden");
    }
    CHECK(frames(rig, 5) == 0, "visible again");
    printf("cocoa resize, minimized and hidden window: checked\n");
    return expect_errors(rig, 0);
}

const PresentSystem present_system = {
    .type_name = type_name,
    .window_cases = window_cases,
};
