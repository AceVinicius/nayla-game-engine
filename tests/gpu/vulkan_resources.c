/* contract/gpu_resources_memory: the device-memory paths that only the Vulkan
 * backend's private objects and this file's Vulkan wrappers can force or see: a
 * failed memory allocation or binding, memory that is not coherent, and a lost
 * device (GPU-016, GPU-062). */

#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/instance.h"
#include "src/gpu/vulkan/resource.h"
#include "src/gpu/vulkan/select.h"
#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"

#define LAZY      VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT
#define LOCAL     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
#define VISIBLE   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
#define COHERENT  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
#define CACHED    VK_MEMORY_PROPERTY_HOST_CACHED_BIT

static const GpuBufferDesc READBACK = {4096, GPU_BUFFER_USAGE_COPY_DESTINATION, GPU_MEMORY_READBACK};
static const GpuTextureDesc TARGET = {64, 32, GPU_FORMAT_RGBA8_UNORM, GPU_TEXTURE_USAGE_RENDER_TARGET};

/* The backend's calls of these functions come here: the executable's definition
 * wins over the loader's. Each forwards to the driver unless a result is forced. */
static struct {
    VkResult allocate, bind, invalidate; /* VK_SUCCESS: forward */
    uint32_t flushes, invalidates;
} calls;

#define NEXT(device, name) ((PFN_##name)vkGetDeviceProcAddr(device, #name))

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo *info,
                                                const VkAllocationCallbacks *allocator, VkDeviceMemory *memory) {
    return calls.allocate != VK_SUCCESS ? calls.allocate
                                        : NEXT(device, vkAllocateMemory)(device, info, allocator, memory);
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory,
                                                  VkDeviceSize offset) {
    return calls.bind != VK_SUCCESS ? calls.bind : NEXT(device, vkBindBufferMemory)(device, buffer, memory, offset);
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory,
                                                 VkDeviceSize offset) {
    return calls.bind != VK_SUCCESS ? calls.bind : NEXT(device, vkBindImageMemory)(device, image, memory, offset);
}

VKAPI_ATTR VkResult VKAPI_CALL vkFlushMappedMemoryRanges(VkDevice device, uint32_t count,
                                                         const VkMappedMemoryRange *ranges) {
    calls.flushes++;
    return NEXT(device, vkFlushMappedMemoryRanges)(device, count, ranges);
}

VKAPI_ATTR VkResult VKAPI_CALL vkInvalidateMappedMemoryRanges(VkDevice device, uint32_t count,
                                                              const VkMappedMemoryRange *ranges) {
    calls.invalidates++;
    return calls.invalidate != VK_SUCCESS ? calls.invalidate
                                          : NEXT(device, vkInvalidateMappedMemoryRanges)(device, count, ranges);
}

/* Needs no GPU: the driver's memory types are untrusted data. */
static int selection(void) {
    VkPhysicalDeviceMemoryProperties memory = {
        .memoryTypeCount = 5,
        .memoryTypes = {{LOCAL | LAZY, 0}, {VISIBLE | COHERENT, 1}, {VISIBLE | CACHED, 9}, {VISIBLE | CACHED, 1},
                        {LOCAL, 0}},
        .memoryHeapCount = 2,
    };
    CHECK(gpu_vk_memory_type(&memory, ~0u, VISIBLE, CACHED | COHERENT) == 1, "the first of the best");
    CHECK(gpu_vk_memory_type(&memory, ~0u, VISIBLE, CACHED) == 3, "preferred, and not a heap out of range");
    CHECK(gpu_vk_memory_type(&memory, ~0u, 0, LOCAL) == 4, "not lazy memory");
    CHECK(gpu_vk_memory_type(&memory, 1u << 1, 0, LOCAL) == 1, "without the preferred flag");
    CHECK(gpu_vk_memory_type(&memory, 1u << 4, VISIBLE, 0) == GPU_VK_NO_MEMORY_TYPE, "a required flag");
    CHECK(gpu_vk_memory_type(&memory, 0, 0, 0) == GPU_VK_NO_MEMORY_TYPE, "no allowed type");
    memory.memoryTypeCount = UINT32_MAX;
    CHECK(gpu_vk_memory_type(&memory, ~0u, LAZY, 0) == GPU_VK_NO_MEMORY_TYPE, "a hostile count");
    return 0;
}

/* Both creates end with `expected`, poisoned outs reset, and every host block
 * given back. The VkBuffer or VkImage made before the failure is the layer's to
 * report when the device is destroyed. */
static int fails(GpuDevice *device, EngineResult expected) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    for (int i = 0; i < 2; i++) {
        GpuBuffer *buffer = POISON(GpuBuffer);
        EXPECT(gpu_buffer_create(&buffer, device, &allocator, &READBACK), expected);
        CHECK(buffer == NULL, "buffer not reset");
        GpuTexture *texture = POISON(GpuTexture);
        EXPECT(gpu_texture_create(&texture, device, &allocator, &TARGET), expected);
        CHECK(texture == NULL, "texture not reset");
    }
    CHECK(tracker.allocs == 4, "%u allocations", (unsigned)tracker.allocs);
    CHECK(tracker.live_count == 0 && tracker.foreign_frees == 0, "%u live", (unsigned)tracker.live_count);
    CHECK(device->allocation_count == 0 && device->child_count == 0, "partial state is left");
    return 0;
}

static int failed_memory(GpuDevice *device, GpuTestLog *log) {
    const VkPhysicalDeviceMemoryProperties memory = device->memory;
    const uint32_t max_allocations = device->max_allocations;

    for (uint32_t i = 0; i < VK_MAX_MEMORY_HEAPS; i++) {
        device->memory.memoryHeaps[i].size = 1;
    }
    CHECK(fails(device, ENGINE_RESULT_OUT_OF_MEMORY) == 0, "a heap too small");
    device->memory = memory;

    device->max_allocations = 0;
    CHECK(fails(device, ENGINE_RESULT_OUT_OF_MEMORY) == 0, "no allocation left");
    device->max_allocations = 1;
    GpuBuffer *buffer = NULL, *second = POISON(GpuBuffer);
    CHECK_OK(gpu_buffer_create(&buffer, device, engine_default_allocator(), &READBACK));
    EXPECT(gpu_buffer_create(&second, device, engine_default_allocator(), &READBACK), ENGINE_RESULT_OUT_OF_MEMORY);
    gpu_buffer_destroy(buffer); /* gives the allocation back */
    CHECK_OK(gpu_buffer_create(&buffer, device, engine_default_allocator(), &READBACK));
    gpu_buffer_destroy(buffer);
    device->max_allocations = max_allocations;

    const uint32_t errors = log->errors;
    device->memory.memoryTypeCount = 0;
    CHECK(fails(device, ENGINE_RESULT_NOT_SUPPORTED) == 0, "no memory type");
    device->memory = memory;
    CHECK(log->errors == errors + 4 * GPU_TEST_ERROR_RECORDS, "%u errors logged", (unsigned)(log->errors - errors));
    log->errors = errors; /* expected */
    return 0;
}

/* A driver error from the allocation or the binding: the buffer or image, and
 * the memory already made, are released. One ERROR per create. */
static int failed_calls(GpuDevice *device, GpuTestLog *log) {
    const struct {
        VkResult allocate, bind;
        EngineResult expected;
    } cases[] = {
        {VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_SUCCESS, ENGINE_RESULT_OUT_OF_MEMORY},
        {VK_ERROR_UNKNOWN, VK_SUCCESS, ENGINE_RESULT_NOT_SUPPORTED},
        {VK_SUCCESS, VK_ERROR_OUT_OF_HOST_MEMORY, ENGINE_RESULT_OUT_OF_MEMORY},
        {VK_SUCCESS, VK_ERROR_UNKNOWN, ENGINE_RESULT_NOT_SUPPORTED},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const uint32_t errors = log->errors;
        calls.allocate = cases[i].allocate;
        calls.bind = cases[i].bind;
        CHECK(fails(device, cases[i].expected) == 0, "driver error %u", (unsigned)i);
        calls.allocate = VK_SUCCESS;
        calls.bind = VK_SUCCESS;
        CHECK(log->errors == errors + 4 * GPU_TEST_ERROR_RECORDS, "%u errors logged",
              (unsigned)(log->errors - errors));
        log->errors = errors; /* expected */
    }
    return 0;
}

/* GPU-062: memory that is not coherent is invalidated once per map and flushed
 * once per unmap; coherent memory needs neither. The calls are valid on coherent
 * memory too, so both paths run on every driver. */
static int coherence(GpuDevice *device, bool coherent) {
    const VkPhysicalDeviceMemoryProperties memory = device->memory;
    for (uint32_t i = 0; i < VK_MAX_MEMORY_TYPES; i++) {
        VkMemoryPropertyFlags *flags = &device->memory.memoryTypes[i].propertyFlags;
        *flags = coherent ? *flags | COHERENT : *flags & ~(VkMemoryPropertyFlags)COHERENT;
    }
    GpuBuffer *buffer = NULL;
    CHECK_OK(gpu_buffer_create(&buffer, device, engine_default_allocator(), &READBACK));
    device->memory = memory;
    CHECK(buffer->coherent == coherent, "coherent is %d", (int)buffer->coherent);
    calls.flushes = 0;
    calls.invalidates = 0;
    const uint32_t each = coherent ? 0 : 1;
    uint8_t *bytes = NULL;
    for (uint32_t round = 1; round <= 2; round++) {
        CHECK_OK(gpu_buffer_map(buffer, 1, 4, &bytes));
        CHECK(calls.invalidates == round * each && calls.flushes == (round - 1) * each,
              "after map %u: %u invalidates, %u flushes", (unsigned)round, (unsigned)calls.invalidates,
              (unsigned)calls.flushes);
        if (round == 1) {
            bytes[0] = 42;
        }
        CHECK(bytes[0] == 42, "read %u", (unsigned)bytes[0]);
        gpu_buffer_unmap(buffer);
        gpu_buffer_unmap(buffer); /* unmapped: nothing to flush */
        CHECK(calls.invalidates == round * each && calls.flushes == round * each,
              "after unmap %u: %u invalidates, %u flushes", (unsigned)round, (unsigned)calls.invalidates,
              (unsigned)calls.flushes);
    }
    gpu_buffer_destroy(buffer);
    return 0;
}

/* A failed invalidate fails the map and leaves the buffer unmapped. */
static int failed_invalidate(GpuDevice *device, GpuTestLog *log) {
    const VkPhysicalDeviceMemoryProperties memory = device->memory;
    for (uint32_t i = 0; i < VK_MAX_MEMORY_TYPES; i++) {
        device->memory.memoryTypes[i].propertyFlags &= ~(VkMemoryPropertyFlags)COHERENT;
    }
    GpuBuffer *buffer = NULL;
    CHECK_OK(gpu_buffer_create(&buffer, device, engine_default_allocator(), &READBACK));
    device->memory = memory;
    const uint32_t errors = log->errors;
    calls.invalidate = VK_ERROR_MEMORY_MAP_FAILED;
    uint8_t *bytes = POISON(uint8_t);
    EXPECT(gpu_buffer_map(buffer, 0, 1, &bytes), ENGINE_RESULT_NOT_SUPPORTED);
    calls.invalidate = VK_SUCCESS;
    CHECK(bytes == NULL, "mapping not reset");
    CHECK(log->errors == errors + GPU_TEST_ERROR_RECORDS, "%u errors logged", (unsigned)(log->errors - errors));
    CHECK(!GPU_TEST_ERROR_RECORDS || strstr(log->last, "VK_ERROR_MEMORY_MAP_FAILED") != NULL, "not named: %s",
          log->last);
    log->errors = errors; /* expected */
    CHECK_OK(gpu_buffer_map(buffer, 0, 1, &bytes)); /* the layer reports it if it is still mapped */
    gpu_buffer_destroy(buffer);
    return 0;
}

/* GPU-016: creates and maps are NOT_SUPPORTED after their argument and state
 * checks; unmap and destroy stay valid. */
static int lost(GpuDevice *device, GpuTestLog *log) {
    GpuBuffer *buffer = NULL, *mapped = NULL;
    GpuTexture *texture = NULL;
    uint8_t *bytes = NULL;
    CHECK_OK(gpu_buffer_create(&buffer, device, engine_default_allocator(), &READBACK));
    CHECK_OK(gpu_buffer_create(&mapped, device, engine_default_allocator(), &READBACK));
    CHECK_OK(gpu_texture_create(&texture, device, engine_default_allocator(), &TARGET));
    CHECK_OK(gpu_buffer_map(mapped, 0, 1, &bytes));

    const uint32_t errors = log->errors;
    gpu_vk_device_set_lost(device, VK_ERROR_DEVICE_LOST);
    GpuBuffer *other = POISON(GpuBuffer);
    EXPECT(gpu_buffer_create(&other, device, engine_default_allocator(), &READBACK), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(other == NULL, "buffer not reset");
    GpuTexture *image = POISON(GpuTexture);
    EXPECT(gpu_texture_create(&image, device, engine_default_allocator(), &TARGET), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(image == NULL, "texture not reset");
    bytes = POISON(uint8_t);
    EXPECT(gpu_buffer_map(buffer, 0, 1, &bytes), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(bytes == NULL, "mapping not reset");
    EXPECT(gpu_buffer_map(buffer, 0, 0, &bytes), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_buffer_map(mapped, 0, 1, &bytes), ENGINE_RESULT_INVALID_STATE);

    gpu_buffer_unmap(mapped);
    gpu_buffer_destroy(mapped);
    gpu_buffer_destroy(buffer);
    gpu_texture_destroy(texture);
    CHECK(device->allocation_count == 0 && device->child_count == 0, "a resource is left");
    CHECK(log->errors == errors + GPU_TEST_ERROR_RECORDS, "the loss logged %u errors",
          (unsigned)(log->errors - errors));
    log->errors = errors; /* expected */
    return 0;
}

int main(void) {
    GpuTestLog log = {0};
    if (selection() != 0 || gpu_test_log_init(&log) != 0) {
        return GPU_TEST_FAIL;
    }
    GpuInstance *instance = NULL;
    int status = gpu_test_open(&instance, &log);
    if (status != GPU_TEST_PASS) {
        return status;
    }
    GpuDevice *device = NULL;
    for (uint32_t i = 0; status == 0 && !device && i < gpu_instance_get_adapter_count(instance); i++) {
        GpuAdapter *adapter = gpu_instance_get_adapter(instance, i);
        bool accepted = false;
        status = gpu_test_probe(adapter, &accepted);
        if (status == 0 && accepted &&
            gpu_device_create(&device, adapter, engine_default_allocator()) != ENGINE_RESULT_SUCCESS) {
            status = GPU_TEST_FAIL;
        }
    }
    if (status == 0 && !device) {
        fprintf(stderr, "✗ FAIL: every adapter was refused\n");
        status = GPU_TEST_FAIL;
    }
    if (status == 0) {
        status = failed_memory(device, &log) || failed_calls(device, &log) || coherence(device, true) ||
                 coherence(device, false) || failed_invalidate(device, &log) || lost(device, &log);
    }
    gpu_device_destroy(device);
    gpu_instance_destroy(instance);
    return gpu_test_verdict(&log, status);
}
