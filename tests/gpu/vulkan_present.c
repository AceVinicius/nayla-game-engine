/* contract/gpu_present: clear and present on a real window of this session
 * (GPU-080 .. GPU-089, gpu.md section 13), Vulkan backend. Here: the cases that
 * depend on no window system, and main. What one system adds, forced driver
 * results included, is in vulkan_present_<system>.c. Only ISO C, Vulkan and the
 * engine's headers here.
 *
 * Skips (77) only as the platform and GPU tests do. */

#include <time.h>

#include "tests/gpu/vulkan_present.h"

/* ------------------------------------------------------------------ helpers */

uint64_t now_ns(void) {
    struct timespec now = {0};
    (void)timespec_get(&now, TIME_UTC);
    return (uint64_t)now.tv_sec * SECOND_NS + (uint64_t)now.tv_nsec;
}

void pump(Rig *rig) {
    platform_pump_events(rig->platform);
    PlatformEvent event;
    while (platform_next_event(rig->platform, &event)) {
    }
}

int wait_for(Rig *rig, uint64_t value) {
    bool reached = false;
    CHECK_OK(gpu_queue_wait(rig->queue, value, 10 * SECOND_NS, &reached));
    CHECK(reached, "the submission did not finish");
    return 0;
}

/* Begins the next command buffer, waiting only if it is still in use. */
int begin(Rig *rig, GpuCommandBuffer **out) {
    const uint32_t i = rig->next;
    CHECK(rig->values[i] == 0 || wait_for(rig, rig->values[i]) == 0, "reuse");
    rig->values[i] = 0;
    CHECK_OK(gpu_cmd_begin(rig->cmd[i]));
    *out = rig->cmd[i];
    return 0;
}

/* Records nothing, or a clear of `image` between its two transitions, and
 * submits without waiting. */
int submit(Rig *rig, GpuTexture *image) {
    GpuCommandBuffer *cmd = NULL;
    CHECK(begin(rig, &cmd) == 0, "begin");
    if (image) {
        const GpuRenderPassDesc pass = {.color_target = image, .clear_color = {0.2f, 0.4f, 0.6f, 1.0f}};
        CHECK_OK(gpu_cmd_transition_texture(cmd, image, GPU_TEXTURE_STATE_PRESENT, GPU_TEXTURE_STATE_RENDER_TARGET));
        CHECK_OK(gpu_cmd_begin_render_pass(cmd, &pass));
        CHECK_OK(gpu_cmd_end_render_pass(cmd));
        CHECK_OK(gpu_cmd_transition_texture(cmd, image, GPU_TEXTURE_STATE_RENDER_TARGET, GPU_TEXTURE_STATE_PRESENT));
    }
    CHECK_OK(gpu_cmd_end(cmd));
    const uint64_t start = now_ns();
    CHECK_OK(gpu_queue_submit(rig->queue, cmd, &rig->last));
    rig->submit_ns = now_ns() - start;
    rig->values[rig->next] = rig->last;
    rig->next = (rig->next + 1) % COMMANDS;
    return 0;
}

/* The next image, through any number of SKIPPED, each within the bound. */
int acquire(Rig *rig, GpuTexture **image) {
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_SKIPPED;
    for (int i = 0; i < 20 && status == GPU_SWAPCHAIN_STATUS_SKIPPED; i++) {
        pump(rig);
        const uint64_t start = now_ns();
        CHECK_OK(gpu_swapchain_acquire(rig->swapchain, image, &status));
        CHECK(now_ns() - start < ACQUIRE_LIMIT_NS, "acquire took too long");
        CHECK((status == GPU_SWAPCHAIN_STATUS_READY) == (*image != NULL), "status %d and its image", (int)status);
    }
    CHECK(status == GPU_SWAPCHAIN_STATUS_READY, "no image in 20 acquires: status %d", (int)status);
    return 0;
}

int present(Rig *rig, GpuSwapchainStatus want) {
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_NONE;
    CHECK_OK(gpu_swapchain_present(rig->swapchain, &status));
    CHECK(status == want, "present reported %d, expected %d", (int)status, (int)want);
    return 0;
}

int frame(Rig *rig) {
    GpuTexture *image = NULL;
    CHECK(acquire(rig, &image) == 0 && submit(rig, image) == 0, "frame");
    return present(rig, GPU_SWAPCHAIN_STATUS_READY);
}

int frames(Rig *rig, int count) {
    for (int i = 0; i < count; i++) {
        CHECK(frame(rig) == 0, "frame %d", i);
    }
    return 0;
}

int configure(Rig *rig, uint32_t width, uint32_t height) {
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
int expect_errors(Rig *rig, uint32_t count) {
    CHECK(rig->log->errors == count * GPU_TEST_ERROR_RECORDS, "%u errors logged: %s", (unsigned)rig->log->errors,
          rig->log->last);
    rig->log->errors = 0;
    return 0;
}

int open_swapchain(Rig *rig) {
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

/* GPU-080: one more swapchain than the device holds is refused before anything
 * is allocated. The rig's own is one of them; a window has one surface, so each
 * of the others needs its own window. */
static int swapchain_limit(Rig *rig) {
    const PlatformWindowDesc desc = {.title = "gpu_present limit", .width = 64, .height = 64};
    PlatformWindow *windows[GPU_VK_MAX_SWAPCHAINS];
    GpuSurface *surfaces[GPU_VK_MAX_SWAPCHAINS];
    GpuSwapchain *swapchains[GPU_VK_MAX_SWAPCHAINS];
    const uint32_t last = GPU_VK_MAX_SWAPCHAINS - 1;
    for (uint32_t i = 0; i <= last; i++) {
        CHECK_OK(platform_window_create(&windows[i], rig->platform, engine_default_allocator(), &desc));
        CHECK_OK(gpu_surface_create(&surfaces[i], rig->instance, engine_default_allocator(), windows[i]));
    }
    for (uint32_t i = 0; i < last; i++) {
        CHECK_OK(gpu_swapchain_create(&swapchains[i], rig->device, engine_default_allocator(), surfaces[i]));
    }

    const uint32_t allocs = rig->tracker.allocs;
    GpuSwapchain *refused = POISON(GpuSwapchain);
    EXPECT(gpu_swapchain_create(&refused, rig->device, &rig->allocator, surfaces[last]),
           ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(refused == NULL && rig->tracker.allocs == allocs, "beyond the limit: out or allocation");
    gpu_swapchain_destroy(swapchains[0]);
    CHECK_OK(gpu_swapchain_create(&swapchains[last], rig->device, engine_default_allocator(), surfaces[last]));

    for (uint32_t i = 0; i <= last; i++) {
        if (i != 0) {
            gpu_swapchain_destroy(swapchains[i]);
        }
        gpu_surface_destroy(surfaces[i]);
        platform_window_destroy(windows[i]);
    }
    pump(rig);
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

    /* GPU-081: a refused configure changes nothing, so the image stays
     * acquired and is presented below without another configure. */
    EXPECT(gpu_swapchain_configure(rig->swapchain, 0, 0), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_swapchain_configure(rig->swapchain, 0, 1), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_swapchain_configure(rig->swapchain, UINT32_MAX, UINT32_MAX), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(expect_errors(rig, 0) == 0, "refused configure");

    gpu_texture_destroy(image);
    CHECK(expect_errors(rig, 1) == 0, "destroying a swapchain image");
    GpuCommandBuffer *cmd = NULL;
    CHECK(begin(rig, &cmd) == 0, "begin");
    EXPECT(gpu_cmd_transition_texture(cmd, image, GPU_TEXTURE_STATE_PRESENT, GPU_TEXTURE_STATE_COPY_SOURCE),
           ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK_OK(gpu_cmd_end(cmd));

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
    CHECK(!present_system.frames_checked || present_system.frames_checked() == 0, "frames_checked");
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

/* Configure and destroy right after a present, with no image acquired. */
static int after_present(Rig *rig) {
    CHECK(frames(rig, 3) == 0, "frames");
    CHECK(configure(rig, rig->width, rig->height) == 0 && frames(rig, 1) == 0, "configure");
    gpu_swapchain_destroy(rig->swapchain);
    CHECK(rig->tracker.live_count == 0, "the swapchain leaks");
    CHECK(open_swapchain(rig) == 0 && configure(rig, rig->width, rig->height) == 0, "reopen");
    return expect_errors(rig, 0);
}

/* Asked of the driver, not of the backend: all that present fences need, in
 * one form. */
static bool driver_offers_present_fences(VkPhysicalDevice device) {
    static VkExtensionProperties instance[512], own[512];
    uint32_t instance_count = 512, own_count = 512;
    if (vkEnumerateInstanceExtensionProperties(NULL, &instance_count, instance) < VK_SUCCESS ||
        vkEnumerateDeviceExtensionProperties(device, NULL, &own_count, own) < VK_SUCCESS) {
        return false;
    }
    bool capabilities2 = false, surface[2] = {false}, swapchain[2] = {false};
    for (uint32_t i = 0; i < instance_count; i++) {
        capabilities2 |= strcmp(instance[i].extensionName, "VK_KHR_get_surface_capabilities2") == 0;
        surface[0] |= strcmp(instance[i].extensionName, "VK_KHR_surface_maintenance1") == 0;
        surface[1] |= strcmp(instance[i].extensionName, "VK_EXT_surface_maintenance1") == 0;
    }
    for (uint32_t i = 0; i < own_count; i++) {
        swapchain[0] |= strcmp(own[i].extensionName, "VK_KHR_swapchain_maintenance1") == 0;
        swapchain[1] |= strcmp(own[i].extensionName, "VK_EXT_swapchain_maintenance1") == 0;
    }
    if (!capabilities2 || !((surface[0] && swapchain[0]) || (surface[1] && swapchain[1]))) {
        return false;
    }
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                          .pNext = &maintenance};
    vkGetPhysicalDeviceFeatures2(device, &features);
    return maintenance.swapchainMaintenance1 == VK_TRUE;
}

/* ------------------------------------------------------- the window (GPU-086) */

#define HIDDEN_FRAMES 30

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
        platform_wait_events(rig->platform, 10 * MS_NS);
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

static int resized(Rig *rig, const TestWindow *driver, void *window) {
    uint32_t presented = 0;
    driver->resize(window, rig->width / 2, rig->height / 2);
    CHECK(size_becomes(rig, rig->width / 2, rig->height / 2) == 0, "resize");
    /* Still configured at the old size. */
    CHECK(timed_frames(rig, &presented) == 0, "before configure");
    CHECK(configured_at(rig, rig->width / 2, rig->height / 2) == 0, "at the new size");
    CHECK(timed_frames(rig, &presented) == 0 && presented > 0, "after configure: %u presented", presented);
    driver->resize(window, rig->width, rig->height);
    CHECK(size_becomes(rig, rig->width, rig->height) == 0, "resize back");
    return configured_at(rig, rig->width, rig->height);
}

static int minimized(Rig *rig, const TestWindow *driver, void *window) {
    uint32_t presented = 0;
    driver->minimize(window);
    CHECK(size_becomes(rig, 0, 0) == 0, "minimize");
    CHECK(driver->minimized(window), "not minimized");
    CHECK(timed_frames(rig, &presented) == 0, "minimized");
    GpuSwapchainInfo info = {0};
    CHECK_OK(gpu_swapchain_get_info(rig->swapchain, &info)); /* still configured */
    printf("minimized window: %u presented\n", presented);
    driver->restore(window);
    CHECK(size_becomes(rig, rig->width, rig->height) == 0, "restore");
    return configured_at(rig, rig->width, rig->height);
}

static int hidden(Rig *rig, const TestWindow *driver, void *window) {
    uint32_t presented = 0;
    driver->hide(window);
    pump(rig);
    CHECK(!driver->visible(window), "not hidden");
    CHECK(timed_frames(rig, &presented) == 0, "hidden");
    CHECK(!driver->visible(window), "shown again");
    CHECK(presented > 0, "nothing was presented on the hidden window");
    printf("hidden window: %u presented\n", presented);
    driver->show(window);
    pump(rig);
    CHECK(driver->visible(window), "not shown");
    return configured_at(rig, rig->width, rig->height);
}

int window_bounds(Rig *rig, const TestWindow *driver, void *window) {
    CHECK(resized(rig, driver, window) == 0, "resized");
    CHECK(minimized(rig, driver, window) == 0, "minimized");
    CHECK(hidden(rig, driver, window) == 0, "hidden");
    CHECK(frames(rig, 5) == 0, "visible again");
    printf("resize, minimized and hidden window: checked\n");
    return expect_errors(rig, 0);
}

/* Every case that presents; run once on each path. */
static int presenting(Rig *rig) {
    CHECK(misuse(rig) == 0, "misuse");
    CHECK(many_frames(rig) == 0, "many_frames");
    CHECK(!present_system.forced_results || present_system.forced_results(rig) == 0, "forced_results");
    CHECK(after_present(rig) == 0, "after_present");
    CHECK(!present_system.window_cases || present_system.window_cases(rig) == 0, "window_cases");
    return 0;
}

int open_objects(Rig *rig, GpuAdapter *adapter) {
    CHECK_OK(gpu_surface_create(&rig->surface, rig->instance, engine_default_allocator(), rig->window));
    CHECK_OK(gpu_device_create(&rig->device, adapter, engine_default_allocator()));
    rig->queue = gpu_device_get_queue(rig->device);
    for (uint32_t i = 0; i < COMMANDS; i++) {
        CHECK_OK(gpu_command_buffer_create(&rig->cmd[i], rig->device, engine_default_allocator()));
        rig->values[i] = 0;
    }
    rig->next = 0;
    if (present_system.device_opened) {
        present_system.device_opened();
    }
    return 0;
}

int close_objects(Rig *rig) {
    gpu_swapchain_destroy(rig->swapchain);
    CHECK(rig->tracker.live_count == 0 && rig->tracker.foreign_frees == 0, "the swapchain leaks");
    for (uint32_t i = 0; i < COMMANDS; i++) {
        bool reached = false;
        /* On a lost device there is nothing to wait for. */
        (void)!gpu_queue_wait(rig->queue, rig->values[i], 10 * SECOND_NS, &reached);
        gpu_command_buffer_destroy(rig->cmd[i]);
    }
    gpu_device_destroy(rig->device);
    gpu_surface_destroy(rig->surface);
    return 0;
}

int loss(Rig *rig, GpuAdapter *adapter, Loss kind, void (*force)(void)) {
    CHECK(open_objects(rig, adapter) == 0, "objects");
    CHECK(open_swapchain(rig) == 0 && configure(rig, rig->width, rig->height) == 0, "swapchain");
    GpuTexture *image = NULL;
    CHECK(acquire(rig, &image) == 0, "acquire");
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_READY;
    if (kind == DEVICE_LOST_IN_CONFIGURE) {
        CHECK(force != NULL, "nothing forces this loss");
        force(); /* found by the drain */
        EXPECT(gpu_swapchain_configure(rig->swapchain, rig->width, rig->height), ENGINE_RESULT_NOT_SUPPORTED);
        GpuSwapchainInfo info;
        EXPECT(gpu_swapchain_get_info(rig->swapchain, &info), ENGINE_RESULT_INVALID_STATE);
    } else {
        CHECK(submit(rig, image) == 0 && wait_for(rig, rig->last) == 0, "submit");
        if (kind == DEVICE_LOST_BEFORE_PRESENT) {
            gpu_vk_device_set_lost(rig->device, VK_ERROR_DEVICE_LOST);
        } else {
            rig->surface->lost = true;
        }
        EXPECT(gpu_swapchain_present(rig->swapchain, &status), ENGINE_RESULT_NOT_SUPPORTED);
        CHECK(status == GPU_SWAPCHAIN_STATUS_NONE, "status not reset");
        EXPECT(gpu_swapchain_present(rig->swapchain, &status), ENGINE_RESULT_INVALID_STATE);
        image = POISON(GpuTexture);
        status = GPU_SWAPCHAIN_STATUS_READY;
        EXPECT(gpu_swapchain_acquire(rig->swapchain, &image, &status), ENGINE_RESULT_NOT_SUPPORTED);
        CHECK(image == NULL && status == GPU_SWAPCHAIN_STATUS_NONE, "outs not reset");
        EXPECT(gpu_swapchain_configure(rig->swapchain, rig->width, rig->height), ENGINE_RESULT_NOT_SUPPORTED);
        GpuSwapchainInfo info;
        CHECK_OK(gpu_swapchain_get_info(rig->swapchain, &info));
    }
    CHECK(close_objects(rig) == 0, "close");
    return expect_errors(rig, kind == SURFACE_LOST_BEFORE_PRESENT ? 0 : 1);
}

static int run(Rig *rig) {
    CHECK_OK(gpu_surface_create(&rig->surface, rig->instance, engine_default_allocator(), rig->window));
    const char *name = present_system.type_name(rig->surface);
    CHECK(name != NULL, "type_name");
    char expected[32];
    snprintf(expected, sizeof expected, "surface created: %s", name);
    CHECK(strcmp(rig->log->last, expected) == 0, "logged \"%s\"", rig->log->last);
    printf("native window type: %s\n", name); /* tools/ci/window-conformance.sh */
    fflush(stdout);

    GpuAdapter *adapter = NULL;
    for (uint32_t i = 0; !adapter && i < gpu_instance_get_adapter_count(rig->instance); i++) {
        bool usable = false;
        CHECK(gpu_test_probe(gpu_instance_get_adapter(rig->instance, i), &usable) == 0, "probe");
        adapter = usable ? gpu_instance_get_adapter(rig->instance, i) : NULL;
    }
    CHECK(adapter != NULL, "no adapter makes a device");
    /* The surface made above only named the window system. */
    gpu_surface_destroy(rig->surface);
    CHECK(open_objects(rig, adapter) == 0, "objects");
    CHECK_OK(platform_window_get_framebuffer_size(rig->window, &rig->width, &rig->height));
    CHECK(rig->width >= 2 && rig->height >= 2, "the window has no size");

    CHECK(null_arguments(rig) == 0, "null_arguments");
    CHECK(creation(rig) == 0, "creation");
    CHECK(swapchain_limit(rig) == 0, "swapchain_limit");
    /* With present fences where the driver offers them, then on the same driver
     * with them forced off. */
    const bool offered = driver_offers_present_fences(rig->device->physical_device);
    CHECK(rig->device->present_fences == offered, "the driver %s present fences and the backend %s them",
          offered ? "offers" : "lacks", offered ? "does not use" : "uses");
    printf("present fences: %s\n", offered ? "active" : "SKIPPED, the driver lacks them");
    for (int pass = offered ? 0 : 1; pass < 2; pass++) {
        CHECK(configure(rig, rig->width, rig->height) == 0, "configure");
        rig->device->present_fences = pass == 0;
        if (present_system.pass_begin) {
            present_system.pass_begin();
        }
        CHECK(presenting(rig) == 0, "with present fences %s", pass == 0 ? "on" : "off");
        CHECK(!present_system.pass_checked || present_system.pass_checked(pass == 0) == 0, "pass_checked");
        printf("presenting, present fences %s: checked\n", pass == 0 ? "on" : "off");
    }
    rig->device->present_fences = offered;
    CHECK(!present_system.surface_lost || present_system.surface_lost(rig) == 0, "surface_lost");

    CHECK(close_objects(rig) == 0, "close");
    CHECK(expect_errors(rig, 0) == 0, "teardown");
    CHECK(!present_system.closed || present_system.closed() == 0, "closed");
    for (Loss kind = DEVICE_LOST_BEFORE_PRESENT; kind <= SURFACE_LOST_BEFORE_PRESENT; kind++) {
        CHECK(loss(rig, adapter, kind, NULL) == 0, "loss %d", (int)kind);
    }
    CHECK(!present_system.losses || present_system.losses(rig, adapter) == 0, "losses");
    return 0;
}

static void stop(void) {
    if (present_system.stop) {
        present_system.stop();
    }
}

int main(void) {
    GpuTestLog log = {0};
    /* INFO, unlike gpu_test_log_init: the surface's type is logged at it. */
    log.sink = (EngineLogSink){gpu_test_log_write, NULL, &log, ENGINE_LOG_LEVEL_INFO};
    if (engine_log_init(&log.logger, ENGINE_LOG_LEVEL_INFO) != ENGINE_RESULT_SUCCESS ||
        engine_log_add_sink(&log.logger, &log.sink) != ENGINE_RESULT_SUCCESS ||
        (present_system.start && present_system.start() != 0)) {
        stop();
        return GPU_TEST_FAIL;
    }
    Rig rig = {.log = &log};
    rig.allocator = (EngineAllocator){tracked_alloc, tracked_free, &rig.tracker};
    const EngineResult result = platform_init(&rig.platform, engine_default_allocator(), &log.logger);
    if (result != ENGINE_RESULT_SUCCESS) {
        stop();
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
            /* Judged before the platform, which may log about the connection
             * this test broke. */
            status = gpu_test_verdict(&log, status);
            platform_window_destroy(rig.window);
            platform_shutdown(rig.platform);
            stop();
            return status;
        }
    } else {
        fprintf(stderr, "✗ FAIL: platform_window_create\n");
    }
    stop();
    return gpu_test_verdict(&log, status);
}
