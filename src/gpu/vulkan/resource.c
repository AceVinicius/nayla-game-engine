/* Buffers, render-target textures and their device memory (GPU-040, GPU-041,
 * GPU-045). */

#include <string.h>

#include "src/gpu/args.h"
#include "src/gpu/vulkan/command.h"
#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/instance.h"
#include "src/gpu/vulkan/resource.h"
#include "src/gpu/vulkan/select.h"

/* The one allocation of a resource. *out_flags: of the memory type used. */
static EngineResult allocate(GpuDevice *device, const VkMemoryRequirements *requirements,
                             VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred, VkDeviceMemory *out,
                             VkMemoryPropertyFlags *out_flags) {
    const uint32_t type =
        gpu_vk_memory_type(&device->memory, requirements->memoryTypeBits, required, preferred);
    if (type == GPU_VK_NO_MEMORY_TYPE) {
        ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "no memory type fits (bits 0x%x, flags 0x%x)",
                         (unsigned)requirements->memoryTypeBits, (unsigned)required);
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    /* Both are limits that the driver must not be asked to exceed:
     * VUID-vkAllocateMemory-pAllocateInfo-01713 and -maxMemoryAllocationCount-04101. */
    const uint32_t heap = device->memory.memoryTypes[type].heapIndex;
    if (requirements->size > device->memory.memoryHeaps[heap].size ||
        device->allocation_count >= device->max_allocations) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    const VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                       .allocationSize = requirements->size,
                                       .memoryTypeIndex = type};
    const VkResult driver = vkAllocateMemory(device->vk, &info, NULL, out);
    if (driver != VK_SUCCESS) {
        *out = VK_NULL_HANDLE;
        return gpu_vk_device_fail(device, "vkAllocateMemory", driver);
    }
    device->allocation_count++;
    *out_flags = device->memory.memoryTypes[type].propertyFlags;
    return ENGINE_RESULT_SUCCESS;
}

static void release_memory(GpuDevice *device, VkDeviceMemory memory) {
    if (memory != VK_NULL_HANDLE) {
        vkFreeMemory(device->vk, memory, NULL); /* unmaps too */
        device->allocation_count--;
    }
}

/* Also what releases a partly built buffer: a null handle is ignored. */
static void release_buffer(GpuBuffer *buffer) {
    vkDestroyBuffer(buffer->device->vk, buffer->vk, NULL);
    release_memory(buffer->device, buffer->memory);
    engine_free(buffer->allocator, buffer);
}

static EngineResult build_buffer(GpuBuffer *buffer) {
    GpuDevice *device = buffer->device;
    const bool upload = buffer->usage == GPU_BUFFER_USAGE_VERTEX;
    const VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                     .size = buffer->size,
                                     .usage = upload ? VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
                                                     : VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VkResult driver = vkCreateBuffer(device->vk, &info, NULL, &buffer->vk);
    if (driver != VK_SUCCESS) {
        buffer->vk = VK_NULL_HANDLE;
        return gpu_vk_device_fail(device, "vkCreateBuffer", driver);
    }
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device->vk, buffer->vk, &requirements);
    VkMemoryPropertyFlags flags = 0;
    /* Cached: the CPU reads a readback buffer. It only writes an upload one. */
    const EngineResult result = allocate(
        device, &requirements, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
        (upload ? 0u : VK_MEMORY_PROPERTY_HOST_CACHED_BIT) | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &buffer->memory,
        &flags);
    if (result != ENGINE_RESULT_SUCCESS) {
        return result;
    }
    buffer->coherent = (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
    driver = vkBindBufferMemory(device->vk, buffer->vk, buffer->memory, 0);
    return driver == VK_SUCCESS ? ENGINE_RESULT_SUCCESS : gpu_vk_device_fail(device, "vkBindBufferMemory", driver);
}

EngineResult gpu_buffer_create(GpuBuffer **out, GpuDevice *device, const EngineAllocator *allocator, const GpuBufferDesc *desc) {
    GPU_RESET(out, NULL);
    if (device) {
        gpu_vk_device_flush_messages(device);
    }
    if (!out || !device || !gpu_allocator_is_usable(allocator) || !desc || desc->size == 0 ||
        !gpu_buffer_pair_ok(desc)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (device->lost || desc->size > device->capabilities.max_buffer_size) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    GpuBuffer *buffer = engine_alloc(allocator, sizeof *buffer, ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
    if (!buffer) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    memset(buffer, 0, sizeof *buffer);
    buffer->allocator = allocator;
    buffer->device = device;
    buffer->size = desc->size;
    buffer->usage = desc->usage;

    const EngineResult result = build_buffer(buffer);
    if (result != ENGINE_RESULT_SUCCESS) {
        release_buffer(buffer);
        gpu_vk_device_flush_messages(device);
        return result;
    }
    gpu_vk_device_flush_messages(device);
    device->child_count++;
    *out = buffer;
    return ENGINE_RESULT_SUCCESS;
}

void gpu_buffer_destroy(GpuBuffer *buffer) {
    if (!buffer) {
        return;
    }
    GpuDevice *device = buffer->device;
    release_buffer(buffer);
    device->child_count--;
    gpu_vk_device_flush_messages(device);
}

/* The whole allocation, so no range has to meet nonCoherentAtomSize. */
static VkMappedMemoryRange whole_range(const GpuBuffer *buffer) {
    return (VkMappedMemoryRange){
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = buffer->memory, .size = VK_WHOLE_SIZE};
}

static EngineResult map_memory(GpuBuffer *buffer, void **out) {
    GpuDevice *device = buffer->device;
    VkResult driver = vkMapMemory(device->vk, buffer->memory, 0, VK_WHOLE_SIZE, 0, out);
    if (driver != VK_SUCCESS) {
        return gpu_vk_device_fail(device, "vkMapMemory", driver);
    }
    if (!buffer->coherent) {
        const VkMappedMemoryRange range = whole_range(buffer);
        driver = vkInvalidateMappedMemoryRanges(device->vk, 1, &range);
        if (driver != VK_SUCCESS) {
            vkUnmapMemory(device->vk, buffer->memory);
            return gpu_vk_device_fail(device, "vkInvalidateMappedMemoryRanges", driver);
        }
    }
    return ENGINE_RESULT_SUCCESS;
}

EngineResult gpu_buffer_map(GpuBuffer *buffer, uint64_t offset, uint64_t size, uint8_t **out) {
    GPU_RESET(out, NULL);
    if (buffer) {
        gpu_vk_device_flush_messages(buffer->device);
    }
    /* GPU-041: never computed as a sum. */
    if (!buffer || !out || size == 0 || offset > buffer->size || size > buffer->size - offset) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (buffer->mapped) {
        return ENGINE_RESULT_INVALID_STATE;
    }
    if (buffer->device->lost) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
#if SIZE_MAX < UINT64_MAX
    if (size > SIZE_MAX || offset > SIZE_MAX) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
#endif
    void *memory = NULL;
    const EngineResult result = map_memory(buffer, &memory);
    gpu_vk_device_flush_messages(buffer->device);
    if (result != ENGINE_RESULT_SUCCESS) {
        return result;
    }
    buffer->mapped = true;
    *out = (uint8_t *)memory + (size_t)offset;
    return ENGINE_RESULT_SUCCESS;
}

void gpu_buffer_unmap(GpuBuffer *buffer) {
    if (!buffer) {
        return;
    }
    GpuDevice *device = buffer->device;
    if (buffer->mapped) {
        /* Unmapping does not flush (GPU-062). Nothing to keep on a lost device. */
        if (!buffer->coherent && !device->lost) {
            const VkMappedMemoryRange range = whole_range(buffer);
            const VkResult driver = vkFlushMappedMemoryRanges(device->vk, 1, &range);
            if (driver != VK_SUCCESS) {
                (void)gpu_vk_device_fail(device, "vkFlushMappedMemoryRanges", driver); /* unmap returns nothing */
            }
        }
        vkUnmapMemory(device->vk, buffer->memory);
        buffer->mapped = false;
    }
    gpu_vk_device_flush_messages(device);
}

static void release_texture(GpuTexture *texture) {
    vkDestroyImageView(texture->device->vk, texture->view, NULL);
    vkDestroyImage(texture->device->vk, texture->vk, NULL);
    release_memory(texture->device, texture->memory);
    engine_free(texture->allocator, texture);
}

static EngineResult build_texture(GpuTexture *texture) {
    GpuDevice *device = texture->device;
    const GpuTextureDesc *desc = &texture->desc;
    const VkImageCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = gpu_vk_format(desc->format),
        .extent = {desc->width, desc->height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                 ((desc->usage & GPU_TEXTURE_USAGE_COPY_SOURCE) ? (VkImageUsageFlags)VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                                                                 : 0u),
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkResult driver = vkCreateImage(device->vk, &info, NULL, &texture->vk);
    if (driver != VK_SUCCESS) {
        texture->vk = VK_NULL_HANDLE;
        return gpu_vk_device_fail(device, "vkCreateImage", driver);
    }
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device->vk, texture->vk, &requirements);
    VkMemoryPropertyFlags flags = 0;
    const EngineResult result = allocate(device, &requirements, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                         &texture->memory, &flags);
    if (result != ENGINE_RESULT_SUCCESS) {
        return result;
    }
    driver = vkBindImageMemory(device->vk, texture->vk, texture->memory, 0);
    if (driver != VK_SUCCESS) {
        return gpu_vk_device_fail(device, "vkBindImageMemory", driver);
    }
    const VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                             .image = texture->vk,
                                             .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                             .format = info.format,
                                             .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    driver = vkCreateImageView(device->vk, &view_info, NULL, &texture->view);
    if (driver != VK_SUCCESS) {
        texture->view = VK_NULL_HANDLE;
        return gpu_vk_device_fail(device, "vkCreateImageView", driver);
    }
    return ENGINE_RESULT_SUCCESS;
}

EngineResult gpu_texture_create(GpuTexture **out, GpuDevice *device, const EngineAllocator *allocator, const GpuTextureDesc *desc) {
    GPU_RESET(out, NULL);
    if (device) {
        gpu_vk_device_flush_messages(device);
    }
    const uint32_t usages = GPU_TEXTURE_USAGE_RENDER_TARGET | GPU_TEXTURE_USAGE_COPY_SOURCE;
    if (!out || !device || !gpu_allocator_is_usable(allocator) || !desc || desc->width == 0 || desc->height == 0 ||
        (desc->format != GPU_FORMAT_RGBA8_UNORM && desc->format != GPU_FORMAT_BGRA8_UNORM) ||
        !(desc->usage & GPU_TEXTURE_USAGE_RENDER_TARGET) || (desc->usage & ~usages) != 0) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    const uint32_t max = device->capabilities.max_texture_dimension_2d;
    if (device->lost || desc->width > max || desc->height > max) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    GpuTexture *texture = engine_alloc(allocator, sizeof *texture, ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
    if (!texture) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    memset(texture, 0, sizeof *texture);
    texture->allocator = allocator;
    texture->device = device;
    texture->desc = *desc;

    const EngineResult result = build_texture(texture);
    if (result != ENGINE_RESULT_SUCCESS) {
        release_texture(texture);
        gpu_vk_device_flush_messages(device);
        return result;
    }
    gpu_vk_device_flush_messages(device);
    device->child_count++;
    texture->next_new = device->new_textures;
    device->new_textures = texture;
    *out = texture;
    return ENGINE_RESULT_SUCCESS;
}

void gpu_texture_destroy(GpuTexture *texture) {
    if (!texture) {
        return;
    }
    GpuDevice *device = texture->device;
    if (texture->swapchain_image) { /* GPU-084: borrowed, never the caller's to destroy */
        ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "a swapchain image cannot be destroyed");
        gpu_vk_device_flush_messages(device);
        return;
    }
    /* The first transition may ride on a submission that does not use the
     * texture, which GPU-014 does not ask the caller to wait for. */
    if (texture->first_use != 0 && !gpu_vk_queue_finish(device, texture->first_use)) {
        /* Leaked whole, and still a child, so the device is leaked too (GPU-014). */
        ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "texture leaked: its submission could not be waited for");
        gpu_vk_device_flush_messages(device);
        return;
    }
    for (GpuTexture **link = &device->new_textures; *link; link = &(*link)->next_new) {
        if (*link == texture) {
            *link = texture->next_new;
            break;
        }
    }
    release_texture(texture);
    device->child_count--;
    gpu_vk_device_flush_messages(device);
}
