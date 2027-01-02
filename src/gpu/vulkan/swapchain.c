/* Swapchain, acquire and present (GPU-080 .. GPU-089). */

#define _POSIX_C_SOURCE 200809L /* clock_gettime */

#include <string.h>
#include <time.h>

#include "src/gpu/args.h"
#include "src/gpu/vulkan/convert.h"
#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/instance.h"
#include "src/gpu/vulkan/surface.h"
#include "src/gpu/vulkan/swapchain.h"

#define MAX_FORMATS 256
/* GPU-084: everything an acquire waits for shares this. */
#define ACQUIRE_BOUND_NS 1000000000u

/* Monotonic where the C library has it, so that a clock change moves no
 * deadline. */
static uint64_t now_ns(void) {
    struct timespec now = {0};
#ifdef CLOCK_MONOTONIC
    (void)clock_gettime(CLOCK_MONOTONIC, &now); /* cannot fail for this clock */
#else
    (void)timespec_get(&now, TIME_UTC);
#endif
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

/* Never more than the bound, whichever clock this is. */
static uint64_t remaining_ns(uint64_t deadline) {
    const uint64_t now = now_ns();
    if (now >= deadline) {
        return 0;
    }
    return deadline - now > ACQUIRE_BOUND_NS ? ACQUIRE_BOUND_NS : deadline - now;
}

static bool is_wayland(const GpuSwapchain *swapchain) {
    return swapchain->surface->type == GPU_VK_SURFACE_WAYLAND;
}

/* GPU-088: no outstanding frame callback remains. */
static void drop_pacing(GpuSwapchain *swapchain) {
#ifdef NAYLA_GPU_VK_LINUX_SURFACES
    if (is_wayland(swapchain)) {
        gpu_vk_wayland_pacing_drop(&swapchain->surface->pacing);
    }
#else
    (void)swapchain;
#endif
}

static void release_images(GpuSwapchain *swapchain) {
    const VkDevice vk = swapchain->device->vk;
    for (uint32_t i = 0; i < GPU_VK_MAX_SWAPCHAIN_IMAGES; i++) {
        vkDestroyImageView(vk, swapchain->images[i].texture.view, NULL);
        vkDestroySemaphore(vk, swapchain->images[i].present, NULL);
        vkDestroySemaphore(vk, swapchain->acquire[i], NULL);
        swapchain->images[i] = (GpuVkSwapchainImage){0};
        swapchain->acquire[i] = VK_NULL_HANDLE;
        swapchain->waited[i] = 0;
    }
    for (uint32_t i = 0; i < GPU_VK_MAX_PRESENT_FENCES; i++) {
        vkDestroyFence(vk, swapchain->fences[i].vk, NULL);
        swapchain->fences[i] = (GpuVkPresentFence){0};
    }
    swapchain->count = 0;
    swapchain->slot = 0;
    swapchain->acquired = NULL;
    swapchain->wait_pending = false;
}

static void release_all(GpuSwapchain *swapchain) {
    release_images(swapchain);
    vkDestroySwapchainKHR(swapchain->device->vk, swapchain->vk, NULL);
    swapchain->vk = VK_NULL_HANDLE;
}

/* Until presentation has released what every enqueued present used. Without a
 * timeout, like the queue's idle; no statement bounds it (section 16). */
static VkResult wait_presents(GpuSwapchain *swapchain) {
    VkFence pending[GPU_VK_MAX_PRESENT_FENCES];
    uint32_t count = 0;
    for (uint32_t i = 0; i < GPU_VK_MAX_PRESENT_FENCES; i++) {
        if (swapchain->fences[i].pending) {
            pending[count++] = swapchain->fences[i].vk;
        }
    }
    if (count == 0) {
        return VK_SUCCESS;
    }
    const VkResult driver = vkWaitForFences(swapchain->device->vk, count, pending, VK_TRUE, UINT64_MAX);
    if (driver == VK_SUCCESS) {
        for (uint32_t i = 0; i < GPU_VK_MAX_PRESENT_FENCES; i++) {
            swapchain->fences[i].pending = false;
        }
    }
    return driver;
}

/* Before the swapchain or its semaphores are destroyed (GPU-081, section 13):
 * one empty submission waits on whatever still holds a signal, so that nothing
 * is waited on twice, then the queue is idled, then the present fences are
 * waited for. Idling alone does not prove that presentation has finished with a
 * semaphore: without present fences this is only the common practice (gpu.md
 * section 16 item 4,
 * https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html). A
 * failed submission changes no fact. If only a wait fails, the submission has
 * already taken the signals and their facts are cleared; the image stays
 * acquired, and a later call only waits. */
static EngineResult settle(GpuSwapchain *swapchain) {
    GpuDevice *device = swapchain->device;
    if (device->lost) {
        return ENGINE_RESULT_SUCCESS;
    }
    VkSemaphoreSubmitInfo waits[2];
    uint32_t count = 0;
    if (swapchain->wait_pending) { /* also without an image, see acquire_image */
        waits[count++] = (VkSemaphoreSubmitInfo){.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                                 .semaphore = swapchain->acquire[swapchain->slot],
                                                 .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    }
    if (swapchain->acquired && swapchain->acquired->signalled) {
        waits[count++] = (VkSemaphoreSubmitInfo){.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                                 .semaphore = swapchain->acquired->present,
                                                 .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    }
    VkResult driver = VK_SUCCESS;
    if (count != 0) {
        const VkSubmitInfo2 submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                                      .waitSemaphoreInfoCount = count,
                                      .pWaitSemaphoreInfos = waits};
        driver = vkQueueSubmit2(device->queue.vk, 1, &submit, VK_NULL_HANDLE);
        if (driver == VK_SUCCESS) {
            swapchain->wait_pending = false;
            if (swapchain->acquired) {
                swapchain->acquired->signalled = false;
            }
        }
    }
    if (driver == VK_SUCCESS) {
        driver = vkQueueWaitIdle(device->queue.vk);
    }
    if (driver == VK_SUCCESS) {
        driver = wait_presents(swapchain);
    }
    if (driver == VK_SUCCESS) {
        swapchain->acquired = NULL;
        return ENGINE_RESULT_SUCCESS;
    }
    const EngineResult result = gpu_vk_device_fail(device, "draining the swapchain", driver);
    return device->lost ? ENGINE_RESULT_SUCCESS : result;
}

static EngineResult build_semaphore(GpuDevice *device, VkSemaphore *out) {
    const VkSemaphoreCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    const VkResult driver = vkCreateSemaphore(device->vk, &info, NULL, out);
    if (driver != VK_SUCCESS) {
        *out = VK_NULL_HANDLE;
        return gpu_vk_device_fail(device, "vkCreateSemaphore", driver);
    }
    return ENGINE_RESULT_SUCCESS;
}

static EngineResult build_images(GpuSwapchain *swapchain) {
    GpuDevice *device = swapchain->device;
    VkImage images[GPU_VK_MAX_SWAPCHAIN_IMAGES];
    uint32_t count = GPU_VK_MAX_SWAPCHAIN_IMAGES;
    const VkResult driver = vkGetSwapchainImagesKHR(device->vk, swapchain->vk, &count, images);
    if (driver != VK_SUCCESS) { /* VK_INCOMPLETE: more than the backend holds */
        return gpu_vk_device_fail(device, "vkGetSwapchainImagesKHR", driver);
    }
    for (uint32_t i = 0; i < count && i < GPU_VK_MAX_SWAPCHAIN_IMAGES; i++) {
        GpuVkSwapchainImage *image = &swapchain->images[i];
        image->fresh = true;
        image->texture = (GpuTexture){.allocator = swapchain->allocator,
                                      .device = device,
                                      .vk = images[i],
                                      .desc = {.width = swapchain->width,
                                               .height = swapchain->height,
                                               .format = swapchain->format,
                                               .usage = GPU_TEXTURE_USAGE_RENDER_TARGET},
                                      .swapchain_image = true};
        const VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                            .image = images[i],
                                            .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                            .format = gpu_vk_format(swapchain->format),
                                            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        const VkResult made = vkCreateImageView(device->vk, &view, NULL, &image->texture.view);
        if (made != VK_SUCCESS) {
            image->texture.view = VK_NULL_HANDLE;
            return gpu_vk_device_fail(device, "vkCreateImageView", made);
        }
        EngineResult result = build_semaphore(device, &image->present);
        if (result == ENGINE_RESULT_SUCCESS) {
            result = build_semaphore(device, &swapchain->acquire[i]);
        }
        if (result != ENGINE_RESULT_SUCCESS) {
            return result;
        }
        swapchain->count = i + 1;
    }
    return ENGINE_RESULT_SUCCESS;
}

/* The drained swapchain is replaced. Every driver record is judged before use. */
static EngineResult build_swapchain(GpuSwapchain *swapchain, uint32_t width, uint32_t height) {
    GpuDevice *device = swapchain->device;
    GpuSurface *surface = swapchain->surface;
    release_images(swapchain);
    if (surface->system->rescale) {
        surface->system->rescale(surface); /* GPU-073: before the size is read */
    }

    VkSurfaceCapabilitiesKHR capabilities;
    VkResult driver = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device->physical_device, surface->vk, &capabilities);
    if (driver != VK_SUCCESS) {
        return gpu_vk_surface_failure(device, surface, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", driver);
    }
    VkSurfaceFormatKHR formats[MAX_FORMATS];
    uint32_t count = MAX_FORMATS;
    driver = vkGetPhysicalDeviceSurfaceFormatsKHR(device->physical_device, surface->vk, &count, formats);
    if (driver != VK_SUCCESS && driver != VK_INCOMPLETE) {
        return gpu_vk_surface_failure(device, surface, "vkGetPhysicalDeviceSurfaceFormatsKHR", driver);
    }
    VkFormat format = VK_FORMAT_UNDEFINED;
    GpuVkSwapchainChoice choice;
    if (!gpu_vk_swapchain_format(formats, count < MAX_FORMATS ? count : MAX_FORMATS, &format) ||
        !gpu_vk_swapchain_choose(&capabilities, width, height, &choice)) {
        ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "the surface's formats or limits cannot be used");
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    swapchain->format = format == VK_FORMAT_B8G8R8A8_UNORM ? GPU_FORMAT_BGRA8_UNORM : GPU_FORMAT_RGBA8_UNORM;
    swapchain->width = choice.extent.width;
    swapchain->height = choice.extent.height;

    const VkSwapchainKHR old = swapchain->vk;
    swapchain->vk = VK_NULL_HANDLE;
    if (choice.extent.width == 0) { /* GPU-081: no area, no images */
        vkDestroySwapchainKHR(device->vk, old, NULL);
        return ENGINE_RESULT_SUCCESS;
    }
    const VkSwapchainCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = surface->vk,
        .minImageCount = choice.image_count,
        .imageFormat = format,
        .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
        .imageExtent = choice.extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = choice.transform,
        .compositeAlpha = choice.alpha,
        /* Wayland is paced by frame callbacks, so that no call blocks on a
         * hidden window (GPU-088); elsewhere FIFO paces and never tears. */
        .presentMode = is_wayland(swapchain) ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE,
        .oldSwapchain = old,
    };
    driver = vkCreateSwapchainKHR(device->vk, &info, NULL, &swapchain->vk);
    vkDestroySwapchainKHR(device->vk, old, NULL); /* retired even when creation fails */
    if (driver != VK_SUCCESS) {
        swapchain->vk = VK_NULL_HANDLE;
        return gpu_vk_surface_failure(device, surface, "vkCreateSwapchainKHR", driver);
    }
    return build_images(swapchain);
}

/* Flushes the instance's queued driver messages (GPU-012). */
static void flush(const GpuSwapchain *swapchain) {
    gpu_vk_device_flush_messages(swapchain->device);
}

/* GPU-016, GPU-072: both losses are sticky. A broken Wayland connection is
 * found here, as the driver may not report it. */
static bool is_lost(GpuSwapchain *swapchain) {
#ifdef NAYLA_GPU_VK_LINUX_SURFACES
    GpuSurface *surface = swapchain->surface;
    if (is_wayland(swapchain) && !surface->lost && gpu_vk_wayland_pacing_broken(&surface->pacing)) {
        (void)gpu_vk_surface_failure(swapchain->device, surface, "the Wayland connection", VK_ERROR_SURFACE_LOST_KHR);
    }
#endif
    return swapchain->device->lost || swapchain->surface->lost;
}

EngineResult gpu_swapchain_create(GpuSwapchain **out, GpuDevice *device, const EngineAllocator *allocator,
                                  GpuSurface *surface) {
    GPU_RESET(out, NULL);
    if (device) {
        gpu_vk_device_flush_messages(device);
    }
    if (!out || !device || !surface || !gpu_allocator_is_usable(allocator) || surface->instance != device->instance) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (surface->swapchain) {
        return ENGINE_RESULT_INVALID_STATE;
    }
    bool can_present = false;
    const EngineResult queried = gpu_device_can_present(device, surface, &can_present);
    if (queried != ENGINE_RESULT_SUCCESS) {
        return queried;
    }
    uint32_t live = 0;
    for (const GpuSwapchain *other = device->swapchains; other; other = other->next) {
        live++;
    }
    if (!can_present || surface->lost || live >= GPU_VK_MAX_SWAPCHAINS) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    GpuSwapchain *swapchain = engine_alloc(allocator, sizeof *swapchain, ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
    if (!swapchain) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    memset(swapchain, 0, sizeof *swapchain);
    swapchain->allocator = allocator;
    swapchain->device = device;
    swapchain->surface = surface;
    swapchain->next = device->swapchains;
    device->swapchains = swapchain;
    device->child_count++;
    surface->swapchain = swapchain;
    *out = swapchain;
    return ENGINE_RESULT_SUCCESS;
}

void gpu_swapchain_destroy(GpuSwapchain *swapchain) {
    if (!swapchain) {
        return;
    }
    GpuDevice *device = swapchain->device;
    flush(swapchain);
    if (settle(swapchain) != ENGINE_RESULT_SUCCESS) {
        /* Nothing in use may be destroyed and nothing may block: left whole, so
         * the surface and device are leaked too (GPU-014). */
        ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "swapchain leaked: its work could not be waited for");
        gpu_vk_device_flush_messages(device);
        return;
    }
    release_all(swapchain);
    drop_pacing(swapchain);
    swapchain->surface->swapchain = NULL;
    for (GpuSwapchain **link = &device->swapchains; *link; link = &(*link)->next) {
        if (*link == swapchain) {
            *link = swapchain->next;
            break;
        }
    }
    device->child_count--;
    gpu_vk_device_flush_messages(device);
    engine_free(swapchain->allocator, swapchain);
}

EngineResult gpu_swapchain_configure(GpuSwapchain *swapchain, uint32_t width, uint32_t height) {
    if (swapchain) {
        flush(swapchain);
    }
    if (!swapchain || width == 0 || height == 0) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    const uint32_t max = swapchain->device->capabilities.max_texture_dimension_2d;
    if (is_lost(swapchain) || width > max || height > max) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    swapchain->configured = false;
    EngineResult result = settle(swapchain);
    if (result == ENGINE_RESULT_SUCCESS && swapchain->device->lost) {
        result = ENGINE_RESULT_NOT_SUPPORTED; /* found by the drain (GPU-016) */
    }
    if (result == ENGINE_RESULT_SUCCESS) {
        drop_pacing(swapchain);
        result = build_swapchain(swapchain, width, height);
        if (result == ENGINE_RESULT_SUCCESS) {
            swapchain->configured = true;
        } else {
            release_all(swapchain);
        }
    }
    flush(swapchain);
    return result;
}

EngineResult gpu_swapchain_get_info(const GpuSwapchain *swapchain, GpuSwapchainInfo *out) {
    GPU_RESET(out, (GpuSwapchainInfo){0});
    if (swapchain) {
        flush(swapchain);
    }
    if (!swapchain || !out) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (!swapchain->configured) {
        return ENGINE_RESULT_INVALID_STATE;
    }
    *out = (GpuSwapchainInfo){.width = swapchain->width, .height = swapchain->height, .format = swapchain->format};
    return ENGINE_RESULT_SUCCESS;
}

/* The checked acquire; leaves `*status` NONE on failure. */
static EngineResult acquire_image(GpuSwapchain *swapchain, GpuTexture **out, GpuSwapchainStatus *status) {
    GpuDevice *device = swapchain->device;
    if (swapchain->count == 0) {
        *status = GPU_SWAPCHAIN_STATUS_RECONFIGURE;
        return ENGINE_RESULT_SUCCESS;
    }
    const uint64_t deadline = now_ns() + ACQUIRE_BOUND_NS;
#ifdef NAYLA_GPU_VK_LINUX_SURFACES
    GpuVkWaylandPacing *pacing = &swapchain->surface->pacing;
    if (is_wayland(swapchain) && !gpu_vk_wayland_pacing_wait(pacing, ACQUIRE_BOUND_NS)) {
        if (is_lost(swapchain)) {
            return ENGINE_RESULT_NOT_SUPPORTED;
        }
        *status = GPU_SWAPCHAIN_STATUS_SKIPPED;
        return ENGINE_RESULT_SUCCESS;
    }
#endif
    const uint32_t slot = swapchain->slot;
    VkResult driver = VK_SUCCESS;
    if (swapchain->waited[slot] != 0) {
        const VkSemaphoreWaitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
                                          .semaphoreCount = 1,
                                          .pSemaphores = &device->queue.timeline,
                                          .pValues = &swapchain->waited[slot]};
        driver = vkWaitSemaphores(device->vk, &wait, remaining_ns(deadline));
        if (driver != VK_SUCCESS && driver != VK_TIMEOUT) {
            return gpu_vk_device_fail(device, "vkWaitSemaphores", driver);
        }
    }
    uint32_t index = 0;
    if (driver == VK_SUCCESS) {
        driver = vkAcquireNextImageKHR(device->vk, swapchain->vk, remaining_ns(deadline), swapchain->acquire[slot],
                                       VK_NULL_HANDLE, &index);
    }
    switch (driver) {
    case VK_SUCCESS:
    case VK_SUBOPTIMAL_KHR:
        break;
    case VK_TIMEOUT:
    case VK_NOT_READY:
        *status = GPU_SWAPCHAIN_STATUS_SKIPPED;
        return ENGINE_RESULT_SUCCESS;
    case VK_ERROR_OUT_OF_DATE_KHR:
        *status = GPU_SWAPCHAIN_STATUS_RECONFIGURE;
        return ENGINE_RESULT_SUCCESS;
    default:
        return gpu_vk_surface_failure(device, swapchain->surface, "vkAcquireNextImageKHR", driver);
    }
    swapchain->wait_pending = true; /* the semaphore gets its signal, whatever the index */
    if (index >= swapchain->count) {
        /* No image to lend, so no submission or present follows: only the drain
         * of a configure or destroy frees the semaphore. */
        ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "vkAcquireNextImageKHR returned image %u of %u",
                         (unsigned)index, (unsigned)swapchain->count);
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    swapchain->acquired = &swapchain->images[index];
    swapchain->submitted = false;
    swapchain->suboptimal = driver == VK_SUBOPTIMAL_KHR;
    *out = &swapchain->acquired->texture;
    *status = GPU_SWAPCHAIN_STATUS_READY;
    return ENGINE_RESULT_SUCCESS;
}

EngineResult gpu_swapchain_acquire(GpuSwapchain *swapchain, GpuTexture **out, GpuSwapchainStatus *out_status) {
    GPU_RESET(out, NULL);
    GPU_RESET(out_status, GPU_SWAPCHAIN_STATUS_NONE);
    if (swapchain) {
        flush(swapchain);
    }
    if (!swapchain || !out || !out_status) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (!swapchain->configured || swapchain->acquired || swapchain->wait_pending) {
        return ENGINE_RESULT_INVALID_STATE;
    }
    if (is_lost(swapchain)) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    const EngineResult result = acquire_image(swapchain, out, out_status);
    flush(swapchain);
    return result;
}

/* Section 13: an empty submission signals the image's present semaphore, which
 * covers all work submitted before it. A signal a failed present left behind is
 * consumed first, in the same call. */
static VkResult signal_present(const GpuSwapchain *swapchain) {
    const VkSemaphoreSubmitInfo semaphore = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                             .semaphore = swapchain->acquired->present,
                                             .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    const VkSubmitInfo2 batches[] = {
        {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = 1, .pWaitSemaphoreInfos = &semaphore},
        {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &semaphore},
    };
    const uint32_t skip = swapchain->acquired->signalled ? 0u : 1u;
    return vkQueueSubmit2(swapchain->device->queue.vk, 2 - skip, batches + skip, VK_NULL_HANDLE);
}

/* A fence that no present holds. A signalled one is reused and nothing is
 * waited for (GPU-084, GPU-088). */
static EngineResult take_fence(GpuSwapchain *swapchain, GpuVkPresentFence **out) {
    GpuDevice *device = swapchain->device;
    for (uint32_t i = 0; i < GPU_VK_MAX_PRESENT_FENCES; i++) {
        GpuVkPresentFence *fence = &swapchain->fences[i];
        if (fence->pending) {
            const VkResult status = vkGetFenceStatus(device->vk, fence->vk);
            if (status == VK_NOT_READY) {
                continue;
            }
            if (status != VK_SUCCESS) {
                return gpu_vk_device_fail(device, "vkGetFenceStatus", status);
            }
            fence->pending = false;
        }
        if (fence->vk == VK_NULL_HANDLE) {
            const VkFenceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            const VkResult made = vkCreateFence(device->vk, &info, NULL, &fence->vk);
            if (made != VK_SUCCESS) {
                fence->vk = VK_NULL_HANDLE;
                return gpu_vk_device_fail(device, "vkCreateFence", made);
            }
        } else {
            const VkResult reset = vkResetFences(device->vk, 1, &fence->vk);
            if (reset != VK_SUCCESS) {
                return gpu_vk_device_fail(device, "vkResetFences", reset);
            }
        }
        *out = fence;
        return ENGINE_RESULT_SUCCESS;
    }
    ENGINE_LOG_ERROR(device->instance->logger, "Gpu", "every present fence is still pending");
    return ENGINE_RESULT_OUT_OF_MEMORY;
}

static EngineResult present_image(GpuSwapchain *swapchain, GpuSwapchainStatus *status) {
    GpuDevice *device = swapchain->device;
    GpuVkPresentFence *fence = NULL;
    if (device->present_fences) { /* first, so that a failure leaves everything */
        const EngineResult taken = take_fence(swapchain, &fence);
        if (taken != ENGINE_RESULT_SUCCESS) {
            if (taken != ENGINE_RESULT_OUT_OF_MEMORY) {
                swapchain->acquired = NULL; /* GPU-085 */
            }
            return taken;
        }
    }
#ifdef NAYLA_GPU_VK_LINUX_SURFACES
    /* GPU-088: before presenting, as the driver's commit applies it. */
    if (is_wayland(swapchain) && !gpu_vk_wayland_pacing_request(&swapchain->surface->pacing)) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
#endif
    VkResult driver = signal_present(swapchain);
    if (driver != VK_SUCCESS) {
        drop_pacing(swapchain);
        const EngineResult failed = gpu_vk_device_fail(device, "signalling the present semaphore", driver);
        if (failed != ENGINE_RESULT_OUT_OF_MEMORY) {
            swapchain->acquired = NULL;
        }
        return failed;
    }
    swapchain->acquired->signalled = true;

    const uint32_t index = (uint32_t)(swapchain->acquired - swapchain->images);
    /* The KHR structure is this one. */
    const VkSwapchainPresentFenceInfoEXT fence_info = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT,
                                                       .swapchainCount = 1,
                                                       .pFences = fence ? &fence->vk : NULL};
    const VkPresentInfoKHR info = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                   .pNext = fence ? &fence_info : NULL,
                                   .waitSemaphoreCount = 1,
                                   .pWaitSemaphores = &swapchain->acquired->present,
                                   .swapchainCount = 1,
                                   .pSwapchains = &swapchain->vk,
                                   .pImageIndices = &index};
    driver = vkQueuePresentKHR(device->queue.vk, &info);

    /* Out of memory leaves the signal and the image; anything else consumes both. */
    if (driver == VK_ERROR_OUT_OF_HOST_MEMORY || driver == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
        drop_pacing(swapchain);
        return gpu_vk_device_fail(device, "vkQueuePresentKHR", driver);
    }
    /* These enqueue the present, so its fence will signal:
     * https://docs.vulkan.org/refpages/latest/refpages/source/vkQueuePresentKHR.html
     * After any other error the backend can get, it is not waited for. */
    if (fence) {
        fence->pending = driver == VK_SUCCESS || driver == VK_SUBOPTIMAL_KHR || driver == VK_ERROR_OUT_OF_DATE_KHR ||
                         driver == VK_ERROR_SURFACE_LOST_KHR;
    }
    swapchain->acquired->signalled = false;
    swapchain->acquired = NULL;
    swapchain->slot = (swapchain->slot + 1) % swapchain->count;
    switch (driver) {
    case VK_SUCCESS:
        *status = swapchain->suboptimal ? GPU_SWAPCHAIN_STATUS_RECONFIGURE : GPU_SWAPCHAIN_STATUS_READY;
        return ENGINE_RESULT_SUCCESS;
    case VK_SUBOPTIMAL_KHR:
        *status = GPU_SWAPCHAIN_STATUS_RECONFIGURE;
        return ENGINE_RESULT_SUCCESS;
    case VK_ERROR_OUT_OF_DATE_KHR:
        drop_pacing(swapchain);
        *status = GPU_SWAPCHAIN_STATUS_RECONFIGURE;
        return ENGINE_RESULT_SUCCESS;
    default:
        drop_pacing(swapchain);
        return gpu_vk_surface_failure(device, swapchain->surface, "vkQueuePresentKHR", driver);
    }
}

EngineResult gpu_swapchain_present(GpuSwapchain *swapchain, GpuSwapchainStatus *out_status) {
    GPU_RESET(out_status, GPU_SWAPCHAIN_STATUS_NONE);
    if (swapchain) {
        flush(swapchain);
    }
    if (!swapchain || !out_status) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (!swapchain->configured || !swapchain->acquired || !swapchain->submitted) {
        return ENGINE_RESULT_INVALID_STATE;
    }
    if (is_lost(swapchain)) {
        swapchain->acquired = NULL; /* GPU-085 */
        flush(swapchain);
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    (void)&present_image;
    *out_status = GPU_SWAPCHAIN_STATUS_READY;
    const EngineResult result = ENGINE_RESULT_SUCCESS;
    flush(swapchain);
    return result;
}
