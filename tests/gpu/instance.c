/* contract/gpu_instance: instance and adapters (GPU-013, GPU-015, GPU-020 ..
 * GPU-024) on the selected backend. Written against gpu/api.h only. */

#include "tests/gpu/gpu_test.h"

/* A non-NULL address to poison out-pointers with. It is never dereferenced. */
static char poison;
#define POISON(Type) ((Type *)(void *)&poison)

#define TRACK_CAPACITY 16

/* Counts every block and fails the `fail_at`th allocation (0: none). */
typedef struct {
    uint32_t allocs, fail_at, foreign_frees;
    void *live[TRACK_CAPACITY];
    uint32_t live_count;
} Tracker;

static void *tracked_alloc(const EngineAllocator *allocator, size_t size, size_t alignment) {
    Tracker *tracker = allocator->user_data;
    if (++tracker->allocs == tracker->fail_at) {
        return NULL;
    }
    void *memory = engine_alloc(engine_default_allocator(), size, alignment);
    for (size_t i = 0; memory && i < TRACK_CAPACITY; i++) {
        if (!tracker->live[i]) {
            tracker->live[i] = memory;
            tracker->live_count++;
            return memory;
        }
    }
    engine_free(engine_default_allocator(), memory);
    return NULL;
}

static void tracked_free(const EngineAllocator *allocator, void *memory) {
    Tracker *tracker = allocator->user_data;
    for (size_t i = 0; i < TRACK_CAPACITY; i++) {
        if (memory && tracker->live[i] == memory) {
            tracker->live[i] = NULL;
            tracker->live_count--;
            engine_free(engine_default_allocator(), memory);
            return;
        }
    }
    tracker->foreign_frees++;
}

/* Needs no GPU, so it never skips. */
static int arguments(void) {
    const EngineAllocator *allocator = engine_default_allocator();
    Tracker tracker = {0};
    EngineAllocator no_alloc = {NULL, tracked_free, &tracker};
    EngineAllocator no_free = {tracked_alloc, NULL, &tracker};
    const EngineAllocator *bad_allocators[] = {NULL, &no_alloc, &no_free};

    EXPECT(gpu_instance_create(NULL, allocator, NULL, 0), ENGINE_RESULT_INVALID_ARGUMENT);
    for (size_t i = 0; i < sizeof bad_allocators / sizeof bad_allocators[0]; i++) {
        GpuInstance *instance = POISON(GpuInstance);
        EXPECT(gpu_instance_create(&instance, bad_allocators[i], NULL, 0), ENGINE_RESULT_INVALID_ARGUMENT);
        CHECK(instance == NULL, "out not reset for bad allocator %u", (unsigned)i);
    }
    const uint32_t bad_flags[] = {GPU_INSTANCE_VALIDATION << 1, UINT32_MAX};
    for (size_t i = 0; i < sizeof bad_flags / sizeof bad_flags[0]; i++) {
        GpuInstance *instance = POISON(GpuInstance);
        EXPECT(gpu_instance_create(&instance, allocator, NULL, bad_flags[i]), ENGINE_RESULT_INVALID_ARGUMENT);
        CHECK(instance == NULL, "out not reset for flags 0x%x", (unsigned)bad_flags[i]);
    }
    CHECK(tracker.allocs == 0, "a rejected argument allocated");

    CHECK(!gpu_instance_is_validation_active(NULL), "validation active on NULL");
    CHECK(gpu_instance_get_adapter_count(NULL) == 0, "adapters on NULL");
    CHECK(gpu_instance_get_adapter(NULL, 0) == NULL, "an adapter from NULL");
    gpu_instance_destroy(NULL);

    GpuAdapterInfo info;
    memset(&info, 0xA5, sizeof info);
    EXPECT(gpu_adapter_get_info(NULL, &info), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(info.name[0] == '\0' && info.vendor_id == 0 && info.device_id == 0 && info.type == 0 &&
              info.reserved == 0 && info.dedicated_memory == 0 && info.shared_memory == 0,
          "info not zeroed");
    return 0;
}

static bool is_utf8(const char *text) {
    const unsigned char *byte = (const unsigned char *)text;
    while (*byte) {
        const int extra = *byte < 0x80 ? 0 : (*byte & 0xE0) == 0xC0 ? 1 : (*byte & 0xF0) == 0xE0 ? 2
                          : (*byte & 0xF8) == 0xF0 ? 3 : -1;
        if (extra < 0) {
            return false;
        }
        byte++;
        for (int i = 0; i < extra; i++, byte++) {
            if ((*byte & 0xC0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}

/* GPU-023, GPU-024. */
static int adapters(GpuInstance *instance) {
    const uint32_t count = gpu_instance_get_adapter_count(instance);
    CHECK(gpu_instance_get_adapter_count(instance) == count, "the count changed");
    CHECK(gpu_instance_get_adapter(instance, count) == NULL, "an adapter at index count");
    CHECK(gpu_instance_get_adapter(instance, UINT32_MAX) == NULL, "an adapter at UINT32_MAX");
    for (uint32_t i = 0; i < count; i++) {
        GpuAdapter *adapter = gpu_instance_get_adapter(instance, i);
        CHECK(adapter != NULL && gpu_instance_get_adapter(instance, i) == adapter, "adapter %u", (unsigned)i);
        GpuAdapterInfo first, second;
        memset(&first, 0xA5, sizeof first);
        memset(&second, 0x5A, sizeof second);
        CHECK_OK(gpu_adapter_get_info(adapter, &first));
        CHECK_OK(gpu_adapter_get_info(adapter, &second));
        CHECK(memchr(first.name, '\0', sizeof first.name) != NULL, "name not terminated");
        CHECK(first.name[0] != '\0' && is_utf8(first.name), "name empty or not UTF-8");
        CHECK(first.type >= GPU_ADAPTER_TYPE_UNKNOWN && first.type <= GPU_ADAPTER_TYPE_CPU, "type %d", (int)first.type);
        CHECK(first.reserved == 0, "reserved not 0");
        CHECK(first.dedicated_memory != 0 || first.shared_memory != 0, "no memory reported");
        CHECK(strcmp(first.name, second.name) == 0 && first.vendor_id == second.vendor_id &&
                  first.device_id == second.device_id && first.type == second.type &&
                  first.dedicated_memory == second.dedicated_memory && first.shared_memory == second.shared_memory,
              "two reads differ");
        EXPECT(gpu_adapter_get_info(adapter, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    }
    return 0;
}

/* GPU-013, GPU-020: every block goes back, and a failure at any allocation is
 * OUT_OF_MEMORY with nothing left behind. */
static int allocations(uint32_t flags, const EngineLogger *logger) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    GpuInstance *instance = NULL;
    CHECK_OK(gpu_instance_create(&instance, &allocator, logger, flags));
    CHECK(tracker.live_count > 0, "the injected allocator holds nothing");
    gpu_instance_destroy(instance);
    const uint32_t total = tracker.allocs;
    CHECK(total >= 2 && tracker.live_count == 0 && tracker.foreign_frees == 0, "%u allocations, %u live",
          (unsigned)total, (unsigned)tracker.live_count);

    for (uint32_t fail_at = 1; fail_at <= total; fail_at++) {
        tracker = (Tracker){.fail_at = fail_at};
        instance = POISON(GpuInstance);
        EXPECT(gpu_instance_create(&instance, &allocator, logger, flags), ENGINE_RESULT_OUT_OF_MEMORY);
        CHECK(instance == NULL, "out not reset when allocation %u fails", (unsigned)fail_at);
        CHECK(tracker.allocs == fail_at, "allocation %u was not reached", (unsigned)fail_at);
        CHECK(tracker.live_count == 0 && tracker.foreign_frees == 0, "allocation %u failing leaks", (unsigned)fail_at);
    }
    printf("flags 0x%x: %u allocations, each failed once\n", (unsigned)flags, (unsigned)total);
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
    status = adapters(instance);
    gpu_instance_destroy(instance); /* one instance at a time (GPU-020) */
    if (status == 0) {
        status = allocations(0, &log.logger);
    }
    if (status == 0) {
        status = allocations(GPU_INSTANCE_VALIDATION, &log.logger);
    }
    if (status == 0) {
        status = allocations(0, NULL);
    }
    return gpu_test_verdict(&log, status);
}
