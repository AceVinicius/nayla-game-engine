/* contract/gpu_device_loss: what the Vulkan backend's private hooks force, a
 * lost device (GPU-016) and an adapter below the minimum (GPU-030). */

#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/instance.h"
#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"

/* GPU-030: one log line, nothing allocated. A refusal is not an error. */
static int below_minimum(GpuAdapter *adapter, GpuTestLog *log) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    const uint32_t version = adapter->api_version;
    adapter->api_version = VK_API_VERSION_1_2;
    const uint32_t records = log->records;
    GpuDevice *device = POISON(GpuDevice);
    EXPECT(gpu_device_create(&device, adapter, &allocator), ENGINE_RESULT_NOT_SUPPORTED);
    adapter->api_version = version;
    CHECK(device == NULL, "out not reset");
    CHECK(tracker.allocs == 0, "a refused adapter allocated");
    CHECK(log->records == records + 1, "%u records, not 1", (unsigned)(log->records - records));
    CHECK(strstr(log->last, "Vulkan 1.3") != NULL, "the log does not say what is missing: %s", log->last);
    return 0;
}

static int lost(GpuAdapter *adapter, GpuTestLog *log) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    GpuDevice *device = NULL, *other = NULL;
    CHECK_OK(gpu_device_create(&device, adapter, &allocator));
    CHECK_OK(gpu_device_create(&other, adapter, engine_default_allocator()));
    GpuQueue *queue = gpu_device_get_queue(device);
    GpuCapabilities before = {0}, after = {0};
    CHECK_OK(gpu_device_get_capabilities(device, &before));

    const uint32_t errors = log->errors;
    gpu_vk_device_set_lost(device, VK_ERROR_DEVICE_LOST);
    gpu_vk_device_set_lost(device, VK_ERROR_DEVICE_LOST);
    const uint64_t timeouts[] = {0, UINT64_MAX};
    for (size_t i = 0; i < sizeof timeouts / sizeof timeouts[0]; i++) {
        bool reached = true;
        EXPECT(gpu_queue_wait(queue, 0, timeouts[i], &reached), ENGINE_RESULT_NOT_SUPPORTED);
        CHECK(!reached, "reached not reset");
    }
    /* The argument checks still come first. */
    bool reached = true;
    EXPECT(gpu_queue_wait(queue, 1, 0, &reached), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK_OK(gpu_device_get_capabilities(device, &after));
    CHECK(after.max_buffer_size == before.max_buffer_size &&
              after.max_texture_dimension_2d == before.max_texture_dimension_2d && after.flags == before.flags,
          "the capabilities changed");
    CHECK(gpu_device_get_queue(device) == queue, "the queue changed");
    CHECK_OK(gpu_queue_wait(gpu_device_get_queue(other), 0, 0, &reached));
    gpu_device_destroy(device);
    CHECK(tracker.live_count == 0 && tracker.foreign_frees == 0, "destroy leaks on a lost device");
    CHECK(log->errors == errors + 1, "the loss logged %u errors, not 1", (unsigned)(log->errors - errors));
    log->errors = errors; /* expected */
    gpu_device_destroy(other);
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
    GpuAdapter *adapter = gpu_instance_get_adapter(instance, 0);
    status = below_minimum(adapter, &log) || lost(adapter, &log);
    gpu_instance_destroy(instance);
    return gpu_test_verdict(&log, status);
}
