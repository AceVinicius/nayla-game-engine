/* THROWAWAY (issue #167): Win32 Vulkan present probe. Never merged.
 * usage: probe            every window scenario, FIFO
 *        probe fence      the same, with a VK_EXT_swapchain_maintenance1 present
 *                         fence on each present
 *        probe integrity  print the process's integrity level and exit */
#define VK_USE_PLATFORM_WIN32_KHR
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <dwmapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define FRAMES 60
#define MAX_IMAGES 16
#define BOUND_NS 1000000000ull /* GPU-084 */

#define CHECK_VK(call)                                                     \
    do {                                                                   \
        VkResult r_ = (call);                                              \
        if (r_ != VK_SUCCESS) {                                            \
            printf("probe: FAIL at step %s: VkResult %d\n", #call, (int)r_); \
            exit(1);                                                       \
        }                                                                  \
    } while (0)

static VkInstance instance;
static VkPhysicalDevice physical;
static VkDevice device;
static VkQueue queue;
static VkSurfaceKHR surface;
static VkSwapchainKHR swapchain;
static VkExtent2D extent;
static VkImage images[MAX_IMAGES];
static VkImageView views[MAX_IMAGES];
static VkSemaphore rendered[MAX_IMAGES];
static uint32_t image_count;
static VkSemaphore acquired;
static VkFence frame_done, present_done;
static VkCommandBuffer commands;
static int use_fence;
static unsigned validation_errors;
static HWND window, cover;

static double now_ms(void) {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

static const char *name_of(VkResult r) {
    static char other[32];
    switch (r) {
    case VK_SUCCESS: return "SUCCESS";
    case VK_TIMEOUT: return "TIMEOUT";
    case VK_NOT_READY: return "NOT_READY";
    case VK_SUBOPTIMAL_KHR: return "SUBOPTIMAL";
    case VK_ERROR_OUT_OF_DATE_KHR: return "OUT_OF_DATE";
    case VK_ERROR_SURFACE_LOST_KHR: return "SURFACE_LOST";
    case VK_ERROR_DEVICE_LOST: return "DEVICE_LOST";
    default: snprintf(other, sizeof other, "VkResult %d", (int)r); return other;
    }
}

static VKAPI_ATTR VkBool32 VKAPI_CALL on_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                 VkDebugUtilsMessageTypeFlagsEXT types,
                                                 const VkDebugUtilsMessengerCallbackDataEXT *data, void *user) {
    (void)types;
    (void)user;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        if (validation_errors++ < 8) {
            printf("validation error: %.400s\n", data->pMessage);
        }
    }
    return VK_FALSE;
}

static void print_integrity(void) {
    HANDLE token;
    BYTE buffer[128];
    DWORD size, level = 0, elevated = 0, session = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        printf("probe: FAIL at step OpenProcessToken\n");
        exit(1);
    }
    if (GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof buffer, &size)) {
        const TOKEN_MANDATORY_LABEL *label = (const TOKEN_MANDATORY_LABEL *)buffer;
        level = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1u);
    }
    GetTokenInformation(token, TokenElevation, &elevated, sizeof elevated, &size);
    CloseHandle(token);
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    printf("process: integrity level 0x%04lx (0x2000 medium, 0x3000 high), TokenElevation %lu, session %lu\n", level,
           elevated, session);
    char path[MAX_PATH] = "(not loaded)";
    GetModuleFileNameA(GetModuleHandleA("vulkan-1.dll"), path, sizeof path);
    uint32_t version = 0;
    CHECK_VK(vkEnumerateInstanceVersion(&version));
    printf("loader: %s, instance version %u.%u.%u\n", path, VK_API_VERSION_MAJOR(version),
           VK_API_VERSION_MINOR(version), VK_API_VERSION_PATCH(version));
}

static LRESULT CALLBACK window_proc(HWND h, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_ERASEBKGND) {
        return 1;
    }
    return DefWindowProcW(h, message, w, l);
}

static void drain(void) {
    MSG message;
    while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

static void pump(DWORD ms) {
    const double end = now_ms() + ms;
    do {
        drain();
        Sleep(1);
    } while (now_ms() < end);
}

static int has(const VkExtensionProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(list[i].extensionName, name) == 0) {
            return 1;
        }
    }
    return 0;
}

static void create_device(void) {
    VkExtensionProperties ext[512];
    uint32_t count = 512;
    CHECK_VK(vkEnumerateInstanceExtensionProperties(NULL, &count, ext));
    const char *instance_names[] = {"VK_KHR_surface", "VK_KHR_win32_surface", "VK_KHR_get_surface_capabilities2",
                                    "VK_EXT_surface_maintenance1", "VK_KHR_surface_maintenance1"};
    for (int i = 0; i < 5; i++) {
        printf("instance extension %s: %s\n", instance_names[i], has(ext, count, instance_names[i]) ? "yes" : "no");
    }
    const char *enabled[8] = {"VK_KHR_surface", "VK_KHR_win32_surface", "VK_EXT_debug_utils"};
    uint32_t enabled_count = 3;
    const int surface_maintenance = has(ext, count, "VK_EXT_surface_maintenance1") &&
                                    has(ext, count, "VK_KHR_get_surface_capabilities2");
    if (surface_maintenance) {
        enabled[enabled_count++] = "VK_KHR_get_surface_capabilities2";
        enabled[enabled_count++] = "VK_EXT_surface_maintenance1";
    }
    const char *layer = "VK_LAYER_KHRONOS_validation";
    const VkDebugUtilsMessengerCreateInfoEXT messenger = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = on_message};
    const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    const VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                       .pNext = &messenger,
                                       .pApplicationInfo = &app,
                                       .enabledLayerCount = 1,
                                       .ppEnabledLayerNames = &layer,
                                       .enabledExtensionCount = enabled_count,
                                       .ppEnabledExtensionNames = enabled};
    CHECK_VK(vkCreateInstance(&info, NULL, &instance));
    PFN_vkCreateDebugUtilsMessengerEXT create_messenger =
        (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
    VkDebugUtilsMessengerEXT ignored;
    CHECK_VK(create_messenger(instance, &messenger, NULL, &ignored)); /* left for process exit */

    uint32_t devices = 1;
    const VkResult listed = vkEnumeratePhysicalDevices(instance, &devices, &physical);
    if ((listed != VK_SUCCESS && listed != VK_INCOMPLETE) || devices == 0) {
        printf("probe: FAIL at step vkEnumeratePhysicalDevices: VkResult %d, %u devices\n", (int)listed, devices);
        exit(1);
    }
    VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                              .pNext = &driver};
    vkGetPhysicalDeviceProperties2(physical, &properties);
    printf("device: %s, API %u.%u.%u, driver %s %s\n", properties.properties.deviceName,
           VK_API_VERSION_MAJOR(properties.properties.apiVersion),
           VK_API_VERSION_MINOR(properties.properties.apiVersion),
           VK_API_VERSION_PATCH(properties.properties.apiVersion), driver.driverName, driver.driverInfo);

    count = 512;
    CHECK_VK(vkEnumerateDeviceExtensionProperties(physical, NULL, &count, ext));
    printf("device extension VK_EXT_swapchain_maintenance1: %s\n",
           has(ext, count, "VK_EXT_swapchain_maintenance1") ? "yes" : "no");
    printf("device extension VK_KHR_swapchain_maintenance1: %s\n",
           has(ext, count, "VK_KHR_swapchain_maintenance1") ? "yes" : "no");
    if (use_fence && (!surface_maintenance || !has(ext, count, "VK_EXT_swapchain_maintenance1"))) {
        printf("probe: FAIL at step present fence: VK_EXT_swapchain_maintenance1 is not available\n");
        exit(1);
    }

    const VkWin32SurfaceCreateInfoKHR surface_info = {.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
                                                      .hinstance = GetModuleHandleW(NULL),
                                                      .hwnd = window};
    CHECK_VK(vkCreateWin32SurfaceKHR(instance, &surface_info, NULL, &surface));
    VkBool32 supported = VK_FALSE;
    CHECK_VK(vkGetPhysicalDeviceSurfaceSupportKHR(physical, 0, surface, &supported));
    printf("queue family 0: surface support %u, win32 presentation support %u\n", supported,
           vkGetPhysicalDeviceWin32PresentationSupportKHR(physical, 0));
    VkPresentModeKHR modes[16];
    uint32_t mode_count = 16;
    CHECK_VK(vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &mode_count, modes));
    printf("present modes (0 immediate, 1 mailbox, 2 fifo, 3 fifo relaxed):");
    for (uint32_t i = 0; i < mode_count; i++) {
        printf(" %d", (int)modes[i]);
    }
    printf("\n");

    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT,
        .swapchainMaintenance1 = VK_TRUE};
    VkPhysicalDeviceVulkan13Features features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                                 .pNext = use_fence ? &maintenance : NULL,
                                                 .synchronization2 = VK_TRUE,
                                                 .dynamicRendering = VK_TRUE};
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    const char *device_ext[] = {"VK_KHR_swapchain", "VK_EXT_swapchain_maintenance1"};
    const VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                                            .pNext = &features,
                                            .queueCreateInfoCount = 1,
                                            .pQueueCreateInfos = &queue_info,
                                            .enabledExtensionCount = use_fence ? 2 : 1,
                                            .ppEnabledExtensionNames = device_ext};
    CHECK_VK(vkCreateDevice(physical, &device_info, NULL, &device));
    vkGetDeviceQueue(device, 0, 0, &queue);

    const VkSemaphoreCreateInfo semaphore = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    const VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK_VK(vkCreateSemaphore(device, &semaphore, NULL, &acquired));
    CHECK_VK(vkCreateFence(device, &fence, NULL, &frame_done));
    CHECK_VK(vkCreateFence(device, &fence, NULL, &present_done));
    VkCommandPool pool;
    const VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                               .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    CHECK_VK(vkCreateCommandPool(device, &pool_info, NULL, &pool));
    const VkCommandBufferAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                                  .commandPool = pool,
                                                  .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                                  .commandBufferCount = 1};
    CHECK_VK(vkAllocateCommandBuffers(device, &allocate, &commands));
}

static VkSurfaceCapabilitiesKHR capabilities(const char *when) {
    VkSurfaceCapabilitiesKHR c;
    CHECK_VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &c));
    RECT client = {0};
    GetClientRect(window, &client);
    printf("[%s] client area %ldx%ld, visible %d, iconic %d; surface currentExtent %ux%u, min %ux%u, max %ux%u, "
           "images %u..%u\n",
           when, client.right, client.bottom, IsWindowVisible(window) != 0, IsIconic(window) != 0,
           c.currentExtent.width, c.currentExtent.height, c.minImageExtent.width, c.minImageExtent.height,
           c.maxImageExtent.width, c.maxImageExtent.height, c.minImageCount, c.maxImageCount);
    return c;
}

/* Replaces the swapchain at the surface's current extent; nothing at 0x0. */
static void configure(const char *when) {
    const VkSurfaceCapabilitiesKHR c = capabilities(when);
    if (c.currentExtent.width == 0 || c.currentExtent.height == 0) {
        printf("[%s] not configured: the surface has no area\n", when);
        return;
    }
    const double start = now_ms();
    CHECK_VK(vkDeviceWaitIdle(device));
    for (uint32_t i = 0; i < image_count; i++) {
        vkDestroyImageView(device, views[i], NULL);
        vkDestroySemaphore(device, rendered[i], NULL);
    }
    extent = c.currentExtent;
    const VkSwapchainKHR old = swapchain;
    const VkSwapchainCreateInfoKHR info = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
                                           .surface = surface,
                                           .minImageCount = c.minImageCount < 3 ? 3 : c.minImageCount,
                                           .imageFormat = VK_FORMAT_B8G8R8A8_UNORM,
                                           .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
                                           .imageExtent = extent,
                                           .imageArrayLayers = 1,
                                           .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                                           .preTransform = c.currentTransform,
                                           .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                                           .presentMode = VK_PRESENT_MODE_FIFO_KHR,
                                           .clipped = VK_TRUE,
                                           .oldSwapchain = old};
    CHECK_VK(vkCreateSwapchainKHR(device, &info, NULL, &swapchain));
    vkDestroySwapchainKHR(device, old, NULL);
    image_count = MAX_IMAGES;
    CHECK_VK(vkGetSwapchainImagesKHR(device, swapchain, &image_count, images));
    for (uint32_t i = 0; i < image_count; i++) {
        const VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                            .image = images[i],
                                            .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                            .format = VK_FORMAT_B8G8R8A8_UNORM,
                                            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        CHECK_VK(vkCreateImageView(device, &view, NULL, &views[i]));
        const VkSemaphoreCreateInfo semaphore = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        CHECK_VK(vkCreateSemaphore(device, &semaphore, NULL, &rendered[i]));
    }
    printf("[%s] configured %ux%u, %u images, in %.1f ms\n", when, extent.width, extent.height, image_count,
           now_ms() - start);
}

static void barrier(VkImage image, VkImageLayout from, VkImageLayout to) {
    const VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                     .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     .srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                     .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     .dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                     .oldLayout = from,
                                     .newLayout = to,
                                     .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                     .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                     .image = image,
                                     .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(commands, &dependency);
}

typedef struct {
    VkResult result;
    unsigned count;
    double worst, total;
} Row;

typedef struct {
    Row rows[8];
    const char *call;
} Tally;

static void tally(Tally *t, VkResult result, double ms) {
    for (int i = 0; i < 8; i++) {
        Row *row = &t->rows[i];
        if (row->count == 0 || row->result == result) {
            row->result = result;
            row->count++;
            row->total += ms;
            row->worst = ms > row->worst ? ms : row->worst;
            return;
        }
    }
}

static void report(const char *when, const Tally *t) {
    for (int i = 0; i < 8 && t->rows[i].count; i++) {
        const Row *row = &t->rows[i];
        printf("[%s] %s -> %s: %u times, mean %.2f ms, worst %.2f ms\n", when, t->call, name_of(row->result),
               row->count, row->total / row->count, row->worst);
    }
}

/* FRAMES attempts on the current swapchain, magenta; never reconfigures. */
static void frames(const char *when) {
    Tally acquire = {.call = "acquire"}, submitted = {.call = "submit"}, present = {.call = "present"},
          done = {.call = "submitted work wait"}, fenced = {.call = "present fence wait"};
    const double begin = now_ms();
    for (int frame = 0; frame < FRAMES; frame++) {
        drain(); /* no sleep: frames go back to back, so a full queue would block */
        uint32_t index = 0;
        double start = now_ms();
        const VkResult got = vkAcquireNextImageKHR(device, swapchain, BOUND_NS, acquired, VK_NULL_HANDLE, &index);
        tally(&acquire, got, now_ms() - start);
        if (got != VK_SUCCESS && got != VK_SUBOPTIMAL_KHR) {
            continue;
        }
        const VkCommandBufferBeginInfo record = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK_VK(vkBeginCommandBuffer(commands, &record));
        barrier(images[index], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const VkRenderingAttachmentInfo color = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                                 .imageView = views[index],
                                                 .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                 .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                                 .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                                 .clearValue = {.color = {.float32 = {1.0f, 0.0f, 1.0f, 1.0f}}}};
        const VkRenderingInfo rendering = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                           .renderArea = {.extent = extent},
                                           .layerCount = 1,
                                           .colorAttachmentCount = 1,
                                           .pColorAttachments = &color};
        vkCmdBeginRendering(commands, &rendering);
        vkCmdEndRendering(commands);
        barrier(images[index], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        CHECK_VK(vkEndCommandBuffer(commands));
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        const VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                                     .waitSemaphoreCount = 1,
                                     .pWaitSemaphores = &acquired,
                                     .pWaitDstStageMask = &stage,
                                     .commandBufferCount = 1,
                                     .pCommandBuffers = &commands,
                                     .signalSemaphoreCount = 1,
                                     .pSignalSemaphores = &rendered[index]};
        start = now_ms();
        const VkResult queued = vkQueueSubmit(queue, 1, &submit, frame_done);
        tally(&submitted, queued, now_ms() - start);
        CHECK_VK(queued);
        const VkSwapchainPresentFenceInfoEXT fence = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT,
                                                      .swapchainCount = 1,
                                                      .pFences = &present_done};
        const VkPresentInfoKHR info = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                       .pNext = use_fence ? &fence : NULL,
                                       .waitSemaphoreCount = 1,
                                       .pWaitSemaphores = &rendered[index],
                                       .swapchainCount = 1,
                                       .pSwapchains = &swapchain,
                                       .pImageIndices = &index};
        start = now_ms();
        const VkResult shown = vkQueuePresentKHR(queue, &info);
        tally(&present, shown, now_ms() - start);
        start = now_ms();
        const VkResult finished = vkWaitForFences(device, 1, &frame_done, VK_TRUE, 5 * BOUND_NS);
        tally(&done, finished, now_ms() - start);
        CHECK_VK(finished);
        CHECK_VK(vkResetFences(device, 1, &frame_done));
        if (use_fence) {
            start = now_ms();
            const VkResult released = vkWaitForFences(device, 1, &present_done, VK_TRUE, 5 * BOUND_NS);
            tally(&fenced, released, now_ms() - start);
            CHECK_VK(released);
            CHECK_VK(vkResetFences(device, 1, &present_done));
        }
    }
    printf("[%s] %d attempts in %.1f ms\n", when, FRAMES, now_ms() - begin);
    report(when, &acquire);
    report(when, &submitted);
    report(when, &present);
    report(when, &done);
    report(when, &fenced);
    fflush(stdout);
}

/* Whether the clear colour is what the desktop shows at the window's centre. */
static void screen_pixel(const char *when) {
    pump(200);
    RECT client;
    GetClientRect(window, &client);
    POINT centre = {client.right / 2, client.bottom / 2};
    ClientToScreen(window, &centre);
    const HDC screen = GetDC(NULL);
    const COLORREF pixel = GetPixel(screen, centre.x, centre.y);
    ReleaseDC(NULL, screen);
    printf("[%s] screen pixel at the window centre: 0x%08lx (magenta is 0x00ff00ff); window at that point: %s\n", when,
           pixel, WindowFromPoint(centre) == window ? "ours" : WindowFromPoint(centre) == cover ? "the cover" : "other");
}

static void scenario(const char *when) {
    pump(500);
    (void)capabilities(when);
    frames(when);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    print_integrity();
    if (argc > 1 && strcmp(argv[1], "integrity") == 0) {
        return 0;
    }
    use_fence = argc > 1 && strcmp(argv[1], "fence") == 0;
    printf("variant: FIFO, %s\n", use_fence ? "VK_EXT_swapchain_maintenance1 present fence" : "no present fence");

    USEROBJECTFLAGS station = {0};
    GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &station, sizeof station, NULL);
    BOOL composition = FALSE;
    DwmIsCompositionEnabled(&composition);
    printf("window station visible %d, DWM composition %d, screen %dx%d\n",
           (station.dwFlags & WSF_VISIBLE) != 0, composition, GetSystemMetrics(SM_CXSCREEN),
           GetSystemMetrics(SM_CYSCREEN));

    const WNDCLASSW window_class = {
        .lpfnWndProc = window_proc, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"probe"};
    RegisterClassW(&window_class);
    window = CreateWindowExW(WS_EX_TOPMOST, L"probe", L"probe", WS_OVERLAPPEDWINDOW, 100, 100, 400, 300, NULL, NULL,
                             window_class.hInstance, NULL);
    if (!window) {
        printf("probe: FAIL at step CreateWindowExW: %lu\n", GetLastError());
        return 1;
    }
    ShowWindow(window, SW_SHOWNORMAL);
    SetForegroundWindow(window);
    pump(500);
    create_device();

    configure("visible");
    scenario("visible");
    screen_pixel("visible");

    SetWindowPos(window, HWND_TOPMOST, 0, 0, 640, 480, SWP_NOMOVE);
    scenario("grown, old swapchain");
    configure("grown, reconfigured");
    frames("grown, reconfigured");

    SetWindowPos(window, HWND_TOPMOST, 0, 0, 320, 240, SWP_NOMOVE);
    scenario("shrunk, old swapchain");
    configure("shrunk, reconfigured");
    frames("shrunk, reconfigured");

    /* Painted black, so the pixel read below tells whether it hides the window. */
    const WNDCLASSW cover_class = {.lpfnWndProc = DefWindowProcW,
                                   .hInstance = window_class.hInstance,
                                   .hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH),
                                   .lpszClassName = L"cover"};
    RegisterClassW(&cover_class);
    cover = CreateWindowExW(WS_EX_TOPMOST, L"cover", L"cover", WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN),
                            GetSystemMetrics(SM_CYSCREEN), NULL, NULL, window_class.hInstance, NULL);
    ShowWindow(cover, SW_SHOWNORMAL);
    SetWindowPos(cover, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(cover);
    scenario("covered");
    screen_pixel("covered");
    DestroyWindow(cover);
    cover = NULL;

    ShowWindow(window, SW_MINIMIZE);
    scenario("minimized, old swapchain");
    configure("minimized, reconfigure attempt");
    frames("minimized, after reconfigure attempt");
    ShowWindow(window, SW_RESTORE);
    scenario("restored, old swapchain");
    configure("restored, reconfigured");
    frames("restored, reconfigured");
    screen_pixel("restored");

    ShowWindow(window, SW_HIDE);
    scenario("hidden");
    ShowWindow(window, SW_SHOW);
    scenario("shown again");

    CHECK_VK(vkDeviceWaitIdle(device));
    printf("validation errors: %u\n", validation_errors);
    printf("probe: DONE\n");
    return validation_errors ? 1 : 0; /* objects are left to process exit */
}
