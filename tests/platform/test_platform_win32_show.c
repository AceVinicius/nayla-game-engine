/* Win32 only, outside conformance (PLATFORM-102): a launcher's STARTUPINFO
 * replaces the nCmdShow of a process's first ShowWindow, and a created window
 * must still be visible (PLATFORM-041).
 * https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-showwindow
 *
 * The override applies once per process, so each case is a child process that
 * this program starts with SW_HIDE. */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string.h>

#include "src/platform/api.h"
#include "src/platform/native.h"
#include "tests/check.h"

#define CHILD_TIMEOUT_MS 20000u

/* Shows the child really was launched hidden, so a pass is not vacuous. */
static bool launched_hidden(void) {
    STARTUPINFOW startup = {0};
    startup.cb = sizeof startup;
    GetStartupInfoW(&startup);
    return (startup.dwFlags & STARTF_USESHOWWINDOW) != 0 && startup.wShowWindow == SW_HIDE;
}

/* The control: without the backend, one ShowWindow(SW_SHOW) leaves the window
 * hidden. If it does not, the engine case below proves nothing. */
static int child_control(void) {
    CHECK(launched_hidden(), "control: not launched with SW_HIDE");
    HWND window = CreateWindowExW(0, L"STATIC", L"control", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                  CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL,
                                  GetModuleHandleW(NULL), NULL);
    CHECK(window != NULL, "control: CreateWindowExW failed with error %lu", GetLastError());
    ShowWindow(window, SW_SHOW);
    BOOL visible = IsWindowVisible(window);
    DestroyWindow(window);
    CHECK(!visible, "control: SW_HIDE did not override the first ShowWindow");
    return 0;
}

static int child_engine(void) {
    CHECK(launched_hidden(), "engine: not launched with SW_HIDE");
    Platform *platform = NULL;
    CHECK_OK(platform_init(&platform, NULL, NULL));

    const PlatformWindowDesc desc = {"hidden launch", 320, 240, 0};
    PlatformWindow *window = NULL;
    EngineResult created = platform_window_create(&window, platform, NULL, &desc);
    PlatformNativeWindow native = {0};
    EngineResult queried = ENGINE_RESULT_INVALID_ARGUMENT;
    BOOL visible = FALSE;
    if (created == ENGINE_RESULT_SUCCESS) {
        queried = platform_window_get_native(window, &native);
        visible = queried == ENGINE_RESULT_SUCCESS && IsWindowVisible((HWND)native.window);
        platform_window_destroy(window);
    }
    platform_shutdown(platform);

    CHECK(created == ENGINE_RESULT_SUCCESS, "platform_window_create returned %s", engine_result_name(created));
    CHECK(queried == ENGINE_RESULT_SUCCESS, "platform_window_get_native returned %s", engine_result_name(queried));
    CHECK(visible, "the window is hidden after platform_window_create");
    return 0;
}

/* Runs this executable again as `mode`, hidden by STARTUPINFO. */
static int run_hidden(const wchar_t *mode) {
    wchar_t path[MAX_PATH];
    DWORD length = GetModuleFileNameW(NULL, path, MAX_PATH);
    CHECK(length > 0 && length < MAX_PATH, "GetModuleFileNameW failed");

    wchar_t command[32] = L"child ";   /* CreateProcessW may write to it */
    wcscat_s(command, sizeof command / sizeof command[0], mode);

    STARTUPINFOW startup = {0};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION child = {0};
    CHECK(CreateProcessW(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &child),
          "CreateProcessW failed with error %lu", GetLastError());

    DWORD code = 1;
    DWORD waited = WaitForSingleObject(child.hProcess, CHILD_TIMEOUT_MS);
    if (waited == WAIT_OBJECT_0) {
        GetExitCodeProcess(child.hProcess, &code);
    } else {
        TerminateProcess(child.hProcess, 1);
    }
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    CHECK(waited == WAIT_OBJECT_0, "child did not finish");
    CHECK(code == 0, "child exited with code %lu", code);
    return 0;
}

static int test_override_bites(void) {
    return run_hidden(L"control");
}

static int test_created_window_is_visible(void) {
    return run_hidden(L"engine");
}

int main(int argc, char **argv) {
    if (argc > 1) {
        return strcmp(argv[1], "control") == 0 ? child_control() : child_engine();
    }
    static const TestCase tests[] = {
        {"unit/platform_win32_show: SW_HIDE launch hides a plain first ShowWindow", test_override_bites},
        {"unit/platform_win32_show: a created window is visible anyway", test_created_window_is_visible},
    };
    return RUN_TESTS(tests);
}
