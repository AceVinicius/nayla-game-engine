/* Device and queue (GPU-030 .. GPU-032, GPU-016). */

#include <string.h>

#include "src/gpu/args.h"
#include "src/gpu/vulkan/convert.h"
#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/instance.h"
#include "src/gpu/vulkan/select.h"

/* Named by the specification only in vulkan_beta.h. A device that has it must
 * enable it: VUID-VkDeviceCreateInfo-pProperties-04451,
 * https://github.com/KhronosGroup/Vulkan-Docs/blob/v1.4.341/chapters/devsandqueues.adoc */
#define PORTABILITY_SUBSET "VK_KHR_portability_subset"

void gpu_vk_device_flush_messages(const GpuDevice *device) {
    gpu_vk_messages_flush(&device->instance->messages, device->instance->logger);
}

void gpu_vk_device_set_lost(GpuDevice *device, VkResult reason) {
    if (device->lost) {
        return;
    }
    device->lost = true;
    ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "the device is lost: %s (%d)", gpu_vk_result_name(reason),
                     (int)reason);
    (void)reason; /* the log macros compile away at high ENGINE_LOG_COMPILE_MIN_LEVEL */
}

EngineResult gpu_vk_device_fail(GpuDevice *device, const char *what, VkResult driver) {
    if (driver == VK_ERROR_DEVICE_LOST) {
        gpu_vk_device_set_lost(device, driver);
    } else {
        ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "%s failed: %s (%d)", what, gpu_vk_result_name(driver),
                         (int)driver);
    }
    (void)what;
    return gpu_vk_driver_result(driver);
}

/* What gpu_vk_select judges. `families` holds GPU_VK_MAX_QUEUE_FAMILIES. */
static GpuVkAdapterRecord read_record(const GpuAdapter *adapter, VkQueueFamilyProperties *families) {
    GpuVkAdapterRecord record = {.api_version = adapter->api_version};
    /* The 1.3 structures mean nothing to an older driver. */
    if (record.api_version < VK_API_VERSION_1_3) {
        return record;
    }
    VkPhysicalDeviceVulkan13Features features13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features features12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
                                                   .pNext = &features13};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                          .pNext = &features12};
    vkGetPhysicalDeviceFeatures2(adapter->physical_device, &features);
    VkPhysicalDeviceVulkan13Properties properties13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
    VkPhysicalDeviceProperties2 properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                              .pNext = &properties13};
    vkGetPhysicalDeviceProperties2(adapter->physical_device, &properties);
    uint32_t count = GPU_VK_MAX_QUEUE_FAMILIES;
    vkGetPhysicalDeviceQueueFamilyProperties(adapter->physical_device, &count, families);

    record.dynamic_rendering = features13.dynamicRendering == VK_TRUE;
    record.synchronization2 = features13.synchronization2 == VK_TRUE;
    record.timeline_semaphore = features12.timelineSemaphore == VK_TRUE;
    record.families = families;
    record.family_count = count < GPU_VK_MAX_QUEUE_FAMILIES ? count : GPU_VK_MAX_QUEUE_FAMILIES;
    record.max_buffer_size = properties13.maxBufferSize;
    record.max_image_dimension_2d = properties.properties.limits.maxImageDimension2D;
    return record;
}

static VkResult query_extensions(const void *context, uint32_t *count, void *items) {
    const GpuAdapter *adapter = context;
    return vkEnumerateDeviceExtensionProperties(adapter->physical_device, NULL, count, items);
}

/* A failed driver call, or a list it got wrong (VK_SUCCESS), during
 * gpu_device_create. An allocator that returned NULL is not logged. */
static EngineResult fail(const GpuInstance *instance, const char *what, VkResult driver, EngineResult result) {
    if (driver != VK_SUCCESS) {
        ENGINE_LOG_ERROR(instance->logger, "Gpu", "%s failed: %s (%d)", what, gpu_vk_result_name(driver), (int)driver);
        return gpu_vk_driver_result(driver);
    }
    if (result != ENGINE_RESULT_OUT_OF_MEMORY) {
        ENGINE_LOG_ERROR(instance->logger, "Gpu", "%s failed: the driver reported an impossible list", what);
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    (void)instance;
    (void)what;
    return result;
}

/* Creates the VkDevice and takes its queue. *out_present: with a swapchain. */
static EngineResult create_vk_device(GpuDevice *device, const GpuAdapter *adapter, uint32_t family,
                                     bool *out_present) {
    void *items = NULL;
    uint32_t count = 0;
    VkResult driver = VK_SUCCESS;
    const EngineResult result = gpu_vk_list(device->allocator, query_extensions, adapter,
                                            sizeof(VkExtensionProperties), GPU_VK_MAX_PROPERTIES, &items, &count,
                                            &driver);
    if (result != ENGINE_RESULT_SUCCESS) {
        return fail(device->instance, "vkEnumerateDeviceExtensionProperties", driver, result);
    }
    const char *extensions[3];
    uint32_t extension_count = 0;
    *out_present = device->instance->surface_extension &&
                   gpu_vk_has_extension(items, count, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    if (*out_present) {
        extensions[extension_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    }
    if (gpu_vk_has_extension(items, count, PORTABILITY_SUBSET)) {
        extensions[extension_count++] = PORTABILITY_SUBSET;
    }
    GpuVkMaintenanceRecord maintenance = device->instance->maintenance;
    maintenance.swapchain = *out_present;
    maintenance.swapchain_khr = gpu_vk_has_extension(items, count, GPU_VK_SWAPCHAIN_MAINTENANCE_KHR);
    maintenance.swapchain_ext = gpu_vk_has_extension(items, count, GPU_VK_SWAPCHAIN_MAINTENANCE_EXT);
    engine_free(device->allocator, items);

    /* The KHR structure is this one. An extension no driver lists is not asked. */
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance1 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
    if (maintenance.swapchain_khr || maintenance.swapchain_ext) {
        VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                              .pNext = &maintenance1};
        vkGetPhysicalDeviceFeatures2(adapter->physical_device, &features);
        maintenance.feature = maintenance1.swapchainMaintenance1 == VK_TRUE;
    }
    const GpuVkMaintenance form = gpu_vk_swapchain_maintenance(&maintenance);
    device->present_fences = form != GPU_VK_MAINTENANCE_NONE;
    if (device->present_fences) {
        extensions[extension_count++] = form == GPU_VK_MAINTENANCE_KHR ? GPU_VK_SWAPCHAIN_MAINTENANCE_KHR
                                                                       : GPU_VK_SWAPCHAIN_MAINTENANCE_EXT;
    }

    VkPhysicalDeviceVulkan13Features features13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                                   .pNext = device->present_fences ? &maintenance1 : NULL,
                                                   .synchronization2 = VK_TRUE,
                                                   .dynamicRendering = VK_TRUE};
    VkPhysicalDeviceVulkan12Features features12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
                                                   .pNext = &features13,
                                                   .timelineSemaphore = VK_TRUE};
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };
    const VkDeviceCreateInfo create_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = &features12,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = extension_count,
        .ppEnabledExtensionNames = extensions,
    };
    driver = vkCreateDevice(adapter->physical_device, &create_info, NULL, &device->vk);
    if (driver != VK_SUCCESS) {
        device->vk = VK_NULL_HANDLE;
        return fail(device->instance, "vkCreateDevice", driver, ENGINE_RESULT_NOT_SUPPORTED);
    }
    device->queue.device = device;
    device->queue.family = family;
    vkGetDeviceQueue(device->vk, family, 0, &device->queue.vk);
    const VkSemaphoreTypeCreateInfo timeline = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                                .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    const VkSemaphoreCreateInfo semaphore_info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
                                                  .pNext = &timeline};
    driver = vkCreateSemaphore(device->vk, &semaphore_info, NULL, &device->queue.timeline);
    if (driver != VK_SUCCESS) {
        vkDestroyDevice(device->vk, NULL);
        return fail(device->instance, "vkCreateSemaphore", driver, ENGINE_RESULT_NOT_SUPPORTED);
    }
    return ENGINE_RESULT_SUCCESS;
}

EngineResult gpu_device_create(GpuDevice **out, GpuAdapter *adapter, const EngineAllocator *allocator) {
    GPU_RESET(out, NULL);
    if (adapter) {
        gpu_vk_messages_flush(&adapter->instance->messages, adapter->instance->logger);
    }
    if (!out || !adapter || !gpu_allocator_is_usable(allocator)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    GpuInstance *instance = adapter->instance;

    /* GPU-010: refused before anything is allocated. */
    VkQueueFamilyProperties families[GPU_VK_MAX_QUEUE_FAMILIES];
    memset(families, 0, sizeof families);
    const GpuVkAdapterRecord record = read_record(adapter, families);
    uint32_t family = 0;
    const char *missing = NULL;
    if (gpu_vk_select(&record, &family, &missing) != ENGINE_RESULT_SUCCESS) {
        ENGINE_LOG_WARN(instance->logger, "Gpu", "adapter %s is refused: it lacks %s", adapter->info.name, missing);
        return ENGINE_RESULT_NOT_SUPPORTED;
    }

    GpuDevice *device = engine_alloc(allocator, sizeof *device, ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
    if (!device) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    memset(device, 0, sizeof *device);
    device->allocator = allocator;
    device->instance = instance;
    device->physical_device = adapter->physical_device;

    bool present = false;
    const EngineResult result = create_vk_device(device, adapter, family, &present);
    gpu_vk_device_flush_messages(device);
    if (result != ENGINE_RESULT_SUCCESS) {
        engine_free(allocator, device);
        return result;
    }
    device->capabilities = gpu_vk_capabilities(&record, present);
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(adapter->physical_device, &properties);
    device->max_allocations = properties.limits.maxMemoryAllocationCount;
    vkGetPhysicalDeviceMemoryProperties(adapter->physical_device, &device->memory);
    instance->device_count++;
    *out = device;
    return ENGINE_RESULT_SUCCESS;
}

void gpu_device_destroy(GpuDevice *device) {
    if (!device) {
        return;
    }
    if (device->child_count != 0) {
        /* GPU-014: leak rather than pull the device from under a child. */
        gpu_vk_device_flush_messages(device);
        ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "device destroyed with %u live children; it is leaked",
                         (unsigned)device->child_count);
        return;
    }
    /* It returns on a lost device too (GPU-016). */
    const VkResult idle = vkDeviceWaitIdle(device->vk);
    if (idle == VK_ERROR_DEVICE_LOST) {
        gpu_vk_device_set_lost(device, idle);
    } else if (idle != VK_SUCCESS) {
        ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "vkDeviceWaitIdle failed: %s (%d)",
                         gpu_vk_result_name(idle), (int)idle);
    }
    vkDestroySemaphore(device->vk, device->queue.timeline, NULL);
    vkDestroyDevice(device->vk, NULL);
    gpu_vk_device_flush_messages(device);
    device->instance->device_count--;
    engine_free(device->allocator, device);
}

EngineResult gpu_device_get_capabilities(const GpuDevice *device, GpuCapabilities *out) {
    GPU_RESET(out, (GpuCapabilities){0});
    if (device) {
        gpu_vk_device_flush_messages(device);
    }
    if (!device || !out) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    *out = device->capabilities; /* stored, so it works on a lost device */
    return ENGINE_RESULT_SUCCESS;
}

GpuQueue *gpu_device_get_queue(GpuDevice *device) {
    if (!device) {
        return NULL;
    }
    gpu_vk_device_flush_messages(device);
    return &device->queue;
}
