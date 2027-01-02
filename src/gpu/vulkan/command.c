/* Command recording, submission and waiting (GPU-046 .. GPU-062). */

#include <math.h>

#include "src/gpu/args.h"
#include "src/gpu/vulkan/command.h"
#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/pipeline.h"
#include "src/gpu/vulkan/resource.h"
#include "src/gpu/vulkan/swapchain.h"

/* How an image is used on one side of a barrier. */
typedef struct {
    VkPipelineStageFlags2 stage;
    VkAccessFlags2 access;
    VkImageLayout layout;
} ImageUse;

/* Compound literals, each one local to the block that uses it: the 64-bit flags
 * are `static const` variables, which MSVC takes in no static initializer. */
#define RENDER_TARGET_USE                                                                                        \
    ((const ImageUse){VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,                                           \
                      VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,           \
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL})
#define COPY_SOURCE_USE                                                                                          \
    ((const ImageUse){VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,                               \
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL})
/* A new image, and where its first transition takes it (GPU-045). */
#define NEW_USE ((const ImageUse){VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED})
#define FIRST_USE                                                                                                \
    ((const ImageUse){VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,                                                      \
                      VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,                               \
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL})

/* A swapchain image in and out of PRESENT. All stages, to chain with the wait on
 * the acquire semaphore; out of PRESENT the contents are undefined (GPU-046). */
#define FROM_PRESENT                                                                                             \
    ((const ImageUse){VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED})
#define TO_PRESENT                                                                                               \
    ((const ImageUse){VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR})

static void image_barrier(VkCommandBuffer commands, VkImage image, const ImageUse *before, const ImageUse *after) {
    const VkImageMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = before->stage,
        .srcAccessMask = before->access,
        .dstStageMask = after->stage,
        .dstAccessMask = after->access,
        .oldLayout = before->layout,
        .newLayout = after->layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    const VkDependencyInfo dependency = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                         .imageMemoryBarrierCount = 1,
                                         .pImageMemoryBarriers = &barrier};
    vkCmdPipelineBarrier2(commands, &dependency);
}

/* Orders what copies wrote before `stage` (GPU-047, GPU-062). */
static void after_copies(VkCommandBuffer commands, VkPipelineStageFlags2 stage, VkAccessFlags2 access) {
    const VkMemoryBarrier2 barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                      .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                                      .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                      .dstStageMask = stage,
                                      .dstAccessMask = access};
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &barrier};
    vkCmdPipelineBarrier2(commands, &dependency);
}

static VkResult begin_once(VkCommandBuffer commands) {
    const VkCommandBufferBeginInfo info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                           .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    return vkBeginCommandBuffer(commands, &info); /* resets it (the pool allows that) */
}

static void release_commands(GpuCommandBuffer *cmd) {
    vkDestroyCommandPool(cmd->device->vk, cmd->pool, NULL); /* frees both buffers */
    engine_free(cmd->allocator, cmd);
}

static EngineResult build_commands(GpuCommandBuffer *cmd) {
    GpuDevice *device = cmd->device;
    const VkCommandPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = device->queue.family};
    VkResult driver = vkCreateCommandPool(device->vk, &pool_info, NULL, &cmd->pool);
    if (driver != VK_SUCCESS) {
        cmd->pool = VK_NULL_HANDLE;
        return gpu_vk_device_fail(device, "vkCreateCommandPool", driver);
    }
    const VkCommandBufferAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                              .commandPool = cmd->pool,
                                              .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                              .commandBufferCount = 2};
    VkCommandBuffer buffers[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    driver = vkAllocateCommandBuffers(device->vk, &info, buffers);
    if (driver != VK_SUCCESS) {
        return gpu_vk_device_fail(device, "vkAllocateCommandBuffers", driver);
    }
    cmd->vk = buffers[0];
    cmd->prologue = buffers[1];
    return ENGINE_RESULT_SUCCESS;
}

EngineResult gpu_command_buffer_create(GpuCommandBuffer **out, GpuDevice *device, const EngineAllocator *allocator) {
    GPU_RESET(out, NULL);
    if (device) {
        gpu_vk_device_flush_messages(device);
    }
    if (!out || !device || !gpu_allocator_is_usable(allocator)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (device->lost) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    GpuCommandBuffer *cmd = engine_alloc(allocator, sizeof *cmd, ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
    if (!cmd) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    *cmd = (GpuCommandBuffer){.allocator = allocator, .device = device, .state = GPU_VK_COMMANDS_INITIAL};

    const EngineResult result = build_commands(cmd);
    if (result != ENGINE_RESULT_SUCCESS) {
        release_commands(cmd);
        gpu_vk_device_flush_messages(device);
        return result;
    }
    gpu_vk_device_flush_messages(device);
    device->child_count++;
    *out = cmd;
    return ENGINE_RESULT_SUCCESS;
}

void gpu_command_buffer_destroy(GpuCommandBuffer *cmd) {
    if (!cmd) {
        return;
    }
    GpuDevice *device = cmd->device;
    release_commands(cmd);
    device->child_count--;
    gpu_vk_device_flush_messages(device);
}

/* The state and loss checks every recording call ends with (GPU-010, GPU-016).
 * The arguments are already checked. */
static EngineResult require(const GpuCommandBuffer *cmd, GpuVkCommandState state) {
    if (cmd->state != state) {
        return ENGINE_RESULT_INVALID_STATE;
    }
    return cmd->device->lost ? ENGINE_RESULT_NOT_SUPPORTED : ENGINE_RESULT_SUCCESS;
}

/* GPU-050: whether the submission is still unfinished. On a lost device nothing
 * is pending; the caller then reports the loss. */
static EngineResult check_finished(const GpuCommandBuffer *cmd) {
    GpuDevice *device = cmd->device;
    if (cmd->state != GPU_VK_COMMANDS_SUBMITTED || device->lost) {
        return ENGINE_RESULT_SUCCESS;
    }
    uint64_t completed = 0;
    const VkResult driver = vkGetSemaphoreCounterValue(device->vk, device->queue.timeline, &completed);
    if (driver != VK_SUCCESS) {
        return gpu_vk_device_fail(device, "vkGetSemaphoreCounterValue", driver);
    }
    return completed < cmd->value ? ENGINE_RESULT_INVALID_STATE : ENGINE_RESULT_SUCCESS;
}

EngineResult gpu_cmd_begin(GpuCommandBuffer *cmd) {
    if (!cmd) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    GpuDevice *device = cmd->device;
    gpu_vk_device_flush_messages(device);
    if (cmd->state == GPU_VK_COMMANDS_RECORDING || cmd->state == GPU_VK_COMMANDS_IN_PASS) {
        return ENGINE_RESULT_INVALID_STATE;
    }
    EngineResult result = check_finished(cmd);
    if (result == ENGINE_RESULT_SUCCESS && device->lost) {
        result = ENGINE_RESULT_NOT_SUPPORTED;
    }
    if (result == ENGINE_RESULT_SUCCESS) {
        const VkResult driver = begin_once(cmd->vk);
        if (driver == VK_SUCCESS) {
            cmd->state = GPU_VK_COMMANDS_RECORDING;
        } else {
            cmd->state = GPU_VK_COMMANDS_INITIAL; /* GPU-050 */
            result = gpu_vk_device_fail(device, "vkBeginCommandBuffer", driver);
        }
    }
    gpu_vk_device_flush_messages(device);
    return result;
}

EngineResult gpu_cmd_end(GpuCommandBuffer *cmd) {
    if (!cmd) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    gpu_vk_device_flush_messages(cmd->device);
    EngineResult result = require(cmd, GPU_VK_COMMANDS_RECORDING);
    if (result != ENGINE_RESULT_SUCCESS) {
        return result;
    }
    /* GPU-062: the host may read once the submission's value is reached. */
    after_copies(cmd->vk, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    const VkResult driver = vkEndCommandBuffer(cmd->vk);
    if (driver == VK_SUCCESS) {
        cmd->state = GPU_VK_COMMANDS_ENDED;
    } else {
        cmd->state = GPU_VK_COMMANDS_INITIAL; /* GPU-050 */
        result = gpu_vk_device_fail(cmd->device, "vkEndCommandBuffer", driver);
    }
    gpu_vk_device_flush_messages(cmd->device);
    return result;
}

/* The use of a state for this texture, or false: PRESENT is only for swapchain
 * images (GPU-047). */
static bool state_use(const GpuTexture *texture, GpuTextureState state, ImageUse present, ImageUse *out) {
    if (state == GPU_TEXTURE_STATE_PRESENT && texture->swapchain_image) {
        *out = present;
    } else if (state == GPU_TEXTURE_STATE_RENDER_TARGET) {
        *out = RENDER_TARGET_USE;
    } else if (state == GPU_TEXTURE_STATE_COPY_SOURCE && (texture->desc.usage & GPU_TEXTURE_USAGE_COPY_SOURCE)) {
        *out = COPY_SOURCE_USE;
    } else {
        return false;
    }
    return true;
}

EngineResult gpu_cmd_transition_texture(GpuCommandBuffer *cmd, GpuTexture *texture, GpuTextureState before, GpuTextureState after) {
    if (cmd) {
        gpu_vk_device_flush_messages(cmd->device);
    }
    if (!cmd || !texture || texture->device != cmd->device || before == after) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    ImageUse from;
    ImageUse to;
    if (!state_use(texture, before, FROM_PRESENT, &from) || !state_use(texture, after, TO_PRESENT, &to)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    const EngineResult result = require(cmd, GPU_VK_COMMANDS_RECORDING);
    if (result == ENGINE_RESULT_SUCCESS) {
        image_barrier(cmd->vk, texture->vk, &from, &to);
        gpu_vk_device_flush_messages(cmd->device);
    }
    return result;
}

/* GPU-052; a NaN fails both comparisons but is refused before. */
static float unit_clamp(float value) {
    return value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
}

EngineResult gpu_cmd_begin_render_pass(GpuCommandBuffer *cmd, const GpuRenderPassDesc *desc) {
    if (cmd) {
        gpu_vk_device_flush_messages(cmd->device);
    }
    if (!cmd || !desc || !desc->color_target || desc->color_target->device != cmd->device) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    VkRenderingAttachmentInfo attachment = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = desc->color_target->view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    for (int i = 0; i < 4; i++) {
        if (!isfinite(desc->clear_color[i])) {
            return ENGINE_RESULT_INVALID_ARGUMENT;
        }
        attachment.clearValue.color.float32[i] = unit_clamp(desc->clear_color[i]);
    }
    const EngineResult result = require(cmd, GPU_VK_COMMANDS_RECORDING);
    if (result != ENGINE_RESULT_SUCCESS) {
        return result;
    }
    const GpuTexture *target = desc->color_target;
    /* Two passes on one target need no transition from the caller, but their
     * writes are still ordered. */
    image_barrier(cmd->vk, target->vk, &RENDER_TARGET_USE, &RENDER_TARGET_USE);
    const VkRenderingInfo info = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {.extent = {target->desc.width, target->desc.height}},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &attachment,
    };
    vkCmdBeginRendering(cmd->vk, &info);
    /* GPU-113: the whole target; the negative height puts y = 1 at row 0. */
    const float width = (float)target->desc.width, height = (float)target->desc.height;
    const VkViewport viewport = {0.0f, height, width, -height, 0.0f, 1.0f};
    vkCmdSetViewport(cmd->vk, 0, 1, &viewport);
    vkCmdSetScissor(cmd->vk, 0, 1, &info.renderArea);
    cmd->bound = (GpuVkBindings){.format = target->desc.format}; /* bindings end with the pass */
    cmd->state = GPU_VK_COMMANDS_IN_PASS;
    gpu_vk_device_flush_messages(cmd->device);
    return ENGINE_RESULT_SUCCESS;
}

EngineResult gpu_cmd_end_render_pass(GpuCommandBuffer *cmd) {
    if (!cmd) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    gpu_vk_device_flush_messages(cmd->device);
    const EngineResult result = require(cmd, GPU_VK_COMMANDS_IN_PASS);
    if (result == ENGINE_RESULT_SUCCESS) {
        vkCmdEndRendering(cmd->vk);
        cmd->state = GPU_VK_COMMANDS_RECORDING;
        gpu_vk_device_flush_messages(cmd->device);
    }
    return result;
}

/* GPU-053, GPU-054. The caller's numbers are untrusted: no bound is computed as
 * a sum of two of them. */
static bool copy_is_valid(const GpuCommandBuffer *cmd, const GpuTextureToBufferCopy *copy) {
    const GpuTexture *source = copy->source;
    const GpuBuffer *destination = copy->destination;
    if (!source || !destination || copy->reserved != 0 || source->device != cmd->device ||
        destination->device != cmd->device || !(source->desc.usage & GPU_TEXTURE_USAGE_COPY_SOURCE) ||
        destination->usage != GPU_BUFFER_USAGE_COPY_DESTINATION) {
        return false;
    }
    if (copy->width == 0 || copy->height == 0 || copy->x > source->desc.width ||
        copy->width > source->desc.width - copy->x || copy->y > source->desc.height ||
        copy->height > source->desc.height - copy->y) {
        return false;
    }
    const uint64_t row = (uint64_t)copy->width * 4;
    const uint64_t max_row = (uint64_t)cmd->device->capabilities.max_texture_dimension_2d * 4;
    if (copy->bytes_per_row % GPU_COPY_ROW_ALIGNMENT != 0 || copy->bytes_per_row < row ||
        copy->bytes_per_row > max_row || copy->destination_offset % GPU_COPY_OFFSET_ALIGNMENT != 0) {
        return false;
    }
    /* height and bytes_per_row are 32-bit, so this fits in 64. */
    const uint64_t length = (uint64_t)copy->bytes_per_row * (copy->height - 1) + row;
    return copy->destination_offset <= destination->size &&
           length <= destination->size - copy->destination_offset;
}

EngineResult gpu_cmd_copy_texture_to_buffer(GpuCommandBuffer *cmd, const GpuTextureToBufferCopy *copy) {
    if (cmd) {
        gpu_vk_device_flush_messages(cmd->device);
    }
    if (!cmd || !copy || !copy_is_valid(cmd, copy)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    const EngineResult result = require(cmd, GPU_VK_COMMANDS_RECORDING);
    if (result != ENGINE_RESULT_SUCCESS) {
        return result;
    }
    /* Copies to the same bytes stay in order. */
    after_copies(cmd->vk, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const VkBufferImageCopy region = {
        .bufferOffset = copy->destination_offset,
        .bufferRowLength = copy->bytes_per_row / 4, /* in texels */
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        /* Inside the texture, whose sides the driver's limit keeps small. */
        .imageOffset = {(int32_t)copy->x, (int32_t)copy->y, 0},
        .imageExtent = {copy->width, copy->height, 1},
    };
    vkCmdCopyImageToBuffer(cmd->vk, copy->source->vk, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, copy->destination->vk,
                           1, &region);
    gpu_vk_device_flush_messages(cmd->device);
    return ENGINE_RESULT_SUCCESS;
}

EngineResult gpu_cmd_bind_pipeline(GpuCommandBuffer *cmd, GpuPipeline *pipeline) {
    if (cmd) {
        gpu_vk_device_flush_messages(cmd->device);
    }
    if (!cmd || !pipeline || pipeline->device != cmd->device) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    /* GPU-121: the format is the pass's, so the state comes first. */
    if (cmd->state == GPU_VK_COMMANDS_IN_PASS && pipeline->color_format != cmd->bound.format) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    const EngineResult result = require(cmd, GPU_VK_COMMANDS_IN_PASS);
    if (result == ENGINE_RESULT_SUCCESS) {
        vkCmdBindPipeline(cmd->vk, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->vk);
        cmd->bound.stride = pipeline->stride;
        cmd->bound.end = pipeline->end;
        gpu_vk_device_flush_messages(cmd->device);
    }
    return result;
}

EngineResult gpu_cmd_bind_vertex_buffer(GpuCommandBuffer *cmd, GpuBuffer *buffer, uint64_t offset) {
    if (cmd) {
        gpu_vk_device_flush_messages(cmd->device);
    }
    if (!cmd || !buffer || buffer->device != cmd->device || buffer->usage != GPU_BUFFER_USAGE_VERTEX ||
        offset % 4 != 0 || offset >= buffer->size) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    const EngineResult result = require(cmd, GPU_VK_COMMANDS_IN_PASS);
    if (result == ENGINE_RESULT_SUCCESS) {
        vkCmdBindVertexBuffers(cmd->vk, 0, 1, &buffer->vk, &offset);
        cmd->bound.available = buffer->size - offset;
        gpu_vk_device_flush_messages(cmd->device);
    }
    return result;
}

EngineResult gpu_cmd_draw(GpuCommandBuffer *cmd, uint32_t vertex_count) {
    if (cmd) {
        gpu_vk_device_flush_messages(cmd->device);
    }
    if (!cmd || vertex_count == 0 || vertex_count % 3 != 0) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (cmd->state != GPU_VK_COMMANDS_IN_PASS || cmd->bound.stride == 0 || cmd->bound.available == 0) {
        return ENGINE_RESULT_INVALID_STATE;
    }
    EngineResult result = gpu_draw_fits(vertex_count, cmd->bound.stride, cmd->bound.end, cmd->bound.available);
    if (result == ENGINE_RESULT_SUCCESS) {
        result = require(cmd, GPU_VK_COMMANDS_IN_PASS); /* loss */
    }
    if (result == ENGINE_RESULT_SUCCESS) {
        vkCmdDraw(cmd->vk, vertex_count, 1, 0, 0);
        gpu_vk_device_flush_messages(cmd->device);
    }
    return result;
}

/* The first transition of every texture that has had none (GPU-045). */
static VkResult record_prologue(const GpuCommandBuffer *cmd) {
    const VkResult driver = begin_once(cmd->prologue);
    if (driver != VK_SUCCESS) {
        return driver;
    }
    for (const GpuTexture *texture = cmd->device->new_textures; texture; texture = texture->next_new) {
        image_barrier(cmd->prologue, texture->vk, &NEW_USE, &FIRST_USE);
    }
    /* GPU-084: presentable even if the caller never touches it. */
    for (const GpuSwapchain *swapchain = cmd->device->swapchains; swapchain; swapchain = swapchain->next) {
        if (swapchain->acquired && swapchain->acquired->fresh) {
            image_barrier(cmd->prologue, swapchain->acquired->texture.vk, &FROM_PRESENT, &TO_PRESENT);
        }
    }
    return vkEndCommandBuffer(cmd->prologue);
}

EngineResult gpu_queue_submit(GpuQueue *queue, GpuCommandBuffer *cmd, uint64_t *out_value) {
    GPU_RESET(out_value, 0);
    if (queue) {
        gpu_vk_device_flush_messages(queue->device);
    }
    if (!queue || !cmd || !out_value || cmd->device != queue->device) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    EngineResult result = require(cmd, GPU_VK_COMMANDS_ENDED);
    if (result != ENGINE_RESULT_SUCCESS) {
        return result;
    }
    GpuDevice *device = queue->device;
    VkCommandBufferSubmitInfo buffers[2];
    uint32_t count = 0;
    /* Section 13: the first submission after an acquire waits on it. */
    VkSemaphoreSubmitInfo waits[GPU_VK_MAX_SWAPCHAINS];
    uint32_t wait_count = 0;
    bool fresh = false;
    for (const GpuSwapchain *swapchain = device->swapchains; swapchain; swapchain = swapchain->next) {
        if (swapchain->acquired && swapchain->wait_pending) {
            waits[wait_count++] =
                (VkSemaphoreSubmitInfo){.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                        .semaphore = swapchain->acquire[swapchain->slot],
                                        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
        }
        fresh |= swapchain->acquired && swapchain->acquired->fresh;
    }
    if (device->new_textures || fresh) {
        const VkResult driver = record_prologue(cmd);
        if (driver != VK_SUCCESS) {
            result = gpu_vk_device_fail(device, "recording the first transitions", driver);
            gpu_vk_device_flush_messages(device);
            return result;
        }
        buffers[count++] = (VkCommandBufferSubmitInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                                                       .commandBuffer = cmd->prologue};
    }
    buffers[count++] = (VkCommandBufferSubmitInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                                                   .commandBuffer = cmd->vk};
    /* One per submission, so it cannot reach UINT64_MAX (GPU-060). */
    const VkSemaphoreSubmitInfo signal = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                          .semaphore = queue->timeline,
                                          .value = queue->last_value + 1,
                                          .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    const VkSubmitInfo2 submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                                  .waitSemaphoreInfoCount = wait_count,
                                  .pWaitSemaphoreInfos = waits,
                                  .commandBufferInfoCount = count,
                                  .pCommandBufferInfos = buffers,
                                  .signalSemaphoreInfoCount = 1,
                                  .pSignalSemaphoreInfos = &signal};
    const VkResult driver = vkQueueSubmit2(queue->vk, 1, &submit, VK_NULL_HANDLE);
    if (driver == VK_SUCCESS) {
        for (GpuTexture *texture = device->new_textures; texture; texture = texture->next_new) {
            texture->first_use = signal.value;
        }
        device->new_textures = NULL;
        for (GpuSwapchain *swapchain = device->swapchains; swapchain; swapchain = swapchain->next) {
            if (!swapchain->acquired) {
                continue;
            }
            if (swapchain->wait_pending) {
                swapchain->waited[swapchain->slot] = signal.value;
                swapchain->wait_pending = false;
            }
            swapchain->acquired->fresh = false;
            swapchain->submitted = true;
        }
        queue->last_value = signal.value;
        cmd->value = signal.value;
        cmd->state = GPU_VK_COMMANDS_SUBMITTED;
        *out_value = signal.value;
    } else {
        result = gpu_vk_device_fail(device, "vkQueueSubmit2", driver);
    }
    gpu_vk_device_flush_messages(device);
    return result;
}

static VkResult wait_value(const GpuDevice *device, uint64_t value, uint64_t timeout_ns) {
    const VkSemaphoreWaitInfo info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
                                      .semaphoreCount = 1,
                                      .pSemaphores = &device->queue.timeline,
                                      .pValues = &value};
    return vkWaitSemaphores(device->vk, &info, timeout_ns);
}

bool gpu_vk_queue_finish(GpuDevice *device, uint64_t value) {
    if (device->lost) {
        return true; /* nothing is pending */
    }
    VkResult driver = wait_value(device, value, UINT64_MAX);
    if (driver == VK_SUCCESS) {
        return true;
    }
    (void)gpu_vk_device_fail(device, "vkWaitSemaphores", driver);
    if (!device->lost) {
        driver = vkQueueWaitIdle(device->queue.vk); /* the other way to wait */
        if (driver == VK_SUCCESS) {
            return true;
        }
        (void)gpu_vk_device_fail(device, "vkQueueWaitIdle", driver);
    }
    return device->lost;
}

EngineResult gpu_queue_wait(GpuQueue *queue, uint64_t value, uint64_t timeout_ns, bool *out_reached) {
    GPU_RESET(out_reached, false);
    if (queue) {
        gpu_vk_device_flush_messages(queue->device);
    }
    /* A value never returned cannot hang (GPU-061). */
    if (!queue || !out_reached || value > queue->last_value) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    GpuDevice *device = queue->device;
    if (device->lost) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    const VkResult driver = wait_value(device, value, timeout_ns);
    EngineResult result = ENGINE_RESULT_SUCCESS;
    if (driver == VK_SUCCESS) {
        *out_reached = true;
    } else if (driver != VK_TIMEOUT) {
        result = gpu_vk_device_fail(device, "vkWaitSemaphores", driver);
    }
    gpu_vk_device_flush_messages(device);
    return result;
}
