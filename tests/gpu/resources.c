/* contract/gpu_resources: buffers and render-target textures (GPU-010, GPU-013
 * .. GPU-015, GPU-040, GPU-041, GPU-045) on the selected backend. Written
 * against gpu/api.h only. */

#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"

#define BUFFER_SIZE 4096u

static const GpuBufferDesc READBACK = {BUFFER_SIZE, GPU_BUFFER_USAGE_COPY_DESTINATION, GPU_MEMORY_READBACK};
static const GpuTextureDesc TARGET = {64, 32, GPU_FORMAT_RGBA8_UNORM,
                                      GPU_TEXTURE_USAGE_RENDER_TARGET | GPU_TEXTURE_USAGE_COPY_SOURCE};

/* Needs no GPU, so it never skips. */
static int arguments(void) {
    const EngineAllocator *allocator = engine_default_allocator();
    GpuBuffer *buffer = POISON(GpuBuffer);
    EXPECT(gpu_buffer_create(&buffer, NULL, allocator, &READBACK), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(buffer == NULL, "out not reset for a NULL device");
    GpuTexture *texture = POISON(GpuTexture);
    EXPECT(gpu_texture_create(&texture, NULL, allocator, &TARGET), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(texture == NULL, "out not reset for a NULL device");
    uint8_t *bytes = POISON(uint8_t);
    EXPECT(gpu_buffer_map(NULL, 0, 1, &bytes), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(bytes == NULL, "out not reset for a NULL buffer");
    gpu_buffer_unmap(NULL);
    gpu_buffer_destroy(NULL);
    gpu_texture_destroy(NULL);
    return 0;
}

static int rejected_buffer(GpuDevice *device, const EngineAllocator *allocator, const GpuBufferDesc *desc,
                           EngineResult expected) {
    GpuBuffer *buffer = POISON(GpuBuffer);
    EXPECT(gpu_buffer_create(&buffer, device, allocator, desc), expected);
    CHECK(buffer == NULL, "out not reset: size %llu, usage 0x%x, memory %d",
          desc ? (unsigned long long)desc->size : 0u, desc ? (unsigned)desc->usage : 0u, desc ? (int)desc->memory : 0);
    return 0;
}

static int rejected_texture(GpuDevice *device, const EngineAllocator *allocator, const GpuTextureDesc *desc,
                            EngineResult expected) {
    GpuTexture *texture = POISON(GpuTexture);
    EXPECT(gpu_texture_create(&texture, device, allocator, desc), expected);
    CHECK(texture == NULL, "out not reset: %ux%u, format %d, usage 0x%x", desc ? (unsigned)desc->width : 0u,
          desc ? (unsigned)desc->height : 0u, desc ? (int)desc->format : 0, desc ? (unsigned)desc->usage : 0u);
    return 0;
}

/* GPU-010: each refusal comes before any allocation. */
static int rejected(GpuDevice *device, const GpuCapabilities *limits) {
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    const EngineAllocator no_alloc = {NULL, tracked_free, &tracker};
    const EngineAllocator no_free = {tracked_alloc, NULL, &tracker};
    const EngineAllocator *bad[] = {NULL, &no_alloc, &no_free};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(rejected_buffer(device, bad[i], &READBACK, ENGINE_RESULT_INVALID_ARGUMENT) == 0, "allocator");
        CHECK(rejected_texture(device, bad[i], &TARGET, ENGINE_RESULT_INVALID_ARGUMENT) == 0, "allocator");
    }
    EXPECT(gpu_buffer_create(NULL, device, &allocator, &READBACK), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_texture_create(NULL, device, &allocator, &TARGET), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(rejected_buffer(device, &allocator, NULL, ENGINE_RESULT_INVALID_ARGUMENT) == 0, "desc");
    CHECK(rejected_texture(device, &allocator, NULL, ENGINE_RESULT_INVALID_ARGUMENT) == 0, "desc");

    const uint64_t max = limits->max_buffer_size;
    const uint32_t copy = GPU_BUFFER_USAGE_COPY_DESTINATION;
    const struct {
        GpuBufferDesc desc;
        EngineResult expected;
    } bad_buffers[] = {
        {{0, copy, GPU_MEMORY_READBACK}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{max + 1, copy, GPU_MEMORY_READBACK}, ENGINE_RESULT_NOT_SUPPORTED},
        {{(uint64_t)UINT32_MAX + max, copy, GPU_MEMORY_READBACK}, ENGINE_RESULT_NOT_SUPPORTED},
        {{UINT64_MAX, copy, GPU_MEMORY_READBACK}, ENGINE_RESULT_NOT_SUPPORTED},
        {{16, 0, GPU_MEMORY_READBACK}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{16, copy, GPU_MEMORY_NONE}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{16, copy, 77}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{16, copy | (1u << 31), GPU_MEMORY_READBACK}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{16, 0, GPU_MEMORY_NONE}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{16, copy, GPU_MEMORY_UPLOAD}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{16, GPU_BUFFER_USAGE_VERTEX, GPU_MEMORY_READBACK}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{16, GPU_BUFFER_USAGE_VERTEX, GPU_MEMORY_NONE}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{16, GPU_BUFFER_USAGE_VERTEX | copy, GPU_MEMORY_UPLOAD}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{16, GPU_BUFFER_USAGE_VERTEX | copy, GPU_MEMORY_READBACK}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{0, GPU_BUFFER_USAGE_VERTEX, GPU_MEMORY_UPLOAD}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{max + 1, GPU_BUFFER_USAGE_VERTEX, GPU_MEMORY_UPLOAD}, ENGINE_RESULT_NOT_SUPPORTED},
        {{UINT64_MAX, GPU_BUFFER_USAGE_VERTEX, GPU_MEMORY_UPLOAD}, ENGINE_RESULT_NOT_SUPPORTED},
        /* INVALID_ARGUMENT comes first (GPU-010). */
        {{UINT64_MAX, 0, GPU_MEMORY_READBACK}, ENGINE_RESULT_INVALID_ARGUMENT},
    };
    for (size_t i = 0; i < sizeof bad_buffers / sizeof bad_buffers[0]; i++) {
        CHECK(rejected_buffer(device, &allocator, &bad_buffers[i].desc, bad_buffers[i].expected) == 0, "buffer %u",
              (unsigned)i);
    }

    const uint32_t side = limits->max_texture_dimension_2d;
    const uint32_t target = GPU_TEXTURE_USAGE_RENDER_TARGET;
    const int32_t rgba = GPU_FORMAT_RGBA8_UNORM;
    const struct {
        GpuTextureDesc desc;
        EngineResult expected;
    } bad_textures[] = {
        {{0, 1, rgba, target}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{1, 0, rgba, target}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{side + 1, 1, rgba, target}, ENGINE_RESULT_NOT_SUPPORTED},
        {{1, side + 1, rgba, target}, ENGINE_RESULT_NOT_SUPPORTED},
        {{UINT32_MAX, 1, rgba, target}, ENGINE_RESULT_NOT_SUPPORTED},
        {{1, UINT32_MAX, rgba, target}, ENGINE_RESULT_NOT_SUPPORTED},
        {{UINT32_MAX, UINT32_MAX, rgba, target}, ENGINE_RESULT_NOT_SUPPORTED},
        {{1, 1, GPU_FORMAT_NONE, target}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{1, 1, 3, target}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{1, 1, -1, target}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{1, 1, rgba, 0}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{1, 1, rgba, GPU_TEXTURE_USAGE_COPY_SOURCE}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{1, 1, rgba, target | (1u << 2)}, ENGINE_RESULT_INVALID_ARGUMENT},
        {{0, UINT32_MAX, rgba, target}, ENGINE_RESULT_INVALID_ARGUMENT},
    };
    for (size_t i = 0; i < sizeof bad_textures / sizeof bad_textures[0]; i++) {
        CHECK(rejected_texture(device, &allocator, &bad_textures[i].desc, bad_textures[i].expected) == 0, "texture %u",
              (unsigned)i);
    }
    CHECK(tracker.allocs == 0, "a rejected call allocated");
    return 0;
}

static uint8_t pattern(uint64_t index) {
    return (uint8_t)(index * 7u + 3u);
}

/* GPU-041: what was written before an unmap is read through the next mapping. */
static int round_trip(GpuDevice *device, uint64_t size) {
    GpuBufferDesc desc = READBACK;
    desc.size = size;
    GpuBuffer *buffer = NULL;
    CHECK_OK(gpu_buffer_create(&buffer, device, engine_default_allocator(), &desc));
    CHECK(buffer != NULL, "no buffer of %llu bytes", (unsigned long long)size);
    uint8_t *bytes = NULL;
    CHECK_OK(gpu_buffer_map(buffer, 0, size, &bytes));
    CHECK(bytes != NULL, "no mapping");
    for (uint64_t i = 0; i < size; i++) {
        bytes[i] = pattern(i);
    }
    gpu_buffer_unmap(buffer);

    const uint64_t offset = size / 3;
    CHECK_OK(gpu_buffer_map(buffer, offset, size - offset, &bytes));
    for (uint64_t i = offset; i < size; i++) {
        CHECK(bytes[i - offset] == pattern(i), "byte %llu of %llu is %u", (unsigned long long)i,
              (unsigned long long)size, (unsigned)bytes[i - offset]);
    }
    gpu_buffer_unmap(buffer);
    gpu_buffer_unmap(buffer); /* unmapped: nothing happens */

    CHECK_OK(gpu_buffer_map(buffer, size - 1, 1, &bytes)); /* the last byte */
    CHECK(bytes[0] == pattern(size - 1), "the last byte");
    gpu_buffer_destroy(buffer); /* mapped: destroy ends the mapping */
    return 0;
}

static int map_ranges(GpuDevice *device) {
    GpuBuffer *buffer = NULL;
    CHECK_OK(gpu_buffer_create(&buffer, device, engine_default_allocator(), &READBACK));
    const struct {
        uint64_t offset, size;
    } outside[] = {
        {0, 0},
        {BUFFER_SIZE, 0},
        {0, BUFFER_SIZE + 1},
        {0, UINT64_MAX},
        {1, BUFFER_SIZE},
        {BUFFER_SIZE, 1},
        {BUFFER_SIZE + 1, 1},
        {1, UINT64_MAX},                 /* the sum wraps to 0 */
        {UINT64_MAX, 1},                 /* and here */
        {UINT64_MAX - 15, 32},           /* wraps to 16, inside the buffer */
        {UINT64_MAX, UINT64_MAX},
    };
    uint8_t *bytes = NULL;
    for (size_t i = 0; i < sizeof outside / sizeof outside[0]; i++) {
        bytes = POISON(uint8_t);
        EXPECT(gpu_buffer_map(buffer, outside[i].offset, outside[i].size, &bytes), ENGINE_RESULT_INVALID_ARGUMENT);
        CHECK(bytes == NULL, "out not reset for range %u", (unsigned)i);
    }
    EXPECT(gpu_buffer_map(buffer, 0, 1, NULL), ENGINE_RESULT_INVALID_ARGUMENT);

    uint8_t *first = NULL;
    CHECK_OK(gpu_buffer_map(buffer, 0, BUFFER_SIZE, &first));
    bytes = POISON(uint8_t);
    EXPECT(gpu_buffer_map(buffer, 0, 1, &bytes), ENGINE_RESULT_INVALID_STATE);
    CHECK(bytes == NULL, "out not reset for a second map");
    bytes = POISON(uint8_t);
    EXPECT(gpu_buffer_map(buffer, 0, 0, &bytes), ENGINE_RESULT_INVALID_ARGUMENT); /* before the state */
    first[0] = 1; /* the first mapping is still valid */
    gpu_buffer_unmap(buffer);
    gpu_buffer_destroy(buffer);
    return 0;
}

static int textures(GpuDevice *device, const GpuCapabilities *limits) {
    const uint32_t side = limits->max_texture_dimension_2d;
    const uint32_t target = GPU_TEXTURE_USAGE_RENDER_TARGET;
    const GpuTextureDesc descs[] = {
        TARGET,
        {1, 1, GPU_FORMAT_RGBA8_UNORM, target},
        {1, 1, GPU_FORMAT_BGRA8_UNORM, target},
        {17, 5, GPU_FORMAT_BGRA8_UNORM, target | GPU_TEXTURE_USAGE_COPY_SOURCE},
        {side, 1, GPU_FORMAT_RGBA8_UNORM, target | GPU_TEXTURE_USAGE_COPY_SOURCE},
        {1, side, GPU_FORMAT_BGRA8_UNORM, target},
    };
    for (size_t i = 0; i < sizeof descs / sizeof descs[0]; i++) {
        GpuTexture *texture = NULL;
        CHECK_OK(gpu_texture_create(&texture, device, engine_default_allocator(), &descs[i]));
        CHECK(texture != NULL, "no texture %u", (unsigned)i);
        gpu_texture_destroy(texture);
    }
    return 0;
}

/* One resource of each kind, made with `allocator`. */
static EngineResult make(GpuDevice *device, const EngineAllocator *allocator, bool texture, void **out) {
    if (texture) {
        GpuTexture *made = POISON(GpuTexture);
        const EngineResult result = gpu_texture_create(&made, device, allocator, &TARGET);
        *out = made;
        return result;
    }
    GpuBuffer *made = POISON(GpuBuffer);
    const EngineResult result = gpu_buffer_create(&made, device, allocator, &READBACK);
    *out = made;
    return result;
}

static void unmake(bool texture, void *object) {
    if (texture) {
        gpu_texture_destroy(object);
    } else {
        gpu_buffer_destroy(object);
    }
}

/* GPU-013: every block goes back, and a failure at any allocation is
 * OUT_OF_MEMORY with nothing left behind. */
static int allocations(GpuDevice *device) {
    for (int kind = 0; kind < 2; kind++) {
        const bool texture = kind == 1;
        Tracker tracker = {0};
        EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
        void *object = NULL;
        CHECK_OK(make(device, &allocator, texture, &object));
        CHECK(tracker.live_count > 0, "the injected allocator holds nothing");
        const uint32_t total = tracker.allocs;
        if (!texture) {
            uint8_t *bytes = NULL;
            CHECK_OK(gpu_buffer_map(object, 0, BUFFER_SIZE, &bytes));
            gpu_buffer_unmap(object);
            CHECK(tracker.allocs == total, "a mapping allocated");
        }
        unmake(texture, object);
        CHECK(tracker.live_count == 0 && tracker.foreign_frees == 0, "%u live", (unsigned)tracker.live_count);

        for (uint32_t fail_at = 1; fail_at <= total; fail_at++) {
            tracker = (Tracker){.fail_at = fail_at};
            EXPECT(make(device, &allocator, texture, &object), ENGINE_RESULT_OUT_OF_MEMORY);
            CHECK(object == NULL, "out not reset when allocation %u fails", (unsigned)fail_at);
            CHECK(tracker.allocs == fail_at, "allocation %u was not reached", (unsigned)fail_at);
            CHECK(tracker.live_count == 0 && tracker.foreign_frees == 0, "allocation %u leaks", (unsigned)fail_at);
        }
        printf("%s: %u allocations, each failed once\n", texture ? "texture" : "buffer", (unsigned)total);
    }
    return 0;
}

/* GPU-014: a device destroyed with a live child logs one ERROR, and both
 * objects still work. */
static int parent_first(GpuAdapter *adapter, GpuTestLog *log) {
    GpuDevice *device = NULL;
    CHECK_OK(gpu_device_create(&device, adapter, engine_default_allocator()));
    for (int kind = 0; kind < 2; kind++) {
        const bool texture = kind == 1;
        void *object = NULL;
        CHECK_OK(make(device, engine_default_allocator(), texture, &object));
        const uint32_t before = log->errors;
        gpu_device_destroy(device);
        CHECK(log->errors == before + GPU_TEST_ERROR_RECORDS, "%u errors logged", (unsigned)(log->errors - before));
        log->errors = before; /* expected */
        if (!texture) {
            uint8_t *bytes = NULL;
            CHECK_OK(gpu_buffer_map(object, 0, BUFFER_SIZE, &bytes));
            bytes[0] = 1;
            gpu_buffer_unmap(object);
        }
        CHECK(textures(device, &(GpuCapabilities){.max_texture_dimension_2d = 64}) == 0, "the device still works");
        unmake(texture, object);
    }
    gpu_device_destroy(device);
    return 0;
}

static int resources(GpuAdapter *adapter, GpuTestLog *log) {
    GpuDevice *device = NULL;
    CHECK_OK(gpu_device_create(&device, adapter, engine_default_allocator()));
    GpuCapabilities limits = {0};
    CHECK_OK(gpu_device_get_capabilities(device, &limits));
    CHECK(rejected(device, &limits) == 0, "rejected");
    const uint64_t sizes[] = {1, 3, 257, BUFFER_SIZE, 1u << 20};
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        CHECK(round_trip(device, sizes[i]) == 0, "round trip");
    }
    CHECK(map_ranges(device) == 0, "map ranges");
    CHECK(textures(device, &limits) == 0, "textures");
    CHECK(allocations(device) == 0, "allocations");
    /* The layer reports here whatever a failed or destroyed resource left. */
    gpu_device_destroy(device);
    return parent_first(adapter, log);
}

int main(void) {
    GpuTestLog log = {0};
    if (arguments() != 0 || gpu_test_log_init(&log) != 0) {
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
            status = resources(adapter, &log);
        }
    }
    if (status == 0 && tested == 0) {
        fprintf(stderr, "✗ FAIL: every adapter was refused\n");
        status = GPU_TEST_FAIL;
    }
    gpu_instance_destroy(instance);
    return gpu_test_verdict(&log, status);
}
