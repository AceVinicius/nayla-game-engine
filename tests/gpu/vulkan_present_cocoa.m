/* contract/gpu_present on macOS: how GPU-086's cases drive the window. It is
 * the platform's, found by its title and driven through AppKit: no native record
 * and no new Platform API. The cases and main are in vulkan_present.c. Manual
 * retain/release. */

#import <AppKit/AppKit.h>

#include "tests/gpu/vulkan_present.h"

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

static void resize(void *window, uint32_t width, uint32_t height) {
    NSWindow *w = (NSWindow *)window;
    [w setContentSize:[w convertRectFromBacking:NSMakeRect(0, 0, width, height)].size];
}

static void minimize(void *window) {
    [(NSWindow *)window miniaturize:nil];
}

static void restore(void *window) {
    [(NSWindow *)window deminiaturize:nil];
}

static void hide(void *window) {
    [(NSWindow *)window orderOut:nil];
}

static void show(void *window) {
    [(NSWindow *)window orderFront:nil];
}

static bool minimized(void *window) {
    return [(NSWindow *)window isMiniaturized];
}

static bool visible(void *window) {
    return [(NSWindow *)window isVisible];
}

static int window_cases(Rig *rig) {
    static const TestWindow driver = {resize, minimize, restore, hide, show, minimized, visible};
    @autoreleasepool {
        NSWindow *window = test_window();
        CHECK(window != nil, "the test's window was not found");
        return window_bounds(rig, &driver, window);
    }
}

const PresentSystem present_system = {
    .type_name = type_name,
    .window_cases = window_cases,
};
