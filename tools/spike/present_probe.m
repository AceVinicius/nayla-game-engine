/* THROWAWAY (#166): never merged. Presents to a CAMetalLayer through whichever
 * single driver VK_DRIVER_FILES names and prints what it returns and how long
 * each call blocks. Any failed step prints "FAIL step=<name>" and exits 1. */

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define VK_USE_PLATFORM_METAL_EXT
#include <vulkan/vulkan.h>

#define MAX_IMAGES 8
#define FRAMES 40

static const char *volatile step = "start";
static unsigned validation_errors;

static void die(const char *name, int result) {
    printf("FAIL step=%s result=%d\n", name, result);
    fflush(stdout);
    exit(1);
}
#define VK(name, call)                     \
    do {                                   \
        step = (name);                     \
        VkResult r_ = (call);              \
        if (r_ != VK_SUCCESS) die(name, r_); \
    } while (0)

static void on_alarm(int sig) {
    (void)sig;
    const char *s = step;
    (void)write(1, "FAIL hang: a call did not return within 60s, step=", 50);
    (void)write(1, s, strlen(s));
    (void)write(1, "\n", 1);
    _exit(2);
}

static double now_ms(void) { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6; }

static const char *vk_name(VkResult r) {
    static char other[16];
    switch (r) {
    case VK_SUCCESS: return "SUCCESS";
    case VK_NOT_READY: return "NOT_READY";
    case VK_TIMEOUT: return "TIMEOUT";
    case VK_SUBOPTIMAL_KHR: return "SUBOPTIMAL";
    case VK_ERROR_OUT_OF_DATE_KHR: return "OUT_OF_DATE";
    case VK_ERROR_SURFACE_LOST_KHR: return "SURFACE_LOST";
    case VK_ERROR_DEVICE_LOST: return "DEVICE_LOST";
    default: snprintf(other, sizeof other, "%d", (int)r); return other;
    }
}

static VKAPI_ATTR VkBool32 VKAPI_CALL on_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                 VkDebugUtilsMessageTypeFlagsEXT types,
                                                 const VkDebugUtilsMessengerCallbackDataEXT *data, void *user) {
    (void)types;
    (void)user;
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) validation_errors++;
    if (validation_errors <= 5) printf("validation message: %.400s\n", data->pMessage);
    return VK_FALSE;
}

/* Events are handled and layer changes committed for `seconds`. */
static void pump(double seconds) {
    const double end = now_ms() + seconds * 1000.0;
    do {
        @autoreleasepool {
            /* Between frames (seconds == 0) it must not sleep: a sleep would
             * hide how long the Vulkan calls block. */
            NSDate *until = seconds > 0 ? [NSDate dateWithTimeIntervalSinceNow:0.01] : NSDate.distantPast;
            NSEvent *event;
            while ((event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                               untilDate:until
                                                  inMode:NSDefaultRunLoopMode
                                                 dequeue:YES])) {
                [NSApp sendEvent:event];
                until = NSDate.distantPast;
            }
            [CATransaction flush];
        }
    } while (now_ms() < end);
}

typedef struct {
    VkInstance instance;
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain;
    VkFormat format;
    VkExtent2D extent;
    uint32_t count;
    VkImage images[MAX_IMAGES];
    VkSemaphore rendered[MAX_IMAGES], acquired;
    VkFence done, presented;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    bool present_fences;
} Rig;

static NSWindow *window;
static NSWindow *cover;
static CAMetalLayer *layer;

static bool has_extension(const VkExtensionProperties *list, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; i++)
        if (!strcmp(list[i].extensionName, name)) return true;
    return false;
}

static void create_instance(Rig *rig, bool *maintenance) {
    uint32_t version = 0;
    VK("vkEnumerateInstanceVersion", vkEnumerateInstanceVersion(&version));
    printf("loader instance version: %u.%u.%u\n", VK_API_VERSION_MAJOR(version), VK_API_VERSION_MINOR(version),
           VK_API_VERSION_PATCH(version));

    VkLayerProperties layers[64];
    uint32_t layer_count = 64;
    step = "vkEnumerateInstanceLayerProperties";
    (void)vkEnumerateInstanceLayerProperties(&layer_count, layers);
    bool listed = false;
    for (uint32_t i = 0; i < layer_count; i++) listed |= !strcmp(layers[i].layerName, "VK_LAYER_KHRONOS_validation");
    printf("validation layer listed: %s\n", listed ? "yes" : "no");

    VkExtensionProperties ext[64];
    uint32_t n = 64;
    step = "vkEnumerateInstanceExtensionProperties";
    (void)vkEnumerateInstanceExtensionProperties(NULL, &n, ext);
    const bool metal = has_extension(ext, n, VK_EXT_METAL_SURFACE_EXTENSION_NAME);
    *maintenance = has_extension(ext, n, "VK_KHR_get_surface_capabilities2") &&
                   has_extension(ext, n, "VK_EXT_surface_maintenance1");
    printf("instance: VK_EXT_metal_surface=%s surface_maintenance1=%s portability_enumeration=%s\n",
           metal ? "yes" : "no", *maintenance ? "yes" : "no",
           has_extension(ext, n, "VK_KHR_portability_enumeration") ? "yes" : "no");

    const char *names[8] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_METAL_SURFACE_EXTENSION_NAME,
                            VK_EXT_DEBUG_UTILS_EXTENSION_NAME, "VK_KHR_portability_enumeration"};
    uint32_t name_count = 4;
    if (*maintenance) {
        names[name_count++] = "VK_KHR_get_surface_capabilities2";
        names[name_count++] = "VK_EXT_surface_maintenance1";
    }
    const VkDebugUtilsMessengerCreateInfoEXT messenger = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT,
        .pfnUserCallback = on_message,
    };
    const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    const char *validation = "VK_LAYER_KHRONOS_validation";
    VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                 .pNext = &messenger,
                                 .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,
                                 .pApplicationInfo = &app,
                                 .enabledLayerCount = 1,
                                 .ppEnabledLayerNames = &validation,
                                 .enabledExtensionCount = name_count,
                                 .ppEnabledExtensionNames = names};
    step = "vkCreateInstance";
    VkResult r = vkCreateInstance(&info, NULL, &rig->instance);
    printf("vkCreateInstance with validation: %s\n", vk_name(r));
    if (r == VK_ERROR_LAYER_NOT_PRESENT) {
        info.enabledLayerCount = 0;
        r = vkCreateInstance(&info, NULL, &rig->instance);
        printf("vkCreateInstance without validation: %s\n", vk_name(r));
    }
    if (r != VK_SUCCESS) die("vkCreateInstance", r);
    PFN_vkCreateDebugUtilsMessengerEXT create =
        (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(rig->instance, "vkCreateDebugUtilsMessengerEXT");
    VkDebugUtilsMessengerEXT handle;
    if (create) VK("vkCreateDebugUtilsMessengerEXT", create(rig->instance, &messenger, NULL, &handle));
}

static void create_window_and_surface(Rig *rig) {
    step = "NSWindow";
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp finishLaunching];
    window = [[NSWindow alloc] initWithContentRect:NSMakeRect(100, 100, 320, 240)
                                         styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskMiniaturizable |
                                                   NSWindowStyleMaskResizable
                                           backing:NSBackingStoreBuffered
                                             defer:NO];
    if (!window) die("NSWindow", 0);
    window.releasedWhenClosed = NO;
    layer = [CAMetalLayer layer];
    window.contentView.layer = layer;
    window.contentView.wantsLayer = YES;
    [window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    pump(1.0);
    printf("screen: %s, backingScaleFactor=%.1f, maximumFramesPerSecond=%ld\n", window.screen ? "present" : "none",
           window.backingScaleFactor, (long)window.screen.maximumFramesPerSecond);

    const VkMetalSurfaceCreateInfoEXT info = {.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT,
                                              .pLayer = layer};
    PFN_vkCreateMetalSurfaceEXT create =
        (PFN_vkCreateMetalSurfaceEXT)vkGetInstanceProcAddr(rig->instance, "vkCreateMetalSurfaceEXT");
    if (!create) die("vkGetInstanceProcAddr(vkCreateMetalSurfaceEXT)", 0);
    VK("vkCreateMetalSurfaceEXT", create(rig->instance, &info, NULL, &rig->surface));
}

static void create_device(Rig *rig, bool maintenance) {
    uint32_t count = 1;
    step = "vkEnumeratePhysicalDevices";
    VkResult r = vkEnumeratePhysicalDevices(rig->instance, &count, &rig->gpu);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || count == 0) die("vkEnumeratePhysicalDevices", r);

    VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &driver};
    vkGetPhysicalDeviceProperties2(rig->gpu, &props);
    printf("adapter: %s | api %u.%u.%u | driver %s %s\n", props.properties.deviceName,
           VK_API_VERSION_MAJOR(props.properties.apiVersion), VK_API_VERSION_MINOR(props.properties.apiVersion),
           VK_API_VERSION_PATCH(props.properties.apiVersion), driver.driverName, driver.driverInfo);

    static VkExtensionProperties ext[512];
    uint32_t n = 512;
    step = "vkEnumerateDeviceExtensionProperties";
    (void)vkEnumerateDeviceExtensionProperties(rig->gpu, NULL, &n, ext);
    const bool swapchain = has_extension(ext, n, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    rig->present_fences = maintenance && has_extension(ext, n, "VK_EXT_swapchain_maintenance1");
    printf("device: swapchain=%s swapchain_maintenance1=%s\n", swapchain ? "yes" : "no",
           has_extension(ext, n, "VK_EXT_swapchain_maintenance1") ? "yes" : "no");
    if (!swapchain) die("VK_KHR_swapchain", 0);

    VkBool32 supported = VK_FALSE;
    VK("vkGetPhysicalDeviceSurfaceSupportKHR",
       vkGetPhysicalDeviceSurfaceSupportKHR(rig->gpu, 0, rig->surface, &supported));
    printf("surface support (queue family 0): %s\n", supported ? "yes" : "no");
    if (!supported) die("surface support", 0);

    VkSurfaceFormatKHR formats[64];
    uint32_t format_count = 64;
    step = "vkGetPhysicalDeviceSurfaceFormatsKHR";
    (void)vkGetPhysicalDeviceSurfaceFormatsKHR(rig->gpu, rig->surface, &format_count, formats);
    for (uint32_t i = 0; i < format_count; i++)
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
            rig->format = formats[i].format;
    printf("surface formats: %u, BGRA8_UNORM sRGB-nonlinear: %s\n", format_count, rig->format ? "yes" : "no");
    if (!rig->format) die("surface format", 0);
    VkPresentModeKHR modes[8];
    uint32_t mode_count = 8;
    step = "vkGetPhysicalDeviceSurfacePresentModesKHR";
    (void)vkGetPhysicalDeviceSurfacePresentModesKHR(rig->gpu, rig->surface, &mode_count, modes);
    printf("present modes (0 IMMEDIATE, 1 MAILBOX, 2 FIFO):");
    for (uint32_t i = 0; i < mode_count; i++) printf(" %d", (int)modes[i]);
    printf("\n");

    const char *names[3] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    uint32_t name_count = 1;
    if (has_extension(ext, n, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT m1 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT,
        .swapchainMaintenance1 = VK_TRUE};
    if (rig->present_fences) names[name_count++] = "VK_EXT_swapchain_maintenance1";
    VkPhysicalDeviceVulkan13Features f13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                            .pNext = rig->present_fences ? &m1 : NULL,
                                            .synchronization2 = VK_TRUE,
                                            .dynamicRendering = VK_TRUE};
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo queue = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                           .queueCount = 1,
                                           .pQueuePriorities = &priority};
    const VkDeviceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                                     .pNext = &f13,
                                     .queueCreateInfoCount = 1,
                                     .pQueueCreateInfos = &queue,
                                     .enabledExtensionCount = name_count,
                                     .ppEnabledExtensionNames = names};
    VK("vkCreateDevice", vkCreateDevice(rig->gpu, &info, NULL, &rig->device));
    vkGetDeviceQueue(rig->device, 0, 0, &rig->queue);

    const VkCommandPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                          .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VK("vkCreateCommandPool", vkCreateCommandPool(rig->device, &pool, NULL, &rig->pool));
    const VkCommandBufferAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                                  .commandPool = rig->pool,
                                                  .commandBufferCount = 1};
    VK("vkAllocateCommandBuffers", vkAllocateCommandBuffers(rig->device, &allocate, &rig->cmd));
    const VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK("vkCreateFence", vkCreateFence(rig->device, &fence, NULL, &rig->done));
    VK("vkCreateFence", vkCreateFence(rig->device, &fence, NULL, &rig->presented));
}

static VkSurfaceCapabilitiesKHR capabilities(const Rig *rig, const char *label) {
    VkSurfaceCapabilitiesKHR c;
    VK("vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
       vkGetPhysicalDeviceSurfaceCapabilitiesKHR(rig->gpu, rig->surface, &c));
    printf("extent %-34s contentsScale=%.1f bounds=%.0fx%.0f drawableSize=%.0fx%.0f currentExtent=%ux%u "
           "min=%ux%u max=%ux%u images=%u..%u\n",
           label, layer.contentsScale, layer.bounds.size.width, layer.bounds.size.height, layer.drawableSize.width,
           layer.drawableSize.height, c.currentExtent.width, c.currentExtent.height, c.minImageExtent.width,
           c.minImageExtent.height, c.maxImageExtent.width, c.maxImageExtent.height, c.minImageCount, c.maxImageCount);
    return c;
}

static void new_semaphore(const Rig *rig, VkSemaphore *s) {
    const VkSemaphoreCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VK("vkCreateSemaphore", vkCreateSemaphore(rig->device, &info, NULL, s));
}

static void configure(Rig *rig) {
    const VkSurfaceCapabilitiesKHR c = capabilities(rig, "at swapchain creation");
    VK("vkDeviceWaitIdle", vkDeviceWaitIdle(rig->device));
    for (uint32_t i = 0; i < rig->count; i++) vkDestroySemaphore(rig->device, rig->rendered[i], NULL);
    vkDestroySemaphore(rig->device, rig->acquired, NULL);
    VkSwapchainKHR old = rig->swapchain;
    uint32_t count = c.minImageCount + 1;
    if (c.maxImageCount && count > c.maxImageCount) count = c.maxImageCount;
    rig->extent = c.currentExtent;
    if (rig->extent.width == UINT32_MAX) rig->extent = (VkExtent2D){320, 240};
    const VkSwapchainCreateInfoKHR info = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
                                           .surface = rig->surface,
                                           .minImageCount = count,
                                           .imageFormat = rig->format,
                                           .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
                                           .imageExtent = rig->extent,
                                           .imageArrayLayers = 1,
                                           .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                                           .preTransform = c.currentTransform,
                                           .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                                           .presentMode = VK_PRESENT_MODE_FIFO_KHR,
                                           .clipped = VK_TRUE,
                                           .oldSwapchain = old};
    const double start = now_ms();
    VK("vkCreateSwapchainKHR", vkCreateSwapchainKHR(rig->device, &info, NULL, &rig->swapchain));
    const double took = now_ms() - start;
    step = "vkDestroySwapchainKHR";
    vkDestroySwapchainKHR(rig->device, old, NULL);
    rig->count = MAX_IMAGES;
    VK("vkGetSwapchainImagesKHR", vkGetSwapchainImagesKHR(rig->device, rig->swapchain, &rig->count, rig->images));
    for (uint32_t i = 0; i < rig->count; i++) new_semaphore(rig, &rig->rendered[i]);
    new_semaphore(rig, &rig->acquired);
    printf("swapchain: %ux%u, %u images, FIFO, created in %.1f ms\n", rig->extent.width, rig->extent.height,
           rig->count, took);
}

/* UNDEFINED -> colour attachment -> clear to (1, 0, 1) -> PRESENT. */
static void record(const Rig *rig, uint32_t index, VkImageView *view) {
    const VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                      .image = rig->images[index],
                                      .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                      .format = rig->format,
                                      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VK("vkCreateImageView", vkCreateImageView(rig->device, &vi, NULL, view));
    const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK("vkBeginCommandBuffer", vkBeginCommandBuffer(rig->cmd, &begin));
    VkImageMemoryBarrier2 barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                     .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     .dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                     .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                     .image = rig->images[index],
                                     .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    const VkDependencyInfo dependency = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                         .imageMemoryBarrierCount = 1,
                                         .pImageMemoryBarriers = &barrier};
    vkCmdPipelineBarrier2(rig->cmd, &dependency);
    const VkRenderingAttachmentInfo colour = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                              .imageView = *view,
                                              .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                              .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                              .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                              .clearValue = {.color = {.float32 = {1.0f, 0.0f, 1.0f, 1.0f}}}};
    const VkRenderingInfo rendering = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                       .renderArea = {{0, 0}, rig->extent},
                                       .layerCount = 1,
                                       .colorAttachmentCount = 1,
                                       .pColorAttachments = &colour};
    vkCmdBeginRendering(rig->cmd, &rendering);
    vkCmdEndRendering(rig->cmd);
    barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    barrier.dstAccessMask = 0;
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier2(rig->cmd, &dependency);
    VK("vkEndCommandBuffer", vkEndCommandBuffer(rig->cmd));
}

typedef struct {
    double min, max, sum;
    unsigned n;
    char results[160];
} Stat;

static void add(Stat *s, double ms, VkResult r) {
    if (!s->n || ms < s->min) s->min = ms;
    if (ms > s->max) s->max = ms;
    s->sum += ms;
    s->n++;
    const char *name = vk_name(r);
    size_t used = strlen(s->results);
    if (!strstr(s->results, name) && used + strlen(name) + 2 < sizeof s->results) {
        snprintf(s->results + used, sizeof s->results - used, "%s ", name);
    }
}

static void report(const char *state, const char *call, const Stat *s) {
    if (s->n)
        printf("timing [%s] %-14s n=%-3u min=%.2f avg=%.2f max=%.2f ms results=%s\n", state, call, s->n, s->min,
               s->sum / s->n, s->max, s->results);
}

/* The state the OS reports, so that the log shows it took effect. */
static void print_state(const char *state) {
    printf("window [%s] isVisible=%d isMiniaturized=%d occlusionVisible=%d appActive=%d\n", state, window.visible,
           window.miniaturized, (window.occlusionState & NSWindowOcclusionStateVisible) != 0, NSApp.active);
}

/* FRAMES frames, one in flight; each call timed. Stops early after 20 s or
 * after OUT_OF_DATE. */
static void frames(Rig *rig, const char *state) {
    Stat acquire = {0}, submit = {0}, present = {0}, work = {0}, fence = {0};
    unsigned presented = 0, skipped = 0;
    const double start = now_ms();
    for (int i = 0; i < FRAMES && now_ms() - start < 20000.0; i++) {
        @autoreleasepool {
            uint32_t index = 0;
            alarm(60);
            step = "vkAcquireNextImageKHR";
            double t = now_ms();
            VkResult r = vkAcquireNextImageKHR(rig->device, rig->swapchain, 1000000000u, rig->acquired,
                                               VK_NULL_HANDLE, &index);
            add(&acquire, now_ms() - t, r);
            if (r == VK_ERROR_OUT_OF_DATE_KHR) break;
            if (r == VK_TIMEOUT || r == VK_NOT_READY) {
                skipped++;
                continue;
            }
            if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) die("vkAcquireNextImageKHR", r);

            VkImageView view;
            record(rig, index, &view);
            const VkSemaphoreSubmitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                                .semaphore = rig->acquired,
                                                .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT};
            const VkSemaphoreSubmitInfo signal = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                                  .semaphore = rig->rendered[index],
                                                  .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
            const VkCommandBufferSubmitInfo cb = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                                                  .commandBuffer = rig->cmd};
            const VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                                      .waitSemaphoreInfoCount = 1,
                                      .pWaitSemaphoreInfos = &wait,
                                      .commandBufferInfoCount = 1,
                                      .pCommandBufferInfos = &cb,
                                      .signalSemaphoreInfoCount = 1,
                                      .pSignalSemaphoreInfos = &signal};
            step = "vkQueueSubmit2";
            t = now_ms();
            r = vkQueueSubmit2(rig->queue, 1, &si, rig->done);
            add(&submit, now_ms() - t, r);
            if (r != VK_SUCCESS) die("vkQueueSubmit2", r);

            const VkSwapchainPresentFenceInfoEXT fi = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT,
                                                       .swapchainCount = 1,
                                                       .pFences = &rig->presented};
            const VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                         .pNext = rig->present_fences ? &fi : NULL,
                                         .waitSemaphoreCount = 1,
                                         .pWaitSemaphores = &rig->rendered[index],
                                         .swapchainCount = 1,
                                         .pSwapchains = &rig->swapchain,
                                         .pImageIndices = &index};
            step = "vkQueuePresentKHR";
            t = now_ms();
            r = vkQueuePresentKHR(rig->queue, &pi);
            add(&present, now_ms() - t, r);
            if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR && r != VK_ERROR_OUT_OF_DATE_KHR) die("vkQueuePresentKHR", r);
            presented += r != VK_ERROR_OUT_OF_DATE_KHR;

            step = "vkWaitForFences(submit)";
            t = now_ms();
            r = vkWaitForFences(rig->device, 1, &rig->done, VK_TRUE, 10000000000u);
            add(&work, now_ms() - t, r);
            if (r != VK_SUCCESS) die("vkWaitForFences(submit)", r);
            VK("vkResetFences", vkResetFences(rig->device, 1, &rig->done));
            if (rig->present_fences) {
                step = "vkWaitForFences(present)";
                t = now_ms();
                r = vkWaitForFences(rig->device, 1, &rig->presented, VK_TRUE, 10000000000u);
                add(&fence, now_ms() - t, r);
                if (r != VK_SUCCESS) die("vkWaitForFences(present)", r);
                VK("vkResetFences", vkResetFences(rig->device, 1, &rig->presented));
            }
            vkDestroyImageView(rig->device, view, NULL);
            pump(0);
        }
    }
    alarm(0);
    printf("frames [%s] presented=%u skipped=%u in %.0f ms\n", state, presented, skipped, now_ms() - start);
    report(state, "acquire", &acquire);
    report(state, "submit", &submit);
    report(state, "present", &present);
    report(state, "submit fence", &work);
    report(state, "present fence", &fence);
    fflush(stdout);
}

/* Acquires without presenting, with a 100 ms timeout, until one fails: shows
 * whether the timeout is used. The swapchain is replaced afterwards. */
static void exhaust(Rig *rig, const char *state) {
    VkSemaphore held[MAX_IMAGES + 2] = {0};
    unsigned n = 0;
    while (n < rig->count + 1) {
        @autoreleasepool {
            new_semaphore(rig, &held[n]);
            uint32_t index = 0;
            alarm(60);
            step = "vkAcquireNextImageKHR(exhaust)";
            const double t = now_ms();
            const VkResult r =
                vkAcquireNextImageKHR(rig->device, rig->swapchain, 100000000u, held[n], VK_NULL_HANDLE, &index);
            printf("exhaust [%s] acquire %u timeout=100ms took %.2f ms -> %s\n", state, n, now_ms() - t, vk_name(r));
            n++;
            if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) break;
        }
    }
    alarm(0);
    configure(rig);
    for (unsigned i = 0; i < n; i++) vkDestroySemaphore(rig->device, held[i], NULL);
}

/* Acquires one image, never presents it and replaces the swapchain, as a
 * resize between acquire and present does (GPU-081); then presents again. */
static void abandon(Rig *rig) {
    for (int round = 0; round < 5; round++) {
        @autoreleasepool {
            uint32_t index = 0;
            alarm(60);
            step = "vkAcquireNextImageKHR(abandon)";
            const double t = now_ms();
            const VkResult r = vkAcquireNextImageKHR(rig->device, rig->swapchain, 100000000u, rig->acquired,
                                                     VK_NULL_HANDLE, &index);
            printf("abandon round %d acquire timeout=100ms took %.2f ms -> %s\n", round, now_ms() - t, vk_name(r));
            if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) {
                const VkSemaphoreSubmitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                                    .semaphore = rig->acquired,
                                                    .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
                const VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                                          .waitSemaphoreInfoCount = 1,
                                          .pWaitSemaphoreInfos = &wait};
                VK("vkQueueSubmit2(abandon)", vkQueueSubmit2(rig->queue, 1, &si, VK_NULL_HANDLE));
            }
            configure(rig);
            char label[32];
            snprintf(label, sizeof label, "after %d abandoned", round + 1);
            frames(rig, label);
        }
    }
    alarm(0);
}

/* The colour on screen at the window's centre, read from the window server.
 * Only with SPIKE_CAPTURE=1: it can ask for a permission on a desktop. */
static void capture(const char *label) {
    if (!getenv("SPIKE_CAPTURE")) return;
    typedef CGImageRef (*Fn)(CGRect, uint32_t, uint32_t, uint32_t);
    Fn fn = (Fn)dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
    CGImageRef image = fn ? fn(CGRectNull, kCGWindowListOptionIncludingWindow, (uint32_t)window.windowNumber,
                               kCGWindowImageBoundsIgnoreFraming)
                          : NULL;
    if (!image) {
        printf("pixel [%s] unavailable\n", label);
        return;
    }
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:image];
    NSColor *c = [rep colorAtX:rep.pixelsWide / 2 y:rep.pixelsHigh / 2];
    c = [c colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    printf("pixel [%s] %ldx%ld centre rgb=%.2f,%.2f,%.2f (cleared to 1,0,1)\n", label, (long)rep.pixelsWide,
           (long)rep.pixelsHigh, c.redComponent, c.greenComponent, c.blueComponent);
    CGImageRelease(image);
}

static void show(void) {
    [NSApp activateIgnoringOtherApps:YES];
    [window makeKeyAndOrderFront:nil];
}

/* Puts the window into the state and waits for the OS to report it (5 s). */
static void enter(const char *state) {
    show();
    pump(1.0);
    if (!strcmp(state, "hidden")) {
        [window orderOut:nil];
    } else if (!strcmp(state, "covered")) {
        cover = [[NSWindow alloc] initWithContentRect:NSInsetRect(window.frame, -50, -50)
                                            styleMask:NSWindowStyleMaskBorderless
                                              backing:NSBackingStoreBuffered
                                                defer:NO];
        cover.releasedWhenClosed = NO;
        cover.backgroundColor = NSColor.blackColor;
        cover.opaque = YES;
        cover.level = NSFloatingWindowLevel;
        [cover orderFrontRegardless];
    } else if (!strcmp(state, "minimized")) {
        [window miniaturize:nil];
    }
    pump(1.0);
    for (int i = 0; i < 40 && (window.occlusionState & NSWindowOcclusionStateVisible) && strcmp(state, "visible"); i++)
        pump(0.1);
    pump(1.0);
}

static void leave(const char *state) {
    if (!strcmp(state, "covered")) [cover orderOut:nil];
    if (!strcmp(state, "minimized")) [window deminiaturize:nil];
    show();
    pump(2.0);
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "frames";
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGALRM, on_alarm);
    @autoreleasepool {
        Rig rig = {0};
        bool maintenance = false;
        alarm(60);
        create_instance(&rig, &maintenance);
        create_window_and_surface(&rig);
        create_device(&rig, maintenance);
        alarm(0);

        if (!strcmp(mode, "abandon")) {
            configure(&rig);
            frames(&rig, "before abandoning");
            abandon(&rig);
        } else if (!strcmp(mode, "exhaust")) {
            /* Apart from the timings: images acquired and never presented can
             * leave the layer short of drawables for what follows. */
            configure(&rig);
            static const char *const states[] = {"visible", "hidden", "covered", "minimized"};
            for (unsigned i = 0; i < 4; i++) {
                enter(states[i]);
                print_state(states[i]);
                /* Presents first: images on screen are what run out. */
                frames(&rig, states[i]);
                exhaust(&rig, states[i]);
                leave(states[i]);
            }
        } else {
            /* (5) currentExtent per contentsScale, before and after a swapchain. */
            capabilities(&rig, "before any swapchain, as AppKit set");
            const double native = window.backingScaleFactor;
            const double scales[] = {1.0, 2.0, 3.0};
            for (unsigned i = 0; i < 3; i++) {
                char label[64];
                layer.contentsScale = scales[i];
                pump(0.2);
                snprintf(label, sizeof label, "320x240pt, scale set to %.0f", scales[i]);
                capabilities(&rig, label);
            }
            layer.contentsScale = native;
            pump(0.2);
            configure(&rig);

            print_state("visible");
            frames(&rig, "visible");
            pump(0.5);
            capture("visible");

            /* Resize without a new swapchain, then with one. */
            [window setContentSize:NSMakeSize(400, 300)];
            pump(1.0);
            capabilities(&rig, "after resize to 400x300pt");
            frames(&rig, "resized, old swapchain");
            configure(&rig);
            frames(&rig, "resized, new swapchain");
            for (unsigned i = 0; i < 2; i++) {
                char label[64];
                layer.contentsScale = scales[i];
                pump(0.2);
                snprintf(label, sizeof label, "400x300pt, scale set to %.0f", scales[i]);
                capabilities(&rig, label);
                frames(&rig, label);
                configure(&rig);
            }
            layer.contentsScale = native;
            [window setContentSize:NSMakeSize(320, 240)];
            pump(1.0);
            configure(&rig);

            static const char *const states[] = {"hidden", "covered", "minimized"};
            for (unsigned i = 0; i < 3; i++) {
                enter(states[i]);
                print_state(states[i]);
                capabilities(&rig, states[i]);
                frames(&rig, states[i]);
                print_state(states[i]);
                leave(states[i]);
                char after[32];
                snprintf(after, sizeof after, "after %s", states[i]);
                print_state(after);
                frames(&rig, after);
                capture(after);
            }
        }
        VK("vkDeviceWaitIdle", vkDeviceWaitIdle(rig.device));
        printf("validation errors: %u\n", validation_errors);
        printf("PROBE DONE\n");
    }
    return 0;
}
