/* VK_KHR_wayland_surface (GPU-070) and frame pacing (GPU-088). The one Vulkan
 * backend file with Wayland headers (ADR-010). Of the window's wl_surface it only
 * requests frame callbacks: no commit, attach or state (PLATFORM-072). */

#define _POSIX_C_SOURCE 200809L /* clock_gettime, poll */

#include "src/gpu/vulkan/surface.h"
#include "src/platform/native.h"

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <time.h>

#include <wayland-client.h>

#include <vulkan/vulkan_wayland.h>

#define MS_NS 1000000u

static VkResult create(VkInstance instance, void *display, void *window, uint64_t window_id, VkSurfaceKHR *out) {
    (void)window_id;
    const VkWaylandSurfaceCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
        .display = display,
        .surface = window,
    };
    return vkCreateWaylandSurfaceKHR(instance, &info, NULL, out);
}

static void frame_done(void *data, struct wl_callback *callback, uint32_t time_ms) {
    (void)time_ms;
    GpuVkWaylandPacing *pacing = data;
    wl_callback_destroy(callback);
    pacing->callback = NULL;
}

static const struct wl_callback_listener frame_listener = {.done = frame_done};

bool gpu_vk_wayland_pacing_init(GpuVkWaylandPacing *pacing, void *display, void *surface) {
    struct wl_event_queue *queue = wl_display_create_queue(display);
    if (!queue) {
        return false;
    }
    struct wl_surface *wrapper = wl_proxy_create_wrapper(surface);
    if (!wrapper) {
        wl_event_queue_destroy(queue);
        return false;
    }
    wl_proxy_set_queue((struct wl_proxy *)wrapper, queue);
    pacing->display = display;
    pacing->queue = queue;
    pacing->wrapper = wrapper;
    pacing->callback = NULL;
    pacing->broken = false;
    return true;
}

void gpu_vk_wayland_pacing_drop(GpuVkWaylandPacing *pacing) {
    if (pacing->callback) {
        wl_callback_destroy(pacing->callback);
        pacing->callback = NULL;
    }
}

void gpu_vk_wayland_pacing_destroy(GpuVkWaylandPacing *pacing) {
    gpu_vk_wayland_pacing_drop(pacing);
    if (pacing->wrapper) {
        wl_proxy_wrapper_destroy(pacing->wrapper);
        wl_event_queue_destroy(pacing->queue);
    }
    *pacing = (GpuVkWaylandPacing){0};
}

bool gpu_vk_wayland_pacing_request(GpuVkWaylandPacing *pacing) {
    gpu_vk_wayland_pacing_drop(pacing);
    struct wl_callback *callback = wl_surface_frame(pacing->wrapper);
    if (!callback) {
        return false;
    }
    (void)wl_callback_add_listener(callback, &frame_listener, pacing);
    pacing->callback = callback;
    return true;
}

static uint64_t now_ns(void) {
    struct timespec now = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &now); /* cannot fail for this clock */
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

/* Rounded up, so a short bound still blocks instead of spinning. */
static int poll_timeout_ms(uint64_t remaining_ns) {
    const uint64_t ms = remaining_ns / MS_NS + (remaining_ns % MS_NS != 0);
    return ms > INT_MAX ? INT_MAX : (int)ms;
}

/* The prepare_read protocol of wl_display, on the private queue:
 * https://wayland.freedesktop.org/docs/html/apb.html
 * Events read for other queues stay there for their owners to dispatch. */
bool gpu_vk_wayland_pacing_wait(GpuVkWaylandPacing *pacing, uint64_t timeout_ns) {
    struct wl_display *display = pacing->display;
    struct wl_event_queue *queue = pacing->queue;
    const uint64_t start = now_ns();
    while (pacing->callback) {
        while (wl_display_prepare_read_queue(display, queue) != 0) {
            if (wl_display_dispatch_queue_pending(display, queue) < 0) {
                pacing->broken = true;
                return false;
            }
        }
        if (!pacing->callback || wl_display_get_error(display) != 0) {
            wl_display_cancel_read(display);
            break;
        }
        short events = POLLIN;
        if (wl_display_flush(display) < 0) {
            if (errno != EAGAIN && errno != EINTR) {
                /* EPIPE does not set the display error, so it is kept here. */
                pacing->broken = true;
                wl_display_cancel_read(display);
                return false;
            }
            events |= POLLOUT; /* the rest is sent on a later turn */
        }
        const uint64_t elapsed = now_ns() - start;
        const bool last = elapsed >= timeout_ns;
        struct pollfd entry = {.fd = wl_display_get_fd(display), .events = events, .revents = 0};
        const int ready = poll(&entry, 1, last ? 0 : poll_timeout_ms(timeout_ns - elapsed));
        const int error = errno;
        if (ready > 0 && (entry.revents & POLLIN)) {
            if (wl_display_read_events(display) < 0) {
                pacing->broken = true;
                return false;
            }
        } else {
            wl_display_cancel_read(display);
            if ((ready < 0 && error != EINTR && error != EAGAIN) ||
                (ready > 0 && (entry.revents & (POLLERR | POLLHUP | POLLNVAL)))) {
                pacing->broken = true;
                return false;
            }
        }
        if (last) {
            (void)wl_display_dispatch_queue_pending(display, queue);
            break;
        }
    }
    return !pacing->callback;
}

bool gpu_vk_wayland_pacing_broken(const GpuVkWaylandPacing *pacing) {
    if (pacing->broken || wl_display_get_error(pacing->display) != 0) {
        return true;
    }
    /* A peer that has gone is seen here even if nothing has read or written
     * since. */
    struct pollfd entry = {.fd = wl_display_get_fd(pacing->display), .events = 0, .revents = 0};
    return poll(&entry, 1, 0) > 0 && (entry.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0;
}

static bool attach(GpuSurface *surface, void *display, void *window) {
    return gpu_vk_wayland_pacing_init(&surface->pacing, display, window);
}

static void detach(GpuSurface *surface) {
    gpu_vk_wayland_pacing_destroy(&surface->pacing);
}

const GpuVkSurfaceSystem gpu_vk_surface_wayland = {
    .type = GPU_VK_SURFACE_WAYLAND,
    .window_type = PLATFORM_NATIVE_WINDOW_WAYLAND,
    .extension = VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
    .name = "WAYLAND",
    .create = create,
    .attach = attach,
    .detach = detach,
};
