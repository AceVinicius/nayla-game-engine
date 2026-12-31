/* contract/gpu_commands_driver: what only forced driver results and watched
 * driver calls show about recording, submission and waiting: an unfinished
 * submission, a timeout, failed calls, barriers and a lost device (GPU-016,
 * GPU-050, GPU-060, GPU-061, GPU-062). */

#include <string.h>

#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/resource.h"
#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"

/* The backend's calls of these functions come here: the executable's definition
 * wins over the loader's. Each forwards to the driver unless a result is forced. */
static struct {
    VkResult pool, begin, end, submit, wait, idle, counter; /* VK_SUCCESS: forward */
    bool unfinished; /* the semaphore counter reads 0 */
} calls;

/* The waits made, for what a destroyed image was preceded by. */
static struct {
    uint64_t value;      /* of the last vkWaitSemaphores */
    bool idle;           /* vkQueueWaitIdle ran */
    uint64_t destroyed;  /* `value` when vkDestroyImage ran */
    bool destroyed_idle; /* `idle` then */
    uint32_t images;     /* destroyed */
} waits;

/* The barriers recorded, for the order validation cannot see (GPU-062) or that
 * a fast driver hides. */
static struct {
    /* Of the current recording. */
    uint32_t copies, passes;
    bool host, copy, pass; /* a barrier to the host, a copy, a pass is noted */
    VkImage pass_image;    /* of the noted pass barrier */
} noted;

static struct {
    uint32_t flushed, unflushed;           /* ends of recordings with a copy */
    uint32_t later_copies, unordered_copies;
    uint32_t later_passes, unordered_passes;
} order;

#define NEXT(device, name) ((PFN_##name)vkGetDeviceProcAddr(device, #name))

static VkDevice current; /* for the calls that take no VkDevice */

VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo *info,
                                                   const VkAllocationCallbacks *allocator, VkCommandPool *pool) {
    return calls.pool != VK_SUCCESS ? calls.pool : NEXT(device, vkCreateCommandPool)(device, info, allocator, pool);
}

VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer commands, const VkCommandBufferBeginInfo *info) {
    memset(&noted, 0, sizeof noted);
    return calls.begin != VK_SUCCESS ? calls.begin : NEXT(current, vkBeginCommandBuffer)(commands, info);
}

VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer commands) {
    if (noted.copies != 0) {
        *(noted.host ? &order.flushed : &order.unflushed) += 1;
    }
    /* Ended even when the failure is forced: a buffer left recording could not
     * be begun again. */
    const VkResult driver = NEXT(current, vkEndCommandBuffer)(commands);
    return calls.end != VK_SUCCESS ? calls.end : driver;
}

VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer commands, const VkDependencyInfo *info) {
    for (uint32_t i = 0; i < info->memoryBarrierCount; i++) {
        const VkMemoryBarrier2 *barrier = &info->pMemoryBarriers[i];
        if ((barrier->srcStageMask & VK_PIPELINE_STAGE_2_COPY_BIT) &&
            (barrier->srcAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT)) {
            noted.host |= (barrier->dstStageMask & VK_PIPELINE_STAGE_2_HOST_BIT) &&
                              (barrier->dstAccessMask & VK_ACCESS_2_HOST_READ_BIT);
            noted.copy |= (barrier->dstStageMask & VK_PIPELINE_STAGE_2_COPY_BIT) &&
                              (barrier->dstAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT);
        }
    }
    /* A target's writes before its next pass: the only image barrier that keeps
     * the attachment layout on both sides. */
    for (uint32_t i = 0; i < info->imageMemoryBarrierCount; i++) {
        const VkImageMemoryBarrier2 *barrier = &info->pImageMemoryBarriers[i];
        if (barrier->oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
            barrier->newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
            (barrier->srcStageMask & VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT) &&
            (barrier->srcAccessMask & VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT) &&
            (barrier->dstStageMask & VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT) &&
            (barrier->dstAccessMask & VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)) {
            noted.pass = true;
            noted.pass_image = barrier->image;
        }
    }
    NEXT(current, vkCmdPipelineBarrier2)(commands, info);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer commands, const VkRenderingInfo *info) {
    if (noted.passes++ != 0) {
        order.later_passes++;
        order.unordered_passes += !noted.pass;
    }
    noted.pass = false;
    NEXT(current, vkCmdBeginRendering)(commands, info);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer(VkCommandBuffer commands, VkImage image, VkImageLayout layout,
                                                  VkBuffer buffer, uint32_t count, const VkBufferImageCopy *regions) {
    if (noted.copies++ != 0) {
        order.later_copies++;
        order.unordered_copies += !noted.copy;
    }
    noted.copy = noted.host = false;
    NEXT(current, vkCmdCopyImageToBuffer)(commands, image, layout, buffer, count, regions);
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue queue, uint32_t count, const VkSubmitInfo2 *submits,
                                              VkFence fence) {
    return calls.submit != VK_SUCCESS ? calls.submit : NEXT(current, vkQueueSubmit2)(queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice device, const VkSemaphoreWaitInfo *info, uint64_t timeout) {
    waits.value = info->pValues[0];
    return calls.wait != VK_SUCCESS ? calls.wait : NEXT(device, vkWaitSemaphores)(device, info, timeout);
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue queue) {
    waits.idle = true;
    return calls.idle != VK_SUCCESS ? calls.idle : NEXT(current, vkQueueWaitIdle)(queue);
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks *allocator) {
    waits.destroyed = waits.value;
    waits.destroyed_idle = waits.idle;
    waits.images++;
    NEXT(device, vkDestroyImage)(device, image, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetSemaphoreCounterValue(VkDevice device, VkSemaphore semaphore, uint64_t *value) {
    if (calls.counter != VK_SUCCESS) {
        return calls.counter;
    }
    if (calls.unfinished) {
        *value = 0;
        return VK_SUCCESS;
    }
    return NEXT(device, vkGetSemaphoreCounterValue)(device, semaphore, value);
}

/* One ERROR per failed call, which is then expected. */
static int logged_once(GpuTestLog *log, uint32_t errors) {
    CHECK(log->errors == errors + GPU_TEST_ERROR_RECORDS, "%u errors logged", (unsigned)(log->errors - errors));
    log->errors = errors;
    return 0;
}

static int submit_fails(GpuQueue *queue, GpuCommandBuffer *cmd, EngineResult expected) {
    uint64_t value = 7;
    EXPECT(gpu_queue_submit(queue, cmd, &value), expected);
    CHECK(value == 0, "value not reset");
    return 0;
}

static int failures(GpuDevice *device, GpuTestLog *log) {
    GpuQueue *queue = gpu_device_get_queue(device);
    GpuCommandBuffer *cmd = POISON(GpuCommandBuffer);
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    uint32_t errors = log->errors;
    calls.pool = VK_ERROR_OUT_OF_HOST_MEMORY;
    EXPECT(gpu_command_buffer_create(&cmd, device, &allocator), ENGINE_RESULT_OUT_OF_MEMORY);
    calls.pool = VK_SUCCESS;
    CHECK(cmd == NULL && tracker.allocs == 1 && tracker.live_count == 0, "partial state is left");
    CHECK(device->child_count == 0, "a child is counted");
    CHECK(logged_once(log, errors) == 0, "pool");

    /* A new texture, so the first submission carries its transition. */
    const GpuTextureDesc desc = {8, 8, GPU_FORMAT_RGBA8_UNORM,
                                 GPU_TEXTURE_USAGE_RENDER_TARGET | GPU_TEXTURE_USAGE_COPY_SOURCE};
    GpuTexture *texture = NULL;
    CHECK_OK(gpu_texture_create(&texture, device, engine_default_allocator(), &desc));
    CHECK_OK(gpu_command_buffer_create(&cmd, device, engine_default_allocator()));

    calls.begin = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    EXPECT(gpu_cmd_begin(cmd), ENGINE_RESULT_OUT_OF_MEMORY);
    calls.begin = VK_SUCCESS;
    CHECK(logged_once(log, errors) == 0, "begin");
    EXPECT(gpu_cmd_end(cmd), ENGINE_RESULT_INVALID_STATE);

    CHECK_OK(gpu_cmd_begin(cmd));
    calls.end = VK_ERROR_OUT_OF_HOST_MEMORY;
    EXPECT(gpu_cmd_end(cmd), ENGINE_RESULT_OUT_OF_MEMORY);
    calls.end = VK_SUCCESS;
    CHECK(logged_once(log, errors) == 0, "end");
    CHECK(submit_fails(queue, cmd, ENGINE_RESULT_INVALID_STATE) == 0, "initial after a failed end");

    /* A failed begin drops the ended recording (GPU-050). */
    CHECK_OK(gpu_cmd_begin(cmd));
    CHECK_OK(gpu_cmd_end(cmd));
    calls.begin = VK_ERROR_OUT_OF_HOST_MEMORY;
    EXPECT(gpu_cmd_begin(cmd), ENGINE_RESULT_OUT_OF_MEMORY);
    calls.begin = VK_SUCCESS;
    CHECK(logged_once(log, errors) == 0, "begin from ended");
    CHECK(submit_fails(queue, cmd, ENGINE_RESULT_INVALID_STATE) == 0, "initial after a failed begin");

    CHECK_OK(gpu_cmd_begin(cmd));
    CHECK_OK(gpu_cmd_transition_texture(cmd, texture, GPU_TEXTURE_STATE_RENDER_TARGET,
                                        GPU_TEXTURE_STATE_COPY_SOURCE));
    CHECK_OK(gpu_cmd_end(cmd));
    calls.submit = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    CHECK(submit_fails(queue, cmd, ENGINE_RESULT_OUT_OF_MEMORY) == 0, "submit");
    calls.submit = VK_SUCCESS;
    CHECK(logged_once(log, errors) == 0, "submit");
    /* The same when recording the first transition fails (GPU-060). */
    calls.begin = VK_ERROR_OUT_OF_HOST_MEMORY;
    CHECK(submit_fails(queue, cmd, ENGINE_RESULT_OUT_OF_MEMORY) == 0, "prologue");
    calls.begin = VK_SUCCESS;
    CHECK(logged_once(log, errors) == 0, "prologue");
    /* Still ended, no value used, and the texture's first transition is kept:
     * without it the layer reports the transition recorded above. */
    uint64_t value = 0;
    CHECK_OK(gpu_queue_submit(queue, cmd, &value));
    CHECK(value == 1, "value %llu", (unsigned long long)value);

    /* A failed query leaves the buffer submitted (GPU-050): the next begin
     * still asks whether it has finished. */
    calls.counter = VK_ERROR_OUT_OF_HOST_MEMORY;
    EXPECT(gpu_cmd_begin(cmd), ENGINE_RESULT_OUT_OF_MEMORY);
    calls.counter = VK_SUCCESS;
    CHECK(logged_once(log, errors) == 0, "counter");
    calls.unfinished = true;
    EXPECT(gpu_cmd_begin(cmd), ENGINE_RESULT_INVALID_STATE);
    calls.unfinished = false;
    calls.wait = VK_TIMEOUT;
    bool reached = true;
    CHECK_OK(gpu_queue_wait(queue, value, 0, &reached));
    CHECK(!reached, "a timeout reached the value");
    calls.wait = VK_ERROR_OUT_OF_HOST_MEMORY;
    reached = true;
    EXPECT(gpu_queue_wait(queue, value, 0, &reached), ENGINE_RESULT_OUT_OF_MEMORY);
    CHECK(!reached, "reached not reset");
    calls.wait = VK_SUCCESS;
    CHECK(logged_once(log, errors) == 0, "wait");
    CHECK_OK(gpu_queue_wait(queue, value, UINT64_MAX, &reached));
    CHECK(reached, "not reached");
    CHECK_OK(gpu_cmd_begin(cmd));
    CHECK_OK(gpu_cmd_end(cmd));
    gpu_command_buffer_destroy(cmd);
    gpu_texture_destroy(texture);
    return 0;
}

/* GPU-014 asks no wait for a texture the submission does not use, but it
 * carries the first transition: destroy waits. If the wait fails it waits for
 * the queue, and if that fails too it destroys nothing. */
static int destroy_waits(GpuDevice *device, GpuTestLog *log) {
    GpuQueue *queue = gpu_device_get_queue(device);
    const GpuTextureDesc desc = {8, 8, GPU_FORMAT_RGBA8_UNORM, GPU_TEXTURE_USAGE_RENDER_TARGET};
    GpuCommandBuffer *cmd = NULL;
    CHECK_OK(gpu_command_buffer_create(&cmd, device, engine_default_allocator()));
    uint32_t errors = log->errors;
    enum { WAITS, WAIT_FAILS, BOTH_FAIL, CASES };

    for (int fails = WAITS; fails < CASES; fails++) {
        GpuTexture *texture = NULL;
        CHECK_OK(gpu_texture_create(&texture, device, engine_default_allocator(), &desc));
        CHECK_OK(gpu_cmd_begin(cmd));
        CHECK_OK(gpu_cmd_end(cmd));
        uint64_t value = 0;
        CHECK_OK(gpu_queue_submit(queue, cmd, &value));
        const uint32_t children = device->child_count;
        waits.value = waits.destroyed = 0;
        waits.idle = waits.destroyed_idle = false;
        waits.images = 0;
        calls.wait = fails == WAITS ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;
        calls.idle = fails == BOTH_FAIL ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
        gpu_texture_destroy(texture);
        calls.wait = calls.idle = VK_SUCCESS;
        if (fails == BOTH_FAIL) {
            CHECK(waits.images == 0 && device->child_count == children, "destroyed while it may be in use");
            /* The wait, the idle wait and the leak. */
            CHECK(log->errors == errors + 3 * GPU_TEST_ERROR_RECORDS, "%u errors", (unsigned)(log->errors - errors));
            log->errors = errors;
            /* Left whole, so it can still go once a wait works. */
            gpu_texture_destroy(texture);
        }
        CHECK(waits.images == 1 && device->child_count == children - 1, "not destroyed: %d", fails);
        CHECK(waits.destroyed == value, "destroyed before the wait for %llu", (unsigned long long)value);
        CHECK(waits.destroyed_idle == (fails != WAITS), "idle wait: %d", fails);
        if (fails == WAIT_FAILS) {
            CHECK(logged_once(log, errors) == 0, "destroy");
        }
        CHECK(log->errors == errors, "errors logged");
        bool reached = false;
        CHECK_OK(gpu_queue_wait(queue, value, UINT64_MAX, &reached));
    }
    gpu_command_buffer_destroy(cmd);
    return 0;
}

/* Two passes on one target, then two copies to the same bytes: each second one
 * is ordered after the first, and the copies reach the host (GPU-062). */
static int ordering(GpuDevice *device) {
    GpuQueue *queue = gpu_device_get_queue(device);
    const GpuTextureDesc desc = {8, 8, GPU_FORMAT_RGBA8_UNORM,
                                 GPU_TEXTURE_USAGE_RENDER_TARGET | GPU_TEXTURE_USAGE_COPY_SOURCE};
    const GpuBufferDesc bytes = {UINT64_C(8) * 256, GPU_BUFFER_USAGE_COPY_DESTINATION, GPU_MEMORY_READBACK};
    GpuTexture *texture = NULL;
    GpuBuffer *buffer = NULL;
    GpuCommandBuffer *cmd = NULL;
    CHECK_OK(gpu_texture_create(&texture, device, engine_default_allocator(), &desc));
    CHECK_OK(gpu_buffer_create(&buffer, device, engine_default_allocator(), &bytes));
    CHECK_OK(gpu_command_buffer_create(&cmd, device, engine_default_allocator()));
    memset(&order, 0, sizeof order);

    CHECK_OK(gpu_cmd_begin(cmd));
    const GpuRenderPassDesc pass = {texture, {0, 0, 0, 0}};
    for (int i = 0; i < 2; i++) {
        CHECK_OK(gpu_cmd_begin_render_pass(cmd, &pass));
        CHECK_OK(gpu_cmd_end_render_pass(cmd));
    }
    CHECK_OK(gpu_cmd_transition_texture(cmd, texture, GPU_TEXTURE_STATE_RENDER_TARGET,
                                        GPU_TEXTURE_STATE_COPY_SOURCE));
    const GpuTextureToBufferCopy copy = {texture, buffer, 0, 0, 0, 8, 8, 256, 0};
    CHECK_OK(gpu_cmd_copy_texture_to_buffer(cmd, &copy));
    CHECK_OK(gpu_cmd_copy_texture_to_buffer(cmd, &copy));
    CHECK_OK(gpu_cmd_end(cmd));
    CHECK(order.later_passes == 1 && order.unordered_passes == 0, "passes: %u later, %u unordered",
          (unsigned)order.later_passes, (unsigned)order.unordered_passes);
    CHECK(order.later_copies == 1 && order.unordered_copies == 0, "copies: %u later, %u unordered",
          (unsigned)order.later_copies, (unsigned)order.unordered_copies);
    CHECK(order.flushed == 1 && order.unflushed == 0, "host: %u flushed, %u not", (unsigned)order.flushed,
          (unsigned)order.unflushed);

    CHECK(noted.pass_image == texture->vk, "the pass barrier is of another image");

    uint64_t value = 0;
    CHECK_OK(gpu_queue_submit(queue, cmd, &value));
    bool reached = false;
    CHECK_OK(gpu_queue_wait(queue, value, UINT64_MAX, &reached));
    gpu_command_buffer_destroy(cmd);
    gpu_buffer_destroy(buffer);
    gpu_texture_destroy(texture);
    return 0;
}

/* GPU-016: the loss a submission detects is sticky; argument and state checks
 * still come first; destroy stays valid. */
static int lost(GpuDevice *device, GpuTestLog *log) {
    GpuQueue *queue = gpu_device_get_queue(device);
    const GpuTextureDesc desc = {8, 8, GPU_FORMAT_RGBA8_UNORM, GPU_TEXTURE_USAGE_RENDER_TARGET};
    GpuTexture *texture = NULL;
    GpuCommandBuffer *ended = NULL, *recording = NULL, *other = POISON(GpuCommandBuffer);
    CHECK_OK(gpu_texture_create(&texture, device, engine_default_allocator(), &desc));
    CHECK_OK(gpu_command_buffer_create(&ended, device, engine_default_allocator()));
    CHECK_OK(gpu_command_buffer_create(&recording, device, engine_default_allocator()));
    /* A submission carries the texture's first transition, for its destroy. */
    CHECK_OK(gpu_cmd_begin(ended));
    CHECK_OK(gpu_cmd_end(ended));
    uint64_t value = 0;
    CHECK_OK(gpu_queue_submit(queue, ended, &value));
    bool reached = false;
    CHECK_OK(gpu_queue_wait(queue, value, UINT64_MAX, &reached));
    CHECK_OK(gpu_cmd_begin(ended));
    CHECK_OK(gpu_cmd_end(ended));
    CHECK_OK(gpu_cmd_begin(recording));

    const uint32_t errors = log->errors;
    calls.submit = VK_ERROR_DEVICE_LOST;
    CHECK(submit_fails(queue, ended, ENGINE_RESULT_NOT_SUPPORTED) == 0, "loss");
    calls.submit = VK_SUCCESS;
    CHECK(device->lost, "the loss is not recorded");
    CHECK(submit_fails(queue, ended, ENGINE_RESULT_NOT_SUPPORTED) == 0, "sticky");
    CHECK(submit_fails(queue, recording, ENGINE_RESULT_INVALID_STATE) == 0, "state first");
    EXPECT(gpu_command_buffer_create(&other, device, engine_default_allocator()), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(other == NULL, "out not reset");
    EXPECT(gpu_cmd_begin(ended), ENGINE_RESULT_NOT_SUPPORTED);
    EXPECT(gpu_cmd_begin(recording), ENGINE_RESULT_INVALID_STATE);
    const GpuRenderPassDesc pass = {texture, {0, 0, 0, 0}};
    EXPECT(gpu_cmd_begin_render_pass(recording, &pass), ENGINE_RESULT_NOT_SUPPORTED);
    EXPECT(gpu_cmd_end_render_pass(recording), ENGINE_RESULT_INVALID_STATE);
    EXPECT(gpu_cmd_end(recording), ENGINE_RESULT_NOT_SUPPORTED);
    reached = true;
    EXPECT(gpu_queue_wait(queue, 0, UINT64_MAX, &reached), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(!reached, "reached not reset");
    CHECK(logged_once(log, errors) == 0, "loss");
    gpu_command_buffer_destroy(recording);
    gpu_command_buffer_destroy(ended);
    waits.value = 0;
    waits.images = 0;
    gpu_texture_destroy(texture);
    CHECK(waits.images == 1 && waits.value == 0, "a lost device was waited for");
    CHECK(device->child_count == 0, "a child is left");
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
        current = device->vk;
        status = failures(device, &log) || destroy_waits(device, &log) || ordering(device) ||
                 lost(device, &log);
    }
    gpu_device_destroy(device);
    gpu_instance_destroy(instance);
    return gpu_test_verdict(&log, status);
}
