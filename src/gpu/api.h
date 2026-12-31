#ifndef GPU_API_H
#define GPU_API_H

/* Abstract GPU API. To be implemented by graphics backends (Vulkan/D3D12/Metal).
 * This is the contract between renderer and GPU-specific code.
 * Must be implementable equally by all three backends.
 * No SDK types should be exposed here.
 */

/* -------------------------------------------------------------------------
 * NORMATIVE: host-memory allocation convention.
 * TASK-007, discharging ADR-009 follow-up #7 for the GPU half.
 * Contract: docs/spec/core/allocator.md, CORE-ALLOC-060..070.
 *
 * Every GPU API entry point that allocates host memory -- every create/init
 * function that returns or initializes an engine-owned object -- takes
 *
 *     const EngineAllocator *allocator
 *
 * as a construction parameter. There is no per-backend and no per-subsystem
 * variation on this, and there is no "change an object's allocator" operation.
 *
 *   CORE-ALLOC-067  The allocator is fixed at construction and stored in the
 *                   object's backend-private struct. Every allocation and
 *                   every release that object performs goes through that one
 *                   stored pointer, which is never reassigned.
 *   CORE-ALLOC-068  An entry point MAY document that allocator == NULL means
 *                   "use engine_default_allocator()". The substitution happens
 *                   once, at construction; NULL is never stored, and no
 *                   allocator is ever resolved lazily or per allocation.
 *   CORE-ALLOC-070  After resolving NULL, the entry point MUST verify that
 *                   both callbacks are non-NULL and return
 *                   ENGINE_RESULT_INVALID_ARGUMENT if either is not. That is
 *                   the one place the check is paid for.
 *   CORE-ALLOC-061..065
 *                   The reference is borrowed: never owned, never copied,
 *                   never mutated, never released by the engine, and it must
 *                   outlive every object constructed from it.
 *
 * HOST MEMORY ONLY -- the boundary.
 * This convention governs HOST (CPU) memory only: the backend's own structs,
 * handle tables, command-recording bookkeeping, and the host side of any
 * staging allocation. DEVICE memory is the GPU API's own subject and is
 * explicitly out of scope for EngineAllocator (allocator.md section 13).
 * Device heaps and device allocation sizes are uint64_t under CORE-TYPES-018,
 * not size_t, and are governed by ADR-008. Do not read this block as covering
 * device allocation.
 *
 * Findings recorded by TASK-007 (all confirmed; no architecture gap found):
 *   - The convention is satisfiable identically by all three backends because
 *     it constrains only the ENGINE's own host allocations, never an SDK's
 *     internal ones.
 *   - A backend MAY forward the stored allocator to an SDK host-allocator hook
 *     where its SDK offers one (only one of the three does). Doing so is a
 *     backend-private implementation detail: it changes nothing observable at
 *     this API, so it is NOT an optional feature and MUST NOT acquire a
 *     capability query. A backend whose SDK has no such hook is not degraded.
 *   - An SDK hook that requires a reallocation callback is served by
 *     allocate-copy-release through the stored allocator, with the shim
 *     recording each block's size and alignment in its own block header or in
 *     user_data (CORE-ALLOC-036 already places that burden on the
 *     implementation). EngineAllocator gains no realloc, see allocator.md
 *     section 13; adding one would be a spec amendment, never a backend
 *     decision.
 *   - An SDK allocation-scope / lifetime hint has no EngineAllocator field and
 *     is discarded at this boundary. A backend that wants it keeps it in its
 *     own per-block record or behind user_data (CORE-ALLOC-004). It MUST NOT
 *     be lifted into the engine interface: a field shaped by one SDK is the
 *     "renamed Vulkan/D3D12" that rules/gpu.md forbids.
 *   - SDK objects with their own runtime lifetime (COM reference counting,
 *     Objective-C retain/release) are never allocated by, and never released
 *     through, an EngineAllocator. They are backend detail under CLAUDE.md
 *     invariant #4: destroy releases the SDK objects by their own SDK calls
 *     first, then releases the engine-allocated struct through the stored
 *     allocator. Those pointers never came from an EngineAllocator's alloc, so
 *     this is outside CORE-ALLOC-030's domain, not an exception to it.
 *   - A backend whose SDK may invoke allocation callbacks from several threads
 *     MUST state at its own entry point that it requires a THREAD_SAFE
 *     allocator (CORE-ALLOC-021), or wrap the caller's allocator itself. That
 *     is a documented backend precondition, not a change to this contract.
 *
 * This block records a decision only: it declares no types and no functions.
 * ------------------------------------------------------------------------- */

#include <stdbool.h>
#include <stdint.h>

#include "src/core/result.h"
#include "src/core/allocator.h"
#include "src/core/logging.h"

/* docs/spec/core/gpu.md, parts 1 and 2. The GPU-0xx rules there define every function;
 * all of them are THREAD_AFFINE to the platform thread (GPU-012). */

/* Forward declaration only: native.h is never included here (PLATFORM-093). */
typedef struct PlatformWindow PlatformWindow;

typedef struct GpuInstance GpuInstance;
typedef struct GpuAdapter GpuAdapter;
typedef struct GpuDevice GpuDevice;
typedef struct GpuQueue GpuQueue;
typedef struct GpuBuffer GpuBuffer;
typedef struct GpuTexture GpuTexture;
typedef struct GpuCommandBuffer GpuCommandBuffer;
typedef struct GpuSurface GpuSurface;
typedef struct GpuSwapchain GpuSwapchain;
typedef struct GpuShader GpuShader;
typedef struct GpuPipeline GpuPipeline;

/* Flags are uint32_t. Enums are stored in structs as int32_t. */
#define GPU_INSTANCE_VALIDATION            (1u << 0)
#define GPU_CAPABILITY_PRESENT             (1u << 0)
#define GPU_CAPABILITY_SHADER_SPIRV        (1u << 1)
#define GPU_CAPABILITY_SHADER_DXIL         (1u << 2)
#define GPU_CAPABILITY_SHADER_METALLIB     (1u << 3)
#define GPU_BUFFER_USAGE_COPY_DESTINATION  (1u << 0)
#define GPU_BUFFER_USAGE_VERTEX            (1u << 1)
#define GPU_TEXTURE_USAGE_RENDER_TARGET    (1u << 0)
#define GPU_TEXTURE_USAGE_COPY_SOURCE      (1u << 1)

#define GPU_ADAPTER_NAME_SIZE        256u
#define GPU_COPY_ROW_ALIGNMENT       256u
#define GPU_COPY_OFFSET_ALIGNMENT    512u
#define GPU_SHADER_MAX_SIZE          (16u << 20)   /* bytes */
#define GPU_VERTEX_MAX_ATTRIBUTES    16u
#define GPU_VERTEX_MAX_STRIDE        2048u         /* bytes */

typedef enum GpuAdapterType {
    GPU_ADAPTER_TYPE_UNKNOWN = 0, GPU_ADAPTER_TYPE_DISCRETE = 1, GPU_ADAPTER_TYPE_INTEGRATED = 2,
    GPU_ADAPTER_TYPE_VIRTUAL = 3, GPU_ADAPTER_TYPE_CPU = 4
} GpuAdapterType;
typedef enum GpuMemory        { GPU_MEMORY_NONE = 0, GPU_MEMORY_READBACK = 1, GPU_MEMORY_UPLOAD = 2 } GpuMemory;
typedef enum GpuFormat        { GPU_FORMAT_NONE = 0, GPU_FORMAT_RGBA8_UNORM = 1, GPU_FORMAT_BGRA8_UNORM = 2 } GpuFormat;
typedef enum GpuTextureState  {
    GPU_TEXTURE_STATE_NONE = 0, GPU_TEXTURE_STATE_PRESENT = 1,
    GPU_TEXTURE_STATE_RENDER_TARGET = 2, GPU_TEXTURE_STATE_COPY_SOURCE = 3
} GpuTextureState;
typedef enum GpuSwapchainStatus {
    GPU_SWAPCHAIN_STATUS_NONE = 0, GPU_SWAPCHAIN_STATUS_READY = 1,
    GPU_SWAPCHAIN_STATUS_RECONFIGURE = 2, GPU_SWAPCHAIN_STATUS_SKIPPED = 3
} GpuSwapchainStatus;

typedef enum GpuShaderFormat {
    GPU_SHADER_FORMAT_NONE = 0, GPU_SHADER_FORMAT_SPIRV = 1,
    GPU_SHADER_FORMAT_DXIL = 2, GPU_SHADER_FORMAT_METALLIB = 3
} GpuShaderFormat;
typedef enum GpuShaderStage  { GPU_SHADER_STAGE_NONE = 0, GPU_SHADER_STAGE_VERTEX = 1, GPU_SHADER_STAGE_FRAGMENT = 2 } GpuShaderStage;
typedef enum GpuVertexFormat {
    GPU_VERTEX_FORMAT_NONE = 0, GPU_VERTEX_FORMAT_FLOAT32X2 = 1,
    GPU_VERTEX_FORMAT_FLOAT32X3 = 2, GPU_VERTEX_FORMAT_FLOAT32X4 = 3
} GpuVertexFormat;

typedef struct GpuAdapterInfo {
    char name[GPU_ADAPTER_NAME_SIZE];
    uint32_t vendor_id, device_id;
    int32_t type;                               /* GpuAdapterType */
    uint32_t reserved;                          /* 0 */
    uint64_t dedicated_memory, shared_memory;   /* bytes, hints; 0 = unknown */
} GpuAdapterInfo;
typedef struct GpuCapabilities { uint64_t max_buffer_size; uint32_t max_texture_dimension_2d; uint32_t flags; } GpuCapabilities;
typedef struct GpuBufferDesc   { uint64_t size; uint32_t usage; int32_t memory; } GpuBufferDesc;
typedef struct GpuTextureDesc  { uint32_t width, height; int32_t format; uint32_t usage; } GpuTextureDesc;
typedef struct GpuRenderPassDesc { GpuTexture *color_target; float clear_color[4]; /* R, G, B, A */ } GpuRenderPassDesc;
typedef struct GpuTextureToBufferCopy {
    GpuTexture *source; GpuBuffer *destination; uint64_t destination_offset;
    uint32_t x, y, width, height, bytes_per_row, reserved;   /* reserved: 0 */
} GpuTextureToBufferCopy;
typedef struct GpuSwapchainInfo { uint32_t width, height; int32_t format; } GpuSwapchainInfo;
typedef struct GpuShaderDesc {
    const uint8_t *code;     /* the bytes of one shader; borrowed for the call */
    size_t code_size;        /* bytes */
    int32_t format;          /* GpuShaderFormat */
    int32_t stage;           /* GpuShaderStage */
} GpuShaderDesc;
typedef struct GpuVertexAttribute {
    uint32_t location;       /* < GPU_VERTEX_MAX_ATTRIBUTES, unique */
    int32_t format;          /* GpuVertexFormat */
    uint32_t offset;         /* bytes from the start of the vertex */
} GpuVertexAttribute;
typedef struct GpuGraphicsPipelineDesc {
    const GpuShader *vertex_shader, *fragment_shader;  /* borrowed for the call */
    const GpuVertexAttribute *attributes;              /* borrowed for the call */
    uint32_t attribute_count;                          /* 1 .. GPU_VERTEX_MAX_ATTRIBUTES */
    uint32_t vertex_stride;                            /* bytes */
    int32_t color_format;                              /* GpuFormat of the pass */
    uint32_t reserved;                                 /* 0 */
} GpuGraphicsPipelineDesc;

ENGINE_NODISCARD EngineResult gpu_instance_create(GpuInstance **out, const EngineAllocator *allocator, const EngineLogger *logger, uint32_t flags);
void         gpu_instance_destroy(GpuInstance *instance);
bool         gpu_instance_is_validation_active(const GpuInstance *instance);
uint32_t     gpu_instance_get_adapter_count(const GpuInstance *instance);
GpuAdapter  *gpu_instance_get_adapter(GpuInstance *instance, uint32_t index);
ENGINE_NODISCARD EngineResult gpu_adapter_get_info(const GpuAdapter *adapter, GpuAdapterInfo *out);

ENGINE_NODISCARD EngineResult gpu_device_create(GpuDevice **out, GpuAdapter *adapter, const EngineAllocator *allocator);
void         gpu_device_destroy(GpuDevice *device);
ENGINE_NODISCARD EngineResult gpu_device_get_capabilities(const GpuDevice *device, GpuCapabilities *out);
ENGINE_NODISCARD EngineResult gpu_device_can_present(const GpuDevice *device, const GpuSurface *surface, bool *out);
GpuQueue    *gpu_device_get_queue(GpuDevice *device);

ENGINE_NODISCARD EngineResult gpu_buffer_create(GpuBuffer **out, GpuDevice *device, const EngineAllocator *allocator, const GpuBufferDesc *desc);
void         gpu_buffer_destroy(GpuBuffer *buffer);
ENGINE_NODISCARD EngineResult gpu_buffer_map(GpuBuffer *buffer, uint64_t offset, uint64_t size, uint8_t **out);
void         gpu_buffer_unmap(GpuBuffer *buffer);

ENGINE_NODISCARD EngineResult gpu_texture_create(GpuTexture **out, GpuDevice *device, const EngineAllocator *allocator, const GpuTextureDesc *desc);
void         gpu_texture_destroy(GpuTexture *texture);

ENGINE_NODISCARD EngineResult gpu_shader_create(GpuShader **out, GpuDevice *device, const EngineAllocator *allocator, const GpuShaderDesc *desc);
void         gpu_shader_destroy(GpuShader *shader);
ENGINE_NODISCARD EngineResult gpu_graphics_pipeline_create(GpuPipeline **out, GpuDevice *device, const EngineAllocator *allocator, const GpuGraphicsPipelineDesc *desc);
void         gpu_pipeline_destroy(GpuPipeline *pipeline);

ENGINE_NODISCARD EngineResult gpu_command_buffer_create(GpuCommandBuffer **out, GpuDevice *device, const EngineAllocator *allocator);
void         gpu_command_buffer_destroy(GpuCommandBuffer *cmd);
ENGINE_NODISCARD EngineResult gpu_cmd_begin(GpuCommandBuffer *cmd);
ENGINE_NODISCARD EngineResult gpu_cmd_end(GpuCommandBuffer *cmd);
ENGINE_NODISCARD EngineResult gpu_cmd_transition_texture(GpuCommandBuffer *cmd, GpuTexture *texture, GpuTextureState before, GpuTextureState after);
ENGINE_NODISCARD EngineResult gpu_cmd_begin_render_pass(GpuCommandBuffer *cmd, const GpuRenderPassDesc *desc);
ENGINE_NODISCARD EngineResult gpu_cmd_end_render_pass(GpuCommandBuffer *cmd);
ENGINE_NODISCARD EngineResult gpu_cmd_copy_texture_to_buffer(GpuCommandBuffer *cmd, const GpuTextureToBufferCopy *copy);

ENGINE_NODISCARD EngineResult gpu_cmd_bind_pipeline(GpuCommandBuffer *cmd, GpuPipeline *pipeline);
ENGINE_NODISCARD EngineResult gpu_cmd_bind_vertex_buffer(GpuCommandBuffer *cmd, GpuBuffer *buffer, uint64_t offset);
ENGINE_NODISCARD EngineResult gpu_cmd_draw(GpuCommandBuffer *cmd, uint32_t vertex_count);

ENGINE_NODISCARD EngineResult gpu_queue_submit(GpuQueue *queue, GpuCommandBuffer *cmd, uint64_t *out_value);
ENGINE_NODISCARD EngineResult gpu_queue_wait(GpuQueue *queue, uint64_t value, uint64_t timeout_ns, bool *out_reached);

ENGINE_NODISCARD EngineResult gpu_surface_create(GpuSurface **out, GpuInstance *instance, const EngineAllocator *allocator, const PlatformWindow *window);
void         gpu_surface_destroy(GpuSurface *surface);

ENGINE_NODISCARD EngineResult gpu_swapchain_create(GpuSwapchain **out, GpuDevice *device, const EngineAllocator *allocator, GpuSurface *surface);
void         gpu_swapchain_destroy(GpuSwapchain *swapchain);
ENGINE_NODISCARD EngineResult gpu_swapchain_configure(GpuSwapchain *swapchain, uint32_t width, uint32_t height);
ENGINE_NODISCARD EngineResult gpu_swapchain_get_info(const GpuSwapchain *swapchain, GpuSwapchainInfo *out);
ENGINE_NODISCARD EngineResult gpu_swapchain_acquire(GpuSwapchain *swapchain, GpuTexture **out, GpuSwapchainStatus *out_status);
ENGINE_NODISCARD EngineResult gpu_swapchain_present(GpuSwapchain *swapchain, GpuSwapchainStatus *out_status);

#endif /* GPU_API_H */
