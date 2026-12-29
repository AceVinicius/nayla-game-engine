/* Win32 only, outside conformance (PLATFORM-102): a launcher's STARTUPINFO
 * replaces the nCmdShow of a process's first ShowWindow, and a created window
 * must still be visible and not minimized (PLATFORM-041).
 * https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-showwindow
 *
 * The override applies once per process, so each case is a child process that
 * this program starts with SW_HIDE or SW_SHOWMINIMIZED. */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string.h>

#include "src/platform/api.h"
#include "src/platform/native.h"
#include "tests/check.h"

#define CHILD_TIMEOUT_MS 20000u

/* Shows the child really was launched that way, so a pass is not vacuous. */
static bool launched_with(WORD show) {
    STARTUPINFOW startup = {0};
    startup.cb = sizeof startup;
    GetStartupInfoW(&startup);
    return (startup.dwFlags & STARTF_USESHOWWINDOW) != 0 && startup.wShowWindow == show;
}

/* The control: without the backend, one ShowWindow(SW_SHOW) leaves the window
 * as the launcher said. If it does not, the engine case proves nothing. */
static int child_control(WORD show) {
    CHECK(launched_with(show), "control: not launched with show state %u", (unsigned)show);
    HWND window = CreateWindowExW(0, L"STATIC", L"control", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                  CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL,
                                  GetModuleHandleW(NULL), NULL);
    CHECK(window != NULL, "control: CreateWindowExW failed with error %lu", GetLastError());
    ShowWindow(window, SW_SHOW);
    BOOL visible = IsWindowVisible(window);
    BOOL iconic = IsIconic(window);
    DestroyWindow(window);
    CHECK(show == SW_HIDE ? !visible : iconic, "control: the launcher did not override the first ShowWindow");
    return 0;
}

static int child_engine(WORD show) {
    CHECK(launched_with(show), "engine: not launched with show state %u", (unsigned)show);
    Platform *platform = NULL;
    CHECK_OK(platform_init(&platform, NULL, NULL));

    const PlatformWindowDesc desc = {"hidden launch", 320, 240, 0};
    PlatformWindow *window = NULL;
    EngineResult created = platform_window_create(&window, platform, NULL, &desc);
    PlatformNativeWindow native = {0};
    EngineResult queried = ENGINE_RESULT_INVALID_ARGUMENT;
    BOOL visible = FALSE;
    BOOL iconic = TRUE;
    uint32_t width = 0;
    uint32_t height = 0;
    EngineResult sized = ENGINE_RESULT_INVALID_ARGUMENT;
    if (created == ENGINE_RESULT_SUCCESS) {
        queried = platform_window_get_native(window, &native);
        visible = queried == ENGINE_RESULT_SUCCESS && IsWindowVisible((HWND)native.window);
        iconic = queried != ENGINE_RESULT_SUCCESS || IsIconic((HWND)native.window);
        sized = platform_window_get_framebuffer_size(window, &width, &height);
        platform_window_destroy(window);
    }
    platform_shutdown(platform);

    CHECK(created == ENGINE_RESULT_SUCCESS, "platform_window_create returned %s", engine_result_name(created));
    CHECK(queried == ENGINE_RESULT_SUCCESS, "platform_window_get_native returned %s", engine_result_name(queried));
    CHECK(visible, "the window is hidden after platform_window_create");
    CHECK(!iconic, "the window is minimized after platform_window_create");
    CHECK(sized == ENGINE_RESULT_SUCCESS && width > 0 && height > 0, "framebuffer size is %u x %u",
          (unsigned)width, (unsigned)height);
    return 0;
}

/* Runs this executable again as `mode`, with `show` in its STARTUPINFO. */
static int run_launched(const wchar_t *mode, WORD show) {
    wchar_t path[MAX_PATH];
    DWORD length = GetModuleFileNameW(NULL, path, MAX_PATH);
    CHECK(length > 0 && length < MAX_PATH, "GetModuleFileNameW failed");

    wchar_t command[32] = L"child ";   /* CreateProcessW may write to it */
    wcscat_s(command, sizeof command / sizeof command[0], mode);

    STARTUPINFOW startup = {0};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = show;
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

static int test_hide_overrides(void) {
    return run_launched(L"control-hidden", SW_HIDE);
}

static int test_hidden_launch(void) {
    return run_launched(L"engine-hidden", SW_HIDE);
}

static int test_minimize_overrides(void) {
    return run_launched(L"control-minimized", SW_SHOWMINIMIZED);
}

static int test_minimized_launch(void) {
    return run_launched(L"engine-minimized", SW_SHOWMINIMIZED);
}

int main(int argc, char **argv) {
    if (argc > 1) {
        WORD show = strstr(argv[1], "minimized") ? SW_SHOWMINIMIZED : SW_HIDE;
        return strncmp(argv[1], "control", 7) == 0 ? child_control(show) : child_engine(show);
    }
    static const TestCase tests[] = {
        {"unit/platform_win32_show: SW_HIDE launch hides a plain first ShowWindow", test_hide_overrides},
        {"unit/platform_win32_show: a created window is visible anyway", test_hidden_launch},
        {"unit/platform_win32_show: a minimized launch minimizes a plain first ShowWindow", test_minimize_overrides},
        {"unit/platform_win32_show: a created window is not minimized anyway", test_minimized_launch},
    };
    return RUN_TESTS(tests);
}
