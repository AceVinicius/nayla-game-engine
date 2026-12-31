#include "src/gpu/vulkan/select.h"

/* GPU-031: a full row of the widest texture must meet GPU-054. */
#define DIMENSION_STEP 64u

EngineResult gpu_vk_select(const GpuVkAdapterRecord *record, uint32_t *out_family, const char **out_missing) {
    *out_family = 0;
    *out_missing = NULL;
    /* A nonzero variant is not the Vulkan API, whatever its numbers say. */
    if (VK_API_VERSION_VARIANT(record->api_version) != 0 || record->api_version < VK_API_VERSION_1_3) {
        *out_missing = "Vulkan 1.3";
    } else if (!record->dynamic_rendering) {
        *out_missing = "the dynamicRendering feature";
    } else if (!record->synchronization2) {
        *out_missing = "the synchronization2 feature";
    } else if (!record->timeline_semaphore) {
        *out_missing = "the timelineSemaphore feature";
    } else if (record->max_buffer_size == 0) {
        *out_missing = "a usable maxBufferSize";
    } else if (record->max_image_dimension_2d < DIMENSION_STEP) {
        *out_missing = "a usable maxImageDimension2D";
    } else {
        for (uint32_t i = 0; i < record->family_count; i++) {
            if ((record->families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && record->families[i].queueCount > 0) {
                *out_family = i;
                return ENGINE_RESULT_SUCCESS;
            }
        }
        *out_missing = "a graphics queue family";
    }
    return ENGINE_RESULT_NOT_SUPPORTED;
}

GpuCapabilities gpu_vk_capabilities(const GpuVkAdapterRecord *record, bool present) {
    return (GpuCapabilities){
        .max_buffer_size = record->max_buffer_size > INT64_MAX ? INT64_MAX : record->max_buffer_size,
        .max_texture_dimension_2d = record->max_image_dimension_2d / DIMENSION_STEP * DIMENSION_STEP,
        /* GPU-100: of the three formats, SPIR-V. */
        .flags = GPU_CAPABILITY_SHADER_SPIRV | (present ? GPU_CAPABILITY_PRESENT : 0),
    };
}

uint32_t gpu_vk_memory_type(const VkPhysicalDeviceMemoryProperties *memory, uint32_t type_bits,
                            VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred) {
    /* Lazy memory is for transient attachments only; protected and AMD
     * device-coherent memory need features that are not enabled. */
    const VkMemoryPropertyFlags unusable = VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT |
                                           VK_MEMORY_PROPERTY_PROTECTED_BIT |
                                           VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD;
    uint32_t best = GPU_VK_NO_MEMORY_TYPE;
    int best_score = -1;
    for (uint32_t i = 0; i < memory->memoryTypeCount && i < VK_MAX_MEMORY_TYPES; i++) {
        const VkMemoryType type = memory->memoryTypes[i];
        if (!(type_bits & (1u << i)) || (type.propertyFlags & required) != required ||
            (type.propertyFlags & unusable) || type.heapIndex >= memory->memoryHeapCount ||
            type.heapIndex >= VK_MAX_MEMORY_HEAPS) {
            continue;
        }
        int score = 0;
        for (VkMemoryPropertyFlags rest = type.propertyFlags & preferred; rest != 0; rest &= rest - 1) {
            score++;
        }
        if (score > best_score) {
            best = i;
            best_score = score;
        }
    }
    return best;
}
