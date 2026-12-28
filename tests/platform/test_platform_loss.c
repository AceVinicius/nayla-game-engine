/* Connection loss mid-run (ADR-012 Decision 6 and follow-up 7, PLATFORM-043).
 * Linux only.
 *
 * usage: test_platform_loss x11|wayland
 *
 * The test starts a private display server (Xvfb or headless Weston), forces
 * the backend onto it, creates two windows, kills the server and checks the
 * lost state through api.h and native.h. Loss is detected once by the wait and
 * once by the pump, each against a fresh server.
 *
 * Skip (exit 77): NAYLA_LINUX_WINDOW_SYSTEM already restricts the run to the
 * other window system (the sanitizer job forces x11), or the server binary is
 * not installed AND NAYLA_TEST_NO_DISPLAY is "1" (PLATFORM-101). A missing
 * server is otherwise a FAIL, so CI cannot skip it silently. */

/* kill, mkdtemp, setenv and friends: strict C23 mode hides POSIX. */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "src/platform/api.h"
#include "src/platform/native.h"
#include "src/core/logging.h"
#include "tests/check.h"

#define SKIP_RETURN_CODE 77
/* Child exit statuses: only a missing executable is SERVER_MISSING. */
#define NOT_FOUND_STATUS 127
#define LAUNCH_FAILED_STATUS 126
#define SELECT_ENV "NAYLA_LINUX_WINDOW_SYSTEM"
#define WAYLAND_SOCKET_NAME "nayla-loss"
#define WINDOW_COUNT 2
#define TRACK_CAPACITY 16
#define DRAIN_LIMIT 1024u
#define MS_NS ((uint64_t)1000000u)
#define SECOND_NS ((uint64_t)1000000000u)
#define SERVER_START_NS (10u * SECOND_NS)
/* The wait used to detect the loss is far longer than the time detection may
 * take, so a wait that sleeps through the loss fails the check. */
#define LONG_WAIT_NS (30u * SECOND_NS)
#define DETECT_LIMIT_NS (5u * SECOND_NS)
#define AT_ONCE_NS SECOND_NS

/* ---- Private display server ------------------------------------------------ */

typedef struct {
    pid_t pid;                /* 0 when not running */
    char  runtime_dir[32];    /* Weston only; empty otherwise */
} Server;

typedef enum { SERVER_UP, SERVER_MISSING, SERVER_FAILED } ServerStatus;

/* Forks and execs argv. The server dies with the test, however the test ends
 * (a ctest timeout, or a backend that exits the process on I/O error). */
static pid_t spawn(char *const argv[]) {
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid == 0) {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) == 0 && getppid() == parent) {
            execvp(argv[0], argv);
            _exit(errno == ENOENT ? NOT_FOUND_STATUS : LAUNCH_FAILED_STATUS);
        }
        _exit(LAUNCH_FAILED_STATUS);
    }
    return pid;
}

/* SIGKILL, then reap: on return the server's sockets are closed. */
static void server_stop(Server *server) {
    if (server->pid > 0) {
        (void)kill(server->pid, SIGKILL);
        (void)waitpid(server->pid, NULL, 0);
        server->pid = 0;
    }
}

static void server_cleanup(Server *server) {
    server_stop(server);
    if (server->runtime_dir[0] != '\0') {
        char path[96];
        (void)snprintf(path, sizeof path, "%s/%s", server->runtime_dir, WAYLAND_SOCKET_NAME);
        (void)unlink(path);
        (void)snprintf(path, sizeof path, "%s/%s.lock", server->runtime_dir, WAYLAND_SOCKET_NAME);
        (void)unlink(path);
        (void)rmdir(server->runtime_dir);
        server->runtime_dir[0] = '\0';
    }
}

/* Why a server that did not come up did not: not installed, or broken. */
static ServerStatus server_start_failure(Server *server) {
    int status = 0;
    bool exited = server->pid > 0 && waitpid(server->pid, &status, WNOHANG) == server->pid;
    if (exited) {
        server->pid = 0;
    }
    server_cleanup(server);
    return exited && WIFEXITED(status) && WEXITSTATUS(status) == NOT_FOUND_STATUS ? SERVER_MISSING
                                                                                  : SERVER_FAILED;
}

/* Xvfb picks a free display number and writes it to -displayfd once it accepts
 * connections (Xserver(1)). DISPLAY is pointed at it. */
static ServerStatus start_xvfb(Server *server) {
    int fds[2];
    if (pipe(fds) != 0) {
        return SERVER_FAILED;
    }
    char fd_arg[16];
    (void)snprintf(fd_arg, sizeof fd_arg, "%d", fds[1]);
    char *const argv[] = {"Xvfb", "-displayfd", fd_arg, "-screen", "0", "640x480x24",
                          "-nolisten", "tcp", "-noreset", NULL};
    server->pid = spawn(argv);
    (void)close(fds[1]);

    char number[16] = {0};
    size_t length = 0;
    bool complete = false;
    uint64_t deadline = platform_time_now_ns() + SERVER_START_NS;
    while (!complete && length + 1 < sizeof number && platform_time_now_ns() < deadline) {
        struct pollfd entry = {.fd = fds[0], .events = POLLIN, .revents = 0};
        if (poll(&entry, 1, 100) <= 0) {
            continue;
        }
        if (read(fds[0], &number[length], 1) != 1) {
            break;   /* EOF: the server exited */
        }
        complete = number[length] == '\n';
        length += complete ? 0u : 1u;
    }
    (void)close(fds[0]);
    if (!complete || length == 0) {
        /* EOF can precede the exit: give the child a moment to become reapable. */
        (void)nanosleep(&(struct timespec){.tv_nsec = 100000000L}, NULL);
        return server_start_failure(server);
    }
    number[length] = '\0';
    char display[20];
    (void)snprintf(display, sizeof display, ":%s", number);
    return setenv("DISPLAY", display, 1) == 0 ? SERVER_UP : SERVER_FAILED;
}

/* Headless Weston on a socket in a private 0700 XDG_RUNTIME_DIR. */
static ServerStatus start_weston(Server *server) {
    (void)snprintf(server->runtime_dir, sizeof server->runtime_dir, "/tmp/nayla-loss-XXXXXX");
    if (!mkdtemp(server->runtime_dir)) {
        server->runtime_dir[0] = '\0';
        return SERVER_FAILED;
    }
    if (setenv("XDG_RUNTIME_DIR", server->runtime_dir, 1) != 0 ||
        setenv("WAYLAND_DISPLAY", WAYLAND_SOCKET_NAME, 1) != 0 ||
        unsetenv("WAYLAND_SOCKET") != 0 || unsetenv("DISPLAY") != 0) {
        server_cleanup(server);
        return SERVER_FAILED;
    }
    char *const argv[] = {"weston", "--backend=headless", "--socket=" WAYLAND_SOCKET_NAME,
                          "--no-config", "--idle-time=0", NULL};
    server->pid = spawn(argv);

    struct sockaddr_un address;
    memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    (void)snprintf(address.sun_path, sizeof address.sun_path, "%s/%s", server->runtime_dir,
                   WAYLAND_SOCKET_NAME);
    uint64_t deadline = platform_time_now_ns() + SERVER_START_NS;
    while (server->pid > 0 && platform_time_now_ns() < deadline) {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        bool up = fd >= 0 && connect(fd, (const struct sockaddr *)&address, sizeof address) == 0;
        if (fd >= 0) {
            (void)close(fd);
        }
        if (up) {
            return SERVER_UP;
        }
        int status = 0;
        if (waitpid(server->pid, &status, WNOHANG) == server->pid) {
            server->pid = 0;
            server_cleanup(server);
            return WIFEXITED(status) && WEXITSTATUS(status) == NOT_FOUND_STATUS ? SERVER_MISSING
                                                                                  : SERVER_FAILED;
        }
        (void)nanosleep(&(struct timespec){.tv_nsec = 20000000L}, NULL);
    }
    return server_start_failure(server);
}

typedef struct {
    const char  *name;          /* value of NAYLA_LINUX_WINDOW_SYSTEM */
    int32_t      native_type;
    ServerStatus (*start)(Server *server);
} WindowSystem;

static const WindowSystem window_systems[] = {
    {"x11", PLATFORM_NATIVE_WINDOW_X11, start_xvfb},
    {"wayland", PLATFORM_NATIVE_WINDOW_WAYLAND, start_weston},
};

/* Set once by main, before any case runs. */
static const WindowSystem *subject;

/* ---- Allocation and log observers ------------------------------------------ */

typedef struct {
    void *live[TRACK_CAPACITY];
    int   allocs;
    int   frees;
    int   foreign_frees;
    int   overflow;
} Tracker;

static void *tracked_alloc(const EngineAllocator *allocator, size_t size, size_t alignment) {
    Tracker *t = allocator->user_data;
    const EngineAllocator *base = engine_default_allocator();
    void *p = (base->alloc)(base, size, alignment);
    if (p == NULL) {
        return NULL;
    }
    t->allocs++;
    for (int i = 0; i < TRACK_CAPACITY; i++) {
        if (t->live[i] == NULL) {
            t->live[i] = p;
            return p;
        }
    }
    t->overflow++;
    return p;
}

static void tracked_free(const EngineAllocator *allocator, void *memory) {
    Tracker *t = allocator->user_data;
    const EngineAllocator *base = engine_default_allocator();
    if (memory != NULL) {
        t->frees++;
        int i = 0;
        while (i < TRACK_CAPACITY && t->live[i] != memory) {
            i++;
        }
        if (i < TRACK_CAPACITY) {
            t->live[i] = NULL;
        } else {
            t->foreign_frees++;
        }
    }
    (base->free)(base, memory);
}

static int live_blocks(const Tracker *t) {
    int live = 0;
    for (int i = 0; i < TRACK_CAPACITY; i++) {
        live += t->live[i] != NULL;
    }
    return live;
}

static void count_errors(const EngineLogSink *sink, const EngineLogRecord *record) {
    if (record->level >= ENGINE_LOG_LEVEL_ERROR) {
        (*(int *)sink->user_data)++;
        fprintf(stderr, "  log ERROR: %s\n", record->message);
    }
}

/* ---- The contract ---------------------------------------------------------- */

typedef void (*DetectFn)(Platform *platform);

static void detect_by_wait(Platform *platform) {
    platform_wait_events(platform, LONG_WAIT_NS);
}

static void detect_by_pump(Platform *platform) {
    platform_pump_events(platform);
}

typedef struct {
    Server           server;
    Tracker          tracker;
    EngineAllocator  allocator;
    int              errors;     /* ERROR records so far */
    EngineLogSink    sink;
    EngineLogger     logger;
    Platform        *platform;
    PlatformWindow  *windows[WINDOW_COUNT];
} Fixture;

/* Drains the queue, adding each CLOSE_REQUESTED to its window's count. */
static int drain(Fixture *f, int closes[WINDOW_COUNT]) {
    PlatformEvent event;
    unsigned count = 0;
    while (platform_next_event(f->platform, &event)) {
        CHECK(++count <= DRAIN_LIMIT, "the event queue never empties");
        if (event.type != PLATFORM_EVENT_WINDOW_CLOSE_REQUESTED) {
            continue;
        }
        int i = 0;
        while (i < WINDOW_COUNT && f->windows[i] != event.window) {
            i++;
        }
        CHECK(i < WINDOW_COUNT, "CLOSE_REQUESTED names a window the test does not own");
        closes[i]++;
    }
    return 0;
}

static int check_loss(Fixture *f, DetectFn detect) {
    static const PlatformWindowDesc desc = {"loss", 320, 240, 0};
    uint32_t widths[WINDOW_COUNT];
    uint32_t heights[WINDOW_COUNT];
    PlatformNativeWindow natives[WINDOW_COUNT];
    int closes[WINDOW_COUNT] = {0};

    CHECK_OK(platform_init(&f->platform, &f->allocator, &f->logger));
    for (int i = 0; i < WINDOW_COUNT; i++) {
        CHECK_OK(platform_window_create(&f->windows[i], f->platform, &f->allocator, &desc));
    }

    /* Before the loss nothing asks to close, so what follows is caused by it. */
    platform_pump_events(f->platform);
    if (drain(f, closes) != 0) {
        return 1;
    }
    for (int i = 0; i < WINDOW_COUNT; i++) {
        CHECK(!platform_window_should_close(f->windows[i]), "window %d should close before the loss", i);
        CHECK(closes[i] == 0, "window %d got CLOSE_REQUESTED before the loss", i);
        CHECK_OK(platform_window_get_framebuffer_size(f->windows[i], &widths[i], &heights[i]));
        CHECK(widths[i] > 0 && heights[i] > 0, "window %d has no size before the loss", i);
        CHECK_OK(platform_window_get_native(f->windows[i], &natives[i]));
        CHECK(natives[i].type == subject->native_type, "window %d has native type %d, not %s", i,
              (int)natives[i].type, subject->name);
    }
    CHECK(f->errors == 0, "ERROR logged before the loss");

    server_stop(&f->server);
    uint64_t start = platform_time_now_ns();
    while (!(platform_window_should_close(f->windows[0]) && platform_window_should_close(f->windows[1])) &&
           platform_time_now_ns() - start < DETECT_LIMIT_NS) {
        detect(f->platform);
    }
    uint64_t elapsed = platform_time_now_ns() - start;
    CHECK(elapsed < DETECT_LIMIT_NS, "the loss was not reported within %u ms (took %llu ms)",
          (unsigned)(DETECT_LIMIT_NS / MS_NS), (unsigned long long)(elapsed / MS_NS));
    if (drain(f, closes) != 0) {
        return 1;
    }
    for (int i = 0; i < WINDOW_COUNT; i++) {
        CHECK(platform_window_should_close(f->windows[i]), "window %d: should_close is false after the loss", i);
        CHECK(closes[i] == 1, "window %d got %d CLOSE_REQUESTED events, expected 1", i, closes[i]);
    }
    CHECK(f->errors == 1, "the loss logged %d ERROR records, expected 1", f->errors);

    /* Pump and wait now return at once; the loss is reported only once. */
    platform_pump_events(f->platform);
    start = platform_time_now_ns();
    platform_wait_events(f->platform, LONG_WAIT_NS);
    elapsed = platform_time_now_ns() - start;
    CHECK(elapsed < AT_ONCE_NS, "wait blocked for %llu ms in the lost state",
          (unsigned long long)(elapsed / MS_NS));
    platform_wait_events(f->platform, UINT64_MAX);   /* a block here hits the CTest TIMEOUT */
    if (drain(f, closes) != 0) {
        return 1;
    }
    for (int i = 0; i < WINDOW_COUNT; i++) {
        CHECK(closes[i] == 1, "window %d got CLOSE_REQUESTED again after the loss", i);
        CHECK(platform_window_should_close(f->windows[i]), "window %d: should_close did not stick", i);
    }
    CHECK(f->errors == 1, "pump or wait logged ERROR again in the lost state");

    /* Queries report the last values. */
    for (int i = 0; i < WINDOW_COUNT; i++) {
        uint32_t width = 0;
        uint32_t height = 0;
        PlatformNativeWindow native;
        memset(&native, 0, sizeof native);
        CHECK_OK(platform_window_get_framebuffer_size(f->windows[i], &width, &height));
        CHECK(width == widths[i] && height == heights[i], "window %d size changed to %ux%u", i,
              (unsigned)width, (unsigned)height);
        CHECK_OK(platform_window_get_native(f->windows[i], &native));
        CHECK(native.type == natives[i].type && native.display == natives[i].display &&
                  native.window == natives[i].window && native.window_id == natives[i].window_id,
              "window %d native handles changed", i);
    }

    PlatformWindow *extra = f->windows[0];   /* poison: must be overwritten with NULL */
    EXPECT(platform_window_create(&extra, f->platform, &f->allocator, &desc), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(extra == NULL, "failed create left *out_window non-NULL");
    CHECK(f->errors == 2, "create in the lost state did not log one ERROR");
    return 0;
}

/* One server, one Platform. Releases everything whether or not a check failed,
 * then checks that destroy and shutdown released every engine allocation. */
static int run_loss(DetectFn detect) {
    Fixture f;
    memset(&f, 0, sizeof f);
    f.allocator = (EngineAllocator){.alloc = tracked_alloc, .free = tracked_free, .user_data = &f.tracker};
    f.sink = (EngineLogSink){.write = count_errors, .user_data = &f.errors, .min_level = ENGINE_LOG_LEVEL_ERROR};
    CHECK_OK(engine_log_init(&f.logger, ENGINE_LOG_LEVEL_ERROR));
    CHECK_OK(engine_log_add_sink(&f.logger, &f.sink));

    CHECK(subject->start(&f.server) == SERVER_UP, "the private %s server did not start", subject->name);

    int rc = check_loss(&f, detect);
    int errors = f.errors;
    for (int i = 0; i < WINDOW_COUNT; i++) {
        platform_window_destroy(f.windows[i]);
    }
    platform_shutdown(f.platform);
    server_cleanup(&f.server);
    if (rc != 0) {
        return rc;
    }
    CHECK(f.errors == errors, "destroy or shutdown logged an ERROR");
    CHECK(f.tracker.allocs > 0, "the injected allocator was never used");
    CHECK(f.tracker.overflow == 0, "tracker capacity exceeded");
    CHECK(f.tracker.foreign_frees == 0, "%d foreign frees", f.tracker.foreign_frees);
    CHECK(live_blocks(&f.tracker) == 0 && f.tracker.allocs == f.tracker.frees,
          "leak: %d allocations, %d frees", f.tracker.allocs, f.tracker.frees);
    return 0;
}

static int test_loss_seen_by_wait(void) {
    return run_loss(detect_by_wait);
}

static int test_loss_seen_by_pump(void) {
    return run_loss(detect_by_pump);
}

int main(int argc, char **argv) {
    for (size_t i = 0; argc == 2 && i < sizeof window_systems / sizeof window_systems[0]; i++) {
        if (strcmp(argv[1], window_systems[i].name) == 0) {
            subject = &window_systems[i];
        }
    }
    if (!subject) {
        fprintf(stderr, "usage: test_platform_loss x11|wayland\n");
        return 2;
    }

    const char *forced = getenv(SELECT_ENV);
    bool other = false;   /* an invalid value names no system, so it skips nothing */
    for (size_t i = 0; forced && i < sizeof window_systems / sizeof window_systems[0]; i++) {
        other = other || (&window_systems[i] != subject && strcmp(forced, window_systems[i].name) == 0);
    }
    if (other) {
        printf("skip: %s=%s restricts this run\n", SELECT_ENV, forced);
        return SKIP_RETURN_CODE;
    }

    /* Probe for the server binary once, so a missing one is not two failures. */
    Server probe = {0};
    ServerStatus status = subject->start(&probe);
    server_cleanup(&probe);
    if (status != SERVER_UP) {
        const char *headless = getenv("NAYLA_TEST_NO_DISPLAY");
        if (status == SERVER_MISSING && headless && strcmp(headless, "1") == 0) {
            printf("skip: no %s server installed and NAYLA_TEST_NO_DISPLAY=1\n", subject->name);
            return SKIP_RETURN_CODE;
        }
        fprintf(stderr, "✗ the private %s server %s\n", subject->name,
                status == SERVER_MISSING ? "is not installed" : "did not start");
        return 1;
    }
    if (setenv(SELECT_ENV, subject->name, 1) != 0) {
        return 1;
    }

    static const TestCase tests[] = {
        {"connection loss seen by wait", test_loss_seen_by_wait},
        {"connection loss seen by pump", test_loss_seen_by_pump},
    };
    return RUN_TESTS(tests);
}
