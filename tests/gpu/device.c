/* contract/gpu_device: device, capabilities and queue (GPU-010, GPU-013 ..
 * GPU-015, GPU-030 .. GPU-032, GPU-061) on the selected backend. Written
 * against gpu/api.h only. */

#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"

/* Needs no GPU, so it never skips. */
static int arguments(void) {
    const EngineAllocator *allocator = engine_default_allocator();
    GpuDevice *device = POISON(GpuDevice);
    EXPECT(gpu_device_create(&device, NULL, allocator), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(device == NULL, "out not reset for a NULL adapter");

    GpuCapabilities capabilities = {UINT64_MAX, UINT32_MAX, UINT32_MAX};
    EXPECT(gpu_device_get_capabilities(NULL, &capabilities), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(capabilities.max_buffer_size == 0 && capabilities.max_texture_dimension_2d == 0 && capabilities.flags == 0,
          "capabilities not zeroed");
    CHECK(gpu_device_get_queue(NULL) == NULL, "a queue from NULL");
    bool reached = true;
    EXPECT(gpu_queue_wait(NULL, 0, 0, &reached), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(!reached, "reached not reset for a NULL queue");
    gpu_device_destroy(NULL);
    return 0;
}

static int rejected(GpuAdapter *adapter) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    EngineAllocator no_alloc = {NULL, tracked_free, &tracker};
    EngineAllocator no_free = {tracked_alloc, NULL, &tracker};
    const EngineAllocator *bad[] = {NULL, &no_alloc, &no_free};
    EXPECT(gpu_device_create(NULL, adapter, &allocator), ENGINE_RESULT_INVALID_ARGUMENT);
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        GpuDevice *device = POISON(GpuDevice);
        EXPECT(gpu_device_create(&device, adapter, bad[i]), ENGINE_RESULT_INVALID_ARGUMENT);
        CHECK(device == NULL, "out not reset for bad allocator %u", (unsigned)i);
    }
    CHECK(tracker.allocs == 0, "a rejected argument allocated");
    return 0;
}

static int queries(GpuDevice *device) {
    GpuCapabilities first = {0}, second = {0};
    CHECK_OK(gpu_device_get_capabilities(device, &first));
    CHECK_OK(gpu_device_get_capabilities(device, &second));
    CHECK(first.max_buffer_size > 0 && first.max_buffer_size <= INT64_MAX, "max_buffer_size %llu",
          (unsigned long long)first.max_buffer_size);
    CHECK(first.max_texture_dimension_2d > 0 && first.max_texture_dimension_2d % 64 == 0, "max dimension %u",
          (unsigned)first.max_texture_dimension_2d);
    CHECK((first.flags & ~GPU_CAPABILITY_PRESENT) == GPU_CAPABILITY_SHADER_SPIRV, "unknown flags 0x%x", (unsigned)first.flags);
    CHECK(first.max_buffer_size == second.max_buffer_size &&
              first.max_texture_dimension_2d == second.max_texture_dimension_2d && first.flags == second.flags,
          "the capabilities changed");
    EXPECT(gpu_device_get_capabilities(device, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    printf("max buffer %llu, max dimension %u, present %u\n", (unsigned long long)first.max_buffer_size,
           (unsigned)first.max_texture_dimension_2d, (unsigned)(first.flags & GPU_CAPABILITY_PRESENT));

    GpuQueue *queue = gpu_device_get_queue(device);
    CHECK(queue != NULL && gpu_device_get_queue(device) == queue, "the queue changed");
    const uint64_t timeouts[] = {0, UINT64_MAX};
    for (size_t i = 0; i < sizeof timeouts / sizeof timeouts[0]; i++) {
        bool reached = false;
        CHECK_OK(gpu_queue_wait(queue, 0, timeouts[i], &reached));
        CHECK(reached, "value 0 not reached");
    }
    const uint64_t never[] = {1, UINT64_MAX};
    for (size_t i = 0; i < sizeof never / sizeof never[0]; i++) {
        bool reached = true;
        EXPECT(gpu_queue_wait(queue, never[i], UINT64_MAX, &reached), ENGINE_RESULT_INVALID_ARGUMENT);
        CHECK(!reached, "reached not reset");
    }
    EXPECT(gpu_queue_wait(queue, 0, 0, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

/* GPU-013: every block goes back, and a failure at any allocation is
 * OUT_OF_MEMORY with nothing left behind. */
static int allocations(GpuAdapter *adapter) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    GpuDevice *device = NULL;
    CHECK_OK(gpu_device_create(&device, adapter, &allocator));
    CHECK(tracker.live_count > 0, "the injected allocator holds nothing");
    const uint32_t total = tracker.allocs;
    CHECK(queries(device) == 0, "queries");
    CHECK(tracker.allocs == total, "a query allocated");
    gpu_device_destroy(device);
    CHECK(tracker.live_count == 0 && tracker.foreign_frees == 0, "%u live", (unsigned)tracker.live_count);

    for (uint32_t fail_at = 1; fail_at <= total; fail_at++) {
        tracker = (Tracker){.fail_at = fail_at};
        device = POISON(GpuDevice);
        EXPECT(gpu_device_create(&device, adapter, &allocator), ENGINE_RESULT_OUT_OF_MEMORY);
        CHECK(device == NULL, "out not reset when allocation %u fails", (unsigned)fail_at);
        CHECK(tracker.allocs == fail_at, "allocation %u was not reached", (unsigned)fail_at);
        CHECK(tracker.live_count == 0 && tracker.foreign_frees == 0, "allocation %u failing leaks", (unsigned)fail_at);
    }
    printf("%u allocations, each failed once\n", (unsigned)total);
    return 0;
}

/* GPU-030: several devices, also on one adapter. */
static int two_devices(GpuAdapter *adapter) {
    GpuDevice *first = NULL, *second = NULL;
    CHECK_OK(gpu_device_create(&first, adapter, engine_default_allocator()));
    CHECK_OK(gpu_device_create(&second, adapter, engine_default_allocator()));
    CHECK(first != second && gpu_device_get_queue(first) != gpu_device_get_queue(second), "shared");
    gpu_device_destroy(first);
    CHECK(queries(second) == 0, "the second device after the first");
    gpu_device_destroy(second);
    return 0;
}

/* GPU-014: an instance destroyed with a live device logs one ERROR and stays. */
static int parent_first(GpuInstance *instance, GpuAdapter *adapter, GpuTestLog *log) {
    GpuDevice *device = NULL;
    CHECK_OK(gpu_device_create(&device, adapter, engine_default_allocator()));
    const uint32_t before = log->errors;
    gpu_instance_destroy(instance);
    CHECK(log->errors == before + GPU_TEST_ERROR_RECORDS, "%u errors logged", (unsigned)(log->errors - before));
    log->errors = before; /* expected */
    CHECK(gpu_instance_get_adapter_count(instance) > 0, "the instance was released");
    CHECK(queries(device) == 0, "the device after its parent's destroy");
    gpu_device_destroy(device);
    return 0;
}

int main(void) {
    GpuTestLog log = {0};
    if (arguments() != 0 || gpu_test_log_init(&log) != 0) {
        return GPU_TEST_FAIL;
    }
    GpuInstance *instance = NULL;
    int status = gpu_test_open(&instance, &log);
    if (status != GPU_TEST_PASS) {
        return status;
    }
    GpuAdapter *usable = NULL;
    for (uint32_t i = 0; status == 0 && i < gpu_instance_get_adapter_count(instance); i++) {
        GpuAdapter *adapter = gpu_instance_get_adapter(instance, i);
        bool accepted = false;
        status = rejected(adapter) || gpu_test_probe(adapter, &accepted);
        if (status == 0 && accepted) {
            usable = adapter;
            status = allocations(adapter) || two_devices(adapter);
        }
    }
    if (status == 0 && !usable) {
        fprintf(stderr, "✗ FAIL: every adapter was refused\n");
        status = GPU_TEST_FAIL;
    }
    if (status == 0) {
        status = parent_first(instance, usable, &log);
    }
    gpu_instance_destroy(instance);
    return gpu_test_verdict(&log, status);
}
