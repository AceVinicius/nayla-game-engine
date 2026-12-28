/* Can this session create a real Win32 window? (#98; gates the `windows` CI job
 * until #34.) Standalone, Windows SDK only. Exits 1 at the first failing step,
 * naming it and GetLastError().
 * build: cl /W4 /WX win32-window-probe.c user32.lib */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>

#define CLASS_NAME L"nayla-window-probe"
#define STYLE WS_OVERLAPPEDWINDOW
#define CYCLES 2
#define CLOSE_TIMEOUT_MS 5000u

#define STEP(ok, name) \
    do { \
        if (!(ok)) { \
            printf("FAIL: %s: GetLastError=%lu\n", (name), GetLastError()); \
            return 1; \
        } \
        printf("ok: %s\n", (name)); \
        SetLastError(0); \
    } while (0)

/* What the window received; reached through GWLP_USERDATA. */
typedef struct {
    int width;
    int height;
    int closed;
} Received;

static LRESULT CALLBACK probe_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        const CREATESTRUCTW *create = (const CREATESTRUCTW *)lparam;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams);
    }
    Received *received = (Received *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (received != NULL && message == WM_SIZE) {
        received->width = LOWORD(lparam);
        received->height = HIWORD(lparam);
    }
    if (received != NULL && message == WM_CLOSE) {
        received->closed = 1;
        return 0; /* destroyed explicitly, as its own step */
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

/* The outer size that gives a `width` x `height` client area at `dpi`. */
static BOOL outer_size(int width, int height, UINT dpi, SIZE *out) {
    RECT rect = {0, 0, width, height};
    if (!AdjustWindowRectExForDpi(&rect, STYLE, FALSE, 0, dpi)) {
        return FALSE;
    }
    out->cx = rect.right - rect.left;
    out->cy = rect.bottom - rect.top;
    return TRUE;
}

static BOOL client_is(HWND window, int width, int height) {
    RECT rect;
    if (!GetClientRect(window, &rect)) {
        return FALSE;
    }
    printf("client size %ldx%ld, expected %dx%d\n", rect.right, rect.bottom, width, height);
    return rect.right == width && rect.bottom == height;
}

static int run_cycle(HINSTANCE instance, UINT dpi) {
    WNDCLASSEXW window_class = {0};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = probe_proc;
    window_class.hInstance = instance;
    window_class.lpszClassName = CLASS_NAME;
    STEP(RegisterClassExW(&window_class) != 0, "RegisterClassExW");

    Received received = {0};
    SIZE size;
    STEP(outer_size(320, 240, dpi, &size), "AdjustWindowRectExForDpi");
    HWND window = CreateWindowExW(0, L"nayla-unregistered", L"probe", STYLE, CW_USEDEFAULT, CW_USEDEFAULT,
                                  size.cx, size.cy, NULL, NULL, instance, &received);
    STEP(window != NULL, "CreateWindowExW");

    /* SW_SHOW: a launcher's STARTUPINFO can override the first SW_SHOWNORMAL. */
    ShowWindow(window, SW_SHOW);
    STEP(IsWindowVisible(window), "IsWindowVisible");
    STEP(client_is(window, 320, 240), "client size 320x240");

    STEP(outer_size(400, 300, dpi, &size), "AdjustWindowRectExForDpi (resize)");
    received.width = 0;
    received.height = 0;
    STEP(SetWindowPos(window, NULL, 0, 0, size.cx, size.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE),
         "SetWindowPos");
    STEP(received.width == 400 && received.height == 300, "WM_SIZE with 400x300");

    STEP(PostMessageW(window, WM_CLOSE, 0, 0), "PostMessageW(WM_CLOSE)");
    ULONGLONG deadline = GetTickCount64() + CLOSE_TIMEOUT_MS;
    while (!received.closed && GetTickCount64() < deadline) {
        MSG message;
        if (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&message);
        } else {
            Sleep(1);
        }
    }
    STEP(received.closed, "receive WM_CLOSE");

    STEP(DestroyWindow(window), "DestroyWindow");
    STEP(UnregisterClassW(CLASS_NAME, instance), "UnregisterClassW");
    return 0;
}

int main(void) {
    /* Unbuffered, so the output survives a crash. */
    setvbuf(stdout, NULL, _IONBF, 0);

    DWORD session = 0;
    STEP(ProcessIdToSessionId(GetCurrentProcessId(), &session), "ProcessIdToSessionId");
    printf("session id: %lu\n", session);

    wchar_t station_name[256] = L"";
    HWINSTA station = GetProcessWindowStation();
    STEP(station != NULL, "GetProcessWindowStation");
    STEP(GetUserObjectInformationW(station, UOI_NAME, station_name, sizeof(station_name), NULL),
         "GetUserObjectInformationW");
    printf("window station: %ls\n", station_name);

    /* Per-monitor aware, so the DPI and the client size are the real ones. */
    STEP(SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2),
         "SetProcessDpiAwarenessContext");
    UINT dpi = GetDpiForSystem();
    printf("dpi: %u\n", dpi);

    for (int cycle = 1; cycle <= CYCLES; cycle++) {
        printf("cycle %d\n", cycle);
        if (run_cycle(GetModuleHandleW(NULL), dpi) != 0) {
            return 1;
        }
    }
    printf("PASS: a real window can be created\n");
    return 0;
}
