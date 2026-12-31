/* contract/gpu_device_loss: what only the Vulkan backend's private objects
 * show or force: a lost device (GPU-016), an adapter below the minimum
 * (GPU-030), and the swapchain extension and features a device is made with. */

#include "src/gpu/vulkan/convert.h"
#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/instance.h"
#include "src/gpu/vulkan/select.h"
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
    CHECK(log->records == records + GPU_TEST_WARN_RECORDS, "%u records logged", (unsigned)(log->records - records));
    CHECK(!GPU_TEST_WARN_RECORDS || strstr(log->last, "Vulkan 1.3") != NULL, "the log does not say what is missing: %s", log->last);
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
    CHECK(log->errors == errors + GPU_TEST_ERROR_RECORDS, "the loss logged %u errors",
          (unsigned)(log->errors - errors));
    log->errors = errors; /* expected */
    gpu_device_destroy(other);
    return 0;
}

/* Whether the driver lists VK_KHR_swapchain for the adapter. */
static int lists_swapchain(const GpuAdapter *adapter, bool *out) {
    static VkExtensionProperties extensions[GPU_VK_MAX_PROPERTIES];
    uint32_t count = GPU_VK_MAX_PROPERTIES;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter->physical_device, NULL, &count, extensions) == VK_SUCCESS,
          "extension list");
    *out = gpu_vk_has_extension(extensions, count, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    return 0;
}

/* The swapchain extension is enabled when it can be, reported as a capability,
 * and not needed for a device. */
static int swapchain(GpuAdapter *adapter) {
    bool listed = false;
    CHECK(lists_swapchain(adapter, &listed) == 0, "lists_swapchain");
    const bool surface = adapter->instance->surface_extension;
    const bool wanted[] = {listed && surface, false};
    for (size_t i = 0; i < 2; i++) {
        /* The second round: as on an instance without VK_KHR_surface. */
        adapter->instance->surface_extension = surface && i == 0;
        GpuDevice *device = NULL;
        const EngineResult result = gpu_device_create(&device, adapter, engine_default_allocator());
        adapter->instance->surface_extension = surface;
        CHECK_OK(result);
        GpuCapabilities capabilities = {0};
        CHECK_OK(gpu_device_get_capabilities(device, &capabilities));
        CHECK(capabilities.flags == (GPU_CAPABILITY_SHADER_SPIRV | (wanted[i] ? GPU_CAPABILITY_PRESENT : 0u)), "round %u: flags 0x%x", (unsigned)i,
              (unsigned)capabilities.flags);
        CHECK(!wanted[i] || vkGetDeviceProcAddr(device->vk, "vkCreateSwapchainKHR") != NULL,
              "PRESENT without the swapchain extension");
        bool reached = false;
        CHECK_OK(gpu_queue_wait(gpu_device_get_queue(device), 0, 0, &reached));
        CHECK(reached, "value 0 not reached");
        gpu_device_destroy(device);
    }
    return 0;
}

/* An empty rendering scope, recorded and never submitted. */
static int record_rendering(const GpuDevice *device, VkCommandPool pool) {
    const VkCommandBufferAllocateInfo allocation = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                                    .commandPool = pool,
                                                    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                                    .commandBufferCount = 1};
    VkCommandBuffer commands = VK_NULL_HANDLE;
    CHECK(vkAllocateCommandBuffers(device->vk, &allocation, &commands) == VK_SUCCESS, "command buffer");
    const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(commands, &begin) == VK_SUCCESS, "begin");
    const VkRenderingInfo rendering = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                       .renderArea = {.extent = {1, 1}},
                                       .layerCount = 1};
    vkCmdBeginRendering(commands, &rendering);
    vkCmdEndRendering(commands);
    CHECK(vkEndCommandBuffer(commands) == VK_SUCCESS, "no dynamicRendering");
    return 0;
}

/* Uses the three features the device must be made with. Without one, the
 * validation layer reports an error, which fails the test. */
static int features(GpuAdapter *adapter) {
    VkQueueFamilyProperties families[GPU_VK_MAX_QUEUE_FAMILIES];
    uint32_t count = GPU_VK_MAX_QUEUE_FAMILIES, family = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(adapter->physical_device, &count, families);
    while (family < count && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
        family++; /* the device's queue is of the first graphics family */
    }
    CHECK(family < count, "no graphics family");

    GpuDevice *device = NULL;
    CHECK_OK(gpu_device_create(&device, adapter, engine_default_allocator()));
    const VkSemaphoreTypeCreateInfo timeline = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                                .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    const VkSemaphoreCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &timeline};
    VkSemaphore semaphore = VK_NULL_HANDLE;
    CHECK(vkCreateSemaphore(device->vk, &info, NULL, &semaphore) == VK_SUCCESS, "no timelineSemaphore");
    vkDestroySemaphore(device->vk, semaphore, NULL);
    CHECK(vkQueueSubmit2(device->queue.vk, 0, NULL, VK_NULL_HANDLE) == VK_SUCCESS, "no synchronization2");
    const VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                               .queueFamilyIndex = family};
    VkCommandPool pool = VK_NULL_HANDLE;
    CHECK(vkCreateCommandPool(device->vk, &pool_info, NULL, &pool) == VK_SUCCESS, "command pool");
    CHECK(record_rendering(device, pool) == 0, "rendering");
    vkDestroyCommandPool(device->vk, pool, NULL);
    gpu_device_destroy(device);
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
    GpuAdapter *adapter = NULL;
    for (uint32_t i = 0; status == 0 && !adapter && i < gpu_instance_get_adapter_count(instance); i++) {
        GpuAdapter *candidate = gpu_instance_get_adapter(instance, i);
        bool accepted = false;
        status = gpu_test_probe(candidate, &accepted);
        adapter = accepted ? candidate : NULL;
    }
    if (status == 0 && !adapter) {
        fprintf(stderr, "✗ FAIL: every adapter was refused\n");
        status = GPU_TEST_FAIL;
    }
    if (status == 0) {
        status = below_minimum(adapter, &log) || swapchain(adapter) || features(adapter) || lost(adapter, &log);
    }
    gpu_instance_destroy(instance);
    return gpu_test_verdict(&log, status);
}
