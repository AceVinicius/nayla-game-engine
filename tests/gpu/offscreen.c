/* contract/gpu_offscreen: recording, submission, waiting and the offscreen
 * clear with readback, through the GPU API only (GPU-046 .. GPU-062). */

#include <math.h>

#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"

#define POISONED 0xA5u
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

#define COPY_USAGE (GPU_TEXTURE_USAGE_RENDER_TARGET | GPU_TEXTURE_USAGE_COPY_SOURCE)
#define RT         GPU_TEXTURE_STATE_RENDER_TARGET
#define SRC        GPU_TEXTURE_STATE_COPY_SOURCE

static GpuTexture *make_texture(GpuDevice *device, const EngineAllocator *allocator, uint32_t width,
                                uint32_t height, GpuFormat format, uint32_t usage) {
    const GpuTextureDesc desc = {width, height, (int32_t)format, usage};
    GpuTexture *texture = NULL;
    return gpu_texture_create(&texture, device, allocator, &desc) == ENGINE_RESULT_SUCCESS ? texture : NULL;
}

static GpuBuffer *make_buffer(GpuDevice *device, const EngineAllocator *allocator, uint64_t size) {
    const GpuBufferDesc desc = {size, GPU_BUFFER_USAGE_COPY_DESTINATION, GPU_MEMORY_READBACK};
    GpuBuffer *buffer = NULL;
    return gpu_buffer_create(&buffer, device, allocator, &desc) == ENGINE_RESULT_SUCCESS ? buffer : NULL;
}

static int clear(GpuCommandBuffer *cmd, GpuTexture *texture, const float colour[4]) {
    const GpuRenderPassDesc pass = {texture, {colour[0], colour[1], colour[2], colour[3]}};
    CHECK_OK(gpu_cmd_begin_render_pass(cmd, &pass));
    CHECK_OK(gpu_cmd_end_render_pass(cmd));
    return 0;
}

static int submit_and_wait(GpuQueue *queue, GpuCommandBuffer *cmd, uint64_t *out_value) {
    uint64_t value = 0;
    CHECK_OK(gpu_queue_submit(queue, cmd, &value));
    bool reached = false;
    CHECK_OK(gpu_queue_wait(queue, value, UINT64_MAX, &reached));
    CHECK(reached, "value %llu not reached", (unsigned long long)value);
    if (out_value) {
        *out_value = value;
    }
    return 0;
}

static int poison_buffer(GpuBuffer *buffer, uint64_t size) {
    uint8_t *bytes = NULL;
    CHECK_OK(gpu_buffer_map(buffer, 0, size, &bytes));
    memset(bytes, (int)POISONED, (size_t)size);
    gpu_buffer_unmap(buffer);
    return 0;
}

#define ROW    512u
#define OFFSET 512u
#define WIDTH  70u /* 280 bytes a row, so rows have padding */
#define HEIGHT 5u
#define SIZE   (OFFSET + ROW * HEIGHT + 64u)

/* Every pixel is `pixel` (each byte within `slack` of it) and nothing before the
 * copy or behind its last byte was written. */
static int check_pixels(GpuBuffer *buffer, const uint8_t pixel[4], int slack) {
    uint8_t *bytes = NULL;
    CHECK_OK(gpu_buffer_map(buffer, 0, SIZE, &bytes));
    int status = 0;
    for (uint32_t i = 0; status == 0 && i < SIZE; i++) {
        const bool before = i < OFFSET;
        const uint32_t at = before ? 0 : i - OFFSET;
        const bool behind = !before && at >= ROW * (HEIGHT - 1) + WIDTH * 4;
        if (before || behind) {
            status = bytes[i] != POISONED;
        } else if (at % ROW < WIDTH * 4) {
            status = abs((int)bytes[i] - (int)pixel[at % 4]) > slack;
        }
        if (status) {
            fprintf(stderr, "✗ byte %u is 0x%02x\n", (unsigned)i, (unsigned)bytes[i]);
        }
    }
    gpu_buffer_unmap(buffer);
    return status;
}

/* GPU-051: clear, copy, compare every pixel; two colours in one texture and one
 * poisoned buffer. GPU-013: recording, submitting and waiting allocate nothing. */
static int clear_readback(GpuDevice *device, GpuFormat format) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    GpuTexture *texture = make_texture(device, &allocator, WIDTH, HEIGHT, format, COPY_USAGE);
    /* Never used: its first transition goes with the same submission. */
    GpuTexture *unused = make_texture(device, &allocator, 8, 8, format, COPY_USAGE);
    GpuTexture *gone = make_texture(device, &allocator, 8, 8, format, COPY_USAGE);
    GpuBuffer *buffer = make_buffer(device, &allocator, SIZE);
    GpuCommandBuffer *cmd = NULL;
    CHECK(texture && unused && gone && buffer, "resources");
    CHECK_OK(gpu_command_buffer_create(&cmd, device, &allocator));
    gpu_texture_destroy(gone); /* before any submission */
    GpuQueue *queue = gpu_device_get_queue(device);
    const uint32_t allocations = tracker.allocs;
    CHECK(allocations == 5, "%u allocations", (unsigned)allocations);

    const bool bgra = format == GPU_FORMAT_BGRA8_UNORM;
    const struct {
        float first[4], colour[4]; /* cleared to `first`, then to `colour` */
        uint8_t rgba[4];
        int slack;
    } rounds[] = {
        {{1, 0, 0, 1}, {1, 0, 0, 1}, {255, 0, 0, 255}, 0},
        {{0, 1, 1, 0}, {0, 1, 1, 0}, {0, 255, 255, 0}, 0},
        {{1, 1, 1, 1}, {0, 0, 1, 0}, {0, 0, 255, 0}, 0}, /* two passes, no transition between */
        {{-1, 2, -1, 2}, {-1, 2, -1, 2}, {0, 255, 0, 255}, 0}, /* GPU-052: clamped */
        {{0.5f, 0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f, 0.5f}, {128, 128, 128, 128}, 1},
    };
    uint64_t last = 0;
    for (size_t i = 0; i < COUNT(rounds); i++) {
        CHECK(poison_buffer(buffer, SIZE) == 0, "poison");
        CHECK_OK(gpu_cmd_begin(cmd));
        if (i != 0) {
            CHECK_OK(gpu_cmd_transition_texture(cmd, texture, SRC, RT));
        }
        CHECK(clear(cmd, texture, rounds[i].first) == 0, "clear");
        CHECK(clear(cmd, texture, rounds[i].colour) == 0, "clear again");
        CHECK_OK(gpu_cmd_transition_texture(cmd, texture, RT, SRC));
        const GpuTextureToBufferCopy copy = {texture, buffer, OFFSET, 0, 0, WIDTH, HEIGHT, ROW, 0};
        CHECK_OK(gpu_cmd_copy_texture_to_buffer(cmd, &copy));
        CHECK_OK(gpu_cmd_end(cmd));
        uint64_t value = 0;
        CHECK(submit_and_wait(queue, cmd, &value) == 0, "submit");
        CHECK(value > last, "value %llu does not increase", (unsigned long long)value);
        last = value;
        uint8_t pixel[4];
        memcpy(pixel, rounds[i].rgba, 4);
        if (bgra) {
            pixel[0] = rounds[i].rgba[2];
            pixel[2] = rounds[i].rgba[0];
        }
        CHECK(check_pixels(buffer, pixel, rounds[i].slack) == 0, "format %d, round %u", (int)format, (unsigned)i);
    }
    CHECK(tracker.allocs == allocations, "recording or submitting allocated");
    gpu_command_buffer_destroy(cmd);
    gpu_buffer_destroy(buffer);
    gpu_texture_destroy(unused);
    gpu_texture_destroy(texture);
    CHECK(tracker.live_count == 0 && tracker.foreign_frees == 0, "%u live", (unsigned)tracker.live_count);
    return 0;
}

/* GPU-060, GPU-061 on a new device. */
static int waiting(GpuDevice *device) {
    GpuQueue *queue = gpu_device_get_queue(device);
    bool reached = true;
    EXPECT(gpu_queue_wait(queue, 1, UINT64_MAX, &reached), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(!reached, "reached not reset");
    CHECK_OK(gpu_queue_wait(queue, 0, 0, &reached));
    CHECK(reached, "0 not reached");

    GpuCommandBuffer *cmd = NULL;
    CHECK_OK(gpu_command_buffer_create(&cmd, device, engine_default_allocator()));
    uint64_t values[3] = {0};
    for (size_t i = 0; i < COUNT(values); i++) {
        CHECK_OK(gpu_cmd_begin(cmd));
        CHECK_OK(gpu_cmd_end(cmd));
        CHECK(submit_and_wait(queue, cmd, &values[i]) == 0, "submit");
    }
    CHECK(values[0] == 1 && values[1] > values[0] && values[2] > values[1], "values");
    for (size_t i = 0; i < COUNT(values); i++) {
        reached = false;
        CHECK_OK(gpu_queue_wait(queue, values[i], 0, &reached));
        CHECK(reached, "a finished value is not reached at once");
    }
    const uint64_t never[] = {values[2] + 1, UINT64_MAX};
    for (size_t i = 0; i < COUNT(never); i++) {
        reached = true;
        EXPECT(gpu_queue_wait(queue, never[i], UINT64_MAX, &reached), ENGINE_RESULT_INVALID_ARGUMENT);
        CHECK(!reached, "reached not reset");
    }
    gpu_command_buffer_destroy(cmd);
    return 0;
}

#define BOUNDS_WIDTH  100u
#define BOUNDS_HEIGHT 4u
/* The last byte of the whole texture at OFFSET and ROW is the buffer's last. */
#define BOUNDS_SIZE   (OFFSET + ROW * (BOUNDS_HEIGHT - 1) + BOUNDS_WIDTH * 4)

/* GPU-053, GPU-054: each bound exact and one past it. */
static int copy_bounds(GpuDevice *device) {
    const EngineAllocator *allocator = engine_default_allocator();
    GpuCapabilities limits = {0};
    CHECK_OK(gpu_device_get_capabilities(device, &limits));
    const uint32_t max_row = limits.max_texture_dimension_2d * 4;
    GpuTexture *texture = make_texture(device, allocator, BOUNDS_WIDTH, BOUNDS_HEIGHT, GPU_FORMAT_RGBA8_UNORM,
                                       COPY_USAGE);
    GpuTexture *target = make_texture(device, allocator, BOUNDS_WIDTH, BOUNDS_HEIGHT, GPU_FORMAT_RGBA8_UNORM,
                                      GPU_TEXTURE_USAGE_RENDER_TARGET);
    GpuBuffer *buffer = make_buffer(device, allocator, BOUNDS_SIZE);
    GpuBuffer *shorter = make_buffer(device, allocator, BOUNDS_SIZE - 1);
    GpuCommandBuffer *cmd = NULL;
    CHECK(texture && target && buffer && shorter, "resources");
    CHECK_OK(gpu_command_buffer_create(&cmd, device, allocator));
    CHECK_OK(gpu_cmd_begin(cmd));
    CHECK_OK(gpu_cmd_transition_texture(cmd, texture, RT, SRC));

#define COPY(source, destination, offset, x, y, w, h, row) \
    {source, destination, offset, x, y, w, h, row, 0}
#define WHOLE(x, y, w, h) COPY(texture, buffer, OFFSET, x, y, w, h, ROW)
    const GpuTextureToBufferCopy accepted[] = {
        WHOLE(0, 0, BOUNDS_WIDTH, BOUNDS_HEIGHT),
        WHOLE(BOUNDS_WIDTH - 1, 0, 1, BOUNDS_HEIGHT),
        WHOLE(0, BOUNDS_HEIGHT - 1, BOUNDS_WIDTH, 1),
        COPY(texture, buffer, 0, 0, 0, BOUNDS_WIDTH, 1, max_row),
    };
    for (size_t i = 0; i < COUNT(accepted); i++) {
        EngineResult result = gpu_cmd_copy_texture_to_buffer(cmd, &accepted[i]);
        CHECK(result == ENGINE_RESULT_SUCCESS, "accepted %u: %s", (unsigned)i, engine_result_name(result));
    }
    const GpuTextureToBufferCopy refused[] = {
        WHOLE(0, 0, 0, 1),
        WHOLE(0, 0, 1, 0),
        WHOLE(0, 0, BOUNDS_WIDTH + 1, 1),
        WHOLE(0, 0, 1, BOUNDS_HEIGHT + 1),
        WHOLE(1, 0, BOUNDS_WIDTH, 1),
        WHOLE(0, 1, 1, BOUNDS_HEIGHT),
        WHOLE(BOUNDS_WIDTH + 1, 0, 1, 1),
        WHOLE(0, BOUNDS_HEIGHT + 1, 1, 1),
        WHOLE(UINT32_MAX, 0, 2, 1),
        WHOLE(0, UINT32_MAX, 1, 2),
        WHOLE(1, 0, UINT32_MAX, 1),
        WHOLE(0, 1, 1, UINT32_MAX),
        COPY(texture, buffer, 0, 0, 0, BOUNDS_WIDTH, 1, 0),
        COPY(texture, buffer, 0, 0, 0, BOUNDS_WIDTH, 1, ROW / 2), /* a multiple, below width * 4 */
        COPY(texture, buffer, 0, 0, 0, 1, 1, 255),
        COPY(texture, buffer, 0, 0, 0, 1, 1, 257),
        COPY(texture, buffer, 0, 0, 0, 1, 1, max_row + 256),
        COPY(texture, buffer, 0, 0, 0, 1, 1, UINT32_MAX - 255),
        COPY(texture, buffer, 256, 0, 0, 1, 1, ROW),
        COPY(texture, buffer, 511, 0, 0, 1, 1, ROW),
        COPY(texture, buffer, 513, 0, 0, 1, 1, ROW),
        COPY(texture, shorter, OFFSET, 0, 0, BOUNDS_WIDTH, BOUNDS_HEIGHT, ROW),
        COPY(texture, buffer, 2 * OFFSET, 0, 0, BOUNDS_WIDTH, BOUNDS_HEIGHT, ROW),
        COPY(texture, buffer, (BOUNDS_SIZE / 512 + 1) * 512, 0, 0, 1, 1, ROW),
        COPY(texture, buffer, UINT64_MAX - 511, 0, 0, 1, 1, ROW),
        COPY(target, buffer, OFFSET, 0, 0, 1, 1, ROW),
        COPY(NULL, buffer, OFFSET, 0, 0, 1, 1, ROW),
        COPY(texture, NULL, OFFSET, 0, 0, 1, 1, ROW),
        {texture, buffer, OFFSET, 0, 0, 1, 1, ROW, 1},
    };
    for (size_t i = 0; i < COUNT(refused); i++) {
        EngineResult result = gpu_cmd_copy_texture_to_buffer(cmd, &refused[i]);
        CHECK(result == ENGINE_RESULT_INVALID_ARGUMENT, "refused %u: %s", (unsigned)i, engine_result_name(result));
    }
    EXPECT(gpu_cmd_copy_texture_to_buffer(cmd, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_cmd_copy_texture_to_buffer(NULL, &accepted[0]), ENGINE_RESULT_INVALID_ARGUMENT);
    /* What was accepted is valid for the driver too. */
    CHECK_OK(gpu_cmd_end(cmd));
    CHECK(submit_and_wait(gpu_device_get_queue(device), cmd, NULL) == 0, "submit");
    gpu_command_buffer_destroy(cmd);
    gpu_buffer_destroy(shorter);
    gpu_buffer_destroy(buffer);
    gpu_texture_destroy(target);
    gpu_texture_destroy(texture);
    return 0;
}

typedef enum { INITIAL, RECORDING, IN_PASS, ENDED, SUBMITTED, STATE_COUNT } State;
typedef enum { BEGIN, END, TRANSITION, BEGIN_PASS, END_PASS, COPY_CALL, SUBMIT, CALL_COUNT } Call;

typedef struct {
    GpuDevice *device;
    GpuTexture *texture;
    GpuBuffer *buffer;
} Rig;

/* *out_value: of a submission that succeeds. */
static EngineResult call_it(const Rig *rig, GpuCommandBuffer *cmd, Call call, uint64_t *out_value) {
    const GpuRenderPassDesc pass = {rig->texture, {0, 0, 0, 0}};
    const GpuTextureToBufferCopy copy = {rig->texture, rig->buffer, 0, 0, 0, 1, 1, 256, 0};
    switch (call) {
    case BEGIN: return gpu_cmd_begin(cmd);
    case END: return gpu_cmd_end(cmd);
    case TRANSITION: return gpu_cmd_transition_texture(cmd, rig->texture, RT, SRC);
    case BEGIN_PASS: return gpu_cmd_begin_render_pass(cmd, &pass);
    case END_PASS: return gpu_cmd_end_render_pass(cmd);
    case COPY_CALL: return gpu_cmd_copy_texture_to_buffer(cmd, &copy);
    default: break;
    }
    *out_value = UINT64_MAX;
    const EngineResult result = gpu_queue_submit(gpu_device_get_queue(rig->device), cmd, out_value);
    /* A failed submission writes 0 (GPU-060). */
    return result != ENGINE_RESULT_SUCCESS && *out_value != 0 ? ENGINE_RESULT_OUT_OF_MEMORY : result;
}

/* Brings a new command buffer into the state. */
static int enter(const Rig *rig, GpuCommandBuffer *cmd, State state) {
    if (state != INITIAL) {
        CHECK_OK(gpu_cmd_begin(cmd));
    }
    if (state == IN_PASS) {
        CHECK_OK(call_it(rig, cmd, BEGIN_PASS, NULL));
    }
    if (state == ENDED || state == SUBMITTED) {
        CHECK_OK(gpu_cmd_end(cmd));
    }
    if (state == SUBMITTED) {
        CHECK(submit_and_wait(gpu_device_get_queue(rig->device), cmd, NULL) == 0, "submit");
    }
    return 0;
}

/* GPU-050: every call in every state. A refused call leaves the state: the
 * buffer can then be finished from it. */
static int states(const Rig *rig) {
    static const bool allowed[STATE_COUNT][CALL_COUNT] = {
        [INITIAL] = {[BEGIN] = true},
        [RECORDING] = {[END] = true, [TRANSITION] = true, [BEGIN_PASS] = true, [COPY_CALL] = true},
        [IN_PASS] = {[END_PASS] = true},
        [ENDED] = {[BEGIN] = true, [SUBMIT] = true},
        [SUBMITTED] = {[BEGIN] = true},
    };
    for (int state = 0; state < STATE_COUNT; state++) {
        for (int call = 0; call < CALL_COUNT; call++) {
            GpuCommandBuffer *cmd = NULL;
            CHECK_OK(gpu_command_buffer_create(&cmd, rig->device, engine_default_allocator()));
            CHECK(enter(rig, cmd, (State)state) == 0, "enter %d", state);
            uint64_t value = 0;
            const EngineResult result = call_it(rig, cmd, (Call)call, &value);
            const EngineResult expected = allowed[state][call] ? ENGINE_RESULT_SUCCESS : ENGINE_RESULT_INVALID_STATE;
            CHECK(result == expected, "state %d, call %d: %s", state, call, engine_result_name(result));
            if (!allowed[state][call] && state != SUBMITTED) {
                if (state == INITIAL) {
                    CHECK_OK(gpu_cmd_begin(cmd));
                }
                if (state == IN_PASS) {
                    CHECK_OK(gpu_cmd_end_render_pass(cmd));
                }
                if (state != ENDED) {
                    CHECK_OK(gpu_cmd_end(cmd));
                }
                CHECK(submit_and_wait(gpu_device_get_queue(rig->device), cmd, NULL) == 0, "state %d changed", state);
            } else if (!allowed[state][call]) {
                /* Still submitted: nothing to submit, and it records again. */
                uint64_t again = 0;
                EXPECT(call_it(rig, cmd, SUBMIT, &again), ENGINE_RESULT_INVALID_STATE);
                CHECK_OK(gpu_cmd_begin(cmd));
                CHECK_OK(gpu_cmd_end(cmd));
                CHECK(submit_and_wait(gpu_device_get_queue(rig->device), cmd, NULL) == 0, "state %d changed", state);
            } else if (allowed[state][call] && call == SUBMIT) {
                uint64_t again = 0;
                EXPECT(call_it(rig, cmd, SUBMIT, &again), ENGINE_RESULT_INVALID_STATE); /* once only */
                /* GPU-014: waited for before its buffer goes. */
                bool reached = false;
                CHECK_OK(gpu_queue_wait(gpu_device_get_queue(rig->device), value, UINT64_MAX, &reached));
            }
            gpu_command_buffer_destroy(cmd);
        }
    }
    return 0;
}

/* GPU-015, GPU-047, GPU-052: the arguments, checked before the state. */
static int arguments(const Rig *rig, GpuAdapter *adapter) {
    const EngineAllocator *allocator = engine_default_allocator();
    GpuDevice *other = NULL;
    CHECK_OK(gpu_device_create(&other, adapter, allocator));
    GpuTexture *foreign = make_texture(other, allocator, 8, 8, GPU_FORMAT_RGBA8_UNORM, COPY_USAGE);
    GpuBuffer *foreign_buffer = make_buffer(other, allocator, 256);
    GpuTexture *target = make_texture(rig->device, allocator, 8, 8, GPU_FORMAT_RGBA8_UNORM,
                                      GPU_TEXTURE_USAGE_RENDER_TARGET);
    CHECK(foreign && foreign_buffer && target, "resources");
    GpuCommandBuffer *cmd = NULL;
    CHECK_OK(gpu_command_buffer_create(&cmd, rig->device, allocator));

    for (int recording = 0; recording < 2; recording++) {
        const struct {
            GpuTexture *texture;
            int before, after;
        } transitions[] = {
            {NULL, RT, SRC}, {rig->texture, RT, RT}, {rig->texture, GPU_TEXTURE_STATE_NONE, RT},
            {rig->texture, RT, GPU_TEXTURE_STATE_NONE}, {rig->texture, RT, 4}, {rig->texture, -1, RT},
            {rig->texture, GPU_TEXTURE_STATE_PRESENT, RT}, {rig->texture, RT, GPU_TEXTURE_STATE_PRESENT},
            {target, RT, SRC}, {target, SRC, RT}, {foreign, RT, SRC},
        };
        for (size_t i = 0; i < COUNT(transitions); i++) {
            const EngineResult result = gpu_cmd_transition_texture(
                cmd, transitions[i].texture, (GpuTextureState)transitions[i].before,
                (GpuTextureState)transitions[i].after);
            CHECK(result == ENGINE_RESULT_INVALID_ARGUMENT, "transition %u: %s", (unsigned)i,
                  engine_result_name(result));
        }
        const float bad[] = {NAN, INFINITY, -INFINITY};
        for (size_t i = 0; i < COUNT(bad) * 4; i++) {
            GpuRenderPassDesc pass = {rig->texture, {0, 0, 0, 0}};
            pass.clear_color[i % 4] = bad[i / 4];
            EXPECT(gpu_cmd_begin_render_pass(cmd, &pass), ENGINE_RESULT_INVALID_ARGUMENT);
        }
        EXPECT(gpu_cmd_begin_render_pass(cmd, &(GpuRenderPassDesc){0}), ENGINE_RESULT_INVALID_ARGUMENT);
        EXPECT(gpu_cmd_begin_render_pass(cmd, &(GpuRenderPassDesc){foreign, {0}}), ENGINE_RESULT_INVALID_ARGUMENT);
        EXPECT(gpu_cmd_begin_render_pass(cmd, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
        const GpuTextureToBufferCopy from = {foreign, rig->buffer, 0, 0, 0, 1, 1, 256, 0};
        const GpuTextureToBufferCopy to = {rig->texture, foreign_buffer, 0, 0, 0, 1, 1, 256, 0};
        EXPECT(gpu_cmd_copy_texture_to_buffer(cmd, &from), ENGINE_RESULT_INVALID_ARGUMENT);
        EXPECT(gpu_cmd_copy_texture_to_buffer(cmd, &to), ENGINE_RESULT_INVALID_ARGUMENT);
        if (!recording) {
            CHECK_OK(gpu_cmd_begin(cmd));
        }
    }
    CHECK_OK(gpu_cmd_end(cmd));
    uint64_t value = 7;
    EXPECT(gpu_queue_submit(gpu_device_get_queue(other), cmd, &value), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(value == 0, "value not reset");
    value = 7;
    EXPECT(gpu_queue_submit(NULL, cmd, &value), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(value == 0, "value not reset");
    value = 7;
    EXPECT(gpu_queue_submit(gpu_device_get_queue(rig->device), NULL, &value), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(value == 0, "value not reset");
    EXPECT(gpu_queue_submit(gpu_device_get_queue(rig->device), cmd, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_cmd_begin(NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_cmd_end(NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_cmd_end_render_pass(NULL), ENGINE_RESULT_INVALID_ARGUMENT);

    GpuCommandBuffer *none = POISON(GpuCommandBuffer);
    EXPECT(gpu_command_buffer_create(&none, NULL, allocator), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(none == NULL, "out not reset");
    none = POISON(GpuCommandBuffer);
    EXPECT(gpu_command_buffer_create(&none, rig->device, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(none == NULL, "out not reset");
    EXPECT(gpu_command_buffer_create(NULL, rig->device, allocator), ENGINE_RESULT_INVALID_ARGUMENT);
    Tracker tracker = {.fail_at = 1};
    EngineAllocator failing = {tracked_alloc, tracked_free, &tracker};
    none = POISON(GpuCommandBuffer);
    EXPECT(gpu_command_buffer_create(&none, rig->device, &failing), ENGINE_RESULT_OUT_OF_MEMORY);
    CHECK(none == NULL && tracker.allocs == 1, "allocation failure");
    gpu_command_buffer_destroy(NULL);

    gpu_command_buffer_destroy(cmd);
    gpu_texture_destroy(target);
    gpu_buffer_destroy(foreign_buffer);
    gpu_texture_destroy(foreign);
    gpu_device_destroy(other);
    return 0;
}

/* GPU-047: a missing transition is not detected by the engine; validation
 * reports it. Without validation the misuse is not run. */
static int missing_transition(const Rig *rig, GpuTestLog *log, bool validation) {
    if (!validation) {
        printf("missing transition: not run, validation is not active\n");
        return 0;
    }
    GpuTexture *texture = make_texture(rig->device, engine_default_allocator(), 8, 8, GPU_FORMAT_RGBA8_UNORM,
                                       COPY_USAGE);
    CHECK(texture, "texture");
    GpuCommandBuffer *cmd = NULL;
    CHECK_OK(gpu_command_buffer_create(&cmd, rig->device, engine_default_allocator()));
    const uint32_t errors = log->errors; /* reported while recording or at submit */
    CHECK_OK(gpu_cmd_begin(cmd));
    const float black[4] = {0};
    CHECK(clear(cmd, texture, black) == 0, "clear");
    const GpuTextureToBufferCopy copy = {texture, rig->buffer, 0, 0, 0, 8, 8, 256, 0};
    CHECK_OK(gpu_cmd_copy_texture_to_buffer(cmd, &copy));
    CHECK_OK(gpu_cmd_end(cmd));
    CHECK(submit_and_wait(gpu_device_get_queue(rig->device), cmd, NULL) == 0, "submit");
    CHECK(!GPU_TEST_ERROR_RECORDS || log->errors > errors, "validation did not report the missing transition");
    log->errors = errors; /* expected */
    gpu_command_buffer_destroy(cmd);
    gpu_texture_destroy(texture);
    return 0;
}

/* GPU-014: a live command buffer keeps the device. */
static int parent_first(GpuDevice *device, GpuTestLog *log) {
    GpuCommandBuffer *cmd = NULL;
    CHECK_OK(gpu_command_buffer_create(&cmd, device, engine_default_allocator()));
    const uint32_t errors = log->errors;
    gpu_device_destroy(device);
    CHECK(log->errors == errors + GPU_TEST_ERROR_RECORDS, "%u errors logged", (unsigned)(log->errors - errors));
    log->errors = errors; /* expected */
    CHECK_OK(gpu_cmd_begin(cmd));
    CHECK_OK(gpu_cmd_end(cmd));
    CHECK(submit_and_wait(gpu_device_get_queue(device), cmd, NULL) == 0, "the device still works");
    gpu_command_buffer_destroy(cmd);
    return 0;
}

static int offscreen(GpuAdapter *adapter, GpuTestLog *log, bool validation) {
    const EngineAllocator *allocator = engine_default_allocator();
    GpuDevice *device = NULL;
    CHECK_OK(gpu_device_create(&device, adapter, allocator));
    CHECK(waiting(device) == 0, "waiting");
    CHECK(clear_readback(device, GPU_FORMAT_RGBA8_UNORM) == 0, "RGBA8");
    CHECK(clear_readback(device, GPU_FORMAT_BGRA8_UNORM) == 0, "BGRA8");
    CHECK(copy_bounds(device) == 0, "copy bounds");
    Rig rig = {device, make_texture(device, allocator, 8, 8, GPU_FORMAT_RGBA8_UNORM, COPY_USAGE),
               make_buffer(device, allocator, 2048)};
    CHECK(rig.texture && rig.buffer, "resources");
    CHECK(states(&rig) == 0, "states");
    CHECK(arguments(&rig, adapter) == 0, "arguments");
    CHECK(missing_transition(&rig, log, validation) == 0, "missing transition");
    gpu_buffer_destroy(rig.buffer);
    gpu_texture_destroy(rig.texture);
    CHECK(parent_first(device, log) == 0, "parent first");
    gpu_device_destroy(device);
    return 0;
}

int main(void) {
    GpuTestLog log = {0};
    if (gpu_test_log_init(&log) != 0) {
        return GPU_TEST_FAIL;
    }
    GpuInstance *instance = NULL;
    int status = gpu_test_open(&instance, &log);
    if (status != GPU_TEST_PASS) {
        return status;
    }
    uint32_t tested = 0;
    for (uint32_t i = 0; status == 0 && i < gpu_instance_get_adapter_count(instance); i++) {
        GpuAdapter *adapter = gpu_instance_get_adapter(instance, i);
        bool accepted = false;
        status = gpu_test_probe(adapter, &accepted);
        if (status == 0 && accepted) {
            tested++;
            status = offscreen(adapter, &log, gpu_instance_is_validation_active(instance));
        }
    }
    if (status == 0 && tested == 0) {
        fprintf(stderr, "✗ FAIL: every adapter was refused\n");
        status = GPU_TEST_FAIL;
    }
    gpu_instance_destroy(instance);
    return gpu_test_verdict(&log, status);
}
