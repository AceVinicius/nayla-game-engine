/*
 * THROWAWAY spike for issue #106. Never merged, not part of any CMake target.
 *
 * usage: spike <wayland|x11> <scenario> [fifo|mailbox]
 * exit:  0 done; 1 a step failed (named); 124 a step hung (named);
 *        23 LeakSanitizer; 66 AddressSanitizer (see run.sh).
 */
#define _GNU_SOURCE
#define VK_USE_PLATFORM_WAYLAND_KHR
#define VK_USE_PLATFORM_XLIB_KHR
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <wayland-client.h>

#include "viewporter-client-protocol.h"
#include "xdg-shell-client-protocol.h"

enum { WIDTH = 320, HEIGHT = 240, WATCHDOG_S = 8, MAX_IMAGES = 16 };
#define SECOND_NS 1000000000ull

/* ---- reporting and watchdog ------------------------------------------- */

static const char *tag = "spike";
static char step_name[256] = "start";

static void say(const char *fmt, ...) {
    va_list args;
    printf("[%s] ", tag);
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    printf("\n");
    fflush(stdout);
}

static void raw(const char *s) {
    if (write(STDOUT_FILENO, s, strlen(s)) < 0) {
        _exit(125);
    }
}

static void on_alarm(int sig) {
    (void)sig;
    raw("[");
    raw(tag);
    raw("] HANG step=");
    raw(step_name);
    raw(" (no return within 8 s)\n");
    _exit(124);
}

/* Names the step about to run and re-arms the watchdog. */
static void step(const char *name) {
    snprintf(step_name, sizeof step_name, "%s", name);
    alarm(WATCHDOG_S);
}

static void fail(const char *why) {
    say("FAIL step=%s: %s", step_name, why);
    exit(1);
}

static void vk_ok(VkResult r) {
    if (r != VK_SUCCESS) {
        say("FAIL step=%s: VkResult %d", step_name, (int)r);
        exit(1);
    }
}

#define VK(name, call) (step(name), vk_ok(call))

static const char *vk_name(VkResult r) {
    switch (r) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_TIMEOUT: return "VK_TIMEOUT";
    case VK_NOT_READY: return "VK_NOT_READY";
    case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    default: return "other";
    }
}

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

/* ---- private Weston ---------------------------------------------------- */

static pid_t weston_pid = -1;

static void start_private_weston(void) {
    static char dir[] = "/tmp/spike-weston.XXXXXX";
    char path[128];
    struct stat st;

    step("start private weston");
    if (mkdtemp(dir) == NULL) {
        fail("mkdtemp");
    }
    setenv("XDG_RUNTIME_DIR", dir, 1);
    setenv("WAYLAND_DISPLAY", "wayland-private", 1);
    unsetenv("WAYLAND_SOCKET");
    weston_pid = fork();
    if (weston_pid < 0) {
        fail("fork");
    }
    if (weston_pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (freopen("/dev/null", "w", stdout) == NULL || freopen("/dev/null", "w", stderr) == NULL) {
            _exit(126);
        }
        execlp("weston", "weston", "--backend=headless", "--socket=wayland-private", "--no-config",
               "--idle-time=0", (char *)NULL);
        _exit(127);
    }
    snprintf(path, sizeof path, "%s/wayland-private", dir);
    for (int i = 0; i < 100; i++) {
        if (stat(path, &st) == 0) {
            say("private weston pid=%d socket=%s", (int)weston_pid, path);
            return;
        }
        usleep(50000);
    }
    fail("private weston socket did not appear");
}

/* Returns only when the kernel reports the compositor stopped. */
static void stop_weston(bool loud) {
    int status = 0;
    step("SIGSTOP private weston");
    if (kill(weston_pid, SIGSTOP) != 0) {
        fail("kill(SIGSTOP)");
    }
    if (waitpid(weston_pid, &status, WUNTRACED) != weston_pid || !WIFSTOPPED(status)) {
        fail("waitpid(WUNTRACED) did not report a stop");
    }
    if (loud) {
        say("weston stopped (waitpid WUNTRACED: WIFSTOPPED, signal %d)", WSTOPSIG(status));
    }
}

static void cont_weston(void) {
    step("SIGCONT private weston");
    if (kill(weston_pid, SIGCONT) != 0) {
        fail("kill(SIGCONT)");
    }
}

static void end_private_weston(void) {
    if (weston_pid > 0) {
        step("end private weston");
        kill(weston_pid, SIGCONT);
        kill(weston_pid, SIGTERM);
        waitpid(weston_pid, NULL, 0);
        weston_pid = -1;
    }
}

/* ---- Wayland window ---------------------------------------------------- */

static struct wl_display *wl;
static struct wl_registry *registry;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm_base;
static struct wp_viewporter *viewporter;
static struct wl_surface *surface;
static struct xdg_surface *xsurface;
static struct xdg_toplevel *toplevel;
static struct wp_viewport *viewport;
static struct wl_buffer *first_buffer;
static struct wl_event_queue *frame_queue;
static struct wl_callback *frame_cb; /* outstanding callback, or NULL */
static bool configured;
static bool list_globals;

static void on_global(void *data, struct wl_registry *r, uint32_t name, const char *iface,
                      uint32_t version) {
    (void)data;
    if (list_globals) {
        say("wayland global %s v%u", iface, version);
    }
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        compositor = wl_registry_bind(r, name, &wl_compositor_interface, version < 4 ? version : 4);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    } else if (strcmp(iface, wp_viewporter_interface.name) == 0) {
        viewporter = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
    }
}

static void on_global_remove(void *data, struct wl_registry *r, uint32_t name) {
    (void)data;
    (void)r;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = on_global,
    .global_remove = on_global_remove,
};

static void on_ping(void *data, struct xdg_wm_base *base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener wm_listener = {.ping = on_ping};

static void on_surface_configure(void *data, struct xdg_surface *s, uint32_t serial) {
    (void)data;
    xdg_surface_ack_configure(s, serial);
    configured = true;
}

static const struct xdg_surface_listener xsurface_listener = {.configure = on_surface_configure};

static void on_toplevel_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h,
                                  struct wl_array *states) {
    (void)data;
    (void)t;
    (void)w;
    (void)h;
    (void)states;
}

static void on_toplevel_close(void *data, struct xdg_toplevel *t) {
    (void)data;
    (void)t;
}

static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = on_toplevel_configure,
    .close = on_toplevel_close,
};

/* The platform's mapping step (ADR-012 Decision 3): a 1x1 shm buffer. */
static void attach_first_buffer(void) {
    int fd = memfd_create("spike", MFD_CLOEXEC);
    struct wl_shm_pool *pool;
    uint32_t pixel = 0xff000000u;

    step("wl_shm 1x1 buffer");
    if (fd < 0 || write(fd, &pixel, sizeof pixel) != (ssize_t)sizeof pixel) {
        fail("memfd");
    }
    pool = wl_shm_create_pool(shm, fd, sizeof pixel);
    first_buffer = wl_shm_pool_create_buffer(pool, 0, 1, 1, 4, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    viewport = wp_viewporter_get_viewport(viewporter, surface);
    wp_viewport_set_destination(viewport, WIDTH, HEIGHT);
    wl_surface_attach(surface, first_buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, WIDTH, HEIGHT);
    wl_surface_commit(surface);
    if (wl_display_roundtrip(wl) < 0) {
        fail("roundtrip after first commit");
    }
}

static void open_wayland(void) {
    step("wl_display_connect");
    wl = wl_display_connect(NULL);
    if (wl == NULL) {
        say("FAIL step=wl_display_connect: no compositor at WAYLAND_DISPLAY=%s (%s)",
            getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "(unset)", strerror(errno));
        exit(1);
    }
    step("wayland registry");
    registry = wl_display_get_registry(wl);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    if (wl_display_roundtrip(wl) < 0) {
        fail("roundtrip");
    }
    if (compositor == NULL || shm == NULL || wm_base == NULL || viewporter == NULL) {
        fail("a required global is missing");
    }
    xdg_wm_base_add_listener(wm_base, &wm_listener, NULL);
    step("xdg toplevel");
    surface = wl_compositor_create_surface(compositor);
    xsurface = xdg_wm_base_get_xdg_surface(wm_base, surface);
    xdg_surface_add_listener(xsurface, &xsurface_listener, NULL);
    toplevel = xdg_surface_get_toplevel(xsurface);
    xdg_toplevel_add_listener(toplevel, &toplevel_listener, NULL);
    xdg_toplevel_set_title(toplevel, "spike-106");
    wl_surface_commit(surface);
    while (!configured) {
        if (wl_display_roundtrip(wl) < 0) {
            fail("roundtrip waiting for configure");
        }
    }
    attach_first_buffer();
    frame_queue = wl_display_create_queue(wl);
}

/* Non-blocking pump of the default queue: what platform_pump_events does. */
static void pump_default(void) {
    struct pollfd p = {.fd = wl_display_get_fd(wl), .events = POLLIN};
    step("pump default queue");
    while (wl_display_prepare_read(wl) != 0) {
        wl_display_dispatch_pending(wl);
    }
    wl_display_flush(wl);
    if (poll(&p, 1, 0) > 0) {
        wl_display_read_events(wl);
    } else {
        wl_display_cancel_read(wl);
    }
    wl_display_dispatch_pending(wl);
}

static void on_frame_done(void *data, struct wl_callback *cb, uint32_t time) {
    (void)data;
    (void)time;
    wl_callback_destroy(cb);
    frame_cb = NULL;
}

static const struct wl_callback_listener frame_listener = {.done = on_frame_done};

/* GPU-088: wl_surface.frame on a private queue, through a proxy wrapper. */
static void request_frame(void) {
    struct wl_surface *wrapper;
    step("wl_surface.frame on a private queue");
    wrapper = wl_proxy_create_wrapper(surface);
    wl_proxy_set_queue((struct wl_proxy *)wrapper, frame_queue);
    frame_cb = wl_surface_frame(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    wl_callback_add_listener(frame_cb, &frame_listener, NULL);
}

/* Bounded wait that dispatches only the private queue. True if it fired. */
static bool wait_frame(int timeout_ms) {
    double deadline = now_ms() + timeout_ms;
    struct pollfd p = {.fd = wl_display_get_fd(wl), .events = POLLIN};

    step("wait for the frame callback");
    while (frame_cb != NULL) {
        int left;
        if (wl_display_prepare_read_queue(wl, frame_queue) != 0) {
            if (wl_display_dispatch_queue_pending(wl, frame_queue) < 0) {
                fail("dispatch of the private queue");
            }
            continue;
        }
        if (wl_display_flush(wl) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(wl);
            fail("wl_display_flush");
        }
        left = (int)(deadline - now_ms());
        if (left <= 0) {
            wl_display_cancel_read(wl);
            break;
        }
        if (poll(&p, 1, left) > 0) {
            if (wl_display_read_events(wl) < 0) {
                fail("wl_display_read_events");
            }
        } else {
            wl_display_cancel_read(wl);
        }
        if (wl_display_dispatch_queue_pending(wl, frame_queue) < 0) {
            fail("dispatch of the private queue");
        }
    }
    return frame_cb == NULL;
}

static void drop_frame(void) {
    if (frame_cb != NULL) {
        wl_callback_destroy(frame_cb);
        frame_cb = NULL;
    }
}

static void close_wayland(void) {
    step("close wayland");
    drop_frame();
    wl_event_queue_destroy(frame_queue);
    wp_viewport_destroy(viewport);
    xdg_toplevel_destroy(toplevel);
    xdg_surface_destroy(xsurface);
    wl_surface_destroy(surface);
    wl_buffer_destroy(first_buffer);
    wp_viewporter_destroy(viewporter);
    xdg_wm_base_destroy(wm_base);
    wl_shm_destroy(shm);
    wl_compositor_destroy(compositor);
    wl_registry_destroy(registry);
    wl_display_disconnect(wl);
}

/* ---- X11 window -------------------------------------------------------- */

static Display *x11;
static Window x11_window;

static Bool is_map_notify(Display *d, XEvent *e, XPointer arg) {
    (void)d;
    (void)arg;
    return e->type == MapNotify;
}

static void open_x11(void) {
    XEvent event;
    step("XOpenDisplay");
    XInitThreads();
    x11 = XOpenDisplay(NULL);
    if (x11 == NULL) {
        say("FAIL step=XOpenDisplay: no X server at DISPLAY=%s",
            getenv("DISPLAY") ? getenv("DISPLAY") : "(unset)");
        exit(1);
    }
    step("XMapWindow");
    x11_window = XCreateSimpleWindow(x11, DefaultRootWindow(x11), 0, 0, WIDTH, HEIGHT, 0, 0, 0);
    XSelectInput(x11, x11_window, StructureNotifyMask);
    XMapWindow(x11, x11_window);
    XIfEvent(x11, &event, is_map_notify, NULL);
}

/* ---- Vulkan ------------------------------------------------------------ */

static VkInstance instance;
static VkDebugUtilsMessengerEXT messenger;
static VkPhysicalDevice physical;
static VkDevice device;
static VkQueue queue;
static uint32_t family;
static VkSurfaceKHR vk_surface;
static VkSwapchainKHR swapchain;
static VkImage images[MAX_IMAGES];
static uint32_t image_count;
static VkSemaphore acquired, presentable[MAX_IMAGES];
static VkFence fence;
static VkCommandPool pool;
static VkCommandBuffer cmd;
static bool wayland;
static int validation_errors;

static VKAPI_ATTR VkBool32 VKAPI_CALL on_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                 VkDebugUtilsMessageTypeFlagsEXT types,
                                                 const VkDebugUtilsMessengerCallbackDataEXT *data,
                                                 void *user) {
    (void)types;
    (void)user;
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        validation_errors++;
        say("validation: %s", data->pMessage);
    }
    return VK_FALSE;
}

static const char *mode_name(VkPresentModeKHR m) {
    switch (m) {
    case VK_PRESENT_MODE_IMMEDIATE_KHR: return "IMMEDIATE";
    case VK_PRESENT_MODE_MAILBOX_KHR: return "MAILBOX";
    case VK_PRESENT_MODE_FIFO_KHR: return "FIFO";
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
    default: return "other";
    }
}

static void open_vulkan(void) {
    const bool validate = getenv("SPIKE_VALIDATION") != NULL;
    const char *extensions[3];
    uint32_t extension_count = 0;
    const char *layer = "VK_LAYER_KHRONOS_validation";
    VkPhysicalDevice list[8];
    uint32_t count = 8;

    if (getenv("SPIKE_KEEP_DRIVER") != NULL) {
        /* Keeps lavapipe mapped so LeakSanitizer can name its frames. */
        step("dlopen libvulkan_lvp.so");
        if (dlopen("libvulkan_lvp.so", RTLD_NOW | RTLD_NODELETE) == NULL) {
            fail(dlerror());
        }
        say("libvulkan_lvp.so kept loaded (RTLD_NODELETE)");
    }

    extensions[extension_count++] = VK_KHR_SURFACE_EXTENSION_NAME;
    extensions[extension_count++] = wayland ? VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME
                                            : VK_KHR_XLIB_SURFACE_EXTENSION_NAME;
    if (validate) {
        extensions[extension_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                             .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                .pApplicationInfo = &app,
                                .enabledLayerCount = validate ? 1u : 0u,
                                .ppEnabledLayerNames = &layer,
                                .enabledExtensionCount = extension_count,
                                .ppEnabledExtensionNames = extensions};
    VK("vkCreateInstance", vkCreateInstance(&ici, NULL, &instance));
    if (validate) {
        VkDebugUtilsMessengerCreateInfoEXT mci = {
            .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
            .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
            .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT,
            .pfnUserCallback = on_message};
        PFN_vkCreateDebugUtilsMessengerEXT create =
            (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance,
                                                                      "vkCreateDebugUtilsMessengerEXT");
        VK("vkCreateDebugUtilsMessengerEXT", create(instance, &mci, NULL, &messenger));
        say("validation layer active");
    }

    if (wayland) {
        VkWaylandSurfaceCreateInfoKHR sci = {
            .sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
            .display = wl,
            .surface = surface};
        VK("vkCreateWaylandSurfaceKHR", vkCreateWaylandSurfaceKHR(instance, &sci, NULL, &vk_surface));
    } else {
        VkXlibSurfaceCreateInfoKHR sci = {
            .sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
            .dpy = x11,
            .window = x11_window};
        VK("vkCreateXlibSurfaceKHR", vkCreateXlibSurfaceKHR(instance, &sci, NULL, &vk_surface));
    }

    step("vkEnumeratePhysicalDevices");
    VkResult r = vkEnumeratePhysicalDevices(instance, &count, list);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) {
        vk_ok(r);
    }
    for (uint32_t i = 0; i < count; i++) {
        VkPhysicalDeviceDriverProperties driver = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                             .pNext = &driver};
        vkGetPhysicalDeviceProperties2(list[i], &props);
        if (props.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && physical == VK_NULL_HANDLE) {
            physical = list[i];
            say("adapter=%s driver=%s %s api=%u.%u.%u", props.properties.deviceName,
                driver.driverName, driver.driverInfo,
                VK_API_VERSION_MAJOR(props.properties.apiVersion),
                VK_API_VERSION_MINOR(props.properties.apiVersion),
                VK_API_VERSION_PATCH(props.properties.apiVersion));
        }
    }
    if (physical == VK_NULL_HANDLE) {
        fail("no CPU adapter (lavapipe)");
    }

    VkQueueFamilyProperties families[16];
    uint32_t family_count = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count, families);
    for (family = 0; family < family_count; family++) {
        if (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            break;
        }
    }
    VkBool32 supported = VK_FALSE;
    VK("vkGetPhysicalDeviceSurfaceSupportKHR",
       vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, vk_surface, &supported));
    say("surface support on graphics queue family %u: %s", family, supported ? "yes" : "no");
    if (!supported) {
        fail("graphics family cannot present");
    }

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                   .queueFamilyIndex = family,
                                   .queueCount = 1,
                                   .pQueuePriorities = &priority};
    const char *device_extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                              .queueCreateInfoCount = 1,
                              .pQueueCreateInfos = &qci,
                              .enabledExtensionCount = 1,
                              .ppEnabledExtensionNames = &device_extension};
    VK("vkCreateDevice", vkCreateDevice(physical, &dci, NULL, &device));
    vkGetDeviceQueue(device, family, 0, &queue);

    VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                   .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                   .queueFamilyIndex = family};
    VK("vkCreateCommandPool", vkCreateCommandPool(device, &pci, NULL, &pool));
    VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                       .commandPool = pool,
                                       .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                       .commandBufferCount = 1};
    VK("vkAllocateCommandBuffers", vkAllocateCommandBuffers(device, &cai, &cmd));
    VkSemaphoreCreateInfo seci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VK("vkCreateSemaphore", vkCreateSemaphore(device, &seci, NULL, &acquired));
    for (int i = 0; i < MAX_IMAGES; i++) {
        VK("vkCreateSemaphore", vkCreateSemaphore(device, &seci, NULL, &presentable[i]));
    }
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK("vkCreateFence", vkCreateFence(device, &fci, NULL, &fence));
}

static void print_surface_info(void) {
    VkSurfaceCapabilitiesKHR caps;
    VkPresentModeKHR modes[16];
    VkSurfaceFormatKHR formats[64];
    uint32_t mode_count = 16, format_count = 64;
    char line[512] = "";

    VK("vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
       vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, vk_surface, &caps));
    say("caps minImageCount=%u maxImageCount=%u currentExtent=%ux%u", caps.minImageCount,
        caps.maxImageCount, caps.currentExtent.width, caps.currentExtent.height);
    step("vkGetPhysicalDeviceSurfacePresentModesKHR");
    VkResult r = vkGetPhysicalDeviceSurfacePresentModesKHR(physical, vk_surface, &mode_count, modes);
    if (r != VK_INCOMPLETE) {
        vk_ok(r);
    }
    for (uint32_t i = 0; i < mode_count; i++) {
        size_t used = strlen(line);
        snprintf(line + used, sizeof line - used, " %s(%d)", mode_name(modes[i]), (int)modes[i]);
    }
    say("present modes on %s:%s", wayland ? "wayland" : "x11", line);
    step("vkGetPhysicalDeviceSurfaceFormatsKHR");
    r = vkGetPhysicalDeviceSurfaceFormatsKHR(physical, vk_surface, &format_count, formats);
    if (r != VK_INCOMPLETE) {
        vk_ok(r);
    }
    line[0] = '\0';
    for (uint32_t i = 0; i < format_count; i++) {
        size_t used = strlen(line);
        snprintf(line + used, sizeof line - used, " %d", (int)formats[i].format);
    }
    say("surface VkFormat values (44=BGRA8_UNORM 37=RGBA8_UNORM):%s", line);
}

static void create_swapchain(VkPresentModeKHR mode) {
    VkSurfaceCapabilitiesKHR caps;
    VkExtent2D extent = {WIDTH, HEIGHT};
    uint32_t wanted;

    VK("vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
       vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, vk_surface, &caps));
    if (caps.currentExtent.width != UINT32_MAX) {
        extent = caps.currentExtent;
    }
    wanted = caps.minImageCount < 3 ? 3 : caps.minImageCount;
    if (caps.maxImageCount != 0 && wanted > caps.maxImageCount) {
        wanted = caps.maxImageCount;
    }
    VkSwapchainCreateInfoKHR sci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = vk_surface,
        .minImageCount = wanted,
        .imageFormat = VK_FORMAT_B8G8R8A8_UNORM,
        .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = mode,
        .clipped = VK_TRUE};
    VK("vkCreateSwapchainKHR", vkCreateSwapchainKHR(device, &sci, NULL, &swapchain));
    image_count = MAX_IMAGES;
    VK("vkGetSwapchainImagesKHR", vkGetSwapchainImagesKHR(device, swapchain, &image_count, images));
    say("swapchain %s %ux%u images=%u", mode_name(mode), extent.width, extent.height, image_count);
}

typedef struct {
    VkResult acquire, present;
    double acquire_ms, present_ms;
} Frame;

/* Acquire (1 s), clear to red, submit, present. No present if acquire gave no image. */
static Frame frame(void) {
    Frame f = {.present = VK_NOT_READY};
    uint32_t index = 0;
    double start;

    step("vkAcquireNextImageKHR");
    start = now_ms();
    f.acquire = vkAcquireNextImageKHR(device, swapchain, SECOND_NS, acquired, VK_NULL_HANDLE, &index);
    f.acquire_ms = now_ms() - start;
    if (f.acquire == VK_TIMEOUT || f.acquire == VK_NOT_READY) {
        return f;
    }
    if (f.acquire != VK_SUBOPTIMAL_KHR) {
        vk_ok(f.acquire);
    }

    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK("vkBeginCommandBuffer", vkBeginCommandBuffer(cmd, &begin));
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = images[index],
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         NULL, 0, NULL, 1, &barrier);
    VkClearColorValue red = {.float32 = {1.0f, 0.0f, 0.0f, 1.0f}};
    vkCmdClearColorImage(cmd, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &red, 1,
                         &barrier.subresourceRange);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, NULL, 0, NULL, 1, &barrier);
    VK("vkEndCommandBuffer", vkEndCommandBuffer(cmd));

    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                           .waitSemaphoreCount = 1,
                           .pWaitSemaphores = &acquired,
                           .pWaitDstStageMask = &stage,
                           .commandBufferCount = 1,
                           .pCommandBuffers = &cmd,
                           .signalSemaphoreCount = 1,
                           .pSignalSemaphores = &presentable[index]};
    VK("vkQueueSubmit", vkQueueSubmit(queue, 1, &submit, fence));
    VK("vkWaitForFences", vkWaitForFences(device, 1, &fence, VK_TRUE, SECOND_NS));
    VK("vkResetFences", vkResetFences(device, 1, &fence));

    VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                .waitSemaphoreCount = 1,
                                .pWaitSemaphores = &presentable[index],
                                .swapchainCount = 1,
                                .pSwapchains = &swapchain,
                                .pImageIndices = &index};
    step("vkQueuePresentKHR");
    start = now_ms();
    f.present = vkQueuePresentKHR(queue, &present);
    f.present_ms = now_ms() - start;
    if (f.present != VK_SUBOPTIMAL_KHR) {
        vk_ok(f.present);
    }
    return f;
}

static void say_frame(const char *what, int i, Frame f) {
    if (f.acquire == VK_TIMEOUT || f.acquire == VK_NOT_READY) {
        say("%s frame %d: acquire=%s after %.1f ms, nothing presented", what, i, vk_name(f.acquire),
            f.acquire_ms);
    } else {
        say("%s frame %d: acquire=%s %.1f ms, present=%s %.1f ms", what, i, vk_name(f.acquire),
            f.acquire_ms, vk_name(f.present), f.present_ms);
    }
}

static void destroy_swapchain(void) {
    VK("vkDeviceWaitIdle", vkDeviceWaitIdle(device));
    step("vkDestroySwapchainKHR");
    vkDestroySwapchainKHR(device, swapchain, NULL);
    swapchain = VK_NULL_HANDLE;
}

static void close_vulkan(void) {
    if (swapchain != VK_NULL_HANDLE) {
        destroy_swapchain();
    }
    step("vkDestroyDevice");
    vkDestroyFence(device, fence, NULL);
    vkDestroySemaphore(device, acquired, NULL);
    for (int i = 0; i < MAX_IMAGES; i++) {
        vkDestroySemaphore(device, presentable[i], NULL);
    }
    vkDestroyCommandPool(device, pool, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroySurfaceKHR(instance, vk_surface, NULL);
    if (messenger != VK_NULL_HANDLE) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
                instance, "vkDestroyDebugUtilsMessengerEXT");
        destroy(instance, messenger, NULL);
    }
    step("vkDestroyInstance");
    vkDestroyInstance(instance, NULL);
}

/* ---- scenarios --------------------------------------------------------- */

/* n frames paced by our callback, as GPU-088 does it. */
static void run_paced(int n, bool loud) {
    int presented = 0, fired = 0, skipped = 0;
    double max_wait = 0;
    for (int i = 0; i < n; i++) {
        pump_default();
        if (frame_cb != NULL) {
            if (!wait_frame(1000)) {
                skipped++;
                continue;
            }
        }
        request_frame();
        Frame f = frame();
        if (f.present != VK_SUCCESS && f.present != VK_SUBOPTIMAL_KHR) {
            drop_frame();
            say_frame("paced", i, f);
            continue;
        }
        presented++;
        double start = now_ms();
        bool ok = wait_frame(1000);
        double waited = now_ms() - start;
        fired += ok ? 1 : 0;
        max_wait = waited > max_wait ? waited : max_wait;
        if (loud && i < 3) {
            say_frame("paced", i, f);
            say("paced frame %d: own callback %s %.1f ms after vkQueuePresentKHR returned", i,
                ok ? "FIRED" : "DID NOT FIRE", waited);
        }
    }
    say("paced summary: asked=%d presented=%d callbacks_fired=%d skipped=%d max_wait_ms=%.1f", n,
        presented, fired, skipped, max_wait);
    if (presented == 0) {
        fail("no frame was presented");
    }
}

/* n frames with no callback of ours. Returns the number presented. */
static int run_unpaced(const char *what, int n, bool stop_on_timeouts) {
    int presented = 0, timeouts = 0;
    double max_acquire = 0, max_present = 0, start = now_ms();
    for (int i = 0; i < n; i++) {
        if (wayland) {
            pump_default();
        }
        Frame f = frame();
        max_acquire = f.acquire_ms > max_acquire ? f.acquire_ms : max_acquire;
        max_present = f.present_ms > max_present ? f.present_ms : max_present;
        if (f.present == VK_SUCCESS || f.present == VK_SUBOPTIMAL_KHR) {
            presented++;
            timeouts = 0;
        } else {
            timeouts++;
        }
        if (i < 8 || f.present != VK_SUCCESS) {
            say_frame(what, i, f);
        }
        if (stop_on_timeouts && timeouts == 3) {
            break;
        }
    }
    say("%s summary: presented=%d total_ms=%.1f max_acquire_ms=%.1f max_present_ms=%.1f", what,
        presented, now_ms() - start, max_acquire, max_present);
    return presented;
}

static void check_x11_pixel(void) {
    unsigned long pixel = 0;
    for (int i = 0; i < 20; i++) {
        step("XGetImage");
        XSync(x11, False);
        XImage *image = XGetImage(x11, x11_window, WIDTH / 2, HEIGHT / 2, 1, 1, AllPlanes, ZPixmap);
        if (image == NULL) {
            fail("XGetImage");
        }
        pixel = XGetPixel(image, 0, 0) & 0xffffffUL;
        XDestroyImage(image);
        if (pixel == 0xff0000UL) {
            break;
        }
        usleep(50000);
    }
    say("x11 window centre pixel=0x%06lx expected=0xff0000 (the presented clear colour)", pixel);
    if (pixel != 0xff0000UL) {
        fail("the presented image is not on screen");
    }
}

static void scenario_nocommit(void) {
    create_swapchain(VK_PRESENT_MODE_MAILBOX_KHR);
    run_paced(3, false);
    request_frame();
    bool fired = wait_frame(1000);
    say("callback requested, NOTHING committed: %s within 1000 ms", fired ? "FIRED" : "did not fire");
    Frame f = frame();
    say_frame("nocommit", 0, f);
    double start = now_ms();
    fired = wait_frame(1000);
    say("same callback after vkQueuePresentKHR (the driver's commit): %s after %.1f ms",
        fired ? "FIRED" : "DID NOT FIRE", now_ms() - start);
}

/* The compositor is stopped; the loop keeps GPU-088's pacing. */
static void scenario_stopped_paced(VkPresentModeKHR mode) {
    enum { CYCLES = 20 };
    int silent = 0, resumed = 0;
    create_swapchain(mode);
    run_paced(10, false);
    for (int c = 0; c < CYCLES; c++) {
        bool loud = c < 2;
        stop_weston(loud);
        request_frame();
        Frame f = frame();
        if (loud) {
            say_frame("stopped", c, f);
        }
        int waits = c == 0 ? 3 : 1;
        bool fired = false;
        for (int i = 0; i < waits; i++) {
            double start = now_ms();
            fired = wait_frame(c == 0 ? 1000 : 200);
            if (loud) {
                say("cycle %d acquire %d: callback %s after %.0f ms -> %s", c, i,
                    fired ? "FIRED" : "did not fire", now_ms() - start,
                    fired ? "acquire would proceed" : "SKIPPED, callback stays outstanding");
            }
        }
        silent += fired ? 0 : 1;
        cont_weston();
        double start = now_ms();
        bool after = wait_frame(1000);
        resumed += after ? 1 : 0;
        if (loud) {
            say("cycle %d after SIGCONT: the outstanding callback %s after %.1f ms", c,
                after ? "FIRED" : "DID NOT FIRE", now_ms() - start);
        }
        drop_frame();
    }
    say("stop/continue summary: cycles=%d silent_while_stopped=%d fired_after_SIGCONT=%d", CYCLES,
        silent, resumed);
    run_paced(5, false);
}

/* The compositor is stopped and nothing paces the loop. */
static void scenario_stopped_unpaced(VkPresentModeKHR mode) {
    create_swapchain(mode);
    run_unpaced("warmup", 10, false);
    stop_weston(true);
    int n = run_unpaced("stopped-unpaced", 20, true);
    say("returned from every call with the compositor stopped; presented=%d", n);
    cont_weston();
    run_unpaced("resumed", 5, false);
}

/* What a configure or destroy does with a stopped compositor. */
static void scenario_stopped_destroy(VkPresentModeKHR mode) {
    create_swapchain(mode);
    run_paced(3, false);
    stop_weston(true);
    request_frame();
    say_frame("stopped-destroy", 0, frame());
    drop_frame();
    destroy_swapchain();
    say("vkDestroySwapchainKHR returned with the compositor stopped");
    create_swapchain(mode);
    say("vkCreateSwapchainKHR returned with the compositor stopped");
    cont_weston();
}

/* A window hidden by the compositor, not a stopped compositor. */
static void scenario_minimize(VkPresentModeKHR mode) {
    create_swapchain(mode);
    run_paced(10, false);
    step("xdg_toplevel_set_minimized");
    xdg_toplevel_set_minimized(toplevel);
    if (wl_display_roundtrip(wl) < 0) {
        fail("roundtrip");
    }
    for (int i = 0; i < 10; i++) {
        usleep(50000);
        pump_default();
    }
    say("asked the compositor to minimize the window");
    int presented = 0, skipped = 0;
    for (int i = 0; i < 5; i++) {
        pump_default();
        if (frame_cb != NULL && !wait_frame(1000)) {
            skipped++;
            say("minimized paced iteration %d: callback did not fire in 1000 ms -> SKIPPED", i);
            continue;
        }
        request_frame();
        Frame f = frame();
        say_frame("minimized-paced", i, f);
        presented++;
    }
    say("minimized paced summary: presented=%d skipped=%d", presented, skipped);
    drop_frame();
    run_unpaced("minimized-unpaced", 10, true);
}

int main(int argc, char **argv) {
    struct sigaction sa;
    VkPresentModeKHR mode = VK_PRESENT_MODE_MAILBOX_KHR;

    setvbuf(stdout, NULL, _IOLBF, 0);
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_alarm;
    sigaction(SIGALRM, &sa, NULL);
    if (getenv("SPIKE_TAG") != NULL) {
        tag = getenv("SPIKE_TAG");
    }
    if (argc < 3) {
        fprintf(stderr, "usage: %s <wayland|x11> <scenario> [fifo|mailbox]\n", argv[0]);
        return 2;
    }
    wayland = strcmp(argv[1], "wayland") == 0;
    const char *scenario = argv[2];
    if (argc > 3 && strcmp(argv[3], "fifo") == 0) {
        mode = VK_PRESENT_MODE_FIFO_KHR;
    }

    if (strcmp(scenario, "leak") == 0) {
        /* Proves LeakSanitizer is armed, so a clean run means something. */
        void *volatile lost = malloc(1234);
        lost = NULL;
        (void)lost;
        say("leaked 1234 bytes on purpose");
        return 0;
    }

    bool private_weston = strncmp(scenario, "stopped", 7) == 0;
    if (private_weston) {
        start_private_weston();
    }
    list_globals = wayland && strcmp(scenario, "info") == 0;
    if (wayland) {
        open_wayland();
    } else {
        open_x11();
    }
    open_vulkan();

    if (strcmp(scenario, "info") == 0) {
        print_surface_info();
    } else if (strcmp(scenario, "present") == 0) {
        create_swapchain(mode);
        if (run_unpaced("unpaced", 60, true) != 60) {
            fail("not all 60 frames were presented");
        }
        if (wayland) {
            run_paced(60, true);
        } else {
            check_x11_pixel();
        }
    } else if (strcmp(scenario, "nocommit") == 0) {
        scenario_nocommit();
    } else if (strcmp(scenario, "trace") == 0) {
        create_swapchain(mode);
        run_paced(2, true);
    } else if (strcmp(scenario, "stopped-paced") == 0) {
        scenario_stopped_paced(mode);
    } else if (strcmp(scenario, "stopped-unpaced") == 0) {
        scenario_stopped_unpaced(mode);
    } else if (strcmp(scenario, "stopped-destroy") == 0) {
        scenario_stopped_destroy(mode);
    } else if (strcmp(scenario, "minimize") == 0) {
        scenario_minimize(mode);
    } else {
        fail("unknown scenario");
    }

    close_vulkan();
    if (wayland) {
        close_wayland();
    } else {
        XDestroyWindow(x11, x11_window);
        XCloseDisplay(x11);
    }
    end_private_weston();
    alarm(0);
    say("validation_errors=%d", validation_errors);
    say("DONE");
    return 0;
}
