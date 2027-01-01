#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "shaders/triangle_spv.h"
#include "src/core/engine.h"
#include "src/core/logging.h"
#include "src/gpu/api.h"
#include "src/platform/api.h"

/* Loop wait timeouts (#45), used after an iteration that presented nothing
 * (GPU-089): TICK_NS is about 60 Hz; IDLE_NS applies while the framebuffer is
 * 0x0 (minimized). */
#define TICK_NS 16700000u
#define IDLE_NS 100000000u

/* NAYLA_FRAME_LIMIT ends the run after that many frames, for CI: presented
 * frames, or loop iterations while there is no GPU. Unset: run until the window
 * is closed. Otherwise decimal digits only, 1 to FRAME_LIMIT_MAX; anything
 * else, empty included, ends the program with status 1 before it opens
 * anything. */
#define FRAME_LIMIT_MAX 1000000u

#ifdef NDEBUG
#define INSTANCE_FLAGS 0u
#else
#define INSTANCE_FLAGS GPU_INSTANCE_VALIDATION
#endif

#define TRY(call)                              \
    do {                                       \
        const EngineResult try_result = (call); \
        if (try_result != ENGINE_RESULT_SUCCESS) { \
            return try_result;                 \
        }                                      \
    } while (0)

/* The environment is untrusted: the bound is checked at each digit, so the
 * value cannot wrap. 0 in *out means no limit. */
static bool parse_frame_limit(const char *text, uint32_t *out) {
    *out = 0;
    if (!text) {
        return true;
    }
    uint32_t value = 0;
    for (; *text != '\0'; text++) {
        if (*text < '0' || *text > '9') {
            return false;
        }
        value = value * 10 + (uint32_t)(*text - '0');
        if (value > FRAME_LIMIT_MAX) {
            return false;
        }
    }
    *out = value;
    return value != 0;
}

typedef struct {
    float position[2], colour[3];
} Vertex;

/* Clockwise on the target, which is the front face (GPU-112); y is up. */
static const Vertex TRIANGLE[] = {
    {{0.0f, 0.5f}, {1.0f, 0.0f, 0.0f}},
    {{0.5f, -0.5f}, {0.0f, 1.0f, 0.0f}},
    {{-0.5f, -0.5f}, {0.0f, 0.0f, 1.0f}},
};
#define TRIANGLE_VERTICES ((uint32_t)(sizeof TRIANGLE / sizeof TRIANGLE[0]))

/* Everything the triangle needs. All zero: no GPU. */
typedef struct {
    GpuInstance *instance;
    GpuSurface *surface;
    GpuDevice *device;
    GpuSwapchain *swapchain;
    GpuBuffer *vertices;
    GpuPipeline *pipeline;
    GpuCommandBuffer *cmd;
    uint64_t submitted;     /* the value of cmd's last submission, or 0 */
    uint32_t width, height; /* last passed to configure (GPU-089); 0: none */
    int32_t format;         /* the pipeline's GpuFormat */
    bool reconfigure;
} Gpu;

/* False, with nothing destroyed, when the last submission may still be running
 * (GPU-014). A lost device (NOT_SUPPORTED, GPU-061) runs nothing. */
static bool gpu_close(Gpu *gpu) {
    if (gpu->submitted != 0) {
        bool reached = false;
        const EngineResult waited =
            gpu_queue_wait(gpu_device_get_queue(gpu->device), gpu->submitted, UINT64_MAX, &reached);
        if (waited != ENGINE_RESULT_NOT_SUPPORTED && (waited != ENGINE_RESULT_SUCCESS || !reached)) {
            return false;
        }
    }
    gpu_swapchain_destroy(gpu->swapchain);
    gpu_command_buffer_destroy(gpu->cmd);
    gpu_pipeline_destroy(gpu->pipeline);
    gpu_buffer_destroy(gpu->vertices);
    gpu_device_destroy(gpu->device);
    gpu_surface_destroy(gpu->surface);
    gpu_instance_destroy(gpu->instance);
    *gpu = (Gpu){0};
    return true;
}

/* The first adapter whose device takes the shaders and presents to the surface
 * (GPU-031, GPU-071); NOT_SUPPORTED when none does. */
static EngineResult gpu_pick_device(Gpu *gpu) {
    for (uint32_t i = 0; i < gpu_instance_get_adapter_count(gpu->instance); i++) {
        const EngineResult created = gpu_device_create(&gpu->device, gpu_instance_get_adapter(gpu->instance, i),
                                                       engine_default_allocator());
        if (created == ENGINE_RESULT_NOT_SUPPORTED) {
            continue;
        }
        TRY(created);
        GpuCapabilities capabilities;
        bool presents = false;
        TRY(gpu_device_get_capabilities(gpu->device, &capabilities));
        TRY(gpu_device_can_present(gpu->device, gpu->surface, &presents));
        if (presents && (capabilities.flags & GPU_CAPABILITY_SHADER_SPIRV) != 0) {
            return ENGINE_RESULT_SUCCESS;
        }
        gpu_device_destroy(gpu->device);
        gpu->device = NULL;
    }
    return ENGINE_RESULT_NOT_SUPPORTED;
}

/* On failure the caller releases what was made with gpu_close. */
static EngineResult gpu_open(Gpu *gpu, const PlatformWindow *window, const EngineLogger *logger) {
    const EngineAllocator *allocator = engine_default_allocator();
    const EngineResult created = gpu_instance_create(&gpu->instance, allocator, logger, INSTANCE_FLAGS);
    /* The two forms of "no adapter was obtained" (ADR-013 Decision 5), which
     * integration/app_triangle may skip on, and nothing else. */
    if (created == ENGINE_RESULT_NOT_SUPPORTED ||
        (created == ENGINE_RESULT_SUCCESS && gpu_instance_get_adapter_count(gpu->instance) == 0)) {
        ENGINE_LOG_WARN(logger, "App", "No GPU adapter was obtained");
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    TRY(created);
    TRY(gpu_surface_create(&gpu->surface, gpu->instance, allocator, window));
    TRY(gpu_pick_device(gpu));

    const GpuBufferDesc desc = {sizeof TRIANGLE, GPU_BUFFER_USAGE_VERTEX, GPU_MEMORY_UPLOAD};
    uint8_t *mapped = NULL;
    TRY(gpu_buffer_create(&gpu->vertices, gpu->device, allocator, &desc));
    TRY(gpu_buffer_map(gpu->vertices, 0, sizeof TRIANGLE, &mapped));
    memcpy(mapped, TRIANGLE, sizeof TRIANGLE);
    gpu_buffer_unmap(gpu->vertices);

    TRY(gpu_command_buffer_create(&gpu->cmd, gpu->device, allocator));
    return gpu_swapchain_create(&gpu->swapchain, gpu->device, allocator, gpu->surface);
}

static EngineResult gpu_build_pipeline(Gpu *gpu, int32_t format) {
    static const GpuVertexAttribute attributes[] = {
        {0, GPU_VERTEX_FORMAT_FLOAT32X2, offsetof(Vertex, position)},
        {1, GPU_VERTEX_FORMAT_FLOAT32X3, offsetof(Vertex, colour)},
    };
    const EngineAllocator *allocator = engine_default_allocator();
    const GpuShaderDesc vertex_desc = {(const uint8_t *)triangle_vert_spv, triangle_vert_spv_size,
                                       GPU_SHADER_FORMAT_SPIRV, GPU_SHADER_STAGE_VERTEX};
    const GpuShaderDesc fragment_desc = {(const uint8_t *)triangle_frag_spv, triangle_frag_spv_size,
                                         GPU_SHADER_FORMAT_SPIRV, GPU_SHADER_STAGE_FRAGMENT};
    gpu_pipeline_destroy(gpu->pipeline);
    gpu->pipeline = NULL;

    GpuShader *vertex = NULL;
    GpuShader *fragment = NULL;
    EngineResult result = gpu_shader_create(&vertex, gpu->device, allocator, &vertex_desc);
    if (result == ENGINE_RESULT_SUCCESS) {
        result = gpu_shader_create(&fragment, gpu->device, allocator, &fragment_desc);
    }
    if (result == ENGINE_RESULT_SUCCESS) {
        const GpuGraphicsPipelineDesc desc = {.vertex_shader = vertex,
                                              .fragment_shader = fragment,
                                              .attributes = attributes,
                                              .attribute_count = 2,
                                              .vertex_stride = sizeof(Vertex),
                                              .color_format = format};
        result = gpu_graphics_pipeline_create(&gpu->pipeline, gpu->device, allocator, &desc);
        gpu->format = format;
    }
    /* GPU-103: the pipeline does not need them. */
    gpu_shader_destroy(fragment);
    gpu_shader_destroy(vertex);
    return result;
}

static EngineResult gpu_record(Gpu *gpu, GpuTexture *image) {
    const GpuRenderPassDesc pass = {image, {0.05f, 0.05f, 0.08f, 1.0f}};
    TRY(gpu_cmd_begin(gpu->cmd));
    TRY(gpu_cmd_transition_texture(gpu->cmd, image, GPU_TEXTURE_STATE_PRESENT, GPU_TEXTURE_STATE_RENDER_TARGET));
    TRY(gpu_cmd_begin_render_pass(gpu->cmd, &pass));
    TRY(gpu_cmd_bind_pipeline(gpu->cmd, gpu->pipeline));
    TRY(gpu_cmd_bind_vertex_buffer(gpu->cmd, gpu->vertices, 0));
    TRY(gpu_cmd_draw(gpu->cmd, TRIANGLE_VERTICES));
    TRY(gpu_cmd_end_render_pass(gpu->cmd));
    TRY(gpu_cmd_transition_texture(gpu->cmd, image, GPU_TEXTURE_STATE_RENDER_TARGET, GPU_TEXTURE_STATE_PRESENT));
    return gpu_cmd_end(gpu->cmd);
}

/* One frame of GPU-089 at a framebuffer size that is not 0x0. *presented is true
 * only when present reports READY: RECONFIGURE may have shown nothing (GPU-083),
 * and SKIPPED or a RECONFIGURE from acquire gave no image. */
static EngineResult gpu_frame(Gpu *gpu, uint32_t width, uint32_t height, bool *presented) {
    *presented = false;
    if (gpu->reconfigure || width != gpu->width || height != gpu->height) {
        TRY(gpu_swapchain_configure(gpu->swapchain, width, height));
        gpu->width = width;
        gpu->height = height;
        gpu->reconfigure = false;
        GpuSwapchainInfo info;
        TRY(gpu_swapchain_get_info(gpu->swapchain, &info));
        /* Configure waited for every submission (GPU-081), so the old pipeline
         * is free. A surface without area has no images and no format. */
        if (info.width != 0 && info.format != gpu->format) {
            TRY(gpu_build_pipeline(gpu, info.format));
        }
    }

    GpuTexture *image = NULL;
    GpuSwapchainStatus status = GPU_SWAPCHAIN_STATUS_NONE;
    TRY(gpu_swapchain_acquire(gpu->swapchain, &image, &status));
    if (status != GPU_SWAPCHAIN_STATUS_READY) {
        gpu->reconfigure = status == GPU_SWAPCHAIN_STATUS_RECONFIGURE;
        return ENGINE_RESULT_SUCCESS;
    }

    GpuQueue *queue = gpu_device_get_queue(gpu->device);
    if (gpu->submitted != 0) { /* one command buffer: one frame in flight */
        bool reached = false;
        TRY(gpu_queue_wait(queue, gpu->submitted, UINT64_MAX, &reached));
    }
    TRY(gpu_record(gpu, image));
    TRY(gpu_queue_submit(queue, gpu->cmd, &gpu->submitted));
    TRY(gpu_swapchain_present(gpu->swapchain, &status));
    gpu->reconfigure = status == GPU_SWAPCHAIN_STATUS_RECONFIGURE;
    *presented = status == GPU_SWAPCHAIN_STATUS_READY;
    return ENGINE_RESULT_SUCCESS;
}

/* Lifecycle follows PLATFORM-083 exactly:
 *   engine_log_init -> add sink -> set context source (PLATFORM-026)
 *   -> engine_init -> platform_init -> platform_window_create -> gpu -> loop
 *   -> gpu shutdown -> platform_window_destroy -> platform_shutdown -> engine_shutdown
 *   -> engine_log_shutdown
 * Each failure jumps to the label that releases what was already acquired;
 * the labels fall through in reverse acquisition order, so no path leaks. */
int main(void) {
    /* The logger is the outermost resource and lives on the stack (CORE-LOG-082).
     * It is the only resource whose failure cannot be reported through itself. */
    EngineLogger logger;
    EngineResult err = engine_log_init(&logger, ENGINE_LOG_LEVEL_INFO);
    if (err != ENGINE_RESULT_SUCCESS) {
        fprintf(stderr, "Failed to initialize logger (%s)\n", engine_result_name(err));
        return 1;
    }

    uint32_t frame_limit = 0;
    Engine *engine = NULL;
    Platform *platform = NULL;
    PlatformWindow *window = NULL;
    bool ok = false;   /* set only by a clean close; any failure keeps it false */

    /* CORE-LOG-050/052: the console sink is the only output. Without it no
     * record can be shown, so this one failure is reported on stderr. */
    err = engine_log_add_sink(&logger, engine_console_log_sink());
    if (err != ENGINE_RESULT_SUCCESS) {
        fprintf(stderr, "Failed to add console sink (%s)\n", engine_result_name(err));
        goto release_logger;
    }

    /* PLATFORM-026: installed before any Platform exists, so records carry real
     * timestamps and thread ids from the first line on. */
    err = engine_log_set_context_source(&logger, platform_log_time_source,
                                        platform_log_thread_id_source, NULL);
    if (err != ENGINE_RESULT_SUCCESS) {
        ENGINE_LOG_ERROR(&logger, "App", "Failed to install log context sources (%s)", engine_result_name(err));
        goto release_logger;
    }

    if (!parse_frame_limit(getenv("NAYLA_FRAME_LIMIT"), &frame_limit)) {
        ENGINE_LOG_ERROR(&logger, "App", "NAYLA_FRAME_LIMIT must be a whole number from 1 to %u", FRAME_LIMIT_MAX);
        goto release_logger;
    }

    err = engine_init(&engine, NULL, &logger);
    if (err != ENGINE_RESULT_SUCCESS) {
        ENGINE_LOG_ERROR(&logger, "App", "Failed to initialize engine (%s)", engine_result_name(err));
        goto release_logger;
    }

    err = platform_init(&platform, NULL, &logger);
    if (err == ENGINE_RESULT_NOT_SUPPORTED) {
        ENGINE_LOG_ERROR(&logger, "App", "No window system is available on this platform (%s); the application cannot run",
                         engine_result_name(err));
        goto release_engine;
    }
    if (err != ENGINE_RESULT_SUCCESS) {
        ENGINE_LOG_ERROR(&logger, "App", "Failed to initialize platform (%s)", engine_result_name(err));
        goto release_engine;
    }

    const PlatformWindowDesc desc = {
        .title  = "Nayla Game Engine",
        .width  = 1280,
        .height = 720,
        .flags  = PLATFORM_WINDOW_RESIZABLE,
    };
    err = platform_window_create(&window, platform, NULL, &desc);
    if (err != ENGINE_RESULT_SUCCESS) {
        ENGINE_LOG_ERROR(&logger, "App", "Failed to create window (%s)", engine_result_name(err));
        goto release_platform;
    }

    /* Without a usable GPU the window and the tick stay. */
    Gpu gpu = {0};
    err = gpu_open(&gpu, window, &logger);
    if (err != ENGINE_RESULT_SUCCESS) {
        gpu_close(&gpu); /* nothing was submitted, so this cannot fail */
        if (err != ENGINE_RESULT_NOT_SUPPORTED) {
            ENGINE_LOG_ERROR(&logger, "App", "Failed to initialize the GPU (%s)", engine_result_name(err));
            goto release_window;
        }
        ENGINE_LOG_WARN(&logger, "App", "No GPU can present (%s); running without a GPU", engine_result_name(err));
    }

    ENGINE_LOG_INFO(&logger, "App", "Window created; running the event loop");
    uint64_t presented = 0;
    uint64_t without_gpu = 0;
    for (;;) {
        platform_pump_events(platform);
        PlatformEvent event;
        while (platform_next_event(platform, &event)) {
            if (event.type == PLATFORM_EVENT_WINDOW_FRAMEBUFFER_RESIZED) {
                ENGINE_LOG_INFO(&logger, "App", "Framebuffer resized to %ux%u", event.width, event.height);
                gpu.reconfigure = true;
            } else if (event.type == PLATFORM_EVENT_WINDOW_CLOSE_REQUESTED) {
                ENGINE_LOG_INFO(&logger, "App", "Window close requested");
            }
        }
        if (platform_window_should_close(window)) {
            ok = true;
            break;
        }
        err = engine_tick(engine);
        if (err != ENGINE_RESULT_SUCCESS) {
            ENGINE_LOG_ERROR(&logger, "App", "Engine tick failed (%s)", engine_result_name(err));
            break;
        }

        uint32_t fb_width = 0;
        uint32_t fb_height = 0;
        err = platform_window_get_framebuffer_size(window, &fb_width, &fb_height);
        if (err != ENGINE_RESULT_SUCCESS) {
            ENGINE_LOG_ERROR(&logger, "App", "Failed to query framebuffer size (%s)", engine_result_name(err));
            break;
        }
        /* A minimized window is 0x0 and is never configured or presented to. */
        const bool minimized = fb_width == 0 || fb_height == 0;
        bool shown = false;
        if (gpu.swapchain && !minimized) {
            err = gpu_frame(&gpu, fb_width, fb_height, &shown);
            /* The surface or device was lost, or the framebuffer is larger
             * than max_texture_dimension_2d (GPU-081). */
            if (err == ENGINE_RESULT_NOT_SUPPORTED) {
                ENGINE_LOG_WARN(&logger, "App", "The GPU stopped presenting (%s); running without a GPU",
                                engine_result_name(err));
                if (!gpu_close(&gpu)) {
                    break; /* reported below */
                }
            } else if (err != ENGINE_RESULT_SUCCESS) {
                ENGINE_LOG_ERROR(&logger, "App", "Failed to draw a frame (%s)", engine_result_name(err));
                break;
            }
        }
        presented += shown;
        without_gpu += !gpu.swapchain;
        if (frame_limit != 0 && presented + without_gpu >= frame_limit) {
            ok = true;
            break;
        }
        /* Present paces the loop (GPU-088); nothing else would block it after an
         * iteration without one (GPU-089, PLATFORM-055). */
        if (!shown) {
            platform_wait_events(platform, minimized ? IDLE_NS : TICK_NS);
        }
    }
    ENGINE_LOG_INFO(&logger, "App", "Presented %llu frames; %llu frames ran without a GPU",
                    (unsigned long long)presented, (unsigned long long)without_gpu);

    if (!gpu_close(&gpu)) {
        /* What is in use stays, and so do the window and platform under its
         * surface (PLATFORM-073): the process exit reclaims them. */
        ENGINE_LOG_ERROR(&logger, "App", "Cannot wait for the GPU; leaving its objects and the window");
        ok = false;
        goto release_engine;
    }
release_window:
    platform_window_destroy(window);
release_platform:
    platform_shutdown(platform);
release_engine:
    err = engine_shutdown(engine);
    if (err != ENGINE_RESULT_SUCCESS) {
        ENGINE_LOG_ERROR(&logger, "App", "Engine shutdown failed (%s)", engine_result_name(err));
        ok = false;
    }
release_logger:
    engine_log_shutdown(&logger);
    return ok ? 0 : 1;
}
