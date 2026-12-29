/* Win32 platform backend: lifecycle, windows, events and the WIN32 native
 * handle (PLATFORM-030..056, -070..074, -080..083).
 *
 * No file-scope mutable state (PLATFORM-090): a window procedure finds its
 * window through GWLP_USERDATA, and the Platform owns the window list. The OS
 * calls the window procedure on the platform thread only (PLATFORM-082). */

#ifndef UNICODE
#define UNICODE /* IDC_ARROW and friends expand to their wide forms */
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <limits.h>
#include <string.h>

#include "src/platform/api.h"
#include "src/platform/native.h"
#include "src/platform/common/platform_common.h"

struct Platform {
    const EngineAllocator *allocator;   /* resolved once at init (PLATFORM-031) */
    const EngineLogger    *logger;      /* stored unchanged (PLATFORM-032) */
    HINSTANCE              instance;
    PlatformEventQueue     queue;       /* fixed array, allocated at init (PLATFORM-052) */
    PlatformWindow        *windows;     /* live windows, doubly linked */
};

struct PlatformWindow {
    const EngineAllocator *allocator;   /* resolved once at create (PLATFORM-031) */
    Platform              *platform;    /* non-owning */
    HWND                   hwnd;        /* owned */
    PlatformWindow        *prev;
    PlatformWindow        *next;
    uint32_t               reported_width;   /* last pixel size seen (PLATFORM-042) */
    uint32_t               reported_height;
    bool                   creating;    /* absorbs creation messages (PLATFORM-041) */
    bool                   should_close; /* sticky (PLATFORM-043) */
};

static const wchar_t window_class_name[] = L"NaylaPlatformWindow";

/* PLATFORM-034: the OS error code and its text, logged at the failure point.
 * The caller reads GetLastError before any cleanup can overwrite it. */
static void log_os_error(const EngineLogger *logger, const char *call, DWORD error) {
    wchar_t wide[256] = L"";
    char text[768] = "";
    DWORD flags = FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK;
    if (FormatMessageW(flags, NULL, error, 0, wide, (DWORD)(sizeof wide / sizeof wide[0]), NULL) == 0 ||
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, (int)sizeof text, NULL, NULL) == 0) {
        text[0] = '\0';
    }
    (void)logger; /* ENGINE_LOG_ERROR compiles away when ENGINE_LOG_COMPILE_MIN_LEVEL > 4 */
    (void)call;
    ENGINE_LOG_ERROR(logger, "Platform", "%s failed with error %lu: %s", call, error, text);
}

/* ---- Window state (PLATFORM-042, PLATFORM-043) --------------------------- */

/* Physical pixels, because the process is per-monitor DPI aware. A minimized or
 * otherwise zero-area window reports 0 x 0 on both axes (PLATFORM-042). */
static void window_pixel_size(const PlatformWindow *window, uint32_t *out_width, uint32_t *out_height) {
    RECT client = {0};
    *out_width = 0;
    *out_height = 0;
    if (!IsIconic(window->hwnd) && GetClientRect(window->hwnd, &client) &&
        client.right > 0 && client.bottom > 0) {
        *out_width = (uint32_t)client.right;
        *out_height = (uint32_t)client.bottom;
    }
}

/* PLATFORM-042, PLATFORM-052: any change in the reported pixel size queues one
 * coalesced FRAMEBUFFER_RESIZED. While the window is creating, the size is
 * recorded but not queued (PLATFORM-041). */
static void window_sync_size(PlatformWindow *window) {
    uint32_t width = 0;
    uint32_t height = 0;
    window_pixel_size(window, &width, &height);
    if (width == window->reported_width && height == window->reported_height) {
        return;
    }
    window->reported_width = width;
    window->reported_height = height;
    if (!window->creating) {
        platform_queue_push(&window->platform->queue, window->platform->logger, window,
                            PLATFORM_EVENT_WINDOW_FRAMEBUFFER_RESIZED, width, height);
    }
}

/* PLATFORM-043: the sticky flag is set once; CLOSE_REQUESTED is queued the first
 * time only, and never for a window still being created (PLATFORM-041). */
static void window_request_close(PlatformWindow *window) {
    if (window->should_close) {
        return;
    }
    window->should_close = true;
    if (!window->creating) {
        platform_queue_push(&window->platform->queue, window->platform->logger, window,
                            PLATFORM_EVENT_WINDOW_CLOSE_REQUESTED, 0, 0);
    }
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        PlatformWindow *created = ((const CREATESTRUCTW *)lparam)->lpCreateParams;
        created->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)created);
    }
    /* NULL before WM_NCCREATE, and once destroy has detached the window. */
    PlatformWindow *window = (PlatformWindow *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (window) {
        switch (message) {
        case WM_SIZE:
            window_sync_size(window);
            break;
        case WM_DPICHANGED: {
            /* The suggested rectangle keeps the logical size on the new monitor;
             * the WM_SIZE it causes reports the new pixel size. */
            const RECT *suggested = (const RECT *)lparam;
            SetWindowPos(hwnd, NULL, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_CLOSE: /* close button and Alt+F4: request only, never destroy (PLATFORM-043) */
            window_request_close(window);
            return 0;
        case WM_QUERYENDSESSION: /* logoff or shutdown: deferred until the application closes */
            /* FALSE ends the queries, so every window is marked now (PLATFORM-043).
             * https://learn.microsoft.com/en-us/windows/win32/shutdown/wm-queryendsession */
            for (PlatformWindow *each = window->platform->windows; each; each = each->next) {
                window_request_close(each);
            }
            return FALSE;
        default:
            break;
        }
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

/* ---- Lifecycle (PLATFORM-033..036) ------------------------------------- */

/* PLATFORM-033: a process on an invisible window station (a service) can create
 * windows nobody sees. Allocates nothing. */
static bool window_station_is_visible(void) {
    USEROBJECTFLAGS flags = {0};
    HWINSTA station = GetProcessWindowStation();
    return station && GetUserObjectInformationW(station, UOI_FLAGS, &flags, sizeof flags, NULL) &&
           (flags.dwFlags & WSF_VISIBLE) != 0;
}

EngineResult platform_init(Platform **out_platform,
                           const EngineAllocator *allocator,
                           const EngineLogger *logger) {
    if (!out_platform) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    *out_platform = NULL;

    const EngineAllocator *resolved = platform_resolve_allocator(allocator);
    if (!resolved) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (!window_station_is_visible()) {
        ENGINE_LOG_ERROR(logger, "Platform", "platform_init: the process has no visible window station");
        return ENGINE_RESULT_NOT_SUPPORTED;
    }

    Platform *platform = engine_alloc(resolved, sizeof *platform, _Alignof(Platform));
    if (!platform) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    if (platform_queue_init(&platform->queue, resolved) != ENGINE_RESULT_SUCCESS) {
        engine_free(resolved, platform);
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    platform->allocator = resolved;
    platform->logger = logger;
    platform->instance = GetModuleHandleW(NULL);
    platform->windows = NULL;

    /* Per-monitor DPI awareness makes client sizes physical pixels. The call
     * fails when awareness is already set, by a manifest or an earlier init
     * (PLATFORM-036), so what counts is the awareness in effect. */
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (GetAwarenessFromDpiAwarenessContext(GetThreadDpiAwarenessContext()) != DPI_AWARENESS_PER_MONITOR_AWARE) {
        ENGINE_LOG_WARN(logger, "Platform",
                        "platform_init: not per-monitor DPI aware; framebuffer sizes may be scaled by the OS");
    }

    WNDCLASSEXW window_class = {0};
    window_class.cbSize = sizeof window_class;
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = platform->instance;
    window_class.hCursor = LoadCursorW(NULL, IDC_ARROW);
    window_class.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    window_class.lpszClassName = window_class_name;
    if (!RegisterClassExW(&window_class)) {
        DWORD error = GetLastError();
        if (error != ERROR_CLASS_ALREADY_EXISTS) { /* PLATFORM-036 */
            log_os_error(logger, "RegisterClassExW", error);
            platform_queue_destroy(&platform->queue, resolved);
            engine_free(resolved, platform);
            return ENGINE_RESULT_NOT_SUPPORTED;
        }
    }

    *out_platform = platform;
    return ENGINE_RESULT_SUCCESS;
}

void platform_shutdown(Platform *platform) {
    if (!platform) {
        return;
    }
    if (platform->windows) {
        /* PLATFORM-035: release nothing; the caller still holds the windows. */
        ENGINE_LOG_ERROR(platform->logger, "Platform", "platform_shutdown: windows are still live; leaking them (PLATFORM-035)");
        return;
    }

    const EngineAllocator *allocator = platform->allocator;
    if (!UnregisterClassW(window_class_name, platform->instance)) {
        log_os_error(platform->logger, "UnregisterClassW", GetLastError());
    }
    platform_queue_destroy(&platform->queue, allocator);
    engine_free(allocator, platform);
}

/* ---- Windows (PLATFORM-040..044) --------------------------------------- */

/* PLATFORM-041: a UTF-16 copy of `title` from `allocator`, invalid UTF-8
 * replaced with U+FFFD. Free *out_title with engine_free. */
static EngineResult title_to_utf16(const EngineAllocator *allocator, const EngineLogger *logger,
                                   const char *title, wchar_t **out_title) {
    char *utf8 = platform_title_sanitize(allocator, title);
    if (!utf8) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    EngineResult result = ENGINE_RESULT_NOT_SUPPORTED;
    wchar_t *wide = NULL;
    /* The conversion counts in int, terminator included. */
    int length = 0;
    if (strlen(utf8) >= INT_MAX) {
        ENGINE_LOG_ERROR(logger, "Platform", "platform_window_create: the title is too long");
    } else {
        length = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
        if (length == 0) {
            log_os_error(logger, "MultiByteToWideChar", GetLastError());
        }
    }
    if (length > 0) {
        wide = engine_alloc(allocator, (size_t)length * sizeof *wide, _Alignof(wchar_t));
        if (!wide) {
            result = ENGINE_RESULT_OUT_OF_MEMORY;
        } else if (MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide, length) != length) {
            log_os_error(logger, "MultiByteToWideChar", GetLastError());
            engine_free(allocator, wide);
            wide = NULL;
        } else {
            result = ENGINE_RESULT_SUCCESS;
        }
    }
    engine_free(allocator, utf8);
    *out_title = wide;
    return result;
}

/* Gives the window a client area of width x height logical units at its
 * monitor's DPI. Sizes that do not fit the OS's int are refused, never
 * truncated (PLATFORM-042). */
static bool window_set_client_size(const PlatformWindow *window, DWORD style, uint32_t width, uint32_t height) {
    const EngineLogger *logger = window->platform->logger;
    UINT dpi = GetDpiForWindow(window->hwnd);
    RECT frame = {0};
    if (dpi == 0 || !AdjustWindowRectExForDpi(&frame, style, FALSE, 0, dpi)) {
        log_os_error(logger, "AdjustWindowRectExForDpi", GetLastError());
        return false;
    }
    uint64_t outer_width = ((uint64_t)width * dpi + USER_DEFAULT_SCREEN_DPI / 2) / USER_DEFAULT_SCREEN_DPI +
                           (uint64_t)(frame.right - frame.left);
    uint64_t outer_height = ((uint64_t)height * dpi + USER_DEFAULT_SCREEN_DPI / 2) / USER_DEFAULT_SCREEN_DPI +
                            (uint64_t)(frame.bottom - frame.top);
    if (outer_width > INT_MAX || outer_height > INT_MAX) {
        ENGINE_LOG_ERROR(logger, "Platform", "platform_window_create: the scaled window size is too large");
        return false;
    }
    if (!SetWindowPos(window->hwnd, NULL, 0, 0, (int)outer_width, (int)outer_height,
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE)) {
        log_os_error(logger, "SetWindowPos", GetLastError());
        return false;
    }
    return true;
}

/* PLATFORM-044: the back pointer first, so no message reaches a dying window. */
static void window_destroy_os(const PlatformWindow *window) {
    SetWindowLongPtrW(window->hwnd, GWLP_USERDATA, 0);
    if (!DestroyWindow(window->hwnd)) {
        log_os_error(window->platform->logger, "DestroyWindow", GetLastError());
    }
}

static void window_unlink(PlatformWindow *window) {
    if (window->prev) {
        window->prev->next = window->next;
    } else {
        window->platform->windows = window->next;
    }
    if (window->next) {
        window->next->prev = window->prev;
    }
}

EngineResult platform_window_create(PlatformWindow **out_window,
                                    Platform *platform,
                                    const EngineAllocator *allocator,
                                    const PlatformWindowDesc *desc) {
    const EngineAllocator *resolved = NULL;
    EngineResult checked = platform_window_create_check(out_window, platform, allocator, desc, &resolved);
    if (checked != ENGINE_RESULT_SUCCESS) {
        return checked;
    }
    /* Refused before anything is allocated (PLATFORM-041, -042). */
    if (desc->width > INT_MAX || desc->height > INT_MAX) {
        ENGINE_LOG_ERROR(platform->logger, "Platform", "platform_window_create: the requested size is too large");
        return ENGINE_RESULT_NOT_SUPPORTED;
    }

    PlatformWindow *window = engine_alloc(resolved, sizeof *window, _Alignof(PlatformWindow));
    if (!window) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    window->allocator = resolved;
    window->platform = platform;
    window->hwnd = NULL;
    window->prev = NULL;
    window->next = NULL;
    window->reported_width = 0;
    window->reported_height = 0;
    window->creating = true;
    window->should_close = false;

    wchar_t *title = NULL;
    EngineResult converted = title_to_utf16(resolved, platform->logger, desc->title, &title);
    if (converted != ENGINE_RESULT_SUCCESS) {
        engine_free(resolved, window);
        return converted;
    }

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    if (desc->flags & PLATFORM_WINDOW_RESIZABLE) {
        style = WS_OVERLAPPEDWINDOW;
    }
    /* Linked before the OS calls, so a session query delivered during them finds
     * this window too (PLATFORM-043). `creating` keeps its events out. */
    window->next = platform->windows;
    if (platform->windows) {
        platform->windows->prev = window;
    }
    platform->windows = window;

    /* Created hidden at the default size: the DPI is known only once the window
     * is on a monitor. window_proc stores the handle in window->hwnd. */
    HWND hwnd = CreateWindowExW(0, window_class_name, title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                                CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, platform->instance, window);
    DWORD error = GetLastError();
    engine_free(resolved, title);
    if (!hwnd) {
        log_os_error(platform->logger, "CreateWindowExW", error);
        window_unlink(window);
        engine_free(resolved, window);
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    if (!window_set_client_size(window, style, desc->width, desc->height)) {
        window_destroy_os(window);
        window_unlink(window);
        engine_free(resolved, window);
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    /* A process's first ShowWindow ignores its argument when the launcher gave a
     * STARTUPINFO, which may say SW_HIDE or SW_SHOWMINIMIZED; later calls obey,
     * and SW_SHOWNORMAL also restores, which SW_SHOW does not (PLATFORM-041).
     * https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-showwindow */
    ShowWindow(hwnd, SW_SHOW);
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        ShowWindow(hwnd, SW_SHOWNORMAL);
    }
    window_sync_size(window);
    window->creating = false;

    *out_window = window;
    return ENGINE_RESULT_SUCCESS;
}

void platform_window_destroy(PlatformWindow *window) {
    if (!window) {
        return;
    }
    Platform *platform = window->platform;
    const EngineAllocator *allocator = window->allocator;

    window_destroy_os(window);
    window_unlink(window);
    platform_queue_purge_window(&platform->queue, window);
    engine_free(allocator, window);
}

bool platform_window_should_close(const PlatformWindow *window) {
    return window ? window->should_close : false;
}

EngineResult platform_window_get_framebuffer_size(const PlatformWindow *window,
                                                  uint32_t *out_width,
                                                  uint32_t *out_height) {
    if (!window || !out_width || !out_height) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    window_pixel_size(window, out_width, out_height);
    return ENGINE_RESULT_SUCCESS;
}

/* ---- Native handle (PLATFORM-070..073) --------------------------------- */

EngineResult platform_window_get_native(const PlatformWindow *window,
                                        PlatformNativeWindow *out_native) {
    if (!window || !out_native) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    /* WIN32 row (PLATFORM-071), borrowed pointers (PLATFORM-072). */
    out_native->type = PLATFORM_NATIVE_WINDOW_WIN32;
    out_native->display = (PlatformNativeObject *)window->platform->instance;
    out_native->window = (PlatformNativeObject *)window->hwnd;
    out_native->window_id = 0;
    return ENGINE_RESULT_SUCCESS;
}

/* ---- Events (PLATFORM-050..056) ---------------------------------------- */

void platform_pump_events(Platform *platform) {
    if (!platform) {
        return;
    }
    MSG message;
    while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            /* An application-level quit closes every live window (PLATFORM-043). */
            for (PlatformWindow *window = platform->windows; window; window = window->next) {
                window_request_close(window);
            }
        } else {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
}

#define NS_PER_MS 1000000u

/* PLATFORM-056: rounded up to whole milliseconds; only UINT64_MAX is unlimited,
 * and a larger finite timeout is clamped below INFINITE. */
static DWORD wait_milliseconds(uint64_t timeout_ns) {
    if (timeout_ns == UINT64_MAX) {
        return INFINITE;
    }
    uint64_t ms = timeout_ns / NS_PER_MS + (timeout_ns % NS_PER_MS != 0);
    return ms < INFINITE ? (DWORD)ms : INFINITE - 1;
}

void platform_wait_events(Platform *platform, uint64_t timeout_ns) {
    if (!platform) {
        return;
    }
    if (timeout_ns != 0) {
        /* MWMO_INPUTAVAILABLE: input already queued but seen also ends the wait.
         * A failed wait is an early return, which PLATFORM-055 allows. */
        (void)MsgWaitForMultipleObjectsEx(0, NULL, wait_milliseconds(timeout_ns), QS_ALLINPUT,
                                          MWMO_INPUTAVAILABLE);
    }
    platform_pump_events(platform);
}

bool platform_next_event(Platform *platform, PlatformEvent *out_event) {
    return platform && platform_queue_pop(&platform->queue, out_event);
}
