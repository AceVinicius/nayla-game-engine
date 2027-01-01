/* The Vulkan backend's swapchain object (GPU-080 .. GPU-089). Internal to the
 * backend; command.c reads it to carry an acquire into the next submission. */
#ifndef NAYLA_GPU_VULKAN_SWAPCHAIN_H
#define NAYLA_GPU_VULKAN_SWAPCHAIN_H

#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"
#include "src/gpu/vulkan/resource.h"
#include "src/gpu/vulkan/swapchain_select.h"

/* A submission waits on one semaphore per swapchain from a fixed array, as it
 * may not allocate (GPU-013). */
#define GPU_VK_MAX_SWAPCHAINS 16u

typedef struct {
    GpuTexture texture; /* what acquire lends out (GPU-084) */
    VkSemaphore present;
    bool signalled; /* `present` holds a signal no present consumed */
    bool fresh;     /* the layout is still undefined */
} GpuVkSwapchainImage;

/* More presents than a swapchain can have images may still hold theirs. */
#define GPU_VK_MAX_PRESENT_FENCES (2u * GPU_VK_MAX_SWAPCHAIN_IMAGES)

typedef struct {
    VkFence vk;   /* VK_NULL_HANDLE: not yet made */
    bool pending; /* a present was enqueued with it and it was not seen signalled */
} GpuVkPresentFence;

/* Semaphores are binary, so the two facts of gpu.md section 13 are recorded:
 * `wait_pending` for the acquire semaphore, `signalled` per image for the
 * present semaphore. */
struct GpuSwapchain {
    const EngineAllocator *allocator;
    GpuDevice *device;
    GpuSurface *surface;
    GpuSwapchain *next; /* the device's live swapchains */
    VkSwapchainKHR vk;  /* may outlive `configured`, after a failed drain */
    int32_t format;
    uint32_t width, height, count;
    bool configured;
    GpuVkSwapchainImage images[GPU_VK_MAX_SWAPCHAIN_IMAGES];
    /* Acquire semaphores, used in turn. `waited`: the submission that waited on
     * each, which must finish before it is acquired with again
     * (VUID-vkAcquireNextImageKHR-semaphore-01779). */
    VkSemaphore acquire[GPU_VK_MAX_SWAPCHAIN_IMAGES];
    uint64_t waited[GPU_VK_MAX_SWAPCHAIN_IMAGES];
    uint32_t slot;
    GpuVkSwapchainImage *acquired; /* or NULL; its semaphore is acquire[slot] */
    bool wait_pending;             /* nothing has waited on acquire[slot] yet; also true without
                                    * `acquired`, after an acquire that named no image */
    bool submitted;                /* something was submitted since the acquire (GPU-085) */
    bool suboptimal;
    /* Section 13: what configure and destroy wait for, where presents carry one. */
    GpuVkPresentFence fences[GPU_VK_MAX_PRESENT_FENCES];
};

#endif
