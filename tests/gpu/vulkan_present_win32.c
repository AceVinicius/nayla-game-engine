/* contract/gpu_present on Windows: how GPU-086's cases drive the window. It is
 * the platform's, found by its title among this thread's windows and driven
 * through user32: no native record and no new Platform API. The cases and main
 * are in vulkan_present.c. */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "tests/gpu/vulkan_present.h"

static const char *type_name(const GpuSurface *surface) {
    return surface->type == GPU_VK_SURFACE_WIN32 ? "WIN32" : NULL;
}

static BOOL CALLBACK match_title(HWND hwnd, LPARAM found) {
    char title[32] = "";
    (void)GetWindowTextA(hwnd, title, (int)sizeof title);
    if (strcmp(title, "gpu_present") != 0) {
        return TRUE;
    }
    *(HWND *)found = hwnd;
    return FALSE;
}

/* A failed call shows as a size or state that the case then does not see. */
static void resize(void *window, uint32_t width, uint32_t height) {
    RECT outer, client;
    if (GetWindowRect(window, &outer) && GetClientRect(window, &client)) {
        (void)SetWindowPos(window, NULL, 0, 0, (int)width + (outer.right - outer.left - client.right),
                           (int)height + (outer.bottom - outer.top - client.bottom),
                           SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static void minimize(void *window) {
    (void)ShowWindow(window, SW_MINIMIZE);
}

static void restore(void *window) {
    (void)ShowWindow(window, SW_RESTORE);
}

static void hide(void *window) {
    (void)ShowWindow(window, SW_HIDE);
}

static void show(void *window) {
    (void)ShowWindow(window, SW_SHOW);
}

static bool minimized(void *window) {
    return IsIconic(window) != 0;
}

static bool visible(void *window) {
    return IsWindowVisible(window) != 0;
}

static int window_cases(Rig *rig) {
    static const TestWindow driver = {resize, minimize, restore, hide, show, minimized, visible};
    HWND window = NULL;
    (void)EnumThreadWindows(GetCurrentThreadId(), match_title, (LPARAM)&window);
    CHECK(window != NULL, "the test's window was not found");
    return window_bounds(rig, &driver, window);
}

const PresentSystem present_system = {
    .type_name = type_name,
    .window_cases = window_cases,
};
