/* contract/gpu_surface on Linux, X11 or Wayland (GPU-088): the names of the two
 * types, and the Wayland pacing. NAYLA_LINUX_WINDOW_SYSTEM forces one. The
 * portable cases and main are in vulkan_surface.c. */

#include <time.h>

#include <wayland-client.h>

#include "tests/gpu/gpu_test.h"
#include "tests/gpu/vulkan_surface.h"

/* 64 bits: PACING_LIMIT_NS does not fit in 32. */
#define MS_NS UINT64_C(1000000)
/* The bound asked of a wait that nothing ends, and what it may take at most. */
#define PACING_BOUND_NS (200u * MS_NS)
#define PACING_LIMIT_NS (5000u * MS_NS)

static uint64_t now_ns(void) {
    struct timespec now = {0};
    (void)timespec_get(&now, TIME_UTC);
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

static void synced(void *data, struct wl_callback *callback, uint32_t serial) {
    (void)serial;
    *(bool *)data = true;
    wl_callback_destroy(callback);
}

static const struct wl_callback_listener synced_listener = {.done = synced};

/* A wait that nothing ends says "not due", within the bound. */
static int not_due(GpuVkWaylandPacing *pacing) {
    const uint64_t start = now_ns();
    CHECK(!gpu_vk_wayland_pacing_wait(pacing, PACING_BOUND_NS), "a frame is due without a commit");
    const uint64_t took = now_ns() - start;
    CHECK(took < PACING_LIMIT_NS, "the wait took %llu ms", (unsigned long long)(took / MS_NS));
    CHECK(pacing->callback != NULL, "the outstanding callback is gone");
    return 0;
}

/* GPU-088. The commit that the driver makes when it presents is made here by
 * the test; the backend never commits. */
static int pacing_waits(Platform *platform, GpuSurface *surface) {
    GpuVkWaylandPacing *pacing = &surface->pacing;
    CHECK(gpu_vk_wayland_pacing_wait(pacing, 0), "not due with nothing requested");
    CHECK(gpu_vk_wayland_pacing_request(pacing), "request");
    CHECK(!gpu_vk_wayland_pacing_wait(pacing, 0), "due at once");
    CHECK(not_due(pacing) == 0, "not_due");

    /* The platform's events arrive on the display's default queue. This one is
     * the test's own, which it can cause at will: the wait reads the connection
     * but must not dispatch it, and platform_pump_events must. */
    bool arrived = false;
    struct wl_callback *sync = wl_display_sync(pacing->display);
    CHECK(sync != NULL, "wl_display_sync");
    CHECK(wl_callback_add_listener(sync, &synced_listener, &arrived) == 0, "listener");
    CHECK(not_due(pacing) == 0, "not_due");
    CHECK(!arrived, "the wait dispatched the platform's queue");
    platform_pump_events(platform);
    CHECK(arrived, "the event did not arrive through platform_pump_events");

    wl_surface_commit(pacing->wrapper);
    CHECK(gpu_vk_wayland_pacing_wait(pacing, PACING_LIMIT_NS), "not due after a commit");
    CHECK(pacing->callback == NULL, "the callback is still outstanding");

    CHECK(gpu_vk_wayland_pacing_request(pacing), "request");
    CHECK(gpu_vk_wayland_pacing_request(pacing), "a second request");
    gpu_vk_wayland_pacing_drop(pacing);
    CHECK(gpu_vk_wayland_pacing_wait(pacing, 0), "not due after a drop");
    /* Left outstanding: destroying the surface drops it. */
    CHECK(gpu_vk_wayland_pacing_request(pacing), "request");
    printf("wayland pacing: checked\n");
    return 0;
}

const char *surface_test_type_name(const GpuSurface *surface) {
    const bool wayland = surface->type == GPU_VK_SURFACE_WAYLAND;
    const char *name = wayland ? "WAYLAND" : "X11";
    const char *forced = getenv("NAYLA_LINUX_WINDOW_SYSTEM");
    if (forced && forced[0] != '\0' && strcmp(forced, wayland ? "wayland" : "x11") != 0) {
        fprintf(stderr, "✗ FAIL: %s was forced, the surface is %s\n", forced, name);
        return NULL;
    }
    return name;
}

int surface_test_system(Platform *platform, GpuSurface *surface) {
    if (surface->type == GPU_VK_SURFACE_WAYLAND) {
        CHECK(pacing_waits(platform, surface) == 0, "pacing_waits");
    } else {
        printf("wayland pacing: not an X11 matter\n");
    }
    return 0;
}
