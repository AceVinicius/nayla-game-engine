/* contract/gpu_surface: a surface from a real window of this session (GPU-070,
 * GPU-071), Vulkan backend. The window system is the platform's choice; the
 * program learns it from the backend's log, without native.h. Here: the cases
 * that depend on no window system, and main; the rest is in
 * vulkan_surface_<system>.c. Only ISO C, Vulkan and the engine's headers here.
 *
 * Skips (77) only as the platform and GPU tests do: no display with
 * NAYLA_TEST_NO_DISPLAY=1, or no adapter with NAYLA_TEST_NO_GPU=1. */

#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/surface.h"
#include "src/platform/api.h"
#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"
#include "tests/gpu/vulkan_surface.h"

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
    const char *name = surface_test_type_name(surface);
    CHECK(name != NULL, "surface_test_type_name");
    char expected[32];
    snprintf(expected, sizeof expected, "surface created: %s", name);
    CHECK(strcmp(log->last, expected) == 0, "logged \"%s\", expected \"%s\"", log->last, expected);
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

    CHECK(surface_test_system(platform, surface) == 0, "surface_test_system");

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
