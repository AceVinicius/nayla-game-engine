/* contract/gpu_surface: a surface from a real window of this session, X11 or
 * Wayland (GPU-070, GPU-071, GPU-088). Linux, Vulkan backend. The window system
 * is the platform's choice (NAYLA_LINUX_WINDOW_SYSTEM forces it); the program
 * learns it from the backend's log, without native.h.
 *
 * Skips (77) only as the platform and GPU tests do: no display with
 * NAYLA_TEST_NO_DISPLAY=1, or no adapter with NAYLA_TEST_NO_GPU=1. */

#include <time.h>

#include <wayland-client.h>

#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/surface.h"
#include "src/platform/api.h"
#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"

/* 64 bits: PACING_LIMIT_NS does not fit in 32. */
#define MS_NS UINT64_C(1000000)
/* The bound asked of a wait that nothing ends, and what it may take at most. */
#define PACING_BOUND_NS (200u * MS_NS)
#define PACING_LIMIT_NS (5000u * MS_NS)

static uint64_t now_ns(void) {
    struct timespec now = {0};
    (void)timespec_get(&now, TIME_UTC);
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

/* INFO, unlike gpu_test_log_init: the surface's type is logged at it. */
static int log_init(GpuTestLog *log) {
    log->sink = (EngineLogSink){gpu_test_log_write, NULL, log, ENGINE_LOG_LEVEL_INFO};
    CHECK_OK(engine_log_init(&log->logger, ENGINE_LOG_LEVEL_INFO));
    CHECK_OK(engine_log_add_sink(&log->logger, &log->sink));
    return 0;
}

/* The type the backend logged for the surface it just created (GPU-070), and
 * the line tools/ci/window-conformance.sh reads. */
static int logged_type(const GpuTestLog *log, const GpuSurface *surface) {
    const bool wayland = surface->type == GPU_VK_SURFACE_WAYLAND;
    const char *name = wayland ? "WAYLAND" : "X11";
    char expected[32];
    snprintf(expected, sizeof expected, "surface created: %s", name);
    CHECK(strcmp(log->last, expected) == 0, "logged \"%s\", expected \"%s\"", log->last, expected);
    const char *forced = getenv("NAYLA_LINUX_WINDOW_SYSTEM");
    if (forced && forced[0] != '\0') {
        CHECK(strcmp(forced, wayland ? "wayland" : "x11") == 0, "%s was forced, the surface is %s", forced, name);
    }
    printf("native window type: %s\n", name);
    fflush(stdout);
    return 0;
}

static int refused_again(GpuInstance *instance, const PlatformWindow *window) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    GpuSurface *second = POISON(GpuSurface);
    EXPECT(gpu_surface_create(&second, instance, &allocator, window), ENGINE_RESULT_INVALID_STATE);
    CHECK(second == NULL && tracker.allocs == 0, "a second surface of one window: out or allocation");
    return 0;
}

/* GPU-013: a failed allocation leaves nothing, the window included. */
static int out_of_memory(GpuInstance *instance, const PlatformWindow *window) {
    Tracker tracker = {.fail_at = 1};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    GpuSurface *surface = POISON(GpuSurface);
    EXPECT(gpu_surface_create(&surface, instance, &allocator, window), ENGINE_RESULT_OUT_OF_MEMORY);
    CHECK(surface == NULL && tracker.allocs == 1 && tracker.live_count == 0, "a failed allocation");
    return 0;
}

/* GPU-071, GPU-015, GPU-016. */
static int presentation(GpuAdapter *adapter, const GpuSurface *surface, const Tracker *tracker, GpuTestLog *log) {
    Tracker device_tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &device_tracker};
    GpuDevice *device = NULL;
    CHECK_OK(gpu_device_create(&device, adapter, &allocator));
    GpuCapabilities capabilities = {0};
    CHECK_OK(gpu_device_get_capabilities(device, &capabilities));
    CHECK((capabilities.flags & GPU_CAPABILITY_PRESENT) != 0, "the device cannot present at all");

    const uint32_t allocs = tracker->allocs, device_allocs = device_tracker.allocs;
    bool can = false;
    CHECK_OK(gpu_device_can_present(device, surface, &can));
    CHECK(can, "the device does not present to this surface");
    CHECK(tracker->allocs == allocs && device_tracker.allocs == device_allocs, "the query allocated");
    printf("presentation supported: yes\n");

    EXPECT(gpu_device_can_present(device, surface, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    can = true;
    EXPECT(gpu_device_can_present(NULL, surface, &can), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(!can, "out not reset for a NULL device");
    can = true;
    EXPECT(gpu_device_can_present(device, NULL, &can), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(!can, "out not reset for a NULL surface");

    device->capabilities.flags &= ~GPU_CAPABILITY_PRESENT;
    can = true;
    CHECK_OK(gpu_device_can_present(device, surface, &can));
    CHECK(!can, "a device without the capability presents");
    device->capabilities.flags = capabilities.flags;

    const uint32_t errors = log->errors;
    gpu_vk_device_set_lost(device, VK_ERROR_DEVICE_LOST);
    can = true;
    EXPECT(gpu_device_can_present(device, surface, &can), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(!can, "out not reset on a lost device");
    CHECK(log->errors == errors + GPU_TEST_ERROR_RECORDS, "the loss logged %u errors",
          (unsigned)(log->errors - errors));
    log->errors = errors; /* expected */

    gpu_device_destroy(device);
    CHECK(device_tracker.live_count == 0 && device_tracker.foreign_frees == 0, "the device leaks");
    return 0;
}

static int usable_adapter(GpuInstance *instance, GpuAdapter **out) {
    GpuAdapter *adapter = NULL;
    for (uint32_t i = 0; !adapter && i < gpu_instance_get_adapter_count(instance); i++) {
        bool usable = false;
        CHECK(gpu_test_probe(gpu_instance_get_adapter(instance, i), &usable) == 0, "probe");
        adapter = usable ? gpu_instance_get_adapter(instance, i) : NULL;
    }
    CHECK(adapter != NULL, "no adapter makes a device");
    *out = adapter;
    return 0;
}

/* GPU-015: a device and a surface of different instances. */
static int other_instance(const GpuSurface *surface, GpuTestLog *log) {
    GpuInstance *instance = NULL;
    CHECK(gpu_test_open(&instance, log) == GPU_TEST_PASS, "a second instance");
    GpuAdapter *adapter = NULL;
    CHECK(usable_adapter(instance, &adapter) == 0, "usable_adapter");
    GpuDevice *device = NULL;
    CHECK_OK(gpu_device_create(&device, adapter, engine_default_allocator()));
    bool can = true;
    EXPECT(gpu_device_can_present(device, surface, &can), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(!can, "out not reset for a surface of another instance");
    gpu_device_destroy(device);
    gpu_instance_destroy(instance);
    return 0;
}

static void synced(void *data, struct wl_callback *callback, uint32_t serial) {
    (void)serial;
    *(bool *)data = true;
    wl_callback_destroy(callback);
}

static const struct wl_callback_listener synced_listener = {.done = synced};

/* A wait that nothing ends says "not due", within the bound. */
static int not_due(GpuVkWaylandPacing *pacing) {
    const uint64_t start = now_ns();
    CHECK(!gpu_vk_wayland_pacing_wait(pacing, PACING_BOUND_NS), "a frame is due without a commit");
    const uint64_t took = now_ns() - start;
    CHECK(took < PACING_LIMIT_NS, "the wait took %llu ms", (unsigned long long)(took / MS_NS));
    CHECK(pacing->callback != NULL, "the outstanding callback is gone");
    return 0;
}

/* GPU-088. The commit that the driver makes when it presents is made here by
 * the test; the backend never commits. */
static int pacing_waits(Platform *platform, GpuSurface *surface) {
    GpuVkWaylandPacing *pacing = &surface->pacing;
    CHECK(gpu_vk_wayland_pacing_wait(pacing, 0), "not due with nothing requested");
    CHECK(gpu_vk_wayland_pacing_request(pacing), "request");
    CHECK(!gpu_vk_wayland_pacing_wait(pacing, 0), "due at once");
    CHECK(not_due(pacing) == 0, "not_due");

    /* The platform's events arrive on the display's default queue. This one is
     * the test's own, which it can cause at will: the wait reads the connection
     * but must not dispatch it, and platform_pump_events must. */
    bool arrived = false;
    struct wl_callback *sync = wl_display_sync(pacing->display);
    CHECK(sync != NULL, "wl_display_sync");
    CHECK(wl_callback_add_listener(sync, &synced_listener, &arrived) == 0, "listener");
    CHECK(not_due(pacing) == 0, "not_due");
    CHECK(!arrived, "the wait dispatched the platform's queue");
    platform_pump_events(platform);
    CHECK(arrived, "the event did not arrive through platform_pump_events");

    wl_surface_commit(pacing->wrapper);
    CHECK(gpu_vk_wayland_pacing_wait(pacing, PACING_LIMIT_NS), "not due after a commit");
    CHECK(pacing->callback == NULL, "the callback is still outstanding");

    CHECK(gpu_vk_wayland_pacing_request(pacing), "request");
    CHECK(gpu_vk_wayland_pacing_request(pacing), "a second request");
    gpu_vk_wayland_pacing_drop(pacing);
    CHECK(gpu_vk_wayland_pacing_wait(pacing, 0), "not due after a drop");
    /* Left outstanding: destroying the surface drops it. */
    CHECK(gpu_vk_wayland_pacing_request(pacing), "request");
    printf("wayland pacing: checked\n");
    return 0;
}

/* GPU-070: two windows, and the older surface is destroyed first. */
static int two_surfaces(Platform *platform, GpuInstance *instance, const PlatformWindow *first_window,
                        const PlatformWindowDesc *desc) {
    PlatformWindow *second_window = NULL;
    CHECK_OK(platform_window_create(&second_window, platform, engine_default_allocator(), desc));
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    GpuSurface *first = NULL, *second = NULL;
    CHECK_OK(gpu_surface_create(&first, instance, &allocator, first_window));
    CHECK_OK(gpu_surface_create(&second, instance, &allocator, second_window));
    gpu_surface_destroy(first);
    CHECK(refused_again(instance, second_window) == 0, "refused_again");
    CHECK_OK(gpu_surface_create(&first, instance, &allocator, first_window));
    gpu_surface_destroy(second);
    gpu_surface_destroy(first);
    CHECK(tracker.allocs == 3 && tracker.live_count == 0 && tracker.foreign_frees == 0, "surfaces leak");
    platform_window_destroy(second_window);
    return 0;
}

static int run(Platform *platform, const PlatformWindow *window, const PlatformWindowDesc *desc,
               GpuInstance **instance, GpuTestLog *log) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    GpuSurface *surface = NULL;
    CHECK_OK(gpu_surface_create(&surface, *instance, &allocator, window));
    CHECK(surface != NULL && tracker.live_count > 0, "the injected allocator holds nothing");
    CHECK(logged_type(log, surface) == 0, "logged_type");
    CHECK(refused_again(*instance, window) == 0, "refused_again");

    GpuAdapter *adapter = NULL;
    CHECK(usable_adapter(*instance, &adapter) == 0, "usable_adapter");
    CHECK(presentation(adapter, surface, &tracker, log) == 0, "presentation");
    CHECK(other_instance(surface, log) == 0, "other_instance");

    if (surface->type == GPU_VK_SURFACE_WAYLAND) {
        CHECK(pacing_waits(platform, surface) == 0, "pacing_waits");
    } else {
        printf("wayland pacing: not an X11 matter\n");
    }

    /* GPU-014: an instance with a live surface is leaked, and both still work. */
    const uint32_t errors = log->errors;
    gpu_instance_destroy(*instance);
    CHECK(log->errors == errors + GPU_TEST_ERROR_RECORDS, "destroying the instance logged %u errors",
          (unsigned)(log->errors - errors));
    log->errors = errors; /* expected */
    CHECK(refused_again(*instance, window) == 0, "refused_again");

    gpu_surface_destroy(surface);
    CHECK(tracker.live_count == 0 && tracker.foreign_frees == 0, "the surface leaks");
    CHECK(out_of_memory(*instance, window) == 0, "out_of_memory");
    CHECK(two_surfaces(platform, *instance, window, desc) == 0, "two_surfaces");
    return 0;
}

int main(void) {
    GpuTestLog log = {0};
    if (log_init(&log) != 0) {
        return GPU_TEST_FAIL;
    }
    Platform *platform = NULL;
    const EngineResult result = platform_init(&platform, engine_default_allocator(), &log.logger);
    if (result != ENGINE_RESULT_SUCCESS) {
        const char *declared = getenv("NAYLA_TEST_NO_DISPLAY");
        if (result == ENGINE_RESULT_NOT_SUPPORTED && declared && strcmp(declared, "1") == 0) {
            printf("skip: no display and NAYLA_TEST_NO_DISPLAY=1\n");
            return GPU_TEST_SKIP;
        }
        fprintf(stderr, "✗ FAIL: platform_init returned %s\n", engine_result_name(result));
        return GPU_TEST_FAIL;
    }
    const PlatformWindowDesc desc = {.title = "gpu_surface", .width = 320, .height = 240};
    PlatformWindow *window = NULL;
    if (platform_window_create(&window, platform, engine_default_allocator(), &desc) != ENGINE_RESULT_SUCCESS) {
        fprintf(stderr, "✗ FAIL: platform_window_create\n");
        platform_shutdown(platform);
        return GPU_TEST_FAIL;
    }
    GpuInstance *instance = NULL;
    int status = gpu_test_open(&instance, &log);
    if (status == GPU_TEST_PASS) {
        status = run(platform, window, &desc, &instance, &log);
        /* After a failed check a surface may still live; the run fails anyway. */
        gpu_instance_destroy(instance);
    }
    platform_window_destroy(window);
    platform_shutdown(platform);
    return gpu_test_verdict(&log, status);
}
