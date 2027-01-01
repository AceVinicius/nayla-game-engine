/* Instance and adapters (GPU-020 .. GPU-024). Vulkan host-allocation callbacks
 * are not used (the allocator block of api.h allows it). */

#include <string.h>

#include "src/gpu/args.h"
#include "src/gpu/vulkan/convert.h"
#include "src/gpu/vulkan/instance.h"

#define VALIDATION_LAYER "VK_LAYER_KHRONOS_validation"
/* Room for every other extension and one per window system. */
#define MAX_EXTENSIONS 10

/* The window systems of this build, from CMakeLists.txt as SURFACE(<type>)... */
#define SURFACE(type) extern const GpuVkSurfaceSystem gpu_vk_surface_##type;
NAYLA_GPU_VK_SURFACES
#undef SURFACE
#define SURFACE(type) &gpu_vk_surface_##type,
static const GpuVkSurfaceSystem *const built_surfaces[] = {NAYLA_GPU_VK_SURFACES NULL};
#undef SURFACE

static VKAPI_ATTR VkBool32 VKAPI_CALL on_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                 VkDebugUtilsMessageTypeFlagsEXT types,
                                                 const VkDebugUtilsMessengerCallbackDataEXT *data, void *user_data) {
    (void)types;
    gpu_vk_messages_push(user_data,
                         severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? ENGINE_LOG_LEVEL_ERROR
                                                                                    : ENGINE_LOG_LEVEL_WARN,
                         data ? data->pMessage : NULL);
    return VK_FALSE; /* the specification reserves VK_TRUE for layer development */
}

static VkResult query_layers(const void *context, uint32_t *count, void *items) {
    (void)context;
    return vkEnumerateInstanceLayerProperties(count, items);
}

static VkResult query_extensions(const void *context, uint32_t *count, void *items) {
    (void)context;
    return vkEnumerateInstanceExtensionProperties(NULL, count, items);
}

/* Logs why a driver call of gpu_instance_create failed, and returns `result`.
 * An allocator that returned NULL is not logged. */
static EngineResult fail(const GpuInstance *instance, const char *what, VkResult driver, EngineResult result) {
    if (driver != VK_SUCCESS) {
        ENGINE_LOG_ERROR(instance->logger, "Gpu", "%s failed: %s (%d)", what, gpu_vk_result_name(driver), (int)driver);
    } else if (result != ENGINE_RESULT_OUT_OF_MEMORY) {
        ENGINE_LOG_ERROR(instance->logger, "Gpu", "%s failed: the driver reported an impossible list", what);
    }
    (void)instance;
    (void)what;
    return result;
}

static EngineResult find_extensions(GpuInstance *instance, bool *out_portability, bool *out_debug_utils) {
    void *items = NULL;
    uint32_t count = 0;
    VkResult driver = VK_SUCCESS;
    EngineResult result = gpu_vk_list(instance->allocator, query_extensions, NULL, sizeof(VkExtensionProperties),
                                      GPU_VK_MAX_PROPERTIES, &items, &count, &driver);
    if (result != ENGINE_RESULT_SUCCESS) {
        return fail(instance, "vkEnumerateInstanceExtensionProperties", driver, result);
    }
    *out_portability = gpu_vk_has_extension(items, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    *out_debug_utils = gpu_vk_has_extension(items, count, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    instance->surface_extension = gpu_vk_has_extension(items, count, VK_KHR_SURFACE_EXTENSION_NAME);
    /* Each window system's extension requires VK_KHR_surface. */
    for (size_t i = 0; instance->surface_extension && built_surfaces[i]; i++) {
        if (gpu_vk_has_extension(items, count, built_surfaces[i]->extension)) {
            instance->surface_systems[built_surfaces[i]->type] = built_surfaces[i];
        }
    }
    /* gpu.md section 13: surface maintenance requires surface capabilities 2,
     * and both are enabled together. */
    if (instance->surface_extension &&
        gpu_vk_has_extension(items, count, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME)) {
        GpuVkMaintenanceRecord *record = &instance->maintenance;
        record->surface_khr = gpu_vk_has_extension(items, count, GPU_VK_SURFACE_MAINTENANCE_KHR);
        record->surface_ext = gpu_vk_has_extension(items, count, GPU_VK_SURFACE_MAINTENANCE_EXT);
        record->surface_capabilities2 = record->surface_khr || record->surface_ext;
    }
    engine_free(instance->allocator, items);
    return ENGINE_RESULT_SUCCESS;
}

static EngineResult find_validation_layer(const GpuInstance *instance, bool *out_found) {
    void *items = NULL;
    uint32_t count = 0;
    VkResult driver = VK_SUCCESS;
    EngineResult result = gpu_vk_list(instance->allocator, query_layers, NULL, sizeof(VkLayerProperties),
                                      GPU_VK_MAX_PROPERTIES, &items, &count, &driver);
    if (result != ENGINE_RESULT_SUCCESS) {
        return fail(instance, "vkEnumerateInstanceLayerProperties", driver, result);
    }
    const VkLayerProperties *layers = items;
    for (uint32_t i = 0; i < count; i++) {
        *out_found |= strncmp(layers[i].layerName, VALIDATION_LAYER, VK_MAX_EXTENSION_NAME_SIZE) == 0;
    }
    engine_free(instance->allocator, items);
    return ENGINE_RESULT_SUCCESS;
}

static EngineResult create_vk_instance(GpuInstance *instance, uint32_t flags) {
    bool portability = false, debug_utils = false, layer = false;
    EngineResult result = find_extensions(instance, &portability, &debug_utils);
    if (result != ENGINE_RESULT_SUCCESS) {
        return result;
    }
    const bool wanted = (flags & GPU_INSTANCE_VALIDATION) != 0;
    if (wanted) {
        result = find_validation_layer(instance, &layer);
        if (result != ENGINE_RESULT_SUCCESS) {
            return result;
        }
    }
    const bool validate = layer && debug_utils;
    if (wanted && !validate) {
        ENGINE_LOG_WARN(instance->logger, "Gpu", "validation requested but not available: " VALIDATION_LAYER
                                                 " or " VK_EXT_DEBUG_UTILS_EXTENSION_NAME " is missing");
    }

    const struct {
        bool enabled;
        const char *name;
    } others[] = {
        /* A device's swapchain extension requires it. */
        {instance->surface_extension, VK_KHR_SURFACE_EXTENSION_NAME},
        {instance->maintenance.surface_capabilities2, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME},
        {instance->maintenance.surface_khr, GPU_VK_SURFACE_MAINTENANCE_KHR},
        {instance->maintenance.surface_ext, GPU_VK_SURFACE_MAINTENANCE_EXT},
        {portability, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME},
        {validate, VK_EXT_DEBUG_UTILS_EXTENSION_NAME},
    };
    _Static_assert(sizeof others / sizeof others[0] + GPU_VK_SURFACE_TYPE_COUNT <= MAX_EXTENSIONS,
                   "MAX_EXTENSIONS cannot hold every instance extension");
    const char *extensions[MAX_EXTENSIONS];
    uint32_t extension_count = 0;
    for (size_t i = 0; i < sizeof others / sizeof others[0]; i++) {
        if (others[i].enabled) {
            extensions[extension_count++] = others[i].name;
        }
    }
    for (size_t i = 0; i < GPU_VK_SURFACE_TYPE_COUNT; i++) {
        if (instance->surface_systems[i]) {
            extensions[extension_count++] = instance->surface_systems[i]->extension;
        }
    }
    /* GPU-023: without it, portability drivers are filtered out. */
    const VkInstanceCreateFlags create_flags = portability ? VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR : 0;
    const VkDebugUtilsMessengerCreateInfoEXT messenger_info = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        /* Not GENERAL: that is the loader's own reporting, not validation. */
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
        .pfnUserCallback = on_message,
        .pUserData = &instance->messages,
    };
    const VkApplicationInfo application = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pEngineName = "nayla",
        .apiVersion = VK_API_VERSION_1_3,
    };
    const char *layers[1] = {VALIDATION_LAYER};
    const VkInstanceCreateInfo create_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        /* Reports about vkCreateInstance and vkDestroyInstance themselves. */
        .pNext = validate ? &messenger_info : NULL,
        .flags = create_flags,
        .pApplicationInfo = &application,
        .enabledLayerCount = validate ? 1u : 0u,
        .ppEnabledLayerNames = layers,
        .enabledExtensionCount = extension_count,
        .ppEnabledExtensionNames = extensions,
    };
    VkResult driver = vkCreateInstance(&create_info, NULL, &instance->vk);
    if (driver != VK_SUCCESS) {
        instance->vk = VK_NULL_HANDLE;
        if (driver == VK_ERROR_INCOMPATIBLE_DRIVER) {
            ENGINE_LOG_WARN(instance->logger, "Gpu", "no usable Vulkan driver: %s", gpu_vk_result_name(driver));
            return gpu_vk_create_result(driver);
        }
        return fail(instance, "vkCreateInstance", driver, gpu_vk_create_result(driver));
    }
    if (!validate) {
        return ENGINE_RESULT_SUCCESS;
    }
    const PFN_vkCreateDebugUtilsMessengerEXT create_messenger =
        (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance->vk, "vkCreateDebugUtilsMessengerEXT");
    instance->destroy_messenger =
        (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance->vk, "vkDestroyDebugUtilsMessengerEXT");
    if (!create_messenger || !instance->destroy_messenger) {
        return fail(instance, "vkGetInstanceProcAddr(debug utils)", VK_ERROR_EXTENSION_NOT_PRESENT,
                    ENGINE_RESULT_INVALID_STATE);
    }
    driver = create_messenger(instance->vk, &messenger_info, NULL, &instance->messenger);
    if (driver != VK_SUCCESS) {
        instance->messenger = VK_NULL_HANDLE;
        return fail(instance, "vkCreateDebugUtilsMessengerEXT", driver, gpu_vk_failure_result(driver));
    }
    return ENGINE_RESULT_SUCCESS;
}

static EngineResult take_adapter_snapshot(GpuInstance *instance) {
    VkPhysicalDevice *devices = NULL;
    uint32_t count = 0;
    VkResult driver = VK_SUCCESS;
    EngineResult result = gpu_vk_list_physical_devices(instance->allocator, vkEnumeratePhysicalDevices, instance->vk,
                                                       &devices, &count, &driver);
    if (result != ENGINE_RESULT_SUCCESS) {
        return fail(instance, "vkEnumeratePhysicalDevices", driver, result);
    }
    if (count == 0) {
        ENGINE_LOG_WARN(instance->logger, "Gpu", "no GPU adapter was found (%s)", gpu_vk_result_name(driver));
        return ENGINE_RESULT_SUCCESS;
    }
    instance->adapters = engine_alloc(instance->allocator, (size_t)count * sizeof *instance->adapters,
                                      ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
    if (!instance->adapters) {
        engine_free(instance->allocator, devices);
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    for (uint32_t i = 0; i < count; i++) {
        VkPhysicalDeviceProperties properties;
        VkPhysicalDeviceMemoryProperties memory;
        vkGetPhysicalDeviceProperties(devices[i], &properties);
        vkGetPhysicalDeviceMemoryProperties(devices[i], &memory);
        instance->adapters[i].instance = instance;
        instance->adapters[i].physical_device = devices[i];
        instance->adapters[i].api_version = properties.apiVersion;
        gpu_vk_adapter_info(&properties, &memory, &instance->adapters[i].info);
    }
    instance->adapter_count = count;
    engine_free(instance->allocator, devices);
    return ENGINE_RESULT_SUCCESS;
}

/* Releases whatever was built. The last messages are logged before the queue
 * goes with the instance. */
static void release(GpuInstance *instance) {
    if (instance->adapters) {
        engine_free(instance->allocator, instance->adapters);
    }
    if (instance->messenger != VK_NULL_HANDLE) {
        instance->destroy_messenger(instance->vk, instance->messenger, NULL);
    }
    if (instance->vk != VK_NULL_HANDLE) {
        vkDestroyInstance(instance->vk, NULL);
    }
    gpu_vk_messages_flush(&instance->messages, instance->logger);
    engine_free(instance->allocator, instance);
}

EngineResult gpu_instance_create(GpuInstance **out, const EngineAllocator *allocator, const EngineLogger *logger, uint32_t flags) {
    if (!gpu_instance_create_args_ok(out, allocator, flags)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    GpuInstance *instance = engine_alloc(allocator, sizeof *instance, ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
    if (!instance) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    memset(instance, 0, sizeof *instance);
    instance->self = instance;
    instance->allocator = allocator;
    instance->logger = logger;
    gpu_vk_messages_init(&instance->messages);

    EngineResult result = create_vk_instance(instance, flags);
    if (result == ENGINE_RESULT_SUCCESS) {
        result = take_adapter_snapshot(instance);
    }
    if (result != ENGINE_RESULT_SUCCESS) {
        release(instance);
        return result;
    }
    gpu_vk_messages_flush(&instance->messages, instance->logger);
    *out = instance;
    return ENGINE_RESULT_SUCCESS;
}

void gpu_instance_destroy(GpuInstance *instance) {
    if (!instance) {
        return;
    }
    if (instance->device_count != 0 || instance->surfaces) {
        /* GPU-014: leak rather than pull the instance from under a child. */
        gpu_vk_messages_flush(&instance->messages, instance->logger);
        ENGINE_LOG_ERROR(instance->logger, "Gpu", "instance destroyed with live children (%u devices%s); it is leaked",
                         (unsigned)instance->device_count, instance->surfaces ? ", surfaces" : "");
        return;
    }
    release(instance);
}

/* GPU-012: a queued driver message is logged by the next call. `self` lets a
 * call that takes the instance as const reach the queue. */
static void flush_messages(GpuInstance *instance) {
    gpu_vk_messages_flush(&instance->messages, instance->logger);
}

bool gpu_instance_is_validation_active(const GpuInstance *instance) {
    if (!instance) {
        return false;
    }
    flush_messages(instance->self);
    return instance->messenger != VK_NULL_HANDLE;
}

uint32_t gpu_instance_get_adapter_count(const GpuInstance *instance) {
    if (!instance) {
        return 0;
    }
    flush_messages(instance->self);
    return instance->adapter_count;
}

GpuAdapter *gpu_instance_get_adapter(GpuInstance *instance, uint32_t index) {
    if (!instance) {
        return NULL;
    }
    flush_messages(instance);
    return index < instance->adapter_count ? &instance->adapters[index] : NULL;
}

EngineResult gpu_adapter_get_info(const GpuAdapter *adapter, GpuAdapterInfo *out) {
    GPU_RESET(out, (GpuAdapterInfo){0});
    if (adapter) {
        flush_messages(adapter->instance);
    }
    if (!adapter || !out) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    *out = adapter->info;
    return ENGINE_RESULT_SUCCESS;
}
