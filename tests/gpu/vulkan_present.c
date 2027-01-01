/* contract/gpu_present: clear and present on a real window of this session, X11
 * or Wayland (GPU-080 .. GPU-089, gpu.md section 13). Linux, Vulkan backend.
 *
 * Driver results are forced by defining the entry points here, which the static
 * backend then calls instead of the loader's. On Wayland the program starts its
 * own Weston, so that it can stop it: a compositor that is stopped sends no
 * frame callback (#106). It is this program's child and is killed with it.
 *
 * Skips (77) only as the platform and GPU tests do. */

#define _GNU_SOURCE /* RTLD_NEXT */

#include <dlfcn.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <X11/Xlib.h>
#define VK_USE_PLATFORM_XLIB_KHR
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

/* ------------------------------------------------------------ forced results */

static struct {
    VkResult acquire, present, submit, idle; /* VK_SUCCESS: not forced */
    const VkSurfaceCapabilitiesKHR *capabilities;
    uint32_t swapchains_made;
    Display *display;
    Window window;
} forced;

/* The loader's function; ISO C has no conversion from void * to one. */
#define REAL(name) \
    PFN_##name real = NULL; \
    void *const symbol = dlsym(RTLD_NEXT, #name); \
    memcpy(&real, &symbol, sizeof real)

/* One shot. */
static VkResult take(VkResult *slot) {
    const VkResult result = *slot;
    *slot = VK_SUCCESS;
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
                                                     VkSemaphore semaphore, VkFence fence, uint32_t *index) {
    REAL(vkAcquireNextImageKHR);
    const VkResult result = take(&forced.acquire);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        return result; /* the semaphore stays unsignalled */
    }
    const VkResult driver = real(device, swapchain, timeout, semaphore, fence, index);
    return driver == VK_SUCCESS ? result : driver;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *info) {
    REAL(vkQueuePresentKHR);
    const VkResult result = take(&forced.present);
    if (result == VK_ERROR_OUT_OF_HOST_MEMORY) {
        return result; /* the semaphore keeps its signal */
    }
    const VkResult driver = real(queue, info); /* anything else consumes it */
    return result == VK_SUCCESS ? driver : result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue queue, uint32_t count, const VkSubmitInfo2 *submits,
                                              VkFence fence) {
    REAL(vkQueueSubmit2);
    const VkResult result = take(&forced.submit);
    return result == VK_SUCCESS ? real(queue, count, submits, fence) : result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice device, VkSurfaceKHR surface,
                                                                         VkSurfaceCapabilitiesKHR *out) {
    REAL(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    if (forced.capabilities) {
        *out = *forced.capabilities;
        return VK_SUCCESS;
    }
    return real(device, surface, out);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR *info,
                                                    const VkAllocationCallbacks *allocator, VkSwapchainKHR *out) {
    REAL(vkCreateSwapchainKHR);
    forced.swapchains_made++;
    return real(device, info, allocator, out);
}

/* Kept to resize and unmap the X11 window, which the platform API cannot. */
VKAPI_ATTR VkResult VKAPI_CALL vkCreateXlibSurfaceKHR(VkInstance instance, const VkXlibSurfaceCreateInfoKHR *info,
                                                      const VkAllocationCallbacks *allocator, VkSurfaceKHR *out) {
    REAL(vkCreateXlibSurfaceKHR);
    forced.display = info->dpy;
    forced.window = info->window;
    return real(instance, info, allocator, out);
}

/* ------------------------------------------------------------------- weston */

static pid_t weston;
static char runtime_dir[] = "/tmp/nayla-present-XXXXXX";

static void stop_weston(void) {
    if (weston <= 0) {
        return;
    }
    (void)kill(weston, SIGKILL); /* ends a stopped process too */
    (void)waitpid(weston, NULL, 0);
    weston = 0;
    char path[96];
    const char *files[] = {"nayla-present", "nayla-present.lock"};
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof path, "%s/%s", runtime_dir, files[i]);
        (void)unlink(path);
    }
    (void)rmdir(runtime_dir);
}

/* Only where the session is already Wayland, so the choice of window system
 * stays the platform's. */
static int start_weston(void) {
    const char *forced_system = getenv("NAYLA_LINUX_WINDOW_SYSTEM");
    const char *session = getenv("WAYLAND_DISPLAY");
    if ((forced_system && strcmp(forced_system, "x11") == 0) || !session || session[0] == '\0') {
        return 0;
    }
    CHECK(mkdtemp(runtime_dir) != NULL, "mkdtemp");
    CHECK(setenv("XDG_RUNTIME_DIR", runtime_dir, 1) == 0 && setenv("WAYLAND_DISPLAY", "nayla-present", 1) == 0,
          "setenv");
    const pid_t parent = getpid();
    weston = fork();
    if (weston == 0) {
        (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() == parent) {
            execlp("weston", "weston", "--backend=headless", "--socket=nayla-present", "--no-config", "--idle-time=0",
                   (char *)NULL);
        }
        _exit(127);
    }
    CHECK(weston > 0, "fork");
    char path[96];
    snprintf(path, sizeof path, "%s/nayla-present", runtime_dir);
    for (int i = 0; i < 1000; i++) {
        struct stat info;
        if (stat(path, &info) == 0) {
            return 0;
        }
        CHECK(waitpid(weston, NULL, WNOHANG) == 0, "weston exited; is it installed?");
        (void)nanosleep(&(struct timespec){0, 10000000}, NULL);
    }
    CHECK(0, "weston made no socket");
}

/* --------------------------------------------------------------------- rig */

typedef struct {
    GpuTestLog *log;
    Platform *platform;
    PlatformWindow *window;
    GpuInstance *instance;
    GpuSurface *surface;
    GpuDevice *device;
    GpuQueue *queue;
    GpuCommandBuffer *cmd;
    GpuSwapchain *swapchain;
    Tracker tracker; /* the swapchain's allocator */
    EngineAllocator allocator;
    uint32_t width, height;
} Rig;

static uint64_t now_ns(void) {
    struct timespec now = {0};
    (void)timespec_get(&now, TIME_UTC);
    return (uint64_t)now.tv_sec * SECOND_NS + (uint64_t)now.tv_nsec;
}

static void pump(Rig *rig) {
    platform_pump_events(rig->platform);
    PlatformEvent event;
    while (platform_next_event(rig->platform, &event)) {
    }
}

/* Records nothing, or a clear of `image` between its two transitions, submits
 * and waits. */
static int submit(Rig *rig, GpuTexture *image) {
    CHECK_OK(gpu_cmd_begin(rig->cmd));
    if (image) {
        const GpuRenderPassDesc pass = {.color_target = image, .clear_color = {0.2f, 0.4f, 0.6f, 1.0f}};
        CHECK_OK(gpu_cmd_transition_texture(rig->cmd, image, GPU_TEXTURE_STATE_PRESENT,
                                            GPU_TEXTURE_STATE_RENDER_TARGET));
        CHECK_OK(gpu_cmd_begin_render_pass(rig->cmd, &pass));
        CHECK_OK(gpu_cmd_end_render_pass(rig->cmd));
        CHECK_OK(gpu_cmd_transition_texture(rig->cmd, image, GPU_TEXTURE_STATE_RENDER_TARGET,
                                            GPU_TEXTURE_STATE_PRESENT));
    }
    CHECK_OK(gpu_cmd_end(rig->cmd));
    uint64_t value = 0;
    CHECK_OK(gpu_queue_submit(rig->queue, rig->cmd, &value));
    bool reached = false;
    CHECK_OK(gpu_queue_wait(rig->queue, value, 10 * SECOND_NS, &reached));
    CHECK(reached, "the submission did not finish");
    return 0;
}

/* The next image, through any number of SKIPPED, each within the bound. */
static int acquire(Rig *rig, GpuTexture **image) {
    for (int i = 0; i < 20; i++) {
        pump(rig);
        GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_NONE;
        const uint64_t start = now_ns();
        CHECK_OK(gpu_swapchain_acquire(rig->swapchain, image, &status));
        CHECK(now_ns() - start < ACQUIRE_LIMIT_NS, "acquire took too long");
        if (status == GPU_SWAPCHAIN_STATUS_READY) {
            CHECK(*image != NULL, "READY without an image");
            return 0;
        }
        CHECK(status == GPU_SWAPCHAIN_STATUS_SKIPPED && *image == NULL, "status %d", (int)status);
    }
    CHECK(0, "no image in 20 acquires");
}

static int present(Rig *rig, GpuSwapchainStatus want) {
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_NONE;
    CHECK_OK(gpu_swapchain_present(rig->swapchain, &status));
    CHECK(status == want, "present reported %d, expected %d", (int)status, (int)want);
    return 0;
}

static int frame(Rig *rig) {
    GpuTexture *image = NULL;
    CHECK(acquire(rig, &image) == 0 && submit(rig, image) == 0, "frame");
    return present(rig, GPU_SWAPCHAIN_STATUS_READY);
}

static int frames(Rig *rig, int count) {
    for (int i = 0; i < count; i++) {
        CHECK(frame(rig) == 0, "frame %d", i);
    }
    return 0;
}

static int configure(Rig *rig, uint32_t width, uint32_t height) {
    CHECK_OK(gpu_swapchain_configure(rig->swapchain, width, height));
    GpuSwapchainInfo info = {0};
    CHECK_OK(gpu_swapchain_get_info(rig->swapchain, &info));
    CHECK(info.width != 0 && info.height != 0, "no size");
    CHECK(info.format == GPU_FORMAT_BGRA8_UNORM || info.format == GPU_FORMAT_RGBA8_UNORM, "format %d",
          (int)info.format);
    /* A Wayland surface has no size of its own. */
    CHECK(rig->surface->type != GPU_VK_SURFACE_WAYLAND || (info.width == width && info.height == height),
          "%ux%u became %ux%u", width, height, info.width, info.height);
    return 0;
}

/* `count` errors were logged, as the case expects; anything else fails the run. */
static int expect_errors(Rig *rig, uint32_t count) {
    CHECK(rig->log->errors == count * GPU_TEST_ERROR_RECORDS, "%u errors logged: %s", (unsigned)rig->log->errors,
          rig->log->last);
    rig->log->errors = 0;
    return 0;
}

static int open_swapchain(Rig *rig) {
    rig->swapchain = POISON(GpuSwapchain);
    CHECK_OK(gpu_swapchain_create(&rig->swapchain, rig->device, &rig->allocator, rig->surface));
    return 0;
}

/* ------------------------------------------------------------------- cases */

/* GPU-014, GPU-015: NULL arguments, with the outs reset. */
static int null_arguments(Rig *rig) {
    GpuSwapchain *made = POISON(GpuSwapchain);
    EXPECT(gpu_swapchain_create(&made, NULL, &rig->allocator, rig->surface), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(made == NULL, "out not reset");
    EXPECT(gpu_swapchain_create(&made, rig->device, &rig->allocator, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    GpuSwapchainInfo info = {1, 1, 1};
    EXPECT(gpu_swapchain_get_info(NULL, &info), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(info.width == 0 && info.height == 0 && info.format == 0, "info not reset");
    GpuTexture *image = POISON(GpuTexture);
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_READY;
    EXPECT(gpu_swapchain_acquire(NULL, &image, &status), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(image == NULL && status == GPU_SWAPCHAIN_STATUS_NONE, "outs not reset");
    status = GPU_SWAPCHAIN_STATUS_READY;
    EXPECT(gpu_swapchain_present(NULL, &status), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(status == GPU_SWAPCHAIN_STATUS_NONE, "status not reset");
    EXPECT(gpu_swapchain_configure(NULL, 1, 1), ENGINE_RESULT_INVALID_ARGUMENT);
    gpu_swapchain_destroy(NULL);
    return 0;
}

/* GPU-080, GPU-081, GPU-082, and the states before a configure. */
static int creation(Rig *rig) {
    GpuSwapchain *refused = POISON(GpuSwapchain);
    const uint32_t flags = rig->device->capabilities.flags;
    rig->device->capabilities.flags = flags & ~GPU_CAPABILITY_PRESENT;
    EXPECT(gpu_swapchain_create(&refused, rig->device, &rig->allocator, rig->surface), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(refused == NULL && rig->tracker.allocs == 0, "a device that cannot present: out or allocation");
    rig->device->capabilities.flags = flags;
    rig->tracker.fail_at = 1;
    refused = POISON(GpuSwapchain);
    EXPECT(gpu_swapchain_create(&refused, rig->device, &rig->allocator, rig->surface), ENGINE_RESULT_OUT_OF_MEMORY);
    CHECK(refused == NULL && rig->tracker.allocs == 1 && rig->tracker.live_count == 0, "a failed allocation");
    rig->tracker = (Tracker){0};

    CHECK(open_swapchain(rig) == 0, "open");
    CHECK(rig->tracker.live_count > 0, "the injected allocator holds nothing");
    GpuSwapchain *second = POISON(GpuSwapchain);
    EXPECT(gpu_swapchain_create(&second, rig->device, &rig->allocator, rig->surface), ENGINE_RESULT_INVALID_STATE);
    CHECK(second == NULL, "out not reset");

    GpuSwapchainInfo info = {1, 1, 1};
    GpuTexture *image = POISON(GpuTexture);
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_READY;
    EXPECT(gpu_swapchain_get_info(rig->swapchain, &info), ENGINE_RESULT_INVALID_STATE);
    CHECK(info.width == 0 && info.height == 0 && info.format == 0, "info not reset");
    EXPECT(gpu_swapchain_acquire(rig->swapchain, &image, &status), ENGINE_RESULT_INVALID_STATE);
    CHECK(image == NULL && status == GPU_SWAPCHAIN_STATUS_NONE, "outs not reset");
    EXPECT(gpu_swapchain_present(rig->swapchain, &status), ENGINE_RESULT_INVALID_STATE);

    EXPECT(gpu_swapchain_configure(rig->swapchain, 0, 0), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_swapchain_configure(rig->swapchain, 0, 1), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_swapchain_configure(rig->swapchain, UINT32_MAX, UINT32_MAX), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(configure(rig, rig->width, rig->height) == 0, "configure");
    return expect_errors(rig, 0);
}

/* GPU-084, GPU-085, GPU-047. */
static int misuse(Rig *rig) {
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_READY;
    EXPECT(gpu_swapchain_present(rig->swapchain, &status), ENGINE_RESULT_INVALID_STATE);
    GpuTexture *image = NULL, *second = POISON(GpuTexture);
    CHECK(acquire(rig, &image) == 0, "acquire");
    EXPECT(gpu_swapchain_acquire(rig->swapchain, &second, &status), ENGINE_RESULT_INVALID_STATE);
    CHECK(second == NULL, "out not reset");
    EXPECT(gpu_swapchain_present(rig->swapchain, &status), ENGINE_RESULT_INVALID_STATE);

    gpu_texture_destroy(image);
    CHECK(expect_errors(rig, 1) == 0, "destroying a swapchain image");
    CHECK_OK(gpu_cmd_begin(rig->cmd));
    EXPECT(gpu_cmd_transition_texture(rig->cmd, image, GPU_TEXTURE_STATE_PRESENT, GPU_TEXTURE_STATE_COPY_SOURCE),
           ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK_OK(gpu_cmd_end(rig->cmd));

    CHECK(submit(rig, image) == 0 && present(rig, GPU_SWAPCHAIN_STATUS_READY) == 0, "the image still works");
    EXPECT(gpu_swapchain_present(rig->swapchain, &status), ENGINE_RESULT_INVALID_STATE);
    return expect_errors(rig, 0);
}

/* GPU-084, GPU-085, GPU-013: every image's first transition with a submission
 * that never touches it, and many frames with a reconfiguration between them. */
static int many_frames(Rig *rig) {
    CHECK(configure(rig, rig->width, rig->height) == 0, "configure");
    for (uint32_t i = 0; i < 2 * GPU_VK_MAX_SWAPCHAIN_IMAGES; i++) {
        GpuTexture *image = NULL;
        CHECK(acquire(rig, &image) == 0 && submit(rig, NULL) == 0, "untouched frame %u", i);
        CHECK(present(rig, GPU_SWAPCHAIN_STATUS_READY) == 0, "present");
    }
    const uint32_t allocs = rig->tracker.allocs;
    CHECK(frames(rig, FRAMES / 2) == 0, "first half");
    CHECK(configure(rig, rig->width / 2, rig->height / 2) == 0, "reconfigure");
    CHECK(frames(rig, FRAMES / 2) == 0, "second half");
    CHECK(rig->tracker.allocs == allocs, "a frame allocated");

    /* GPU-081: configure and destroy with an image acquired, before and after a
     * submission. */
    for (int submitted = 0; submitted < 2; submitted++) {
        for (int destroy = 0; destroy < 2; destroy++) {
            GpuTexture *image = NULL;
            CHECK(acquire(rig, &image) == 0, "acquire");
            CHECK(!submitted || submit(rig, image) == 0, "submit");
            if (destroy) {
                gpu_swapchain_destroy(rig->swapchain);
                CHECK(rig->tracker.live_count == 0 && rig->tracker.foreign_frees == 0, "the swapchain leaks");
                CHECK(open_swapchain(rig) == 0, "open");
            }
            CHECK(configure(rig, rig->width, rig->height) == 0 && frames(rig, 3) == 0, "frames after it");
        }
    }
    return expect_errors(rig, 0);
}

/* gpu.md section 13 and GPU-083, GPU-085, on forced driver results. */
static int driver_results(Rig *rig) {
    GpuTexture *image = NULL;
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_READY;

    /* A failed submission leaves the acquire to the next one. */
    CHECK(acquire(rig, &image) == 0, "acquire");
    CHECK_OK(gpu_cmd_begin(rig->cmd));
    CHECK_OK(gpu_cmd_end(rig->cmd));
    uint64_t value = 0;
    forced.submit = VK_ERROR_OUT_OF_HOST_MEMORY;
    EXPECT(gpu_queue_submit(rig->queue, rig->cmd, &value), ENGINE_RESULT_OUT_OF_MEMORY);
    EXPECT(gpu_swapchain_present(rig->swapchain, &status), ENGINE_RESULT_INVALID_STATE);
    CHECK(submit(rig, image) == 0, "submit");
    CHECK(present(rig, GPU_SWAPCHAIN_STATUS_READY) == 0 && frames(rig, 3) == 0, "after a failed submission");
    CHECK(expect_errors(rig, 1) == 0, "failed submission");

    /* A present out of memory keeps the image; the retry succeeds. Then the same
     * signal is drained by a configure, and by a destroy. */
    for (int next = 0; next < 3; next++) {
        CHECK(acquire(rig, &image) == 0 && submit(rig, image) == 0, "frame");
        forced.present = VK_ERROR_OUT_OF_HOST_MEMORY;
        EXPECT(gpu_swapchain_present(rig->swapchain, &status), ENGINE_RESULT_OUT_OF_MEMORY);
        CHECK(status == GPU_SWAPCHAIN_STATUS_NONE, "status not reset");
        if (next == 0) {
            GpuTexture *second = NULL;
            EXPECT(gpu_swapchain_acquire(rig->swapchain, &second, &status), ENGINE_RESULT_INVALID_STATE);
            CHECK(submit(rig, NULL) == 0 && present(rig, GPU_SWAPCHAIN_STATUS_READY) == 0, "retry");
        } else if (next == 2) {
            gpu_swapchain_destroy(rig->swapchain);
            CHECK(open_swapchain(rig) == 0, "open");
        }
        CHECK(configure(rig, rig->width, rig->height) == 0 && frames(rig, 5) == 0, "after a failed present");
        CHECK(expect_errors(rig, 1) == 0, "failed present");
    }

    /* The drain runs out of memory: configure keeps everything for the next. */
    CHECK(acquire(rig, &image) == 0, "acquire");
    forced.submit = VK_ERROR_OUT_OF_HOST_MEMORY;
    EXPECT(gpu_swapchain_configure(rig->swapchain, rig->width, rig->height), ENGINE_RESULT_OUT_OF_MEMORY);
    GpuSwapchainInfo info;
    EXPECT(gpu_swapchain_get_info(rig->swapchain, &info), ENGINE_RESULT_INVALID_STATE);
    CHECK(configure(rig, rig->width, rig->height) == 0 && frames(rig, 3) == 0, "after a failed drain");
    CHECK(expect_errors(rig, 1) == 0, "failed drain in configure");

    /* As does destroy: it leaves the swapchain whole and logs the leak. The
     * second call is this test's own cleanup. */
    CHECK(acquire(rig, &image) == 0, "acquire");
    forced.submit = VK_ERROR_OUT_OF_HOST_MEMORY;
    gpu_swapchain_destroy(rig->swapchain);
    CHECK(rig->tracker.live_count == 1, "a swapchain in use was freed");
    CHECK(expect_errors(rig, 2) == 0, "failed drain in destroy");
    gpu_swapchain_destroy(rig->swapchain);
    CHECK(rig->tracker.live_count == 0, "the swapchain leaks");
    CHECK(open_swapchain(rig) == 0 && configure(rig, rig->width, rig->height) == 0, "reopen");

    /* A suboptimal acquire gives an image, and the present says RECONFIGURE. */
    forced.acquire = VK_SUBOPTIMAL_KHR;
    CHECK(acquire(rig, &image) == 0 && submit(rig, image) == 0, "suboptimal acquire");
    CHECK(present(rig, GPU_SWAPCHAIN_STATUS_RECONFIGURE) == 0, "suboptimal");
    CHECK(configure(rig, rig->width, rig->height) == 0, "configure");

    forced.acquire = VK_ERROR_OUT_OF_DATE_KHR;
    image = POISON(GpuTexture);
    CHECK_OK(gpu_swapchain_acquire(rig->swapchain, &image, &status));
    CHECK(status == GPU_SWAPCHAIN_STATUS_RECONFIGURE && image == NULL, "out-of-date acquire: %d", (int)status);
    CHECK(configure(rig, rig->width, rig->height) == 0, "configure");

    CHECK(acquire(rig, &image) == 0 && submit(rig, image) == 0, "frame");
    forced.present = VK_ERROR_OUT_OF_DATE_KHR;
    CHECK(present(rig, GPU_SWAPCHAIN_STATUS_RECONFIGURE) == 0, "out-of-date present");
    CHECK(configure(rig, rig->width, rig->height) == 0 && frames(rig, 3) == 0, "after out of date");

    CHECK(acquire(rig, &image) == 0 && submit(rig, image) == 0, "frame");
    forced.present = VK_SUBOPTIMAL_KHR;
    CHECK(present(rig, GPU_SWAPCHAIN_STATUS_RECONFIGURE) == 0, "suboptimal present");
    CHECK(configure(rig, rig->width, rig->height) == 0 && frames(rig, 3) == 0, "after suboptimal");
    return expect_errors(rig, 0);
}

/* GPU-081: a surface without area, and records that cannot be used. */
static int surface_records(Rig *rig) {
    VkSurfaceCapabilitiesKHR capabilities = {.minImageCount = 2,
                                             .currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
                                             .supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR};
    forced.capabilities = &capabilities; /* every extent 0 */
    const uint32_t made = forced.swapchains_made;
    CHECK_OK(gpu_swapchain_configure(rig->swapchain, rig->width, rig->height));
    CHECK(forced.swapchains_made == made, "a swapchain was made at 0x0");
    GpuSwapchainInfo info = {1, 1, 1};
    CHECK_OK(gpu_swapchain_get_info(rig->swapchain, &info));
    CHECK(info.width == 0 && info.height == 0, "%ux%u without area", info.width, info.height);
    GpuTexture *image = POISON(GpuTexture);
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_NONE;
    CHECK_OK(gpu_swapchain_acquire(rig->swapchain, &image, &status));
    CHECK(status == GPU_SWAPCHAIN_STATUS_RECONFIGURE && image == NULL, "acquire without area: %d", (int)status);
    CHECK(expect_errors(rig, 0) == 0, "no area");

    capabilities.minImageCount = UINT32_MAX;
    EXPECT(gpu_swapchain_configure(rig->swapchain, rig->width, rig->height), ENGINE_RESULT_NOT_SUPPORTED);
    EXPECT(gpu_swapchain_get_info(rig->swapchain, &info), ENGINE_RESULT_INVALID_STATE);
    forced.capabilities = NULL;
    CHECK(expect_errors(rig, 1) == 0, "hostile count");
    CHECK(configure(rig, rig->width, rig->height) == 0 && frames(rig, 3) == 0, "after it");
    return 0;
}

/* X11: a real size change, then a window that is not shown. */
static int x11_window(Rig *rig) {
    CHECK(forced.display != NULL, "the Xlib surface was not seen");
    XResizeWindow(forced.display, forced.window, rig->width / 2, rig->height / 2);
    XSync(forced.display, False);
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_READY;
    for (int i = 0; i < 60 && status != GPU_SWAPCHAIN_STATUS_RECONFIGURE; i++) {
        pump(rig);
        GpuTexture *image = NULL;
        CHECK_OK(gpu_swapchain_acquire(rig->swapchain, &image, &status));
        if (status == GPU_SWAPCHAIN_STATUS_READY) {
            CHECK(submit(rig, image) == 0, "submit");
            CHECK_OK(gpu_swapchain_present(rig->swapchain, &status));
        }
    }
    CHECK(status == GPU_SWAPCHAIN_STATUS_RECONFIGURE, "no RECONFIGURE after a size change");
    CHECK(configure(rig, rig->width / 2, rig->height / 2) == 0 && frames(rig, 5) == 0, "at the new size");
    GpuSwapchainInfo info;
    CHECK_OK(gpu_swapchain_get_info(rig->swapchain, &info));
    CHECK(info.width == rig->width / 2 && info.height == rig->height / 2, "%ux%u", info.width, info.height);

    XUnmapWindow(forced.display, forced.window);
    XSync(forced.display, False);
    for (int i = 0; i < 10; i++) {
        pump(rig);
        GpuTexture *image = NULL;
        const uint64_t start = now_ns();
        CHECK_OK(gpu_swapchain_acquire(rig->swapchain, &image, &status));
        CHECK(now_ns() - start < ACQUIRE_LIMIT_NS, "acquire on a hidden window took too long");
        if (status == GPU_SWAPCHAIN_STATUS_READY) {
            CHECK(submit(rig, image) == 0, "submit");
            CHECK_OK(gpu_swapchain_present(rig->swapchain, &status));
        }
    }
    XMapWindow(forced.display, forced.window);
    XSync(forced.display, False);
    printf("x11 resize and hidden window: checked\n");
    return expect_errors(rig, 0);
}

/* GPU-088: the callback paces presents; without the wait MAILBOX makes
 * thousands a second. The headless Weston repaints about 60 times a second. */
static int paced(Rig *rig) {
    CHECK(configure(rig, rig->width, rig->height) == 0, "configure");
    const uint64_t start = now_ns();
    uint32_t presents = 0;
    while (now_ns() - start < SECOND_NS) {
        CHECK(frame(rig) == 0, "frame");
        presents++;
    }
    printf("presents in one second: %u\n", presents);
    CHECK(presents >= 5 && presents <= 150, "%u presents in one second", presents);
    return expect_errors(rig, 0);
}

/* GPU-088: no callback, so SKIPPED within the bound, and presentation resumes
 * with the callbacks. */
static int stopped_compositor(Rig *rig) {
    CHECK(frames(rig, 3) == 0, "frames");
    CHECK(kill(weston, SIGSTOP) == 0, "SIGSTOP");
    int stopped = 0;
    CHECK(waitpid(weston, &stopped, WUNTRACED) == weston && WIFSTOPPED(stopped), "weston did not stop");

    int skipped = 0;
    /* One callback may have been sent before the stop. */
    for (int i = 0; i < 4 && skipped < 2; i++) {
        GpuTexture *image = POISON(GpuTexture);
        GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_NONE;
        const uint64_t start = now_ns();
        CHECK_OK(gpu_swapchain_acquire(rig->swapchain, &image, &status));
        const uint64_t took = now_ns() - start;
        CHECK(took < ACQUIRE_LIMIT_NS, "acquire took %llu ms", (unsigned long long)(took / MS_NS));
        if (status == GPU_SWAPCHAIN_STATUS_READY) {
            CHECK(submit(rig, image) == 0 && present(rig, GPU_SWAPCHAIN_STATUS_READY) == 0, "frame");
        } else {
            CHECK(status == GPU_SWAPCHAIN_STATUS_SKIPPED && image == NULL, "status %d", (int)status);
            CHECK(rig->surface->pacing.callback != NULL, "skipped without an outstanding callback");
            skipped++;
        }
        pump(rig);
    }
    CHECK(skipped == 2, "no SKIPPED while the compositor is stopped");

    CHECK(kill(weston, SIGCONT) == 0, "SIGCONT");
    CHECK(frames(rig, 5) == 0, "presenting again");
    printf("wayland stopped compositor: checked\n");
    return expect_errors(rig, 0);
}

/* GPU-072, GPU-014. Last: the loss is sticky. */
static int surface_loss(Rig *rig) {
    gpu_surface_destroy(rig->surface);
    CHECK(expect_errors(rig, 1) == 0, "destroying a surface with a swapchain");

    GpuTexture *image = NULL;
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_NONE;
    CHECK(acquire(rig, &image) == 0 && submit(rig, image) == 0, "frame");
    forced.present = VK_ERROR_SURFACE_LOST_KHR;
    EXPECT(gpu_swapchain_present(rig->swapchain, &status), ENGINE_RESULT_NOT_SUPPORTED);
    EXPECT(gpu_swapchain_present(rig->swapchain, &status), ENGINE_RESULT_INVALID_STATE);
    EXPECT(gpu_swapchain_acquire(rig->swapchain, &image, &status), ENGINE_RESULT_NOT_SUPPORTED);
    EXPECT(gpu_swapchain_configure(rig->swapchain, rig->width, rig->height), ENGINE_RESULT_NOT_SUPPORTED);
    GpuSwapchainInfo info;
    CHECK_OK(gpu_swapchain_get_info(rig->swapchain, &info));
    CHECK(submit(rig, NULL) == 0, "the device is not lost");
    return expect_errors(rig, 1);
}

/* GPU-016, on a fresh surface and device. */
static int device_loss(Rig *rig, GpuAdapter *adapter) {
    CHECK_OK(gpu_surface_create(&rig->surface, rig->instance, engine_default_allocator(), rig->window));
    CHECK_OK(gpu_device_create(&rig->device, adapter, engine_default_allocator()));
    CHECK(open_swapchain(rig) == 0 && configure(rig, rig->width, rig->height) == 0, "swapchain");
    gpu_vk_device_set_lost(rig->device, VK_ERROR_DEVICE_LOST);
    GpuTexture *image = POISON(GpuTexture);
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_READY;
    EXPECT(gpu_swapchain_acquire(rig->swapchain, &image, &status), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(image == NULL && status == GPU_SWAPCHAIN_STATUS_NONE, "outs not reset");
    EXPECT(gpu_swapchain_configure(rig->swapchain, rig->width, rig->height), ENGINE_RESULT_NOT_SUPPORTED);
    GpuSwapchainInfo info;
    CHECK_OK(gpu_swapchain_get_info(rig->swapchain, &info));
    gpu_swapchain_destroy(rig->swapchain);
    gpu_device_destroy(rig->device);
    gpu_surface_destroy(rig->surface);
    CHECK(rig->tracker.live_count == 0, "a lost device's swapchain leaks");
    return expect_errors(rig, 1);
}

static int run(Rig *rig) {
    CHECK_OK(gpu_surface_create(&rig->surface, rig->instance, engine_default_allocator(), rig->window));
    const bool wayland = rig->surface->type == GPU_VK_SURFACE_WAYLAND;
    const char *name = wayland ? "WAYLAND" : "X11";
    char expected[32];
    snprintf(expected, sizeof expected, "surface created: %s", name);
    CHECK(strcmp(rig->log->last, expected) == 0, "logged \"%s\"", rig->log->last);
    CHECK(wayland == (weston > 0), "the surface's type is not the session's");
    printf("native window type: %s\n", name); /* tools/ci/window-conformance.sh */
    fflush(stdout);

    GpuAdapter *adapter = NULL;
    for (uint32_t i = 0; !adapter && i < gpu_instance_get_adapter_count(rig->instance); i++) {
        bool usable = false;
        CHECK(gpu_test_probe(gpu_instance_get_adapter(rig->instance, i), &usable) == 0, "probe");
        adapter = usable ? gpu_instance_get_adapter(rig->instance, i) : NULL;
    }
    CHECK(adapter != NULL, "no adapter makes a device");
    CHECK_OK(gpu_device_create(&rig->device, adapter, engine_default_allocator()));
    rig->queue = gpu_device_get_queue(rig->device);
    CHECK_OK(gpu_command_buffer_create(&rig->cmd, rig->device, engine_default_allocator()));
    CHECK_OK(platform_window_get_framebuffer_size(rig->window, &rig->width, &rig->height));
    CHECK(rig->width >= 2 && rig->height >= 2, "the window has no size");

    CHECK(null_arguments(rig) == 0, "null_arguments");
    CHECK(creation(rig) == 0, "creation");
    CHECK(misuse(rig) == 0, "misuse");
    CHECK(many_frames(rig) == 0, "many_frames");
    CHECK(driver_results(rig) == 0, "driver_results");
    CHECK(surface_records(rig) == 0, "surface_records");
    if (wayland) {
        CHECK(paced(rig) == 0, "paced");
        CHECK(stopped_compositor(rig) == 0, "stopped_compositor");
    } else {
        CHECK(x11_window(rig) == 0, "x11_window");
    }
    CHECK(surface_loss(rig) == 0, "surface_loss");

    gpu_swapchain_destroy(rig->swapchain);
    CHECK(rig->tracker.live_count == 0 && rig->tracker.foreign_frees == 0, "the swapchain leaks");
    gpu_command_buffer_destroy(rig->cmd);
    gpu_device_destroy(rig->device);
    gpu_surface_destroy(rig->surface);
    CHECK(expect_errors(rig, 0) == 0, "teardown");
    return device_loss(rig, adapter);
}

int main(void) {
    GpuTestLog log = {0};
    /* INFO, unlike gpu_test_log_init: the surface's type is logged at it. */
    log.sink = (EngineLogSink){gpu_test_log_write, NULL, &log, ENGINE_LOG_LEVEL_INFO};
    if (engine_log_init(&log.logger, ENGINE_LOG_LEVEL_INFO) != ENGINE_RESULT_SUCCESS ||
        engine_log_add_sink(&log.logger, &log.sink) != ENGINE_RESULT_SUCCESS || start_weston() != 0) {
        stop_weston();
        return GPU_TEST_FAIL;
    }
    Rig rig = {.log = &log};
    rig.allocator = (EngineAllocator){tracked_alloc, tracked_free, &rig.tracker};
    const EngineResult result = platform_init(&rig.platform, engine_default_allocator(), &log.logger);
    if (result != ENGINE_RESULT_SUCCESS) {
        stop_weston();
        const char *declared = getenv("NAYLA_TEST_NO_DISPLAY");
        if (result == ENGINE_RESULT_NOT_SUPPORTED && declared && strcmp(declared, "1") == 0) {
            printf("skip: no display and NAYLA_TEST_NO_DISPLAY=1\n");
            return GPU_TEST_SKIP;
        }
        fprintf(stderr, "✗ FAIL: platform_init returned %s\n", engine_result_name(result));
        return GPU_TEST_FAIL;
    }
    const PlatformWindowDesc desc = {.title = "gpu_present", .width = 320, .height = 240};
    int status = GPU_TEST_FAIL;
    if (platform_window_create(&rig.window, rig.platform, engine_default_allocator(), &desc) ==
        ENGINE_RESULT_SUCCESS) {
        status = gpu_test_open(&rig.instance, &log);
        if (status == GPU_TEST_PASS) {
            status = run(&rig);
        }
        /* A failed run leaves its objects to the process's end: destroying them
         * in order is what the passing run does. */
        if (status == GPU_TEST_PASS) {
            gpu_instance_destroy(rig.instance);
            platform_window_destroy(rig.window);
            platform_shutdown(rig.platform);
        }
    } else {
        fprintf(stderr, "✗ FAIL: platform_window_create\n");
    }
    stop_weston();
    return gpu_test_verdict(&log, status);
}
