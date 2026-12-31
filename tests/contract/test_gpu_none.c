/* contract/gpu_none: GPU-026, one case per entry point of gpu.md section 10.
 * No object but NULL can exist in this backend, so every function other than the
 * two device-creating ones is called with NULL objects (GPU-014, GPU-015). */

#include <string.h>

#include "src/gpu/api.h"
#include "tests/check.h"

/* A non-NULL address to poison out-pointers with, and to stand in for objects
 * the none backend never dereferences. */
static char poison;
#define POISON(Type) ((Type *)(void *)&poison)

/* The out-pointer is poisoned, the call returns `code`, the out is reset. */
#define EXPECT_OUT(Type, poisoned, reset, call, code) \
    do { \
        Type out = (poisoned); \
        EXPECT(call, code); \
        CHECK(out == (reset), #call " did not reset its out"); \
    } while (0)

typedef struct {
    uint32_t calls;
} AllocCount;

static void *counting_alloc(const EngineAllocator *allocator, size_t size, size_t alignment) {
    (void)size;
    (void)alignment;
    ((AllocCount *)allocator->user_data)->calls++;
    return NULL;
}

static void counting_free(const EngineAllocator *allocator, void *memory) {
    (void)memory;
    ((AllocCount *)allocator->user_data)->calls++;
}

typedef struct {
    uint32_t records;
    int32_t level;
    bool gpu_subsystem;
} LogCapture;

static void capture_write(const EngineLogSink *sink, const EngineLogRecord *record) {
    LogCapture *capture = sink->user_data;
    capture->records++;
    capture->level = (int32_t)record->level;
    capture->gpu_subsystem = strcmp(record->subsystem, "Gpu") == 0;
}

static int instance_create(void) {
    AllocCount count = {0};
    EngineAllocator allocator = {counting_alloc, counting_free, &count};
    EngineAllocator no_alloc = {NULL, counting_free, &count};
    EngineAllocator no_free = {counting_alloc, NULL, &count};
    LogCapture capture = {0};
    EngineLogSink sink = {capture_write, NULL, &capture, ENGINE_LOG_LEVEL_TRACE};
    EngineLogger logger;
    CHECK_OK(engine_log_init(&logger, ENGINE_LOG_LEVEL_TRACE));
    CHECK_OK(engine_log_add_sink(&logger, &sink));

    EXPECT(gpu_instance_create(NULL, &allocator, &logger, 0), ENGINE_RESULT_INVALID_ARGUMENT);
    const EngineAllocator *bad_allocators[] = {NULL, &no_alloc, &no_free};
    for (size_t i = 0; i < sizeof bad_allocators / sizeof bad_allocators[0]; i++) {
        EXPECT_OUT(GpuInstance *, POISON(GpuInstance), NULL,
                   gpu_instance_create(&out, bad_allocators[i], &logger, 0), ENGINE_RESULT_INVALID_ARGUMENT);
    }
    const uint32_t bad_flags[] = {GPU_INSTANCE_VALIDATION << 1, UINT32_MAX};
    for (size_t i = 0; i < sizeof bad_flags / sizeof bad_flags[0]; i++) {
        EXPECT_OUT(GpuInstance *, POISON(GpuInstance), NULL,
                   gpu_instance_create(&out, &allocator, &logger, bad_flags[i]), ENGINE_RESULT_INVALID_ARGUMENT);
    }
    CHECK(capture.records == 0, "a rejected argument logged %u records", (unsigned)capture.records);

    EXPECT_OUT(GpuInstance *, POISON(GpuInstance), NULL,
               gpu_instance_create(&out, &allocator, &logger, GPU_INSTANCE_VALIDATION), ENGINE_RESULT_NOT_SUPPORTED);
    /* LOG-INV-13: a build whose compile gate is above WARN has no call site. */
    const uint32_t expected = ENGINE_LOG_COMPILE_MIN_LEVEL <= ENGINE_LOG_LEVEL_WARN ? 1 : 0;
    CHECK(capture.records == expected, "GPU-021: %u records, expected %u", (unsigned)capture.records,
          (unsigned)expected);
    CHECK(expected == 0 || (capture.level == ENGINE_LOG_LEVEL_WARN && capture.gpu_subsystem),
          "record is not a Gpu warning");
    EXPECT_OUT(GpuInstance *, POISON(GpuInstance), NULL,
               gpu_instance_create(&out, &allocator, NULL, 0), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(count.calls == 0, "GPU-026: allocator called %u times", (unsigned)count.calls);
    engine_log_shutdown(&logger);
    return 0;
}

static int instance_destroy(void) {
    gpu_instance_destroy(NULL);
    return 0;
}

static int instance_is_validation_active(void) {
    CHECK(!gpu_instance_is_validation_active(NULL), "expected false");
    return 0;
}

static int instance_get_adapter_count(void) {
    CHECK(gpu_instance_get_adapter_count(NULL) == 0, "expected 0");
    return 0;
}

static int instance_get_adapter(void) {
    CHECK(gpu_instance_get_adapter(NULL, 0) == NULL, "expected NULL");
    CHECK(gpu_instance_get_adapter(NULL, UINT32_MAX) == NULL, "expected NULL");
    return 0;
}

static int adapter_get_info(void) {
    GpuAdapterInfo info;
    memset(&info, 0xAB, sizeof info);
    EXPECT(gpu_adapter_get_info(NULL, &info), ENGINE_RESULT_INVALID_ARGUMENT);
    for (size_t i = 0; i < sizeof info.name; i++) {
        CHECK(info.name[i] == 0, "name[%zu] not zeroed", i);
    }
    CHECK(info.vendor_id == 0 && info.device_id == 0 && info.type == 0 && info.reserved == 0 &&
          info.dedicated_memory == 0 && info.shared_memory == 0, "info not zeroed");
    EXPECT(gpu_adapter_get_info(NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int device_create(void) {
    AllocCount count = {0};
    EngineAllocator allocator = {counting_alloc, counting_free, &count};
    EngineAllocator no_alloc = {NULL, counting_free, &count};
    GpuAdapter *adapter = POISON(GpuAdapter);

    EXPECT(gpu_device_create(NULL, adapter, &allocator), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT_OUT(GpuDevice *, POISON(GpuDevice), NULL,
               gpu_device_create(&out, NULL, &allocator), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT_OUT(GpuDevice *, POISON(GpuDevice), NULL,
               gpu_device_create(&out, adapter, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT_OUT(GpuDevice *, POISON(GpuDevice), NULL,
               gpu_device_create(&out, adapter, &no_alloc), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT_OUT(GpuDevice *, POISON(GpuDevice), NULL,
               gpu_device_create(&out, adapter, &allocator), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(count.calls == 0, "GPU-026: allocator called %u times", (unsigned)count.calls);
    return 0;
}

static int device_destroy(void) {
    gpu_device_destroy(NULL);
    return 0;
}

static int device_get_capabilities(void) {
    GpuCapabilities caps = {UINT64_MAX, UINT32_MAX, UINT32_MAX};
    EXPECT(gpu_device_get_capabilities(NULL, &caps), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(caps.max_buffer_size == 0 && caps.max_texture_dimension_2d == 0 && caps.flags == 0, "caps not zeroed");
    EXPECT(gpu_device_get_capabilities(NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int device_can_present(void) {
    EXPECT_OUT(bool, true, false, gpu_device_can_present(NULL, NULL, &out), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_device_can_present(NULL, NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int device_get_queue(void) {
    CHECK(gpu_device_get_queue(NULL) == NULL, "expected NULL");
    return 0;
}

/* A create function: NULL parent is INVALID_ARGUMENT, with *out reset. */
#define EXPECT_NO_OBJECT(Type, call) \
    EXPECT_OUT(Type *, POISON(Type), NULL, call, ENGINE_RESULT_INVALID_ARGUMENT)

static int buffer_create(void) {
    GpuBufferDesc desc = {1, GPU_BUFFER_USAGE_COPY_DESTINATION, GPU_MEMORY_READBACK};
    EXPECT_NO_OBJECT(GpuBuffer, gpu_buffer_create(&out, NULL, engine_default_allocator(), &desc));
    EXPECT(gpu_buffer_create(NULL, NULL, NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int buffer_destroy(void) {
    gpu_buffer_destroy(NULL);
    return 0;
}

static int buffer_map(void) {
    EXPECT_OUT(uint8_t *, POISON(uint8_t), NULL, gpu_buffer_map(NULL, 0, 1, &out), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_buffer_map(NULL, 0, 1, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int buffer_unmap(void) {
    gpu_buffer_unmap(NULL);
    return 0;
}

static int texture_create(void) {
    GpuTextureDesc desc = {1, 1, GPU_FORMAT_RGBA8_UNORM, GPU_TEXTURE_USAGE_RENDER_TARGET};
    EXPECT_NO_OBJECT(GpuTexture, gpu_texture_create(&out, NULL, engine_default_allocator(), &desc));
    EXPECT(gpu_texture_create(NULL, NULL, NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int texture_destroy(void) {
    gpu_texture_destroy(NULL);
    return 0;
}

static int command_buffer_create(void) {
    EXPECT_NO_OBJECT(GpuCommandBuffer, gpu_command_buffer_create(&out, NULL, engine_default_allocator()));
    EXPECT(gpu_command_buffer_create(NULL, NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int command_buffer_destroy(void) {
    gpu_command_buffer_destroy(NULL);
    return 0;
}

static int cmd_begin(void) {
    EXPECT(gpu_cmd_begin(NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int cmd_end(void) {
    EXPECT(gpu_cmd_end(NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int cmd_transition_texture(void) {
    EXPECT(gpu_cmd_transition_texture(NULL, NULL, GPU_TEXTURE_STATE_RENDER_TARGET, GPU_TEXTURE_STATE_COPY_SOURCE),
           ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int cmd_begin_render_pass(void) {
    GpuRenderPassDesc desc = {0};
    EXPECT(gpu_cmd_begin_render_pass(NULL, &desc), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int cmd_end_render_pass(void) {
    EXPECT(gpu_cmd_end_render_pass(NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int cmd_copy_texture_to_buffer(void) {
    GpuTextureToBufferCopy copy = {0};
    EXPECT(gpu_cmd_copy_texture_to_buffer(NULL, &copy), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int shader_create(void) {
    static const uint8_t code[4] = {0};
    const GpuShaderDesc desc = {code, sizeof code, GPU_SHADER_FORMAT_SPIRV, GPU_SHADER_STAGE_VERTEX};
    EXPECT_NO_OBJECT(GpuShader, gpu_shader_create(&out, NULL, engine_default_allocator(), &desc));
    EXPECT(gpu_shader_create(NULL, NULL, NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int shader_destroy(void) {
    gpu_shader_destroy(NULL);
    return 0;
}

static int graphics_pipeline_create(void) {
    const GpuGraphicsPipelineDesc desc = {0};
    EXPECT_NO_OBJECT(GpuPipeline, gpu_graphics_pipeline_create(&out, NULL, engine_default_allocator(), &desc));
    EXPECT(gpu_graphics_pipeline_create(NULL, NULL, NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int pipeline_destroy(void) {
    gpu_pipeline_destroy(NULL);
    return 0;
}

static int cmd_bind_pipeline(void) {
    EXPECT(gpu_cmd_bind_pipeline(NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int cmd_bind_vertex_buffer(void) {
    EXPECT(gpu_cmd_bind_vertex_buffer(NULL, NULL, 0), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int cmd_draw(void) {
    EXPECT(gpu_cmd_draw(NULL, 3), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int queue_submit(void) {
    EXPECT_OUT(uint64_t, UINT64_MAX, 0, gpu_queue_submit(NULL, NULL, &out), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_queue_submit(NULL, NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int queue_wait(void) {
    EXPECT_OUT(bool, true, false, gpu_queue_wait(NULL, 0, 0, &out), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_queue_wait(NULL, 0, 0, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int surface_create(void) {
    EXPECT_NO_OBJECT(GpuSurface, gpu_surface_create(&out, NULL, engine_default_allocator(), NULL));
    EXPECT(gpu_surface_create(NULL, NULL, NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int surface_destroy(void) {
    gpu_surface_destroy(NULL);
    return 0;
}

static int swapchain_create(void) {
    EXPECT_NO_OBJECT(GpuSwapchain, gpu_swapchain_create(&out, NULL, engine_default_allocator(), NULL));
    EXPECT(gpu_swapchain_create(NULL, NULL, NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int swapchain_destroy(void) {
    gpu_swapchain_destroy(NULL);
    return 0;
}

static int swapchain_configure(void) {
    EXPECT(gpu_swapchain_configure(NULL, 1, 1), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int swapchain_get_info(void) {
    GpuSwapchainInfo info = {UINT32_MAX, UINT32_MAX, GPU_FORMAT_BGRA8_UNORM};
    EXPECT(gpu_swapchain_get_info(NULL, &info), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(info.width == 0 && info.height == 0 && info.format == GPU_FORMAT_NONE, "info not zeroed");
    EXPECT(gpu_swapchain_get_info(NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int swapchain_acquire(void) {
    GpuTexture *texture = POISON(GpuTexture);
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_READY;
    EXPECT(gpu_swapchain_acquire(NULL, &texture, &status), ENGINE_RESULT_INVALID_ARGUMENT);
    CHECK(texture == NULL && status == GPU_SWAPCHAIN_STATUS_NONE, "outs not reset");
    EXPECT(gpu_swapchain_acquire(NULL, NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

static int swapchain_present(void) {
    EXPECT_OUT(GpuSwapchainStatus, GPU_SWAPCHAIN_STATUS_READY, GPU_SWAPCHAIN_STATUS_NONE,
               gpu_swapchain_present(NULL, &out), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_swapchain_present(NULL, NULL), ENGINE_RESULT_INVALID_ARGUMENT);
    return 0;
}

#define CASE(fn) {"gpu_" #fn, fn}

int main(void) {
    const TestCase tests[] = {
        CASE(instance_create), CASE(instance_destroy), CASE(instance_is_validation_active),
        CASE(instance_get_adapter_count), CASE(instance_get_adapter), CASE(adapter_get_info),
        CASE(device_create), CASE(device_destroy), CASE(device_get_capabilities),
        CASE(device_can_present), CASE(device_get_queue), CASE(buffer_create),
        CASE(buffer_destroy), CASE(buffer_map), CASE(buffer_unmap),
        CASE(texture_create), CASE(texture_destroy), CASE(command_buffer_create),
        CASE(command_buffer_destroy), CASE(cmd_begin), CASE(cmd_end),
        CASE(cmd_transition_texture), CASE(cmd_begin_render_pass), CASE(cmd_end_render_pass),
        CASE(cmd_copy_texture_to_buffer), CASE(queue_submit), CASE(queue_wait),
        CASE(surface_create), CASE(surface_destroy), CASE(swapchain_create),
        CASE(swapchain_destroy), CASE(swapchain_configure), CASE(swapchain_get_info),
        CASE(swapchain_acquire), CASE(swapchain_present), CASE(shader_create),
        CASE(shader_destroy), CASE(graphics_pipeline_create), CASE(pipeline_destroy),
        CASE(cmd_bind_pipeline), CASE(cmd_bind_vertex_buffer), CASE(cmd_draw),
    };
    return RUN_TESTS(tests);
}
