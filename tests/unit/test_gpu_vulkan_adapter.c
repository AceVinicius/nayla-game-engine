/* unit/gpu_vulkan_adapter: what the Vulkan backend does with driver data, on
 * made-up records. No driver is used. */

#include <stdint.h>
#include <string.h>

#include "src/gpu/vulkan/convert.h"
#include "src/gpu/vulkan/messages.h"
#include "tests/check.h"

/* ---- names and records (GPU-024) ------------------------------------------ */

static GpuAdapterInfo convert(const VkPhysicalDeviceProperties *properties,
                              const VkPhysicalDeviceMemoryProperties *memory) {
    GpuAdapterInfo info;
    memset(&info, 0xA5, sizeof info);
    gpu_vk_adapter_info(properties, memory, &info);
    return info;
}

/* The name converted from `size` bytes of `bytes`, the rest of the driver's
 * field filled with `fill`. */
static GpuAdapterInfo named(const char *bytes, size_t size, char fill) {
    VkPhysicalDeviceProperties properties = {0};
    const VkPhysicalDeviceMemoryProperties memory = {0};
    memset(properties.deviceName, fill, sizeof properties.deviceName);
    memcpy(properties.deviceName, bytes, size);
    return convert(&properties, &memory);
}

static int names(void) {
    GpuAdapterInfo info = named("llvmpipe", sizeof "llvmpipe", 'x');
    CHECK(strcmp(info.name, "llvmpipe") == 0, "plain name: %s", info.name);

    /* Unterminated: 256 bytes and no NUL. */
    info = named("", 0, 'a');
    CHECK(memchr(info.name, '\0', sizeof info.name) != NULL && strlen(info.name) == 255, "unterminated name");

    /* A two-byte character over the cut goes as a whole. */
    char long_name[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
    memset(long_name, 'a', sizeof long_name);
    long_name[254] = (char)0xC3;
    long_name[255] = (char)0xA9;
    info = named(long_name, sizeof long_name, 'a');
    CHECK(strlen(info.name) == 254, "cut inside a character: %u bytes", (unsigned)strlen(info.name));
    /* One that just fits stays. */
    long_name[253] = (char)0xC3;
    long_name[254] = (char)0xA9;
    long_name[255] = 'a';
    info = named(long_name, sizeof long_name, 'a');
    CHECK(strlen(info.name) == 255 && info.name[253] == (char)0xC3 && info.name[254] == (char)0xA9, "character lost");

    /* Not UTF-8: a stray byte, an overlong form, a surrogate, above U+10FFFF,
     * and a sequence with no end. Valid ones beside them survive. */
    static const struct {
        const char *in, *out;
    } cases[] = {
        {"a\x80z", "a?z"},
        {"\xC0\xAF", "??"},
        {"\xED\xA0\x80", "???"},
        {"\xF4\x90\x80\x80", "????"},
        {"ab\xE2\x82", "ab??"},
        {"\xE2\x82\xAC\xF0\x9F\x98\x80", "\xE2\x82\xAC\xF0\x9F\x98\x80"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        info = named(cases[i].in, strlen(cases[i].in) + 1, 'x');
        CHECK(strcmp(info.name, cases[i].out) == 0, "UTF-8 case %u: %s", (unsigned)i, info.name);
    }
    return 0;
}

static int records(void) {
    static const struct {
        VkPhysicalDeviceType in;
        int32_t out;
    } types[] = {
        {VK_PHYSICAL_DEVICE_TYPE_OTHER, GPU_ADAPTER_TYPE_UNKNOWN},
        {VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, GPU_ADAPTER_TYPE_INTEGRATED},
        {VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, GPU_ADAPTER_TYPE_DISCRETE},
        {VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU, GPU_ADAPTER_TYPE_VIRTUAL},
        {VK_PHYSICAL_DEVICE_TYPE_CPU, GPU_ADAPTER_TYPE_CPU},
        {(VkPhysicalDeviceType)1000, GPU_ADAPTER_TYPE_UNKNOWN},
    };
    VkPhysicalDeviceProperties properties = {.vendorID = 0x10005, .deviceID = UINT32_MAX};
    VkPhysicalDeviceMemoryProperties memory = {
        .memoryHeapCount = 3,
        .memoryHeaps = {{.size = 100, .flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}, {.size = 20}, {.size = 3}},
    };
    for (size_t i = 0; i < sizeof types / sizeof types[0]; i++) {
        properties.deviceType = types[i].in;
        const GpuAdapterInfo info = convert(&properties, &memory);
        const bool unified = types[i].out == GPU_ADAPTER_TYPE_INTEGRATED || types[i].out == GPU_ADAPTER_TYPE_CPU;
        CHECK(info.type == types[i].out, "type %u", (unsigned)i);
        CHECK(info.vendor_id == 0x10005 && info.device_id == UINT32_MAX && info.reserved == 0, "ids");
        CHECK(info.dedicated_memory == (unified ? 0u : 100u) && info.shared_memory == (unified ? 123u : 23u),
              "memory of type %u", (unsigned)i);
    }
    /* A hostile heap count is clamped, and the sums saturate. */
    memory.memoryHeapCount = UINT32_MAX;
    for (uint32_t i = 0; i < VK_MAX_MEMORY_HEAPS; i++) {
        memory.memoryHeaps[i] = (VkMemoryHeap){.size = UINT64_MAX};
    }
    const GpuAdapterInfo info = convert(&properties, &memory);
    CHECK(info.shared_memory == UINT64_MAX && info.dedicated_memory == 0, "not saturated");
    return 0;
}

/* ---- enumeration (GPU-021, GPU-023) --------------------------------------- */

/* A made-up driver, passed to the backend as the VkInstance handle. */
typedef struct {
    uint32_t count;           /* what the count query reports */
    uint32_t grows;           /* reads that find one more device than counted */
    uint32_t written;         /* if not 0, what a read claims to have written */
    VkResult count_result, read_result;
    uint32_t calls;
} FakeDriver;

static VKAPI_ATTR VkResult VKAPI_CALL fake_enumerate(VkInstance instance, uint32_t *count, VkPhysicalDevice *devices) {
    FakeDriver *driver = (FakeDriver *)(void *)instance;
    driver->calls++;
    if (!devices) {
        *count = driver->count;
        return driver->count_result;
    }
    if (driver->read_result != VK_SUCCESS) {
        return driver->read_result;
    }
    if (driver->grows > 0) {
        driver->grows--;
        driver->count++;
        return VK_INCOMPLETE;
    }
    for (uint32_t i = 0; i < *count && i < driver->count; i++) {
        devices[i] = (VkPhysicalDevice)(void *)driver;
    }
    *count = driver->written ? driver->written : driver->count < *count ? driver->count : *count;
    return VK_SUCCESS;
}

/* Runs one enumeration and releases what it returned. */
static int enumerate(FakeDriver driver, EngineResult expected, uint32_t expected_count, VkResult expected_driver) {
    VkPhysicalDevice *devices = (VkPhysicalDevice *)(void *)&driver;
    uint32_t count = 99;
    VkResult failure = VK_EVENT_SET;
    EXPECT(gpu_vk_list_physical_devices(engine_default_allocator(), fake_enumerate, (VkInstance)(void *)&driver,
                                        &devices, &count, &failure),
           expected);
    CHECK(count == expected_count, "count %u, expected %u", (unsigned)count, (unsigned)expected_count);
    CHECK((devices != NULL) == (expected_count != 0), "devices do not match the count");
    CHECK(failure == expected_driver, "driver result %d, expected %d", (int)failure, (int)expected_driver);
    CHECK(driver.calls <= 2 * GPU_VK_MAX_ATTEMPTS, "%u driver calls", (unsigned)driver.calls);
    if (devices) {
        engine_free(engine_default_allocator(), devices);
    }
    return 0;
}

#define OK ENGINE_RESULT_SUCCESS
#define OOM ENGINE_RESULT_OUT_OF_MEMORY
#define BAD ENGINE_RESULT_INVALID_STATE

static int lists(void) {
    static const struct {
        FakeDriver driver;
        EngineResult result;
        uint32_t count;
        VkResult failure;
    } cases[] = {
        {{.count = 2}, OK, 2, VK_SUCCESS},
        /* Zero adapters, in both forms the loader has. */
        {{.count = 0}, OK, 0, VK_SUCCESS},
        {{.count_result = VK_ERROR_INITIALIZATION_FAILED}, OK, 0, VK_ERROR_INITIALIZATION_FAILED},
        {{.count = 1, .read_result = VK_ERROR_INITIALIZATION_FAILED}, OK, 0, VK_ERROR_INITIALIZATION_FAILED},
        /* The count changes between the calls. */
        {{.count = 1, .grows = 2}, OK, 3, VK_SUCCESS},
        {{.count = 1, .grows = UINT32_MAX}, BAD, 0, VK_INCOMPLETE},
        /* Hostile counts. */
        {{.count = GPU_VK_MAX_ADAPTERS + 1}, BAD, 0, VK_SUCCESS},
        {{.count = UINT32_MAX}, BAD, 0, VK_SUCCESS},
        {{.count = 1, .written = 2}, BAD, 0, VK_SUCCESS},
        /* Driver failures. */
        {{.count_result = VK_ERROR_OUT_OF_HOST_MEMORY}, OOM, 0, VK_ERROR_OUT_OF_HOST_MEMORY},
        {{.count = 1, .read_result = VK_ERROR_OUT_OF_DEVICE_MEMORY}, OOM, 0, VK_ERROR_OUT_OF_DEVICE_MEMORY},
        {{.count_result = VK_ERROR_INCOMPATIBLE_DRIVER}, BAD, 0, VK_ERROR_INCOMPATIBLE_DRIVER},
        {{.count = 1, .read_result = VK_ERROR_UNKNOWN}, BAD, 0, VK_ERROR_UNKNOWN},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        CHECK(enumerate(cases[i].driver, cases[i].result, cases[i].count, cases[i].failure) == 0, "list case %u",
              (unsigned)i);
    }
    return 0;
}

static int create_results(void) {
    CHECK(gpu_vk_create_result(VK_SUCCESS) == OK, "success");
    CHECK(gpu_vk_create_result(VK_ERROR_INCOMPATIBLE_DRIVER) == ENGINE_RESULT_NOT_SUPPORTED, "incompatible driver");
    CHECK(gpu_vk_create_result(VK_ERROR_OUT_OF_HOST_MEMORY) == OOM, "host memory");
    CHECK(gpu_vk_create_result(VK_ERROR_OUT_OF_DEVICE_MEMORY) == OOM, "device memory");
    CHECK(gpu_vk_create_result(VK_ERROR_INITIALIZATION_FAILED) == BAD, "initialization failed");
    CHECK(gpu_vk_create_result(VK_ERROR_LAYER_NOT_PRESENT) == BAD, "layer not present");
    /* GPU-011: after the instance exists, a driver failure is NOT_SUPPORTED. */
    CHECK(gpu_vk_driver_result(VK_ERROR_OUT_OF_HOST_MEMORY) == OOM, "driver, host memory");
    CHECK(gpu_vk_driver_result(VK_ERROR_OUT_OF_DEVICE_MEMORY) == OOM, "driver, device memory");
    CHECK(gpu_vk_driver_result(VK_ERROR_INITIALIZATION_FAILED) == ENGINE_RESULT_NOT_SUPPORTED, "driver, other");
    CHECK(gpu_vk_driver_result(VK_ERROR_DEVICE_LOST) == ENGINE_RESULT_NOT_SUPPORTED, "driver, lost");
    CHECK(strcmp(gpu_vk_result_name(VK_ERROR_INCOMPATIBLE_DRIVER), "VK_ERROR_INCOMPATIBLE_DRIVER") == 0, "name");
    return 0;
}

/* ---- queued messages (GPU-012, GPU-022) ----------------------------------- */

typedef struct {
    uint32_t errors, warnings;
    size_t last_length;
    char first[64], last_error[64], last_warning[64];
} Capture;

static void capture_write(const EngineLogSink *sink, const EngineLogRecord *record) {
    Capture *capture = sink->user_data;
    if (capture->errors + capture->warnings == 0) {
        snprintf(capture->first, sizeof capture->first, "%s", record->message);
    }
    char *last = record->level == ENGINE_LOG_LEVEL_ERROR ? capture->last_error : capture->last_warning;
    snprintf(last, sizeof capture->last_error, "%s", record->message);
    capture->errors += record->level == ENGINE_LOG_LEVEL_ERROR;
    capture->warnings += record->level == ENGINE_LOG_LEVEL_WARN;
    capture->last_length = record->message_length;
}

static int messages(void) {
    static GpuVkMessages queue;
    Capture capture = {0};
    const EngineLogSink sink = {capture_write, NULL, &capture, ENGINE_LOG_LEVEL_TRACE};
    EngineLogger logger;
    CHECK_OK(engine_log_init(&logger, ENGINE_LOG_LEVEL_TRACE));
    CHECK_OK(engine_log_add_sink(&logger, &sink));
    gpu_vk_messages_init(&queue);
    /* LOG-INV-13: a level below the compile gate has no call site. */
    const uint32_t error = ENGINE_LOG_COMPILE_MIN_LEVEL <= ENGINE_LOG_LEVEL_ERROR ? 1 : 0;
    const uint32_t warn = ENGINE_LOG_COMPILE_MIN_LEVEL <= ENGINE_LOG_LEVEL_WARN ? 1 : 0;

    /* Queued, not logged; "%" is text, not a format; a NULL is survived. */
    gpu_vk_messages_push(&queue, ENGINE_LOG_LEVEL_ERROR, "100% %s %n");
    gpu_vk_messages_push(&queue, ENGINE_LOG_LEVEL_WARN, NULL);
    CHECK(capture.errors == 0 && capture.warnings == 0, "logged before the flush");
    gpu_vk_messages_flush(&queue, &logger);
    CHECK(capture.errors == error && capture.warnings == warn, "%u errors, %u warnings", (unsigned)capture.errors,
          (unsigned)capture.warnings);
    CHECK(!error || strcmp(capture.first, "100% %s %n") == 0, "oldest first and verbatim: %s", capture.first);
    gpu_vk_messages_flush(&queue, &logger);
    CHECK(capture.errors == error && capture.warnings == warn, "a message was logged twice");

    /* A long message is cut to fit. */
    static char huge[4 * GPU_VK_MESSAGE_SIZE];
    memset(huge, 'm', sizeof huge - 1);
    gpu_vk_messages_push(&queue, ENGINE_LOG_LEVEL_ERROR, huge);
    gpu_vk_messages_flush(&queue, &logger);
    CHECK(!error || (capture.last_length > 0 && capture.last_length < GPU_VK_MESSAGE_SIZE), "length %u",
          (unsigned)capture.last_length);

    /* A full queue loses messages but says so: one record for the errors and
     * one for the warnings, at their levels, each with the number lost. */
    capture = (Capture){0};
    for (uint32_t i = 0; i < GPU_VK_MESSAGE_CAPACITY; i++) {
        gpu_vk_messages_push(&queue, ENGINE_LOG_LEVEL_WARN, "queued");
    }
    for (uint32_t i = 0; i < 3; i++) {
        gpu_vk_messages_push(&queue, ENGINE_LOG_LEVEL_ERROR, "lost");
    }
    for (uint32_t i = 0; i < 2; i++) {
        gpu_vk_messages_push(&queue, ENGINE_LOG_LEVEL_WARN, "lost");
    }
    gpu_vk_messages_flush(&queue, &logger);
    CHECK(capture.errors == error && capture.warnings == (GPU_VK_MESSAGE_CAPACITY + 1) * warn,
          "%u errors, %u warnings", (unsigned)capture.errors, (unsigned)capture.warnings);
    CHECK(!error || strncmp(capture.last_error, "3 driver errors ", 16) == 0, "errors lost: %s", capture.last_error);
    CHECK(!warn || strncmp(capture.last_warning, "2 driver warnings ", 18) == 0, "warnings lost: %s",
          capture.last_warning);
    gpu_vk_messages_flush(&queue, NULL); /* a NULL logger discards */
    engine_log_shutdown(&logger);
    return 0;
}

int main(void) {
    const TestCase tests[] = {
        {"names", names},           {"records", records},   {"lists", lists},
        {"create_results", create_results}, {"messages", messages},
    };
    return RUN_TESTS(tests);
}
