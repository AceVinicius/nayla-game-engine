/* Command and submission entry points of engine_gpu_none (ADR-013 Decision 3):
 * no command buffer can exist (GPU-014, GPU-015, GPU-026). */

#include "src/gpu/args.h"

EngineResult gpu_command_buffer_create(GpuCommandBuffer **out, GpuDevice *device, const EngineAllocator *allocator) {
    GPU_RESET(out, NULL);
    (void)device;
    (void)allocator;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

void gpu_command_buffer_destroy(GpuCommandBuffer *cmd) {
    (void)cmd;
}

EngineResult gpu_cmd_begin(GpuCommandBuffer *cmd) {
    (void)cmd;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_end(GpuCommandBuffer *cmd) {
    (void)cmd;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_transition_texture(GpuCommandBuffer *cmd, GpuTexture *texture, GpuTextureState before, GpuTextureState after) {
    (void)cmd;
    (void)texture;
    (void)before;
    (void)after;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_begin_render_pass(GpuCommandBuffer *cmd, const GpuRenderPassDesc *desc) {
    (void)cmd;
    (void)desc;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_end_render_pass(GpuCommandBuffer *cmd) {
    (void)cmd;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_copy_texture_to_buffer(GpuCommandBuffer *cmd, const GpuTextureToBufferCopy *copy) {
    (void)cmd;
    (void)copy;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_bind_pipeline(GpuCommandBuffer *cmd, GpuPipeline *pipeline) {
    (void)cmd;
    (void)pipeline;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_bind_vertex_buffer(GpuCommandBuffer *cmd, GpuBuffer *buffer, uint64_t offset) {
    (void)cmd;
    (void)buffer;
    (void)offset;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_cmd_draw(GpuCommandBuffer *cmd, uint32_t vertex_count) {
    (void)cmd;
    (void)vertex_count;
    return ENGINE_RESULT_INVALID_ARGUMENT;
}

EngineResult gpu_queue_submit(GpuQueue *queue, GpuCommandBuffer *cmd, uint64_t *out_value) {
    (void)queue;
    (void)cmd;
    GPU_RESET(out_value, 0);
    return ENGINE_RESULT_INVALID_ARGUMENT;
}
