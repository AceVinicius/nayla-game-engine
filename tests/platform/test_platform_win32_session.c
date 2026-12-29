/* Win32 only, outside conformance (PLATFORM-102): WM_QUERYENDSESSION is
 * refused, and since FALSE ends the queries, every window, including one still
 * being created, gets the close request (PLATFORM-041, -043).
 * https://learn.microsoft.com/en-us/windows/win32/shutdown/wm-queryendsession */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wchar.h>

#include "src/platform/api.h"
#include "src/platform/native.h"
#include "tests/check.h"

#define DRAIN_LIMIT 64

static const PlatformWindowDesc desc_a = {"session A", 320, 240, 0};
static const PlatformWindowDesc desc_b = {"session B", 320, 240, 0};

/* NULL if the handle cannot be queried. */
static HWND handle_of(const PlatformWindow *window) {
    PlatformNativeWindow native = {0};
    if (platform_window_get_native(window, &native) != ENGINE_RESULT_SUCCESS) {
        return NULL;
    }
    return (HWND)native.window;
}

/* Empties the queue and counts what each window had in it. */
typedef struct {
    int close_a;
    int close_b;
    int other;
} Drained;

static Drained drain(Platform *platform, const PlatformWindow *a, const PlatformWindow *b) {
    Drained drained = {0};
    PlatformEvent event = {0};
    for (int i = 0; i < DRAIN_LIMIT && platform_next_event(platform, &event); i++) {
        if (event.type == PLATFORM_EVENT_WINDOW_CLOSE_REQUESTED && event.window == a) {
            drained.close_a++;
        } else if (event.type == PLATFORM_EVENT_WINDOW_CLOSE_REQUESTED && event.window == b) {
            drained.close_b++;
        } else {
            drained.other++;
        }
    }
    return drained;
}

static int check_both_live(Platform *platform, PlatformWindow *a, PlatformWindow *b) {
    HWND hwnd = handle_of(a);
    CHECK(hwnd != NULL, "no native handle");
    (void)drain(platform, a, b);

    CHECK(SendMessageW(hwnd, WM_QUERYENDSESSION, 0, 0) == FALSE, "the session end was not refused");
    CHECK(platform_window_should_close(a), "A was not marked");
    CHECK(platform_window_should_close(b), "B was not marked");
    Drained events = drain(platform, a, b);
    CHECK(events.close_a == 1 && events.close_b == 1, "CLOSE_REQUESTED: A %d, B %d, expected 1 each",
          events.close_a, events.close_b);
    return 0;
}

static int test_every_window_is_asked(void) {
    Platform *platform = NULL;
    CHECK_OK(platform_init(&platform, NULL, NULL));
    PlatformWindow *a = NULL;
    PlatformWindow *b = NULL;
    int failed = 1;
    if (platform_window_create(&a, platform, NULL, &desc_a) == ENGINE_RESULT_SUCCESS &&
        platform_window_create(&b, platform, NULL, &desc_b) == ENGINE_RESULT_SUCCESS) {
        failed = check_both_live(platform, a, b);
    }
    platform_window_destroy(b);
    platform_window_destroy(a);
    platform_shutdown(platform);
    CHECK(a != NULL && b != NULL, "window creation failed");
    return failed;
}

/* The hook sends the query to A from inside B's CreateWindowExW. */
static HWND query_target;
static bool query_sent;
static LRESULT query_answer;

static LRESULT CALLBACK query_during_create(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HCBT_CREATEWND && !query_sent) {
        const CBT_CREATEWNDW *created = (const CBT_CREATEWNDW *)lparam;
        if (created->lpcs->lpszName && wcscmp(created->lpcs->lpszName, L"session B") == 0) {
            query_sent = true;
            query_answer = SendMessageW(query_target, WM_QUERYENDSESSION, 0, 0);
        }
    }
    return CallNextHookEx(NULL, code, wparam, lparam);
}

static int check_window_being_created(Platform *platform, PlatformWindow *a, PlatformWindow **b) {
    query_target = handle_of(a);
    CHECK(query_target != NULL, "no native handle");
    (void)drain(platform, a, NULL);
    query_sent = false;
    query_answer = TRUE;

    HHOOK hook = SetWindowsHookExW(WH_CBT, query_during_create, NULL, GetCurrentThreadId());
    CHECK(hook != NULL, "SetWindowsHookExW failed with error %lu", GetLastError());
    EngineResult created = platform_window_create(b, platform, NULL, &desc_b);
    UnhookWindowsHookEx(hook);

    CHECK(created == ENGINE_RESULT_SUCCESS, "platform_window_create returned %s", engine_result_name(created));
    CHECK(query_sent, "the query was not sent during creation");
    CHECK(query_answer == FALSE, "the session end was not refused");
    CHECK(platform_window_should_close(a), "A was not marked");
    CHECK(platform_window_should_close(*b), "the window being created was not marked");
    Drained events = drain(platform, a, *b);
    CHECK(events.close_a == 1 && events.close_b == 0 && events.other == 0,
          "events: A close %d, B close %d, other %d", events.close_a, events.close_b, events.other);
    return 0;
}

static int test_window_being_created_is_asked(void) {
    Platform *platform = NULL;
    CHECK_OK(platform_init(&platform, NULL, NULL));
    PlatformWindow *a = NULL;
    PlatformWindow *b = NULL;
    int failed = 1;
    if (platform_window_create(&a, platform, NULL, &desc_a) == ENGINE_RESULT_SUCCESS) {
        failed = check_window_being_created(platform, a, &b);
    }
    platform_window_destroy(b);
    platform_window_destroy(a);
    platform_shutdown(platform);
    CHECK(a != NULL, "window creation failed");
    return failed;
}

int main(void) {
    static const TestCase tests[] = {
        {"unit/platform_win32_session: every window is asked to close", test_every_window_is_asked},
        {"unit/platform_win32_session: so is a window still being created", test_window_being_created_is_asked},
    };
    return RUN_TESTS(tests);
}
