/* The Vulkan backend's instance and adapter objects. Internal to the backend;
 * its tests read and force them too. */
#ifndef NAYLA_GPU_VULKAN_INSTANCE_H
#define NAYLA_GPU_VULKAN_INSTANCE_H

#include <vulkan/vulkan.h>

#include "src/gpu/api.h"
#include "src/gpu/vulkan/messages.h"
#include "src/gpu/vulkan/surface.h"
#include "src/gpu/vulkan/swapchain_select.h"

struct GpuAdapter {
    GpuInstance *instance; /* whose queued messages a call on this adapter logs */
    VkPhysicalDevice physical_device;
    uint32_t api_version; /* the driver's; gpu_device_create judges it (GPU-030) */
    GpuAdapterInfo info; /* read once, with the snapshot (GPU-023) */
};

struct GpuInstance {
    GpuInstance *self; /* mutable, for the calls that take it as const (GPU-012) */
    const EngineAllocator *allocator;
    const EngineLogger *logger;
    VkInstance vk;
    VkDebugUtilsMessengerEXT messenger; /* VK_NULL_HANDLE: validation not active */
    PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger;
    GpuAdapter *adapters;
    uint32_t adapter_count;
    uint32_t device_count; /* live children (GPU-014) */
    bool surface_extension; /* VK_KHR_surface is enabled: a swapchain may be */
    /* By type: the window systems whose extension is enabled, else NULL. */
    const GpuVkSurfaceSystem *surface_systems[GPU_VK_SURFACE_TYPE_COUNT];
    GpuVkMaintenanceRecord maintenance; /* the instance's fields: what is enabled */
    GpuSurface *surfaces; /* live children (GPU-014, GPU-070); see surface.h */
    GpuVkMessages messages;
};

#endif
