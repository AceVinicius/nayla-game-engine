/* contract/gpu_surface_native: native records a surface must refuse (GPU-070,
 * PLATFORM-071), on the Vulkan backend. This program supplies its own
 * platform_window_get_native and does not link a platform backend, so it lives
 * in tests/platform/, the one test directory that may include native.h
 * (PLAT-INV-2). Every record in this file is refused before the driver sees it,
 * so the pointers in it are never dereferenced; on macOS
 * test_gpu_surface_native_cocoa.m also checks a real view (GPU-073). */

#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"
#include "tests/platform/test_gpu_surface_native.h"

/* A non-NULL native object that does not exist. */
static char fake_object;
#define FAKE ((PlatformNativeObject *)(void *)&fake_object)

PlatformNativeWindow record;
static uint32_t record_reads;

EngineResult platform_window_get_native(const PlatformWindow *window, PlatformNativeWindow *out_native) {
    (void)window;
    record_reads++;
    *out_native = record;
    return ENGINE_RESULT_SUCCESS;
}

typedef struct {
    const char *name;
    PlatformNativeWindow record;
    EngineResult expected;
} Case;

/* One create call with `record`, which must end as named, allocating nothing. */
static int refused(GpuInstance *instance, const Case *item) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    record = item->record;
    const uint32_t reads = record_reads;
    GpuSurface *surface = POISON(GpuSurface);
    const EngineResult result = gpu_surface_create(&surface, instance, &allocator, WINDOW);
    CHECK(result == item->expected, "%s: %s, expected %s", item->name, engine_result_name(result),
          engine_result_name(item->expected));
    CHECK(surface == NULL, "%s: out not reset", item->name);
    CHECK(record_reads == reads + 1, "%s: the record was not read", item->name);
    CHECK(tracker.allocs == 0, "%s: allocated", item->name);
    return 0;
}

static int records(GpuInstance *instance) {
    const EngineResult invalid = ENGINE_RESULT_INVALID_ARGUMENT, unsupported = ENGINE_RESULT_NOT_SUPPORTED;
    const Case cases[] = {
        {"type NONE", {PLATFORM_NATIVE_WINDOW_NONE, FAKE, FAKE, 1}, unsupported},
        {"unknown type", {99, FAKE, FAKE, 1}, unsupported},
        {"negative type", {-1, FAKE, FAKE, 1}, unsupported},
#ifndef _WIN32
        /* Where WIN32 is built, the backend would use the handles. */
        {"WIN32", {PLATFORM_NATIVE_WINDOW_WIN32, FAKE, FAKE, 0}, unsupported},
#endif
        {"WIN32, NULL display", {PLATFORM_NATIVE_WINDOW_WIN32, NULL, FAKE, 0}, invalid},
        {"WIN32, NULL window", {PLATFORM_NATIVE_WINDOW_WIN32, FAKE, NULL, 0}, invalid},
#ifndef __APPLE__
        /* Where COCOA is built, the backend would use the pointer. */
        {"COCOA", {PLATFORM_NATIVE_WINDOW_COCOA, NULL, FAKE, 0}, unsupported},
#endif
        {"COCOA, NULL window", {PLATFORM_NATIVE_WINDOW_COCOA, NULL, NULL, 0}, invalid},
        {"X11, NULL display", {PLATFORM_NATIVE_WINDOW_X11, NULL, NULL, 1}, invalid},
        {"X11, zero window_id", {PLATFORM_NATIVE_WINDOW_X11, FAKE, NULL, 0}, invalid},
        {"X11, window_id above 32 bits", {PLATFORM_NATIVE_WINDOW_X11, FAKE, NULL, (uint64_t)UINT32_MAX + 1}, invalid},
        {"WAYLAND, NULL display", {PLATFORM_NATIVE_WINDOW_WAYLAND, NULL, FAKE, 0}, invalid},
        {"WAYLAND, NULL window", {PLATFORM_NATIVE_WINDOW_WAYLAND, FAKE, NULL, 0}, invalid},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        CHECK(refused(instance, &cases[i]) == 0, "%s", cases[i].name);
    }
    return 0;
}

/* GPU-070: a complete record of a type whose extension the driver lacks. */
static int driver_lacks(GpuInstance *instance) {
    const GpuVkSurfaceSystem *systems[GPU_VK_SURFACE_TYPE_COUNT];
    /* Element by element: MSVC warns (C4090) when an array of pointers to const
     * is passed as the void * of memcpy or memset. */
    for (size_t i = 0; i < GPU_VK_SURFACE_TYPE_COUNT; i++) {
        systems[i] = instance->surface_systems[i];
        if (i != GPU_VK_SURFACE_WIN32) {
            instance->surface_systems[i] = NULL;
        }
    }
    const Case cases[] = {
        {"X11 the driver lacks", {PLATFORM_NATIVE_WINDOW_X11, FAKE, NULL, 1}, ENGINE_RESULT_NOT_SUPPORTED},
        {"WAYLAND the driver lacks", {PLATFORM_NATIVE_WINDOW_WAYLAND, FAKE, FAKE, 0}, ENGINE_RESULT_NOT_SUPPORTED},
        {"WIN32 the driver lacks", {PLATFORM_NATIVE_WINDOW_WIN32, FAKE, FAKE, 0}, ENGINE_RESULT_NOT_SUPPORTED},
        {"COCOA the driver lacks", {PLATFORM_NATIVE_WINDOW_COCOA, NULL, FAKE, 0}, ENGINE_RESULT_NOT_SUPPORTED},
    };
    int status = 0;
    for (size_t i = 0; status == 0 && i < sizeof cases / sizeof cases[0]; i++) {
        status = refused(instance, &cases[i]);
    }
    for (size_t i = 0; i < GPU_VK_SURFACE_TYPE_COUNT; i++) {
        instance->surface_systems[i] = systems[i];
    }
    return status;
}

/* GPU-010, GPU-015: refused before the record is read. */
static int arguments(GpuInstance *instance) {
    const EngineAllocator *allocator = engine_default_allocator();
    Tracker tracker = {0};
    const EngineAllocator no_alloc = {NULL, tracked_free, &tracker};
    const EngineAllocator no_free = {tracked_alloc, NULL, &tracker};
    const EngineAllocator *bad[] = {NULL, &no_alloc, &no_free};
    record = (PlatformNativeWindow){PLATFORM_NATIVE_WINDOW_X11, FAKE, NULL, 1};
    const uint32_t reads = record_reads;

    EXPECT(gpu_surface_create(NULL, instance, allocator, WINDOW), ENGINE_RESULT_INVALID_ARGUMENT);
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        GpuSurface *surface = POISON(GpuSurface);
        EXPECT(gpu_surface_create(&surface, instance, bad[i], WINDOW), ENGINE_RESULT_INVALID_ARGUMENT);
        CHECK(surface == NULL, "out not reset for bad allocator %u", (unsigned)i);
    }
    GpuSurface *surface = POISON(GpuSurface);
    EXPECT(gpu_surface_create(&surface, NULL, allocator, WINDOW), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(surface == NULL, "out not reset for a NULL instance");
    surface = POISON(GpuSurface);
    EXPECT(gpu_surface_create(&surface, instance, allocator, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(surface == NULL, "out not reset for a NULL window");
    CHECK(record_reads == reads, "a rejected argument read the record");

    bool can = true;
    EXPECT(gpu_device_can_present(NULL, NULL, &can), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(!can, "out not reset");
    gpu_surface_destroy(NULL);
    return 0;
}

int main(void) {
    GpuTestLog log = {0};
    if (gpu_test_log_init(&log) != 0) {
        return GPU_TEST_FAIL;
    }
    GpuInstance *instance = NULL;
    int status = gpu_test_open(&instance, &log);
    if (status != GPU_TEST_PASS) {
        return status;
    }
    status = arguments(instance);
    if (status == 0) {
        status = records(instance);
    }
    if (status == 0) {
        status = driver_lacks(instance);
    }
#ifdef __APPLE__
    if (status == 0) {
        status = cocoa_cases(instance, &log);
    }
#endif
    gpu_instance_destroy(instance);
    if (status == 0) {
        printf("%u native records refused\n", (unsigned)record_reads);
    }
    return gpu_test_verdict(&log, status);
}
