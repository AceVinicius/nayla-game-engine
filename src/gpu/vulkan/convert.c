#include "src/gpu/vulkan/convert.h"

#include <string.h>

const char *gpu_vk_result_name(VkResult result) {
    switch (result) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_INCOMPLETE: return "VK_INCOMPLETE";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
    default: return "unexpected VkResult";
    }
}

EngineResult gpu_vk_failure_result(VkResult result) {
    return result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY
               ? ENGINE_RESULT_OUT_OF_MEMORY
               : ENGINE_RESULT_INVALID_STATE;
}

EngineResult gpu_vk_driver_result(VkResult result) {
    const EngineResult failure = gpu_vk_failure_result(result);
    return failure == ENGINE_RESULT_OUT_OF_MEMORY ? failure : ENGINE_RESULT_NOT_SUPPORTED;
}

bool gpu_vk_has_extension(const VkExtensionProperties *extensions, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; i++) {
        /* Bounded: the driver's name need not be terminated. */
        if (strncmp(extensions[i].extensionName, name, VK_MAX_EXTENSION_NAME_SIZE) == 0) {
            return true;
        }
    }
    return false;
}

EngineResult gpu_vk_create_result(VkResult result) {
    if (result == VK_SUCCESS) {
        return ENGINE_RESULT_SUCCESS;
    }
    if (result == VK_ERROR_INCOMPATIBLE_DRIVER) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    return gpu_vk_failure_result(result);
}

EngineResult gpu_vk_list(const EngineAllocator *allocator, GpuVkQuery query, const void *context,
                         size_t item_size, uint32_t max_count, void **out_items, uint32_t *out_count,
                         VkResult *out_driver) {
    *out_items = NULL;
    *out_count = 0;
    *out_driver = VK_SUCCESS;
    for (uint32_t attempt = 0; attempt < GPU_VK_MAX_ATTEMPTS; attempt++) {
        uint32_t count = 0;
        VkResult result = query(context, &count, NULL);
        if (result != VK_SUCCESS) {
            *out_driver = result;
            return gpu_vk_failure_result(result);
        }
        if (count == 0) {
            return ENGINE_RESULT_SUCCESS;
        }
        if (count > max_count || item_size > SIZE_MAX / count) {
            return ENGINE_RESULT_INVALID_STATE;
        }
        void *items = engine_alloc(allocator, (size_t)count * item_size, ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
        if (!items) {
            return ENGINE_RESULT_OUT_OF_MEMORY;
        }
        memset(items, 0, (size_t)count * item_size);
        uint32_t written = count;
        result = query(context, &written, items);
        /* A driver that claims more than it was given room for is not read. */
        if (result == VK_SUCCESS && written > 0 && written <= count) {
            *out_items = items;
            *out_count = written;
            return ENGINE_RESULT_SUCCESS;
        }
        engine_free(allocator, items);
        if (result == VK_SUCCESS) {
            return written == 0 ? ENGINE_RESULT_SUCCESS : ENGINE_RESULT_INVALID_STATE;
        }
        if (result != VK_INCOMPLETE) {
            *out_driver = result;
            return gpu_vk_failure_result(result);
        }
    }
    *out_driver = VK_INCOMPLETE;
    return ENGINE_RESULT_INVALID_STATE;
}

typedef struct {
    PFN_vkEnumeratePhysicalDevices enumerate;
    VkInstance instance;
} PhysicalDeviceQuery;

static VkResult query_physical_devices(const void *context, uint32_t *count, void *items) {
    const PhysicalDeviceQuery *query = context;
    return query->enumerate(query->instance, count, items);
}

EngineResult gpu_vk_list_physical_devices(const EngineAllocator *allocator, PFN_vkEnumeratePhysicalDevices enumerate,
                                          VkInstance instance, VkPhysicalDevice **out_devices, uint32_t *out_count,
                                          VkResult *out_driver) {
    const PhysicalDeviceQuery query = {enumerate, instance};
    void *devices = NULL;
    EngineResult result = gpu_vk_list(allocator, query_physical_devices, &query, sizeof(VkPhysicalDevice),
                                      GPU_VK_MAX_ADAPTERS, &devices, out_count, out_driver);
    *out_devices = devices;
    return *out_driver == VK_ERROR_INITIALIZATION_FAILED ? ENGINE_RESULT_SUCCESS : result;
}

/* The bytes of the UTF-8 character at text[0], or 0 if the first `available`
 * bytes do not hold a valid one. No overlong form, surrogate or value above
 * U+10FFFF (RFC 3629, section 4). */
static size_t utf8_length(const unsigned char *text, size_t available) {
    const unsigned char first = text[0];
    if (first < 0x80) {
        return 1;
    }
    size_t length;
    unsigned char low = 0x80, high = 0xBF; /* the range of the second byte */
    if (first >= 0xC2 && first <= 0xDF) {
        length = 2;
    } else if (first >= 0xE0 && first <= 0xEF) {
        length = 3;
        low = first == 0xE0 ? 0xA0 : 0x80;
        high = first == 0xED ? 0x9F : 0xBF;
    } else if (first >= 0xF0 && first <= 0xF4) {
        length = 4;
        low = first == 0xF0 ? 0x90 : 0x80;
        high = first == 0xF4 ? 0x8F : 0xBF;
    } else {
        return 0;
    }
    if (length > available || text[1] < low || text[1] > high) {
        return 0;
    }
    for (size_t i = 2; i < length; i++) {
        if (text[i] < 0x80 || text[i] > 0xBF) {
            return 0;
        }
    }
    return length;
}

/* GPU-024: always terminated, valid UTF-8, cut at a character boundary. The
 * source need not be terminated; a byte that is not UTF-8 becomes '?'. */
static void copy_name(char (*out)[GPU_ADAPTER_NAME_SIZE], const char *source, size_t source_size) {
    const unsigned char *text = (const unsigned char *)source;
    size_t read = 0, written = 0;
    while (read < source_size && text[read] != '\0') {
        const size_t length = utf8_length(text + read, source_size - read);
        const size_t output = length ? length : 1;
        if (output > GPU_ADAPTER_NAME_SIZE - 1 - written) {
            break;
        }
        if (length) {
            memcpy(*out + written, text + read, length);
        } else {
            (*out)[written] = '?';
        }
        read += output;
        written += output;
    }
    (*out)[written] = '\0';
}

static uint64_t add_saturated(uint64_t a, uint64_t b) {
    return b > UINT64_MAX - a ? UINT64_MAX : a + b;
}

void gpu_vk_adapter_info(const VkPhysicalDeviceProperties *properties,
                         const VkPhysicalDeviceMemoryProperties *memory, GpuAdapterInfo *out) {
    memset(out, 0, sizeof *out);
    copy_name(&out->name, properties->deviceName, sizeof properties->deviceName);
    out->vendor_id = properties->vendorID;
    out->device_id = properties->deviceID;
    switch (properties->deviceType) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: out->type = GPU_ADAPTER_TYPE_DISCRETE; break;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: out->type = GPU_ADAPTER_TYPE_INTEGRATED; break;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: out->type = GPU_ADAPTER_TYPE_VIRTUAL; break;
    case VK_PHYSICAL_DEVICE_TYPE_CPU: out->type = GPU_ADAPTER_TYPE_CPU; break;
    default: out->type = GPU_ADAPTER_TYPE_UNKNOWN; break;
    }
    /* On an integrated or CPU device the "device local" heaps are system
     * memory, so all of it is shared. */
    const bool unified = out->type == GPU_ADAPTER_TYPE_INTEGRATED || out->type == GPU_ADAPTER_TYPE_CPU;
    const uint32_t heaps = memory->memoryHeapCount < VK_MAX_MEMORY_HEAPS ? memory->memoryHeapCount : VK_MAX_MEMORY_HEAPS;
    for (uint32_t i = 0; i < heaps; i++) {
        const VkMemoryHeap *heap = &memory->memoryHeaps[i];
        uint64_t *total = !unified && (heap->flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ? &out->dedicated_memory
                                                                                      : &out->shared_memory;
        *total = add_saturated(*total, heap->size);
    }
}
