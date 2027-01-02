/* contract/gpu_present: what its portable cases (vulkan_present.c) share with
 * the file of each window system (vulkan_present_<system>.c), which this
 * program is also built from. No system header here. */
#ifndef NAYLA_TESTS_GPU_VULKAN_PRESENT_H
#define NAYLA_TESTS_GPU_VULKAN_PRESENT_H

#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan.h>

#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/surface.h"
#include "src/gpu/vulkan/swapchain.h"
#include "src/platform/api.h"
#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"

#define MS_NS UINT64_C(1000000)
#define SECOND_NS (1000u * MS_NS)
/* GPU-084's second, and what a call that keeps it may take at most. */
#define ACQUIRE_LIMIT_NS (1500u * MS_NS)
#define FRAMES 320
/* Command buffers used in turn, waited for only on reuse. One more than a
 * swapchain's images, so that no such wait covers an acquire semaphore's own
 * submission before the backend must. */
#define COMMANDS (GPU_VK_MAX_SWAPCHAIN_IMAGES + 1)
#define WAITED 64

typedef struct {
    GpuTestLog *log;
    Platform *platform;
    PlatformWindow *window;
    GpuInstance *instance;
    GpuSurface *surface;
    GpuDevice *device;
    GpuQueue *queue;
    GpuCommandBuffer *cmd[COMMANDS];
    uint64_t values[COMMANDS]; /* of each one's unwaited submission, or 0 */
    uint32_t next;
    uint64_t last; /* the latest submission */
    uint64_t submit_ns; /* what its gpu_queue_submit took */
    GpuSwapchain *swapchain;
    Tracker tracker; /* the swapchain's allocator */
    EngineAllocator allocator;
    uint32_t width, height;
} Rig;

/* The helpers of the cases, defined in vulkan_present.c. */
uint64_t now_ns(void);
void pump(Rig *rig);
int wait_for(Rig *rig, uint64_t value);
int begin(Rig *rig, GpuCommandBuffer **out);
int submit(Rig *rig, GpuTexture *image);
int acquire(Rig *rig, GpuTexture **image);
int present(Rig *rig, GpuSwapchainStatus want);
int frame(Rig *rig);
int frames(Rig *rig, int count);
int configure(Rig *rig, uint32_t width, uint32_t height);
int expect_errors(Rig *rig, uint32_t count);
int open_swapchain(Rig *rig);
int open_objects(Rig *rig, GpuAdapter *adapter);
int close_objects(Rig *rig);

typedef enum {
    DEVICE_LOST_BEFORE_PRESENT,
    SURFACE_LOST_BEFORE_PRESENT,
    DEVICE_LOST_IN_CONFIGURE,
} Loss;

/* GPU-011, GPU-016, GPU-072, GPU-085, on fresh objects. `force` makes the loss
 * of DEVICE_LOST_IN_CONFIGURE, which the driver has to report; else NULL. */
int loss(Rig *rig, GpuAdapter *adapter, Loss kind, void (*force)(void));

/* What a window system does to the test's window, named by `window`, for
 * window_bounds. Sizes are framebuffer pixels. */
typedef struct {
    void (*resize)(void *window, uint32_t width, uint32_t height);
    void (*minimize)(void *window);
    void (*restore)(void *window);
    void (*hide)(void *window);
    void (*show)(void *window);
    bool (*minimized)(void *window);
    bool (*visible)(void *window);
} TestWindow;

/* GPU-086 on `WIN32` and `COCOA`: a resize, a minimized window whose swapchain
 * stays configured and a hidden window, every acquire, submit and present
 * timed. */
int window_bounds(Rig *rig, const TestWindow *driver, void *window);

/* What one window system adds. Every member but `type_name` may be NULL: what
 * needs forced driver results or the window system's own calls is left out. */
typedef struct {
    int (*start)(void); /* before platform_init */
    void (*stop)(void); /* at the end of every run, and safe to call twice */
    /* The name the backend logs for this surface's type; NULL: the surface is
     * not the session's, and why was printed. */
    const char *(*type_name)(const GpuSurface *surface);
    void (*device_opened)(void);
    void (*pass_begin)(void);
    int (*frames_checked)(void);                  /* in many_frames, after its frames */
    int (*forced_results)(Rig *rig);              /* in each pass, before after_present */
    int (*window_cases)(Rig *rig);                /* at the end of each pass */
    int (*pass_checked)(bool fences);             /* after each pass */
    int (*surface_lost)(Rig *rig);                /* after the passes */
    int (*closed)(void);                          /* after their objects are destroyed */
    int (*losses)(Rig *rig, GpuAdapter *adapter); /* last */
} PresentSystem;

extern const PresentSystem present_system;

#endif
