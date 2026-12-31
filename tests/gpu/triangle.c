/* contract/gpu_triangle: shaders, the pipeline, binding and drawing, through the
 * GPU API only (GPU-101 .. GPU-124). The shaders are SPIR-V, so an adapter
 * without that format gets no draw; part 2's Vulkan backend is the only one. */

#include <stddef.h>

#include "tests/gpu/gpu_test.h"
#include "tests/gpu/tracker.h"

#include "tests/gpu/shaders/triangle.frag.spv.h"
#include "tests/gpu/shaders/triangle.vert.spv.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

#define SIDE 64u
#define ROW  (SIDE * 4u) /* a multiple of GPU_COPY_ROW_ALIGNMENT */
#define SIZE (ROW * SIDE)

#define RT  GPU_TEXTURE_STATE_RENDER_TARGET
#define SRC GPU_TEXTURE_STATE_COPY_SOURCE

typedef struct {
    float position[2], colour[3];
} Vertex;

#define CYAN 0.0f, 1.0f, 1.0f
static const Vertex VERTICES[] = {
    /* 0: the upper left half-quadrant, clockwise on the target. */
    {{-1, 1}, {CYAN}}, {{0, 1}, {CYAN}}, {{-1, 0}, {CYAN}},
    /* 3: the lower right one, clockwise. */
    {{1, -1}, {CYAN}}, {{0, -1}, {CYAN}}, {{1, 0}, {CYAN}},
    /* 6: the upper left one, counter-clockwise. */
    {{-1, 1}, {CYAN}}, {{-1, 0}, {CYAN}}, {{0, 1}, {CYAN}},
};

static const uint8_t CLEAR_RGBA[4] = {255, 0, 0, 255};
static const uint8_t FRONT_RGBA[4] = {0, 255, 255, 255};
static const uint8_t BACK_RGBA[4] = {255, 0, 255, 255};

static const GpuVertexAttribute ATTRIBUTES[] = {
    {1, GPU_VERTEX_FORMAT_FLOAT32X3, offsetof(Vertex, colour)},
    {0, GPU_VERTEX_FORMAT_FLOAT32X2, offsetof(Vertex, position)},
};

typedef struct {
    GpuDevice *device;
    GpuShader *vertex, *fragment;
    GpuPipeline *rgba, *bgra;
    GpuBuffer *vertices, *readback;
    GpuTexture *target;
    GpuCommandBuffer *cmd;
} Rig;

static EngineResult create_shader(GpuShader **out, GpuDevice *device, const void *code, size_t size,
                                  GpuShaderStage stage) {
    const GpuShaderDesc desc = {code, size, GPU_SHADER_FORMAT_SPIRV, (int32_t)stage};
    return gpu_shader_create(out, device, engine_default_allocator(), &desc);
}

static GpuGraphicsPipelineDesc pipeline_desc(const Rig *rig, GpuFormat format) {
    return (GpuGraphicsPipelineDesc){.vertex_shader = rig->vertex,
                                     .fragment_shader = rig->fragment,
                                     .attributes = ATTRIBUTES,
                                     .attribute_count = COUNT(ATTRIBUTES),
                                     .vertex_stride = sizeof(Vertex),
                                     .color_format = (int32_t)format};
}

static GpuBuffer *upload(GpuDevice *device, const void *bytes, uint64_t size) {
    const GpuBufferDesc desc = {size, GPU_BUFFER_USAGE_VERTEX, GPU_MEMORY_UPLOAD};
    GpuBuffer *buffer = NULL;
    uint8_t *mapped = NULL;
    if (gpu_buffer_create(&buffer, device, engine_default_allocator(), &desc) != ENGINE_RESULT_SUCCESS ||
        gpu_buffer_map(buffer, 0, size, &mapped) != ENGINE_RESULT_SUCCESS) {
        gpu_buffer_destroy(buffer);
        return NULL;
    }
    memcpy(mapped, bytes, (size_t)size);
    gpu_buffer_unmap(buffer);
    return buffer;
}

static GpuTexture *target_of(GpuDevice *device, GpuFormat format) {
    const GpuTextureDesc desc = {SIDE, SIDE, (int32_t)format,
                                 GPU_TEXTURE_USAGE_RENDER_TARGET | GPU_TEXTURE_USAGE_COPY_SOURCE};
    GpuTexture *texture = NULL;
    return gpu_texture_create(&texture, device, engine_default_allocator(), &desc) == ENGINE_RESULT_SUCCESS
               ? texture
               : NULL;
}

static int begin_pass(GpuCommandBuffer *cmd, GpuTexture *target) {
    const GpuRenderPassDesc pass = {target, {1, 0, 0, 1}};
    CHECK_OK(gpu_cmd_begin_render_pass(cmd, &pass));
    return 0;
}

/* One submission: a pass that draws `count` vertices from `offset`, then the
 * copy of the target into the readback buffer. */
static int render(const Rig *rig, GpuTexture *target, GpuPipeline *pipeline, uint64_t offset, uint32_t count) {
    uint8_t *bytes = NULL;
    CHECK_OK(gpu_buffer_map(rig->readback, 0, SIZE, &bytes));
    memset(bytes, 0x5A, SIZE);
    gpu_buffer_unmap(rig->readback);

    CHECK_OK(gpu_cmd_begin(rig->cmd));
    CHECK(begin_pass(rig->cmd, target) == 0, "pass");
    CHECK_OK(gpu_cmd_bind_pipeline(rig->cmd, pipeline));
    CHECK_OK(gpu_cmd_bind_vertex_buffer(rig->cmd, rig->vertices, offset));
    CHECK_OK(gpu_cmd_draw(rig->cmd, count));
    CHECK_OK(gpu_cmd_end_render_pass(rig->cmd));
    CHECK_OK(gpu_cmd_transition_texture(rig->cmd, target, RT, SRC));
    const GpuTextureToBufferCopy copy = {target, rig->readback, 0, 0, 0, SIDE, SIDE, ROW, 0};
    CHECK_OK(gpu_cmd_copy_texture_to_buffer(rig->cmd, &copy));
    CHECK_OK(gpu_cmd_transition_texture(rig->cmd, target, SRC, RT));
    CHECK_OK(gpu_cmd_end(rig->cmd));
    uint64_t value = 0;
    GpuQueue *queue = gpu_device_get_queue(rig->device);
    CHECK_OK(gpu_queue_submit(queue, rig->cmd, &value));
    bool reached = false;
    CHECK_OK(gpu_queue_wait(queue, value, UINT64_MAX, &reached));
    CHECK(reached, "not reached");
    return 0;
}

/* Pixels far from every edge (GPU-124): inside and outside the upper left
 * triangle, and their point reflections for the lower right one. */
static const uint32_t INSIDE[][2] = {{2, 2}, {8, 8}, {24, 3}, {3, 24}, {14, 14}};
static const uint32_t OUTSIDE[][2] = {{30, 30}, {40, 8}, {8, 40}, {60, 4}, {4, 60}, {36, 2}, {2, 36}};

static int check_pixel(const uint8_t *bytes, uint32_t x, uint32_t y, const uint8_t rgba[4], bool bgra) {
    const uint8_t *p = bytes + (size_t)y * ROW + (size_t)x * 4;
    const uint8_t expected[4] = {rgba[bgra ? 2 : 0], rgba[1], rgba[bgra ? 0 : 2], rgba[3]};
    CHECK(memcmp(p, expected, 4) == 0, "pixel %u,%u is %u,%u,%u,%u, expected %u,%u,%u,%u", (unsigned)x,
          (unsigned)y, p[0], p[1], p[2], p[3], expected[0], expected[1], expected[2], expected[3]);
    return 0;
}

/* The upper left triangle is `upper`, the lower right one `lower`. */
static int check_image(const Rig *rig, bool bgra, const uint8_t upper[4], const uint8_t lower[4]) {
    uint8_t *bytes = NULL;
    CHECK_OK(gpu_buffer_map(rig->readback, 0, SIZE, &bytes));
    int status = 0;
    for (size_t i = 0; status == 0 && i < COUNT(INSIDE); i++) {
        status = check_pixel(bytes, INSIDE[i][0], INSIDE[i][1], upper, bgra) ||
                 check_pixel(bytes, SIDE - 1 - INSIDE[i][0], SIDE - 1 - INSIDE[i][1], lower, bgra);
    }
    for (size_t i = 0; status == 0 && i < COUNT(OUTSIDE); i++) {
        status = check_pixel(bytes, OUTSIDE[i][0], OUTSIDE[i][1], CLEAR_RGBA, bgra);
    }
    gpu_buffer_unmap(rig->readback);
    return status;
}

static int drawing(const Rig *rig) {
    /* GPU-113: row 0 is the top. GPU-112: the clockwise triangle is the front. */
    CHECK(render(rig, rig->target, rig->rgba, 0, 3) == 0, "render");
    CHECK(check_image(rig, false, FRONT_RGBA, CLEAR_RGBA) == 0, "one triangle");
    /* GPU-112: the other winding covers the same pixels, as a back face. */
    CHECK(render(rig, rig->target, rig->rgba, 6 * sizeof(Vertex), 3) == 0, "render");
    CHECK(check_image(rig, false, BACK_RGBA, CLEAR_RGBA) == 0, "counter-clockwise");
    /* Two triangles, and vertex 0 at the bound offset. */
    CHECK(render(rig, rig->target, rig->rgba, 0, 6) == 0, "render");
    CHECK(check_image(rig, false, FRONT_RGBA, FRONT_RGBA) == 0, "two triangles");
    CHECK(render(rig, rig->target, rig->rgba, 3 * sizeof(Vertex), 3) == 0, "render");
    CHECK(check_image(rig, false, CLEAR_RGBA, FRONT_RGBA) == 0, "offset");

    GpuTexture *bgra = target_of(rig->device, GPU_FORMAT_BGRA8_UNORM);
    CHECK(bgra, "target");
    CHECK(render(rig, bgra, rig->bgra, 0, 3) == 0, "render");
    CHECK(check_image(rig, true, FRONT_RGBA, CLEAR_RGBA) == 0, "BGRA8");
    gpu_texture_destroy(bgra);
    return 0;
}

static int wide_position(const Rig *rig) {
    /* A wider position format: the shader takes its first two components. */
    static const float wide[3][7] = {{-1, 1, 0, 1, CYAN}, {0, 1, 0, 1, CYAN}, {-1, 0, 0, 1, CYAN}};
    static const GpuVertexAttribute attributes[] = {{0, GPU_VERTEX_FORMAT_FLOAT32X4, 0},
                                                    {1, GPU_VERTEX_FORMAT_FLOAT32X3, 16}};
    GpuGraphicsPipelineDesc desc = pipeline_desc(rig, GPU_FORMAT_RGBA8_UNORM);
    desc.attributes = attributes;
    desc.vertex_stride = sizeof wide[0];
    Rig other = *rig;
    other.vertices = upload(rig->device, wide, sizeof wide);
    GpuPipeline *pipeline = NULL;
    CHECK_OK(gpu_graphics_pipeline_create(&pipeline, rig->device, engine_default_allocator(), &desc));
    CHECK(other.vertices, "buffer");
    CHECK(render(&other, rig->target, pipeline, 0, 3) == 0, "render");
    CHECK(check_image(rig, false, FRONT_RGBA, CLEAR_RGBA) == 0, "FLOAT32X4");
    gpu_pipeline_destroy(pipeline);
    gpu_buffer_destroy(other.vertices);
    return 0;
}

/* --- Malformed shaders (GPU-101, GPU-102) ------------------------------- */

#define OP(count, code) (((uint32_t)(count) << 16) | (code))
#define MAIN            0x6e69616du /* "main" */

/* A minimal vertex shader; the indices name what the cases change. */
static const uint32_t MODULE[] = {
    0x07230203, 0x00010000, 0, 8, 0,         /*  0: header */
    OP(2, 17), 1,                            /*  5: OpCapability Shader */
    OP(3, 14), 0, 1,                         /*  7: OpMemoryModel */
    OP(5, 15), 0, 1, MAIN, 0,                /* 10: OpEntryPoint Vertex %1 "main" */
    OP(2, 19), 2,                            /* 15: OpTypeVoid */
    OP(3, 33), 3, 2,                         /* 17: OpTypeFunction */
    OP(5, 54), 2, 1, 0, 3,                   /* 20: OpFunction */
    OP(2, 248), 4,                           /* 25 */
    OP(1, 253),                              /* 27 */
    OP(1, 56),                               /* 28: OpFunctionEnd */
};
#define WORDS COUNT(MODULE)

/* Creates a vertex shader from `size` bytes, and expects `code` and no object
 * on failure. */
static int expect_shader(const Rig *rig, const void *bytes, size_t size, GpuShaderStage stage, EngineResult code) {
    GpuShader *shader = POISON(GpuShader);
    const EngineResult result = create_shader(&shader, rig->device, bytes, size, stage);
    CHECK(result == code, "%s, expected %s", engine_result_name(result), engine_result_name(code));
    CHECK(code == ENGINE_RESULT_SUCCESS ? shader && shader != POISON(GpuShader) : !shader, "out");
    if (code == ENGINE_RESULT_SUCCESS) {
        gpu_shader_destroy(shader);
    }
    return 0;
}

static int malformed_words(const Rig *rig) {
    const EngineResult ia = ENGINE_RESULT_INVALID_ARGUMENT, ns = ENGINE_RESULT_NOT_SUPPORTED;
    const GpuShaderStage vertex = GPU_SHADER_STAGE_VERTEX;
    /* The module itself is good, so each case fails for its one change. */
    CHECK(expect_shader(rig, MODULE, sizeof MODULE, vertex, ENGINE_RESULT_SUCCESS) == 0, "minimal module");

    for (size_t words = 1; words < WORDS; words++) { /* in an exact-size block, for ASan */
        uint32_t *cut = engine_alloc(engine_default_allocator(), words * 4, 4);
        CHECK(cut, "allocation");
        memcpy(cut, MODULE, words * 4);
        const int status = expect_shader(rig, cut, words * 4, vertex, ia);
        engine_free(engine_default_allocator(), cut);
        CHECK(status == 0, "truncated to %u words", (unsigned)words);
    }

    const struct {
        const char *name;
        size_t at;
        uint32_t word;
        EngineResult expected;
    } patches[] = {
        {"wrong magic", 0, 0xdeadbeef, ia},
        {"swapped magic", 0, 0x03022307, ia},
        {"version 0", 1, 0, ns},
        {"version 1.6", 1, 0x00010600, ENGINE_RESULT_SUCCESS},
        {"version 1.7", 1, 0x00010700, ns},
        {"version low byte", 1, 0x00010001, ns},
        {"version high byte", 1, 0x01010000, ns},
        {"word count 0", 5, OP(0, 17), ia},
        {"word count past the end", 28, OP(2, 56), ia},
        {"huge word count", 5, OP(0xffff, 17), ia},
        {"short capability", 27, OP(1, 17), ia},
        {"short entry point", 27, OP(1, 15), ia},
        {"short function", 27, OP(1, 54), ia},
        {"short variable", 27, OP(1, 59), ia},
        {"no entry point", 10, OP(5, 5), ia}, /* an OpName instead */
        {"compute entry point", 11, 5, ia},
        {"fragment entry point", 11, 4, ia},
        {"unterminated name", 14, MAIN, ia},
        {"undefined entry function", 12, 7, ia},
        {"function not closed", 28, OP(1, 253), ia},
        {"foreign capability", 6, 10, ns}, /* Float64 */
    };
    for (size_t i = 0; i < COUNT(patches); i++) {
        uint32_t words[WORDS];
        memcpy(words, MODULE, sizeof words);
        words[patches[i].at] = patches[i].word;
        CHECK(expect_shader(rig, words, sizeof words, vertex, patches[i].expected) == 0, "%s", patches[i].name);
    }
    CHECK(expect_shader(rig, MODULE, sizeof MODULE, GPU_SHADER_STAGE_FRAGMENT, ia) == 0, "wrong stage");

    /* Instructions added before the word at `at`. */
    const struct {
        const char *name;
        size_t at, count;
        uint32_t words[10];
        EngineResult expected;
    } inserts[] = {
        {"two entry points", 15, 5, {OP(5, 15), 0, 1, MAIN, 0}, ia},
        {"extension", 7, 2, {OP(2, 10), 0x78}, ns},
        {"uniform variable", 20, 4, {OP(4, 59), 5, 6, 2}, ns},
        {"push constant", 20, 4, {OP(4, 59), 5, 6, 9}, ns},
        {"a function inside a function", 25, 5, {OP(5, 54), 2, 5, 0, 3}, ia},
        {"malformed before unsupported", 15, 3, {OP(2, 17), 10, OP(0, 0)}, ia},
    };
    for (size_t i = 0; i < COUNT(inserts); i++) {
        uint32_t words[WORDS + 10];
        const size_t at = inserts[i].at, count = inserts[i].count;
        memcpy(words, MODULE, at * 4);
        memcpy(words + at, inserts[i].words, count * 4);
        memcpy(words + at + count, MODULE + at, (WORDS - at) * 4);
        CHECK(expect_shader(rig, words, (WORDS + count) * 4, vertex, inserts[i].expected) == 0, "%s",
              inserts[i].name);
    }

    uint8_t bytes[sizeof MODULE + 1];
    memcpy(bytes + 1, MODULE, sizeof MODULE);
    CHECK(expect_shader(rig, bytes + 1, sizeof MODULE, vertex, ENGINE_RESULT_SUCCESS) == 0, "odd address");
    CHECK(expect_shader(rig, bytes + 1, sizeof MODULE - 1, vertex, ia) == 0, "one byte short");
    CHECK(expect_shader(rig, bytes + 1, sizeof MODULE - 2, vertex, ia) == 0, "not a multiple of 4");
    return 0;
}

/* GPU-101, steps 1 and 2: none of them calls the allocator. */
static int shader_arguments(const Rig *rig) {
    const EngineResult ia = ENGINE_RESULT_INVALID_ARGUMENT, ns = ENGINE_RESULT_NOT_SUPPORTED;
    Tracker tracker = {0};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    const uint8_t *good = (const uint8_t *)MODULE;
    static const uint8_t damaged[3] = {1, 2, 3};
    const int32_t spirv = GPU_SHADER_FORMAT_SPIRV, vertex = GPU_SHADER_STAGE_VERTEX;
    const struct {
        const char *name;
        GpuShaderDesc desc;
        EngineResult expected;
    } cases[] = {
        {"NULL code", {NULL, sizeof MODULE, spirv, vertex}, ia},
        {"empty", {good, 0, spirv, vertex}, ia},
        {"format none", {good, sizeof MODULE, GPU_SHADER_FORMAT_NONE, vertex}, ia},
        {"format unknown", {good, sizeof MODULE, 4, vertex}, ia},
        {"format negative", {good, sizeof MODULE, -1, vertex}, ia},
        {"stage none", {good, sizeof MODULE, spirv, GPU_SHADER_STAGE_NONE}, ia},
        {"stage unknown", {good, sizeof MODULE, spirv, 3}, ia},
        {"DXIL", {good, sizeof MODULE, GPU_SHADER_FORMAT_DXIL, vertex}, ns},
        {"metallib", {good, sizeof MODULE, GPU_SHADER_FORMAT_METALLIB, vertex}, ns},
        {"damaged DXIL", {damaged, sizeof damaged, GPU_SHADER_FORMAT_DXIL, vertex}, ns},
        {"damaged metallib", {damaged, sizeof damaged, GPU_SHADER_FORMAT_METALLIB, vertex}, ns},
        {"too large", {good, (size_t)GPU_SHADER_MAX_SIZE + 1, spirv, vertex}, ns},
        {"SIZE_MAX", {good, SIZE_MAX, spirv, vertex}, ns},
        {"truncated", {good, 8, spirv, vertex}, ia},
    };
    for (size_t i = 0; i < COUNT(cases); i++) {
        GpuShader *shader = POISON(GpuShader);
        const EngineResult result = gpu_shader_create(&shader, rig->device, &allocator, &cases[i].desc);
        CHECK(result == cases[i].expected && !shader, "%s: %s", cases[i].name, engine_result_name(result));
    }
    CHECK(tracker.allocs == 0, "%u allocations", (unsigned)tracker.allocs);

    const GpuShaderDesc desc = {good, sizeof MODULE, spirv, vertex};
    GpuShader *shader = POISON(GpuShader);
    EXPECT(gpu_shader_create(&shader, NULL, &allocator, &desc), ia);
    CHECK(!shader, "out");
    shader = POISON(GpuShader);
    EXPECT(gpu_shader_create(&shader, rig->device, NULL, &desc), ia);
    CHECK(!shader, "out");
    shader = POISON(GpuShader);
    EXPECT(gpu_shader_create(&shader, rig->device, &allocator, NULL), ia);
    CHECK(!shader, "out");
    EXPECT(gpu_shader_create(NULL, rig->device, &allocator, &desc), ia);
    gpu_shader_destroy(NULL);

    /* Every allocation can fail, and what was built is released (GPU-013). */
    EngineResult result = ENGINE_RESULT_OUT_OF_MEMORY;
    uint32_t failures = 0;
    while (result == ENGINE_RESULT_OUT_OF_MEMORY && failures < TRACK_CAPACITY) {
        tracker = (Tracker){.fail_at = failures + 1};
        shader = POISON(GpuShader);
        result = gpu_shader_create(&shader, rig->device, &allocator, &desc);
        if (result == ENGINE_RESULT_OUT_OF_MEMORY) {
            CHECK(!shader && tracker.live_count == 0, "partial shader");
            failures++;
        }
    }
    CHECK(result == ENGINE_RESULT_SUCCESS && failures > 0, "%u failures", (unsigned)failures);
    gpu_shader_destroy(shader);
    CHECK(tracker.live_count == 0 && tracker.foreign_frees == 0, "shader leaks");
    return 0;
}

/* --- Invalid layouts and pipeline arguments (GPU-110, GPU-111) ---------- */

/* `expected` for this description; no object unless it succeeds. */
static int expect_pipeline(const Rig *rig, const GpuGraphicsPipelineDesc *desc, EngineResult expected) {
    GpuPipeline *pipeline = POISON(GpuPipeline);
    const EngineResult result =
        gpu_graphics_pipeline_create(&pipeline, rig->device, engine_default_allocator(), desc);
    CHECK(result == expected, "%s, expected %s", engine_result_name(result), engine_result_name(expected));
    CHECK(expected == ENGINE_RESULT_SUCCESS ? pipeline && pipeline != POISON(GpuPipeline) : !pipeline, "out");
    if (expected == ENGINE_RESULT_SUCCESS) {
        gpu_pipeline_destroy(pipeline);
    }
    return 0;
}

static int layouts(const Rig *rig, GpuDevice *foreign) {
    const EngineResult ia = ENGINE_RESULT_INVALID_ARGUMENT, ok = ENGINE_RESULT_SUCCESS;
    const int32_t x2 = GPU_VERTEX_FORMAT_FLOAT32X2, x3 = GPU_VERTEX_FORMAT_FLOAT32X3,
                  x4 = GPU_VERTEX_FORMAT_FLOAT32X4;
    const struct {
        const char *name;
        GpuVertexAttribute second; /* beside position at location 0, offset 0 */
        uint32_t stride;
        EngineResult expected;
    } cases[] = {
        {"the reference", {1, x3, 8}, 20, ok},
        {"largest stride", {1, x3, 8}, 2048, ok},
        {"ends at the largest stride", {1, x4, 2032}, 2048, ok},
        {"stride too large", {1, x3, 8}, 2052, ia},
        {"stride not a multiple of 4", {1, x3, 8}, 22, ia},
        {"stride 0", {1, x3, 8}, 0, ia},
        {"stride 4", {1, x3, 0}, 4, ia},
        {"offset not a multiple of 4", {1, x3, 6}, 20, ia},
        {"attribute past the stride", {1, x3, 12}, 20, ia},
        {"offset past the stride", {1, x3, 24}, 20, ia},
        {"offset that wraps", {1, x3, UINT32_MAX - 3}, 20, ia},
        {"format none", {1, GPU_VERTEX_FORMAT_NONE, 8}, 20, ia},
        {"format unknown", {1, 4, 8}, 20, ia},
        {"location 16", {16, x3, 8}, 20, ia},
        {"repeated location", {0, x3, 8}, 20, ia},
    };
    GpuGraphicsPipelineDesc desc = pipeline_desc(rig, GPU_FORMAT_RGBA8_UNORM);
    for (size_t i = 0; i < COUNT(cases); i++) {
        const GpuVertexAttribute attributes[] = {{0, x2, 0}, cases[i].second};
        desc.attributes = attributes;
        desc.vertex_stride = cases[i].stride;
        CHECK(expect_pipeline(rig, &desc, cases[i].expected) == 0, "%s", cases[i].name);
    }

    /* 16 attributes up to location 15; the shader reads only two of them. */
    GpuVertexAttribute many[GPU_VERTEX_MAX_ATTRIBUTES + 1];
    for (uint32_t i = 0; i < COUNT(many); i++) {
        many[i] = (GpuVertexAttribute){i % GPU_VERTEX_MAX_ATTRIBUTES, x3, 0};
    }
    desc.attributes = many;
    desc.vertex_stride = 12;
    desc.attribute_count = GPU_VERTEX_MAX_ATTRIBUTES;
    CHECK(expect_pipeline(rig, &desc, ok) == 0, "16 attributes");
    desc.attribute_count = GPU_VERTEX_MAX_ATTRIBUTES + 1;
    CHECK(expect_pipeline(rig, &desc, ia) == 0, "17 attributes");
    desc.attribute_count = UINT32_MAX;
    CHECK(expect_pipeline(rig, &desc, ia) == 0, "UINT32_MAX attributes");
    desc.attribute_count = 0;
    CHECK(expect_pipeline(rig, &desc, ia) == 0, "no attributes");

    GpuShader *foreign_vertex = NULL;
    CHECK_OK(create_shader(&foreign_vertex, foreign, triangle_vert_spv, sizeof triangle_vert_spv,
                           GPU_SHADER_STAGE_VERTEX));
    const GpuGraphicsPipelineDesc good = pipeline_desc(rig, GPU_FORMAT_RGBA8_UNORM);
    GpuGraphicsPipelineDesc bad[9];
    for (size_t i = 0; i < COUNT(bad); i++) {
        bad[i] = good;
    }
    bad[0].vertex_shader = NULL;
    bad[1].fragment_shader = NULL;
    bad[2].vertex_shader = rig->fragment;
    bad[3].fragment_shader = rig->vertex;
    bad[4].vertex_shader = foreign_vertex;
    bad[5].attributes = NULL;
    bad[6].color_format = GPU_FORMAT_NONE;
    bad[7].color_format = 3;
    bad[8].reserved = 1;
    for (size_t i = 0; i < COUNT(bad); i++) {
        CHECK(expect_pipeline(rig, &bad[i], ia) == 0, "bad description %u", (unsigned)i);
    }
    gpu_shader_destroy(foreign_vertex);
    CHECK(expect_pipeline(rig, NULL, ia) == 0, "NULL description");
    EXPECT(gpu_graphics_pipeline_create(NULL, rig->device, engine_default_allocator(), &good), ia);
    GpuPipeline *pipeline = POISON(GpuPipeline);
    EXPECT(gpu_graphics_pipeline_create(&pipeline, NULL, engine_default_allocator(), &good), ia);
    CHECK(!pipeline, "out");
    pipeline = POISON(GpuPipeline);
    EXPECT(gpu_graphics_pipeline_create(&pipeline, rig->device, NULL, &good), ia);
    CHECK(!pipeline, "out");
    Tracker tracker = {.fail_at = 1};
    EngineAllocator allocator = {tracked_alloc, tracked_free, &tracker};
    pipeline = POISON(GpuPipeline);
    EXPECT(gpu_graphics_pipeline_create(&pipeline, rig->device, &allocator, &good), ENGINE_RESULT_OUT_OF_MEMORY);
    CHECK(!pipeline && tracker.allocs == 1, "allocation failure");
    tracker = (Tracker){0};
    CHECK_OK(gpu_graphics_pipeline_create(&pipeline, rig->device, &allocator, &good));
    gpu_pipeline_destroy(pipeline);
    CHECK(tracker.allocs > 0 && tracker.live_count == 0 && tracker.foreign_frees == 0, "pipeline leaks");
    gpu_pipeline_destroy(NULL);
    return 0;
}

/* --- Binding and drawing (GPU-121 .. GPU-123) --------------------------- */

static int binding(const Rig *rig, GpuDevice *foreign) {
    const EngineResult ia = ENGINE_RESULT_INVALID_ARGUMENT, is = ENGINE_RESULT_INVALID_STATE;
    GpuCommandBuffer *cmd = rig->cmd;
    const uint64_t size = sizeof VERTICES;
    GpuBuffer *three = upload(rig->device, VERTICES, 3 * sizeof(Vertex));
    GpuBuffer *elsewhere = upload(foreign, VERTICES, size);
    CHECK(three && elsewhere, "buffers");
    /* The same shaders' pipeline with a larger stride: two vertices fit in three. */
    GpuGraphicsPipelineDesc desc = pipeline_desc(rig, GPU_FORMAT_RGBA8_UNORM);
    desc.vertex_stride = 2 * sizeof(Vertex);
    GpuPipeline *sparse = NULL;
    CHECK_OK(gpu_graphics_pipeline_create(&sparse, rig->device, engine_default_allocator(), &desc));

    /* Before recording and before a pass. */
    for (int recording = 0; recording < 2; recording++) {
        EXPECT(gpu_cmd_bind_pipeline(cmd, rig->rgba), is);
        EXPECT(gpu_cmd_bind_pipeline(cmd, rig->bgra), is); /* the format needs the pass */
        EXPECT(gpu_cmd_bind_vertex_buffer(cmd, three, 0), is);
        EXPECT(gpu_cmd_draw(cmd, 3), is);
        EXPECT(gpu_cmd_draw(cmd, UINT32_MAX), is); /* a multiple of 3 */
        EXPECT(gpu_cmd_draw(cmd, 0), ia);          /* the count comes first */
        EXPECT(gpu_cmd_draw(cmd, 4), ia);
        if (!recording) {
            CHECK_OK(gpu_cmd_begin(cmd));
        }
    }

    CHECK(begin_pass(cmd, rig->target) == 0, "pass");
    EXPECT(gpu_cmd_draw(cmd, 3), is); /* nothing bound */
    EXPECT(gpu_cmd_bind_vertex_buffer(cmd, three, 0), ENGINE_RESULT_SUCCESS);
    EXPECT(gpu_cmd_draw(cmd, 3), is); /* no pipeline */
    EXPECT(gpu_cmd_bind_pipeline(cmd, rig->bgra), ia);
    EXPECT(gpu_cmd_draw(cmd, 3), is); /* and none was bound */
    CHECK_OK(gpu_cmd_bind_pipeline(cmd, rig->rgba)); /* after the buffer */
    CHECK_OK(gpu_cmd_draw(cmd, 3));
    EXPECT(gpu_cmd_draw(cmd, 1), ia);
    EXPECT(gpu_cmd_draw(cmd, 6), ia); /* the last fitting count and three more */
    EXPECT(gpu_cmd_draw(cmd, UINT32_MAX), ia);

    CHECK_OK(gpu_cmd_bind_vertex_buffer(cmd, three, sizeof(Vertex))); /* replaces */
    EXPECT(gpu_cmd_draw(cmd, 3), ia);
    CHECK_OK(gpu_cmd_bind_vertex_buffer(cmd, three, 3 * sizeof(Vertex) - 4));
    EXPECT(gpu_cmd_draw(cmd, 3), ia);
    EXPECT(gpu_cmd_bind_vertex_buffer(cmd, three, 3 * sizeof(Vertex)), ia);
    EXPECT(gpu_cmd_bind_vertex_buffer(cmd, three, UINT64_MAX - 3), ia);
    EXPECT(gpu_cmd_bind_vertex_buffer(cmd, three, 2), ia);
    EXPECT(gpu_cmd_bind_vertex_buffer(cmd, rig->readback, 0), ia); /* no VERTEX usage */
    EXPECT(gpu_cmd_bind_vertex_buffer(cmd, elsewhere, 0), ia);
    EXPECT(gpu_cmd_bind_vertex_buffer(cmd, NULL, 0), ia);
    EXPECT(gpu_cmd_bind_pipeline(cmd, NULL), ia);
    EXPECT(gpu_cmd_bind_vertex_buffer(NULL, three, 0), ia);
    EXPECT(gpu_cmd_bind_pipeline(NULL, rig->rgba), ia);
    EXPECT(gpu_cmd_draw(NULL, 3), ia);

    CHECK_OK(gpu_cmd_bind_vertex_buffer(cmd, three, 0));
    CHECK_OK(gpu_cmd_draw(cmd, 3));
    CHECK_OK(gpu_cmd_bind_pipeline(cmd, sparse));
    EXPECT(gpu_cmd_draw(cmd, 3), ia); /* GPU-123: the new stride counts */
    CHECK_OK(gpu_cmd_end_render_pass(cmd));

    /* GPU-121: bindings end with the pass. */
    EXPECT(gpu_cmd_draw(cmd, 3), is);
    CHECK(begin_pass(cmd, rig->target) == 0, "second pass");
    EXPECT(gpu_cmd_draw(cmd, 3), is);
    CHECK_OK(gpu_cmd_bind_pipeline(cmd, rig->rgba));
    EXPECT(gpu_cmd_draw(cmd, 3), is);
    CHECK_OK(gpu_cmd_end_render_pass(cmd));
    CHECK_OK(gpu_cmd_end(cmd));
    EXPECT(gpu_cmd_bind_pipeline(cmd, rig->rgba), is);
    EXPECT(gpu_cmd_draw(cmd, 3), is);

    /* A copy needs a destination with that usage. */
    CHECK_OK(gpu_cmd_begin(cmd));
    CHECK_OK(gpu_cmd_transition_texture(cmd, rig->target, RT, SRC));
    const GpuTextureToBufferCopy copy = {rig->target, three, 0, 0, 0, 1, 1, ROW, 0};
    EXPECT(gpu_cmd_copy_texture_to_buffer(cmd, &copy), ia);
    CHECK_OK(gpu_cmd_transition_texture(cmd, rig->target, SRC, RT));
    CHECK_OK(gpu_cmd_end(cmd));

    gpu_pipeline_destroy(sparse);
    gpu_buffer_destroy(elsewhere);
    gpu_buffer_destroy(three);
    return 0;
}

/* GPU-040, GPU-041: the pair of part 2. */
static int upload_memory(const Rig *rig) {
    const GpuBufferDesc desc = {1, GPU_BUFFER_USAGE_VERTEX, GPU_MEMORY_UPLOAD};
    GpuBuffer *buffer = NULL;
    CHECK_OK(gpu_buffer_create(&buffer, rig->device, engine_default_allocator(), &desc));
    gpu_buffer_destroy(buffer);
    uint8_t pattern[300];
    for (size_t i = 0; i < sizeof pattern; i++) {
        pattern[i] = (uint8_t)(i * 7 + 1);
    }
    buffer = upload(rig->device, pattern, sizeof pattern);
    CHECK(buffer, "buffer");
    uint8_t *bytes = NULL;
    CHECK_OK(gpu_buffer_map(buffer, 1, sizeof pattern - 1, &bytes));
    CHECK(memcmp(bytes, pattern + 1, sizeof pattern - 1) == 0, "the bytes changed");
    gpu_buffer_unmap(buffer);
    gpu_buffer_destroy(buffer);
    return 0;
}

/* GPU-014: a live shader or pipeline keeps the device. */
static int parent_first(Rig *rig, GpuTestLog *log) {
    CHECK_OK(create_shader(&rig->vertex, rig->device, triangle_vert_spv, sizeof triangle_vert_spv,
                           GPU_SHADER_STAGE_VERTEX));
    for (int round = 0; round < 2; round++) {
        const uint32_t errors = log->errors;
        gpu_device_destroy(rig->device);
        CHECK(log->errors == errors + GPU_TEST_ERROR_RECORDS, "%u errors logged", (unsigned)(log->errors - errors));
        log->errors = errors; /* expected */
        if (round == 0) {
            gpu_shader_destroy(rig->vertex);
            gpu_pipeline_destroy(rig->rgba);
            CHECK_OK(create_shader(&rig->vertex, rig->device, triangle_vert_spv, sizeof triangle_vert_spv,
                                   GPU_SHADER_STAGE_VERTEX));
            CHECK_OK(create_shader(&rig->fragment, rig->device, triangle_frag_spv, sizeof triangle_frag_spv,
                                   GPU_SHADER_STAGE_FRAGMENT));
            const GpuGraphicsPipelineDesc desc = pipeline_desc(rig, GPU_FORMAT_RGBA8_UNORM);
            CHECK_OK(gpu_graphics_pipeline_create(&rig->rgba, rig->device, engine_default_allocator(), &desc));
            gpu_shader_destroy(rig->vertex);
            gpu_shader_destroy(rig->fragment);
        }
    }
    /* Round 1 left only the pipeline. */
    gpu_pipeline_destroy(rig->rgba);
    return 0;
}

static int triangle(GpuAdapter *adapter, GpuTestLog *log) {
    Rig rig = {0};
    GpuDevice *foreign = NULL;
    CHECK_OK(gpu_device_create(&rig.device, adapter, engine_default_allocator()));
    CHECK_OK(gpu_device_create(&foreign, adapter, engine_default_allocator()));
    GpuCapabilities capabilities = {0};
    CHECK_OK(gpu_device_get_capabilities(rig.device, &capabilities));
    CHECK(capabilities.flags & GPU_CAPABILITY_SHADER_SPIRV, "flags 0x%x", (unsigned)capabilities.flags);

    CHECK_OK(create_shader(&rig.vertex, rig.device, triangle_vert_spv, sizeof triangle_vert_spv,
                           GPU_SHADER_STAGE_VERTEX));
    CHECK_OK(create_shader(&rig.fragment, rig.device, triangle_frag_spv, sizeof triangle_frag_spv,
                           GPU_SHADER_STAGE_FRAGMENT));
    CHECK(malformed_words(&rig) == 0, "malformed shaders");
    CHECK(shader_arguments(&rig) == 0, "shader arguments");
    CHECK(layouts(&rig, foreign) == 0, "layouts");

    GpuGraphicsPipelineDesc desc = pipeline_desc(&rig, GPU_FORMAT_RGBA8_UNORM);
    CHECK_OK(gpu_graphics_pipeline_create(&rig.rgba, rig.device, engine_default_allocator(), &desc));
    desc.color_format = GPU_FORMAT_BGRA8_UNORM;
    CHECK_OK(gpu_graphics_pipeline_create(&rig.bgra, rig.device, engine_default_allocator(), &desc));
    rig.vertices = upload(rig.device, VERTICES, sizeof VERTICES);
    const GpuBufferDesc readback = {SIZE, GPU_BUFFER_USAGE_COPY_DESTINATION, GPU_MEMORY_READBACK};
    CHECK_OK(gpu_buffer_create(&rig.readback, rig.device, engine_default_allocator(), &readback));
    rig.target = target_of(rig.device, GPU_FORMAT_RGBA8_UNORM);
    CHECK(rig.vertices && rig.target, "resources");
    CHECK_OK(gpu_command_buffer_create(&rig.cmd, rig.device, engine_default_allocator()));
    /* GPU-103: the pipelines outlive their shaders. */
    gpu_shader_destroy(rig.vertex);
    gpu_shader_destroy(rig.fragment);
    CHECK(drawing(&rig) == 0, "drawing");

    CHECK_OK(create_shader(&rig.vertex, rig.device, triangle_vert_spv, sizeof triangle_vert_spv,
                           GPU_SHADER_STAGE_VERTEX));
    CHECK_OK(create_shader(&rig.fragment, rig.device, triangle_frag_spv, sizeof triangle_frag_spv,
                           GPU_SHADER_STAGE_FRAGMENT));
    CHECK(wide_position(&rig) == 0, "wide position");
    CHECK(binding(&rig, foreign) == 0, "binding");
    CHECK(upload_memory(&rig) == 0, "upload memory");
    gpu_shader_destroy(rig.vertex);
    gpu_shader_destroy(rig.fragment);

    gpu_command_buffer_destroy(rig.cmd);
    gpu_texture_destroy(rig.target);
    gpu_buffer_destroy(rig.readback);
    gpu_buffer_destroy(rig.vertices);
    gpu_pipeline_destroy(rig.bgra);
    CHECK(parent_first(&rig, log) == 0, "parent first");
    gpu_device_destroy(foreign);
    gpu_device_destroy(rig.device);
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
            status = triangle(adapter, &log);
        }
    }
    if (status == 0 && tested == 0) {
        fprintf(stderr, "✗ FAIL: every adapter was refused\n");
        status = GPU_TEST_FAIL;
    }
    gpu_instance_destroy(instance);
    return gpu_test_verdict(&log, status);
}
