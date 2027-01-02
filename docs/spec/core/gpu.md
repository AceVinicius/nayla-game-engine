# GPU API — Contract Specification, Parts 1 and 2

**Status:** Accepted (part 1 2026-12-28, part 2 2026-12-30). Part 1: the header (#103) and the `none` backend (#104) are implemented; in the Vulkan backend, instance and adapters (#107), the device, queue, capabilities and device loss (#108), buffers and textures (#109), recording, submission and waits (#110), X11 and Wayland surfaces (#62), Cocoa surfaces (#174) and swapchains (#111) are implemented; Win32 surfaces are not. Part 2 (§18–§21): the declarations, the `none` backend and the Vulkan backend are implemented (#113).
**Date:** 2026-12-30
**Author:** `gpu-architect`
**Scope:** instance, adapter, device, one graphics queue, capabilities, buffer, render-target texture, commands (transition, clear, copy to buffer), submission, surface and swapchain (part 1); shader, vertex layout, graphics pipeline, vertex buffer, draw (part 2). Binding on `src/gpu/api.h` and every GPU backend.
**Supersedes:** specs.md §18–29, §31–34 and §42 where they disagree with this document. specs.md remains a historical draft.
**Widens:** three result meanings of `result.md` §4 for the GPU API only (GPU-011). No code is added.
**Depends on:** `types.md` (no `bool` in cross-backend structs, `uint32_t` flags, `int32_t` stored enums). `result.md` (closed code set, precedence, out-parameters). `allocator.md` (borrow-and-store ownership, thread-safety levels). `logging.md` (explicit logger, `NULL` discards). `platform.md` (PLATFORM-055 wait, PLATFORM-070..074 native handles, PLATFORM-080 platform thread, PLATFORM-093 links).
**Related:** ADR-013 (backend selection, `none`, GPU tests); ADR-014 (shader representation); ADR-012 Decision 6 (Wayland surface state); issues #18, #62, #103–#114; `rules/gpu.md`.

**Numbering:** rules start at `GPU-010`, because specs.md §71 already uses `GPU-001`..`GPU-009` as task names. Gaps are intentional.

**Two parts:** part 2 (#112) adds §18–§21 and rows to the tables of §10, §13, §14 and §15. Sections and rules of part 1 keep their numbers.

**Not in either part:** bind groups, reflection, depth, blending, sampling, texture upload, index buffers, instancing, more than one queue.

---

## 1. Design in one page

The contract states what a caller can observe. It names no semaphore, fence, layout, heap, descriptor, drawable or present mode. Where the three APIs differ, it takes the strictest rule that all three can meet:

| Difference | Contract |
|---|---|
| Metal commits a command buffer only once; Vulkan and D3D12 can resubmit | one submission per recording (GPU-060) |
| Metal's wait for a drawable is either up to one second or unlimited; Vulkan and D3D12 take a timeout | acquire has a bound, not a parameter (GPU-084) |
| D3D12 needs 256-byte rows and 512-byte offsets; Metal limits the row size; Vulkan needs neither | fixed copy layout (GPU-054) |
| Vulkan and D3D12 need explicit states; Metal tracks hazards itself | explicit transitions, which Metal accepts and ignores (GPU-046, GPU-047) |
| Each API takes its own shader binary | bytes with a format tag, and a capability per format (GPU-100) |
| Vulkan's clip space has Y down; D3D12's and Metal's have Y up | Y up; the Vulkan backend flips the viewport (GPU-113) |
| D3D12 puts the vertex stride in the buffer view; Vulkan and Metal can put it in the pipeline | stride in the pipeline; the D3D12 backend sets the view when it draws (GPU-122) |
| The vertex index starts at the first vertex drawn in Vulkan and Metal, and at 0 in D3D12 | no first-vertex parameter; the bind offset selects the start (GPU-123) |
| Vulkan waits on objects; D3D12 fences and Metal completion are values and events | one increasing `uint64_t` per submission (GPU-060, GPU-061) |

---

## 2. Types and signatures

`src/gpu/api.h` declares exactly these functions (part 1, #103) and those of §18 (part 2, #113), plus its allocator block. Opaque types: `GpuInstance`, `GpuAdapter`, `GpuDevice`, `GpuQueue`, `GpuBuffer`, `GpuTexture`, `GpuCommandBuffer`, `GpuSurface`, `GpuSwapchain`; part 2 adds `GpuShader` and `GpuPipeline`.

```c
/* Flags are uint32_t. Enums are stored in structs as int32_t. */
#define GPU_INSTANCE_VALIDATION            (1u << 0)
#define GPU_CAPABILITY_PRESENT             (1u << 0)
#define GPU_BUFFER_USAGE_COPY_DESTINATION  (1u << 0)
#define GPU_TEXTURE_USAGE_RENDER_TARGET    (1u << 0)
#define GPU_TEXTURE_USAGE_COPY_SOURCE      (1u << 1)

#define GPU_ADAPTER_NAME_SIZE        256u
#define GPU_COPY_ROW_ALIGNMENT       256u
#define GPU_COPY_OFFSET_ALIGNMENT    512u

typedef enum GpuAdapterType {
    GPU_ADAPTER_TYPE_UNKNOWN = 0, GPU_ADAPTER_TYPE_DISCRETE = 1, GPU_ADAPTER_TYPE_INTEGRATED = 2,
    GPU_ADAPTER_TYPE_VIRTUAL = 3, GPU_ADAPTER_TYPE_CPU = 4
} GpuAdapterType;
typedef enum GpuMemory        { GPU_MEMORY_NONE = 0, GPU_MEMORY_READBACK = 1 } GpuMemory;
typedef enum GpuFormat        { GPU_FORMAT_NONE = 0, GPU_FORMAT_RGBA8_UNORM = 1, GPU_FORMAT_BGRA8_UNORM = 2 } GpuFormat;
typedef enum GpuTextureState  {
    GPU_TEXTURE_STATE_NONE = 0, GPU_TEXTURE_STATE_PRESENT = 1,
    GPU_TEXTURE_STATE_RENDER_TARGET = 2, GPU_TEXTURE_STATE_COPY_SOURCE = 3
} GpuTextureState;
typedef enum GpuSwapchainStatus {
    GPU_SWAPCHAIN_STATUS_NONE = 0, GPU_SWAPCHAIN_STATUS_READY = 1,
    GPU_SWAPCHAIN_STATUS_RECONFIGURE = 2, GPU_SWAPCHAIN_STATUS_SKIPPED = 3
} GpuSwapchainStatus;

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

/* Every function that returns EngineResult is ENGINE_NODISCARD. */
EngineResult gpu_instance_create(GpuInstance **out, const EngineAllocator *allocator, const EngineLogger *logger, uint32_t flags);
void         gpu_instance_destroy(GpuInstance *instance);
bool         gpu_instance_is_validation_active(const GpuInstance *instance);
uint32_t     gpu_instance_get_adapter_count(const GpuInstance *instance);
GpuAdapter  *gpu_instance_get_adapter(GpuInstance *instance, uint32_t index);
EngineResult gpu_adapter_get_info(const GpuAdapter *adapter, GpuAdapterInfo *out);

EngineResult gpu_device_create(GpuDevice **out, GpuAdapter *adapter, const EngineAllocator *allocator);
void         gpu_device_destroy(GpuDevice *device);
EngineResult gpu_device_get_capabilities(const GpuDevice *device, GpuCapabilities *out);
EngineResult gpu_device_can_present(const GpuDevice *device, const GpuSurface *surface, bool *out);
GpuQueue    *gpu_device_get_queue(GpuDevice *device);

EngineResult gpu_buffer_create(GpuBuffer **out, GpuDevice *device, const EngineAllocator *allocator, const GpuBufferDesc *desc);
void         gpu_buffer_destroy(GpuBuffer *buffer);
EngineResult gpu_buffer_map(GpuBuffer *buffer, uint64_t offset, uint64_t size, uint8_t **out);
void         gpu_buffer_unmap(GpuBuffer *buffer);

EngineResult gpu_texture_create(GpuTexture **out, GpuDevice *device, const EngineAllocator *allocator, const GpuTextureDesc *desc);
void         gpu_texture_destroy(GpuTexture *texture);

EngineResult gpu_command_buffer_create(GpuCommandBuffer **out, GpuDevice *device, const EngineAllocator *allocator);
void         gpu_command_buffer_destroy(GpuCommandBuffer *cmd);
EngineResult gpu_cmd_begin(GpuCommandBuffer *cmd);
EngineResult gpu_cmd_end(GpuCommandBuffer *cmd);
EngineResult gpu_cmd_transition_texture(GpuCommandBuffer *cmd, GpuTexture *texture, GpuTextureState before, GpuTextureState after);
EngineResult gpu_cmd_begin_render_pass(GpuCommandBuffer *cmd, const GpuRenderPassDesc *desc);
EngineResult gpu_cmd_end_render_pass(GpuCommandBuffer *cmd);
EngineResult gpu_cmd_copy_texture_to_buffer(GpuCommandBuffer *cmd, const GpuTextureToBufferCopy *copy);

EngineResult gpu_queue_submit(GpuQueue *queue, GpuCommandBuffer *cmd, uint64_t *out_value);
EngineResult gpu_queue_wait(GpuQueue *queue, uint64_t value, uint64_t timeout_ns, bool *out_reached);

EngineResult gpu_surface_create(GpuSurface **out, GpuInstance *instance, const EngineAllocator *allocator, const PlatformWindow *window);
void         gpu_surface_destroy(GpuSurface *surface);

EngineResult gpu_swapchain_create(GpuSwapchain **out, GpuDevice *device, const EngineAllocator *allocator, GpuSurface *surface);
void         gpu_swapchain_destroy(GpuSwapchain *swapchain);
EngineResult gpu_swapchain_configure(GpuSwapchain *swapchain, uint32_t width, uint32_t height);
EngineResult gpu_swapchain_get_info(const GpuSwapchain *swapchain, GpuSwapchainInfo *out);
EngineResult gpu_swapchain_acquire(GpuSwapchain *swapchain, GpuTexture **out, GpuSwapchainStatus *out_status);
EngineResult gpu_swapchain_present(GpuSwapchain *swapchain, GpuSwapchainStatus *out_status);
```

---

## 3. Rules for every function

**GPU-010 (result order).** Checks run in the order `INVALID_ARGUMENT`, `INVALID_STATE`, `NOT_SUPPORTED`, `OUT_OF_MEMORY` (CORE-RESULT-012), before any allocation or driver call that has an effect. Three rules state their own order: GPU-101 reads the binary only after its size and format are accepted, and GPU-121 and GPU-123 have checks that need the pass or its bindings and so run after the state check. A size of 0 is `INVALID_ARGUMENT`; a size above a device limit, `UINT32_MAX` and `UINT64_MAX` included, is `NOT_SUPPORTED`. An offset or range outside an existing object is `INVALID_ARGUMENT`. *Test:* a counting allocator sees no call for each rejected size.

**GPU-011 (what the codes mean here).** `NOT_SUPPORTED` also covers a lost device (GPU-016), a lost surface (GPU-072) and any driver failure after the instance exists, logged at `ERROR` with the driver's error as text, as PLATFORM-034 does for the OS. `OUT_OF_MEMORY` also covers host or device memory exhaustion that the driver reports. `INVALID_STATE` also covers a driver failure inside `gpu_instance_create` that is neither "no adapter" nor lack of memory (GPU-021). No code is added, so issue #18 is not triggered: a caller reacts to a lost device as to any `NOT_SUPPORTED`, by logging and stopping or by building a new device. *Test:* each case of GPU-016, GPU-021 and GPU-072 returns the code named there and logs once.

**GPU-012 (threads).** Every GPU API function, present included, is `THREAD_AFFINE` to the platform thread (PLATFORM-080). The backend calls the allocator and the logger only on that thread, inside a GPU API call; a driver message that arrives on another thread is queued and logged by the next call. *Reason:* DXGI warns of a deadlock when [the presenting thread is not the window's message thread](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/d3d10-graphics-programming-guide-dxgi), and Vulkan makes the caller [synchronize access to these objects](https://docs.vulkan.org/spec/latest/chapters/fundamentals.html). *Test:* allocator and logger record their thread identity.

**GPU-013 (allocator and logger).** Every create function borrows its allocator until the object is destroyed (CORE-ALLOC-060..065); `NULL` is `INVALID_ARGUMENT`. The instance borrows the logger; its children log through it under the subsystem `"Gpu"`; `NULL` discards. Between creation and destruction, only `gpu_swapchain_configure` may call the allocator. Memory that a driver allocates for itself is outside this rule. *Test:* a counting allocator is unchanged across acquire, record, submit, wait and present, and balanced after destruction.

**GPU-014 (ownership).** Each created object belongs to the caller, who destroys it once, before its parent: swapchain before surface and device; surface before instance and before its `PlatformWindow` (PLATFORM-073); buffer, texture, shader, pipeline and command buffer before device; device before instance. Adapter, queue and swapchain image are borrowed and have no destroy call. Destroying `NULL` does nothing. Destroying a parent that has live children logs `ERROR` and leaks the parent, as PLATFORM-035 does. The caller waits (GPU-061) before it destroys a buffer, texture, pipeline or command buffer that a submission uses; not waiting is undefined behaviour that native validation may report. A shader is used only by the call that creates a pipeline (GPU-103). `gpu_device_destroy` and `gpu_swapchain_destroy` wait for the queue's submissions themselves. `gpu_texture_destroy` waits itself for a submission that uses the texture only through commands the backend added (§13, first transition), since the caller cannot know of it. If the driver cannot complete the wait of `gpu_texture_destroy` or `gpu_swapchain_destroy` and the device is not lost, the call logs `ERROR` and leaks the object whole: it stays a live child, so its device and instance, and a swapchain's surface, leak too when they are destroyed. The caller gets no result and treats the object as destroyed. *Reason:* Vulkan forbids destroying an image [before the submitted commands that refer to it have completed](https://docs.vulkan.org/refpages/latest/refpages/source/vkDestroyImage.html), and a semaphore [before the batches that refer to it have](https://docs.vulkan.org/refpages/latest/refpages/source/vkDestroySemaphore.html); its waits [can run out of memory](https://docs.vulkan.org/refpages/latest/refpages/source/vkWaitSemaphores.html), [`vkQueueWaitIdle`](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueWaitIdle.html) included. *Test:* a device destroyed with a live buffer logs one `ERROR`, and both objects still work; with every wait of the driver forced to fail, a texture destroy logs `ERROR` and destroys nothing; so does a swapchain destroy whose drain (§13) is forced to fail (#111).

**GPU-015 (arguments).** `NULL` for a required pointer, an unknown enum value, an unknown flag bit or a nonzero `reserved` field is `INVALID_ARGUMENT`. So are objects that belong to different devices, or a device and surface from different instances. On failure every out-pointer that is not `NULL` receives `NULL`, `false`, 0 or the enum's `NONE`; an out-struct is zeroed. *Test:* outs are poisoned before each failing call.

**GPU-016 (device loss).** Loss is sticky. After any call detects it, every function that returns `EngineResult` on the device, its queue or its children returns `NOT_SUPPORTED` once its `INVALID_ARGUMENT` and `INVALID_STATE` checks pass. The exceptions read stored values and keep working: `gpu_device_get_capabilities`, `gpu_swapchain_get_info`. The backend logs `ERROR` once, with the driver's reason. Waits return: no call blocks on work that will never finish. Every destroy call and `gpu_buffer_unmap` stay valid. The contents of a mapping are undefined after loss, and the caller MUST NOT access a mapping once a call has reported it. GPU tests fail on a lost device; they never skip (ADR-013 Decision 5). Recovery is a new device. *Upstream:* Vulkan [keeps the handles of a lost device valid and makes waits return in finite time](https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html); D3D12 [signals all fences to `UINT64_MAX`](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-getdeviceremovedreason), so the backend MUST read a completed value of `UINT64_MAX` as loss and never as progress. Vulkan also keeps mapped memory accessible, but no upstream statement was found for D3D12 or Metal, so the contract does not promise it. A Metal command buffer ends with [an error status](https://developer.apple.com/documentation/metal/mtlcommandbuffer/status), and the Metal backend treats any such end as loss. *Test:* #108's backend-private hook sets the state; every entry point is then called.

---

## 4. Instance and adapters

**GPU-020 (`gpu_instance_create`).** Connects to the graphics API and takes the adapter snapshot (GPU-023). `flags` is 0 or `GPU_INSTANCE_VALIDATION`. At most one `GpuInstance` is alive per process; creating another after destroying the first is valid. A second live instance is undefined and not detected, because detecting it needs global state (CLAUDE.md invariant #5). *Reason:* D3D12's debug layer [must be enabled before a device exists, and enabling it later removes the device](https://learn.microsoft.com/en-us/windows/win32/api/d3d12sdklayers/nf-d3d12sdklayers-id3d12debug-enabledebuglayer). *Test:* create, destroy, create again.

**GPU-021 (no adapter, and nothing else).** The results of `gpu_instance_create` are disjoint:
- `NOT_SUPPORTED`: the graphics API has no usable driver, so no instance exists. On Vulkan this is exactly `VK_ERROR_INCOMPATIBLE_DRIVER` from `vkCreateInstance`. It is logged. The `none` backend also returns it (GPU-026).
- `SUCCESS` with an adapter count of 0: the instance exists and enumeration **found none**. On Vulkan this is `VK_ERROR_INITIALIZATION_FAILED` from `vkEnumeratePhysicalDevices`, which the loader returns when [no driver reports a device](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/physical_device_enumeration.c#L437-L443), and success with a count of zero, when [its ID filters hide every device](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/physical_device_enumeration.c#L1704-L1745). It is logged at `WARN`. On D3D12 it is [`DXGI_ERROR_NOT_FOUND`](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgifactory1-enumadapters1) for index 0; on Metal, an empty [device list](https://developer.apple.com/documentation/metal/mtlcopyalldevices()).
- `OUT_OF_MEMORY`: the allocator returned `NULL`, or the driver reported lack of host or device memory.
- `INVALID_STATE`: any other failure of instance creation or enumeration, `VK_ERROR_INITIALIZATION_FAILED` from `vkCreateInstance` included. It is logged at `ERROR`.

A GPU test may skip only on the first two, and only with `NAYLA_TEST_NO_GPU=1` (ADR-013 Decision 5). *Test:* undeclared, the first two fail; `INVALID_STATE` and `OUT_OF_MEMORY` always fail.

**GPU-022 (validation).** `GPU_INSTANCE_VALIDATION` asks for the graphics API's own validation. If it is missing, creation still succeeds, logs `WARN`, and `gpu_instance_is_validation_active` returns `false`; it is never reported as `NOT_SUPPORTED`. When active, each validation error that the graphics API delivers to the backend is logged at `ERROR` and each warning at `WARN`. The backend may hold them in a bounded queue until it logs them (GPU-012). The queue has room for at least 16; when it is full, messages lose their text, and which ones is not specified. The loss itself is logged, with the number lost: at `ERROR` if an error is or may be among them, otherwise at `WARN`. So a delivered error always leaves an `ERROR` record. `gpu_instance_is_validation_active(NULL)` is `false`. Validation is optional: only its presence is promised, not which mistakes it finds. On Metal it is [set by the environment](https://developer.apple.com/documentation/xcode/validating-your-apps-metal-api-usage) before the process starts, so the flag cannot turn it on; the query reports whether it is on. Its messages do not reach the backend: the same page documents only an assertion, the system log or nothing, and an assertion is the default for errors. *Test:* a Debug GPU test fails when the query is `false`; a full queue that loses an error and a warning logs one more record at each level (`unit/gpu_vulkan_adapter`).

**GPU-023 (adapter list).** The list is fixed when the instance is created; a new GPU needs a new instance, which is also [how DXGI works](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgifactory1-iscurrent). It contains every adapter the graphics API reports, software ones included, in the API's order. It MUST include adapters that `gpu_device_create` would refuse. On Vulkan the backend therefore repeats enumeration on [`VK_INCOMPLETE`](https://docs.vulkan.org/refpages/latest/refpages/source/vkEnumeratePhysicalDevices.html) and, when the loader offers it, enables [portability enumeration](https://docs.vulkan.org/refpages/latest/refpages/source/VkInstanceCreateFlagBits.html), without which [portability drivers are filtered out](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderDriverInterface.md#loader-implementation-of-vk_khr_portability_enumeration). `gpu_instance_get_adapter_count(NULL)` is 0. `gpu_instance_get_adapter` returns a pointer borrowed until the instance is destroyed, and `NULL` for a `NULL` instance or an index that is out of range, `UINT32_MAX` included. *Test:* two reads of the list are identical.

**GPU-024 (`gpu_adapter_get_info`).** `name` is always NUL-terminated, valid UTF-8, cut at a character boundary. IDs are 0 and memory sizes are 0 when the API does not report them; Metal reports [a name](https://developer.apple.com/documentation/metal/mtldevice/name) but no PCI IDs. The values are for logs and for choosing an adapter, never for deciding what a device can do (GPU-031). *Test:* the name validates as UTF-8.

**GPU-026 (`none` backend).** `engine_gpu_none` has two device-creating entry points: `gpu_instance_create` and `gpu_device_create`. Each validates its arguments, then returns `NOT_SUPPORTED`. No other object can exist, so every other function is reachable only with `NULL` objects and follows GPU-014, GPU-015, GPU-022, GPU-023 and GPU-032. It never references `platform_window_get_native` and never calls the allocator. *Test:* `contract/gpu_none` (#104), one case per row of §10. The rows marked *part 2* join it with #113, which declares those functions.

---

## 5. Device, capabilities, queue

**GPU-030 (`gpu_device_create`).** Creates a device with one graphics queue. The minimum is Vulkan 1.3 with a graphics queue family, D3D12 feature level 11_0, or any Metal device that has a command queue. An adapter below the minimum is refused with `NOT_SUPPORTED`, logged with what is missing. Vulkan 1.3 makes [synchronization2, dynamic rendering and timeline semaphores mandatory](https://docs.vulkan.org/spec/latest/chapters/features.html), so the backend checks one version and not three extensions. Several devices may be alive, also on one adapter. No surface is involved: if the chosen graphics family cannot present to a surface, `gpu_device_can_present` says so. A caller that wants another adapter tries the next one. *Test:* an adapter below 1.3 (forced, #108) gives `NOT_SUPPORTED` and one log line.

**GPU-031 (`gpu_device_get_capabilities`).** The values never change for a device. `max_buffer_size` is the largest size `gpu_buffer_create` does not refuse for its size. The backend caps it at `INT64_MAX`, whatever the driver reports, so `max_buffer_size + 1` cannot wrap. `max_texture_dimension_2d` is the largest width or height of a texture, rounded down to a multiple of 64 so that a full row always meets GPU-054. `GPU_CAPABILITY_PRESENT` means the device can create swapchains at all. `GPU_CAPABILITY_SHADER_SPIRV`, `_DXIL` and `_METALLIB` say which shader formats the device accepts (GPU-100). A capability is not a promise of memory: a permitted size may still return `OUT_OF_MEMORY`. *Test:* both limits are nonzero, and `max_buffer_size` is at most `INT64_MAX`.

**GPU-032 (`gpu_device_get_queue`).** Returns the device's only queue, borrowed until the device is destroyed: the same pointer on every call, `NULL` for `NULL`. *Test:* two calls are equal.

---

## 6. Buffers

**GPU-040 (`gpu_buffer_create`).** `size` is a `uint64_t`: 0 is `INVALID_ARGUMENT`, more than `max_buffer_size` is `NOT_SUPPORTED`. Two pairs are valid: `usage` `GPU_BUFFER_USAGE_COPY_DESTINATION` with `memory` `GPU_MEMORY_READBACK`, and, from part 2, `GPU_BUFFER_USAGE_VERTEX` with `GPU_MEMORY_UPLOAD`. Any other value or combination, 0 included, is `INVALID_ARGUMENT`. The contents start undefined. The backend rounds the size up as it needs, with a checked addition. Buffers have no states: a readback buffer is always a copy destination, and an upload buffer always one that the GPU reads, which D3D12 [requires of its readback and upload heaps](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_heap_type). *Test:* each invalid pair; sizes 0, 1, `max_buffer_size + 1` and `UINT64_MAX`.

**GPU-041 (`gpu_buffer_map`, `gpu_buffer_unmap`).** Map gives a pointer to `size` bytes starting at `offset`, for reading and writing, valid until unmap. `size` 0, or a range that does not fit (`offset > buffer size` or `size > buffer size - offset`, never computed as a sum), is `INVALID_ARGUMENT`. A size that does not fit in `size_t` is `NOT_SUPPORTED`. A second map before unmap is `INVALID_STATE`. Unmapping `NULL` or an unmapped buffer does nothing. GPU writes are visible only through a mapping made **after** `gpu_queue_wait` reported their submission reached. Mapping never waits for the GPU; Vulkan [does not check whether the memory is in use](https://docs.vulkan.org/refpages/latest/refpages/source/vkMapMemory.html). A buffer may stay mapped while a submission writes it, but the caller does not access the mapping until that submission has finished; what it would read is undefined. An `UPLOAD` buffer works the other way round: a submission sees what the CPU wrote through a mapping that was **unmapped before** `gpu_queue_submit`. The CPU MUST NOT write bytes that an unfinished submission reads; what the GPU would read is undefined. Reading an `UPLOAD` mapping is allowed but can be slow, as D3D12 [says of its upload heap](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_heap_type). *Test:* for both kinds of memory, write a pattern, unmap, map, read it back; ranges that overflow.

---

## 7. Textures and states

**GPU-045 (`gpu_texture_create`).** Creates a 2D texture with one mip level and one sample. A `width` or `height` of 0 is `INVALID_ARGUMENT`; above `max_texture_dimension_2d` it is `NOT_SUPPORTED`. `format` is `RGBA8_UNORM` or `BGRA8_UNORM`; both are available on every device. `usage` contains `RENDER_TARGET` and may add `COPY_SOURCE`; anything else is `INVALID_ARGUMENT`. The texture starts in `RENDER_TARGET` with undefined contents. *Upstream:* both formats are mandatory colour attachments [in Vulkan](https://docs.vulkan.org/spec/latest/chapters/formats.html), renderable [in D3D](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/format-support-for-direct3d-11-0-feature-level-hardware) and available to all GPU families [in Metal](https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf). *Test:* each limit, and a first clear without a transition.

**GPU-046 (states).** There are three: `PRESENT` (only for swapchain images), `RENDER_TARGET` and `COPY_SOURCE`. `NONE` is never a valid argument. `COPY_SOURCE` is the third state that issue #102 left open. It exists because D3D12 [requires that state](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_resource_states) for the source of a copy, and Vulkan accepts only [the transfer-source, general or shared-present layout](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdCopyImageToBuffer.html). Hiding the change inside the copy command was rejected: the caller would no longer know the texture's state after a copy, and synchronization would not be explicit (`rules/gpu.md`). *Test:* clear, transition, copy, with no validation error.

**GPU-047 (`gpu_cmd_transition_texture`).** Records a change from `before` to `after` and orders earlier work on the texture before later work. It is `INVALID_ARGUMENT` when `before == after`, when either is `NONE` or unknown, when `PRESENT` is used with a texture that is not a swapchain image, or when `COPY_SOURCE` is used with a texture created without that usage. The state persists across submissions. A transition **out of** `PRESENT` leaves the contents undefined; every other transition keeps them. The caller names the true current state. A valid but wrong `before`, or a missing transition, is not detected by the engine: Vulkan and D3D12 validation report it, Metal has nothing to report. *Test:* omitting the transition before the copy produces an `ERROR` record under Vulkan validation (#110).

---

## 8. Commands

**GPU-050 (recording).** `gpu_command_buffer_create` gives an empty command buffer. It is in one of four states: *initial* (after creation), *recording*, *ended*, *submitted*. `gpu_cmd_begin` starts a recording from *initial*, from *ended* (the old recording is dropped) or from *submitted* once the submission has finished; while recording or while the submission is unfinished it is `INVALID_STATE`, and it never waits. `gpu_cmd_end` is valid while recording and outside a render pass. Transition and copy are valid while recording and outside a render pass. Bind and draw (§21) are valid while recording and inside one. Any other order is `INVALID_STATE`. A call that fails records nothing and does not change the state, with two exceptions. The buffer becomes *initial*, and any recording it held is lost, when the driver fails (a) in `gpu_cmd_end`, or (b) in `gpu_cmd_begin` while it starts the new recording, after every check has passed. A driver failure while `gpu_cmd_begin` asks whether the submission has finished is not (b): the buffer stays *submitted*, because the GPU may still use it. *Reason for (b):* D3D12 starts a recording in two steps. The allocator's reset [reuses the memory of the old recording](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandallocator-reset), and the list's reset after it [can still run out of memory](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-reset). Vulkan says that an out-of-memory error [modifies no existing object](https://docs.vulkan.org/spec/latest/chapters/fundamentals.html#fundamentals-errorcodes), but we found no such statement for its other errors. Every backend can drop the old recording, so the contract has one result for all. *Upstream:* a D3D12 allocator [is not reset while the GPU uses it](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandallocator-reset), and a Vulkan command buffer [is not begun while pending](https://docs.vulkan.org/refpages/latest/refpages/source/vkBeginCommandBuffer.html). After a failed `Close`, a D3D12 list [can never be reset](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-reset), so that backend needs a new list for the next recording. *Test:* a table of every call in every state; with an injected driver failure, (a), and (b) from *ended*: submit is then `INVALID_STATE` and a new recording works; a failed query of the submission leaves the buffer *submitted*.

**GPU-051 (render pass).** `gpu_cmd_begin_render_pass` takes one colour target with `RENDER_TARGET` usage and clears all of it to `clear_color`; `gpu_cmd_end_render_pass` stores the result. The target is in `RENDER_TARGET` when the pass runs. Beginning inside a pass, or ending outside one, is `INVALID_STATE`. An empty pass is how a texture is cleared; draws (GPU-123) go between the two calls. There is no separate clear command, because Metal clears through [a pass's load action](https://developer.apple.com/documentation/metal/mtlloadaction/clear). *Test:* clear, copy, compare every pixel.

**GPU-052 (clear values).** A NaN or infinite component is `INVALID_ARGUMENT`. The backend clamps the others to [0, 1]. 0.0 is stored as 0 and 1.0 as 255; any other value `v` is stored within 1 of `v * 255`. Channels are linear, with no sRGB encoding. *Upstream:* Vulkan allows [either nearest integer, and requires exact 0 and 1](https://docs.vulkan.org/spec/latest/chapters/fundamentals.html); D3D [rounds to nearest](https://learn.microsoft.com/en-us/windows/win32/direct3d10/d3d10-graphics-programming-guide-resources-data-conversion). *Test:* 0, 1, 0.5, -1, 2, NaN.

**GPU-053 (`gpu_cmd_copy_texture_to_buffer`).** Copies the rectangle `x, y, width, height` of a texture in `COPY_SOURCE` to `destination`. Row `r` starts at `destination_offset + r * bytes_per_row`; row 0 is the top row; each pixel is 4 bytes in the order the format names. Padding bytes between rows are not specified. `INVALID_ARGUMENT`: a `width` or `height` of 0; a rectangle outside the texture (`x > texture width` or `width > texture width - x`, and the same for `y` and `height`, never computed as a sum); a layout that breaks GPU-054; a source without `COPY_SOURCE` usage; a destination without `COPY_DESTINATION` usage; a last byte beyond the buffer. After the rectangle and the layout are known to be valid, the last byte is computed in `uint64_t` as `bytes_per_row * (height - 1) + width * 4` and compared with `size - destination_offset`, after `destination_offset <= size` is known, so nothing overflows. The usage of the destination is checked because an upload buffer (GPU-040) cannot receive a copy: Vulkan [requires the transfer-destination usage](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdCopyImageToBuffer.html), and D3D12 [keeps upload heaps in a read state](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_heap_type). The engine makes the check itself, so the result is the same on every backend. *Test:* each bound exact and one past it, `x` and `y` of `UINT32_MAX`, offsets near `UINT64_MAX`, and a `VERTEX` buffer as the destination.

**GPU-054 (copy layout).** `bytes_per_row` is a multiple of `GPU_COPY_ROW_ALIGNMENT` (256), at least `width * 4` and at most `max_texture_dimension_2d * 4`, both computed in `uint64_t`. `destination_offset` is a multiple of `GPU_COPY_OFFSET_ALIGNMENT` (512). These are constants and not capabilities, so a caller has one code path. *Upstream:* the multiples are [D3D12's](https://learn.microsoft.com/en-us/windows/win32/direct3d12/upload-and-readback-of-texture-data); the maximum is [Metal's](https://developer.apple.com/documentation/metal/mtlblitcommandencoder/copy(from:sourceslice:sourcelevel:sourceorigin:sourcesize:to:destinationoffset:destinationbytesperrow:destinationbytesperimage:)); Vulkan's [row length in texels](https://docs.vulkan.org/refpages/latest/refpages/source/VkBufferImageCopy.html) can express both. *Test:* 255, 256, 257 and the maximum.

---

## 9. Submission

**GPU-060 (`gpu_queue_submit`).** Submits one *ended* command buffer and returns its value. A device's first value is 1; each later one is greater; 0 and `UINT64_MAX` are never returned. Submissions run in order, and transitions order work across them. A buffer that is not *ended* is `INVALID_STATE`: one recording is submitted once, because Metal [commits a command buffer only one time](https://developer.apple.com/documentation/metal/mtlcommandbuffer/commit()). On failure `*out_value` is 0, no value is used, and the buffer stays *ended*. *Test:* values increase; a second submit fails.

**GPU-061 (`gpu_queue_wait`).** Waits until the submission with this value, and all before it, have finished. A timeout is not an error: the result is `SUCCESS` with `*out_reached == false`. Value 0 is reached at once. A value never returned by `gpu_queue_submit`, `UINT64_MAX` included, is `INVALID_ARGUMENT`, so it cannot hang. `timeout_ns` 0 only asks. `UINT64_MAX` waits until the work finishes or the device is lost. A backend whose timer is coarser rounds the timeout up and never down to a busy loop. On a lost device the result is `NOT_SUPPORTED`, at once. *Upstream:* [`vkWaitSemaphores`](https://docs.vulkan.org/refpages/latest/refpages/source/vkWaitSemaphores.html) has the same timeout rules. *Test:* 0, the last value, the last value + 1, `UINT64_MAX`.

**GPU-062 (visibility).** When a wait reports a value reached, the bytes its copies wrote can be read through a new mapping. The backend adds what its API needs: in Vulkan a [barrier to the host](https://docs.vulkan.org/refpages/latest/refpages/source/vkInvalidateMappedMemoryRanges.html) in the submission and an invalidate when mapping memory that is not coherent. For the other direction, CPU writes to an `UPLOAD` buffer, a Vulkan submission itself [makes earlier host writes available](https://docs.vulkan.org/spec/latest/chapters/synchronization.html); memory that is not coherent also needs a flush at unmap, because unmapping [does not flush](https://docs.vulkan.org/refpages/latest/refpages/source/vkFlushMappedMemoryRanges.html). The caller limits how many frames are in flight by waiting on older values. *Test:* the readback in GPU-051.

---

## 10. Entry points

*Thread* is the platform thread for every row (GPU-012). IA = `INVALID_ARGUMENT`, IS = `INVALID_STATE`, NS = `NOT_SUPPORTED`, OOM = `OUT_OF_MEMORY`. "—" means the function cannot fail.

| Entry point | Rule | Owner of the result | Lifetime | Failure codes |
|---|---|---|---|---|
| `gpu_instance_create` | GPU-020, GPU-021 | caller | until destroy | IA, IS, NS, OOM |
| `gpu_instance_destroy` | GPU-014 | — | ends the instance and its adapters | — |
| `gpu_instance_is_validation_active` | GPU-022 | value | — | — (`false`) |
| `gpu_instance_get_adapter_count` | GPU-023 | value | — | — (0) |
| `gpu_instance_get_adapter` | GPU-023 | instance | until the instance is destroyed | — (`NULL`) |
| `gpu_adapter_get_info` | GPU-024 | caller's struct | copy | IA |
| `gpu_device_create` | GPU-030 | caller | until destroy; inside the instance's | IA, NS, OOM |
| `gpu_device_destroy` | GPU-014 | — | ends the device and its queue | — |
| `gpu_device_get_capabilities` | GPU-031 | caller's struct | copy | IA |
| `gpu_device_can_present` | GPU-071 | value | true when asked | IA, NS, OOM |
| `gpu_device_get_queue` | GPU-032 | device | until the device is destroyed | — (`NULL`) |
| `gpu_buffer_create` | GPU-040 | caller | until destroy; inside the device's | IA, NS, OOM |
| `gpu_buffer_destroy` | GPU-014 | — | ends the buffer and its mapping | — |
| `gpu_buffer_map` | GPU-041 | buffer | until unmap or destroy | IA, IS, NS, OOM |
| `gpu_buffer_unmap` | GPU-041 | — | ends the mapping | — |
| `gpu_texture_create` | GPU-045 | caller | until destroy; inside the device's | IA, NS, OOM |
| `gpu_texture_destroy` | GPU-014, GPU-084 | — | ends the texture | — |
| `gpu_command_buffer_create` | GPU-050 | caller | until destroy; inside the device's | IA, NS, OOM |
| `gpu_command_buffer_destroy` | GPU-014 | — | ends the command buffer | — |
| `gpu_cmd_begin` | GPU-050 | — | starts a recording | IA, IS, NS, OOM |
| `gpu_cmd_end` | GPU-050 | — | ends the recording | IA, IS, NS, OOM |
| `gpu_cmd_transition_texture` | GPU-047 | — | texture is used until the submission finishes | IA, IS, NS, OOM |
| `gpu_cmd_begin_render_pass` | GPU-051, GPU-052 | — | as above | IA, IS, NS, OOM |
| `gpu_cmd_end_render_pass` | GPU-051 | — | as above | IA, IS, NS, OOM |
| `gpu_cmd_copy_texture_to_buffer` | GPU-053, GPU-054 | — | as above, and the buffer | IA, IS, NS, OOM |
| `gpu_queue_submit` | GPU-060, GPU-086 | value | valid for the device's life | IA, IS, NS, OOM |
| `gpu_queue_wait` | GPU-061 | value | true when asked | IA, NS, OOM |
| `gpu_surface_create` | GPU-070, GPU-073 | caller | until destroy; inside the instance's and the window's | IA, IS, NS, OOM |
| `gpu_surface_destroy` | GPU-014, GPU-073 | — | ends the surface | — |
| `gpu_swapchain_create` | GPU-080 | caller | until destroy; inside the device's and the surface's | IA, IS, NS, OOM |
| `gpu_swapchain_destroy` | GPU-014 | — | ends the swapchain and its images | — |
| `gpu_swapchain_configure` | GPU-073, GPU-081 | swapchain | images live until the next configure or destroy | IA, NS, OOM |
| `gpu_swapchain_get_info` | GPU-082 | caller's struct | copy | IA, IS |
| `gpu_swapchain_acquire` | GPU-083, GPU-084, GPU-086 | swapchain | image is usable until present, configure or destroy | IA, IS, NS, OOM |
| `gpu_swapchain_present` | GPU-083, GPU-085, GPU-086 | — | ends the use of the image | IA, IS, NS, OOM |
| `gpu_shader_create` (*part 2*) | GPU-101, GPU-102 | caller | until destroy; inside the device's | IA, NS, OOM |
| `gpu_shader_destroy` (*part 2*) | GPU-014, GPU-103 | — | ends the shader; pipelines made from it stay valid | — |
| `gpu_graphics_pipeline_create` (*part 2*) | GPU-110, GPU-111 | caller | until destroy; inside the device's | IA, NS, OOM |
| `gpu_pipeline_destroy` (*part 2*) | GPU-014, GPU-111 | — | ends the pipeline | — |
| `gpu_cmd_bind_pipeline` (*part 2*) | GPU-121 | — | pipeline is used until the submission finishes; bound until the pass ends | IA, IS, NS, OOM |
| `gpu_cmd_bind_vertex_buffer` (*part 2*) | GPU-122 | — | as above, for the buffer | IA, IS, NS, OOM |
| `gpu_cmd_draw` (*part 2*) | GPU-123 | — | uses what is bound | IA, IS, NS, OOM |

---

## 11. Surface

**GPU-070 (`gpu_surface_create`).** Reads the window's native record (PLATFORM-070) and connects it to the instance, logging its type (`X11`, `WAYLAND`, `WIN32`, `COCOA`). A `NULL` window is `INVALID_ARGUMENT`. So is a record in which a field that the table of PLATFORM-071 fills for its type is `NULL` or 0, for example a `NULL` display or an X11 window ID of 0. A record type the backend or the installed driver cannot use is `NOT_SUPPORTED`. A window that already has a live `GpuSurface` is `INVALID_STATE`; the backend finds it in the instance's own list. The surface uses the window as PLATFORM-072 permits and never changes it, except for installing the `CAMetalLayer` (GPU-073); of a `WIN32` record it only reads the handles. *Test:* #62's malformed records.

**GPU-071 (`gpu_device_can_present`).** Answers whether this device can make a swapchain for this surface: the queue can present to it, the surface offers one of the two formats of GPU-045, and, on Wayland, the present mode of GPU-088. "No" is `SUCCESS` with `false`. A `true` can become out of date if the surface is lost. *Upstream:* Vulkan asks [per queue family and surface](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPhysicalDeviceSurfaceSupportKHR.html); D3D12 and Metal have no such query that we found, so on a device with `GPU_CAPABILITY_PRESENT` those backends answer `true` for their own surface type (§13). *Test:* a device without `GPU_CAPABILITY_PRESENT` answers `false`.

**GPU-072 (surface loss).** When the window system takes the surface away ([`VK_ERROR_SURFACE_LOST_KHR`](https://docs.vulkan.org/refpages/latest/refpages/source/VkResult.html), or a broken Wayland or X11 connection), configure, acquire and present on it return `NOT_SUPPORTED` from then on, logged once at `ERROR`. The device is not lost and offscreen work continues. Recovery is a new swapchain and surface. *Test:* close the display connection (as in #61); offscreen submit still works.

**GPU-073 (Cocoa layer).** On a `COCOA` surface the GPU backend creates the `CAMetalLayer`, owns its properties, and is the only one that sets them. The platform backend and the caller do nothing.
- *Install:* `gpu_surface_create` assigns a new layer to the view's `layer` and then sets `wantsLayer`, the order that [makes the view host the layer](https://developer.apple.com/documentation/appkit/nsview/wantslayer).
- *Scale:* the backend sets `contentsScale` to the window's [`backingScaleFactor`](https://developer.apple.com/documentation/appkit/nswindow/backingscalefactor) in `gpu_surface_create`, and again in every `gpu_swapchain_configure` before it reads the surface's size. Apple leaves this to whoever [creates the layer, whose default is 1.0](https://developer.apple.com/documentation/quartzcore/calayer/contentsscale); a layer that nobody scaled stayed at 1.0 on a 2.0 display (#166). The scale decides the size in pixels: [MoltenVK](https://github.com/KhronosGroup/MoltenVK/blob/v1.4.2/MoltenVK/MoltenVK/OS/CAMetalLayer%2BMoltenVK.mm#L32-38) and [Mesa](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-26.3.3/src/vulkan/wsi/wsi_common_metal_layer.m#L17-43) report the layer's bounds times `contentsScale`, and a Metal backend sets [`drawableSize`](https://developer.apple.com/documentation/quartzcore/cametallayer/drawablesize) itself.
- *Another display:* the backend observes nothing. A move to a display with another scale changes the framebuffer size, which queues `FRAMEBUFFER_RESIZED` (PLATFORM-042); the caller then configures (GPU-089), and that sets the scale. Until then the old scale stays. Should the size in pixels happen not to change, the images still have the right size, and only the scale is old until the next configure.
- *Destroy:* `gpu_surface_destroy` releases the backend's own reference and leaves the view alone. It neither removes the layer nor restores the previous one, because PLATFORM-072 sanctions only installing. The view keeps the layer, which may still show the last image, until the window is destroyed or a later surface on it installs a new layer. A `gpu_surface_create` that fails after installing leaves its layer there too. A layer is never replaced while its surface is live (GPU-070), which would make MoltenVK [report the surface as lost](https://github.com/KhronosGroup/MoltenVK/blob/v1.4.2/MoltenVK/MoltenVK/GPUObjects/MVKSurface.mm#L105-121).

*Test:* `contract/gpu_surface_native` on macOS (#174), with a window and view that the test makes: after create, the layer's scale equals the window's; the test then sets the layer's `contentsScale` to 3, configures, and finds the window's scale again and `gpu_swapchain_get_info` equal to the view's size in pixels, which fails without the scaling in configure even on a display with scale 1.0. On such a display, the one CI has (#166), only this configure half can catch a missing scale: the check after create passes there with the default of 1.0 too. After destroy the view still has the same layer, and a second surface installs another one and configures.

---

## 12. Swapchain

**GPU-080 (`gpu_swapchain_create`).** Binds a device to a surface. It creates no images: the swapchain starts *unconfigured*. A surface that already has a live swapchain is `INVALID_STATE`; both [Vulkan](https://docs.vulkan.org/refpages/latest/refpages/source/vkCreateSwapchainKHR.html) and [DXGI](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgifactory2-createswapchainforhwnd) allow one per window. It is `NOT_SUPPORTED` when `gpu_device_can_present` would answer `false`, and when the device already has as many live swapchains as the backend supports. That number is the backend's choice, but at least 16; a leaked swapchain (GPU-014) still counts. *Reason:* a submission may have to wait for every acquired image and may not allocate (GPU-013), so a backend may keep a fixed table; the Vulkan backend's holds 16. The limit is the engine's own, not one of a graphics API, so every backend can meet the minimum. *Test:* a second create on one surface fails, and succeeds after the first is destroyed; a create beyond the backend's limit is `NOT_SUPPORTED` and allocates nothing.

**GPU-081 (`gpu_swapchain_configure`).** Creates the images for a size in pixels. A `width` or `height` of 0 is `INVALID_ARGUMENT`: a minimized window is not configured at all. Above `max_texture_dimension_2d` it is `NOT_SUPPORTED`. Any other size is clamped to what the surface accepts, and the image count is the backend's choice within the surface's limits. It first waits for all submissions of the device, then drops an acquired image that was not presented; earlier `GpuTexture` pointers of this swapchain become invalid. If the surface has no area at that moment although the caller passed a nonzero size, which Vulkan [allows on Win32 and X11](https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html), the result is `SUCCESS` without images, and acquire reports `RECONFIGURE`. A call refused by its checks (GPU-010), which are a bad argument, a size above the limit, and a device or surface that the checks find lost, changes nothing: a configured swapchain stays configured, and an acquired image stays acquired. After any later failure the swapchain is *unconfigured* and may be configured again. *Test:* 0x0, 0x1, `UINT32_MAX`, each also on a configured swapchain, which then presents without another configure; configure and destroy with an image acquired, both before and after a submission, and configure and destroy after a present forced to fail with `OUT_OF_MEMORY`; no validation error in any of them.

**GPU-082 (`gpu_swapchain_get_info`).** Gives the real width, height and format, which the caller uses instead of the size it asked for. The format is `BGRA8_UNORM` or `RGBA8_UNORM`, chosen by the backend. An *unconfigured* swapchain is `INVALID_STATE`. When configure succeeded without images, width and height are 0. *Test:* before the first configure, and after one that was clamped.

**GPU-083 (status).** Acquire and present return an `EngineResult` and a `GpuSwapchainStatus`. The status is meaningful only on `SUCCESS`; on failure it is `NONE`.
- `READY`: acquire gave an image; present handed it over.
- `RECONFIGURE`: from acquire, no image was given (`*out` is `NULL`); from present, the image was consumed and may or may not be shown. The caller configures with the current framebuffer size before the next acquire. It is a **hint**: some systems never report it, so the caller also configures on every `FRAMEBUFFER_RESIZED` event and whenever the size differs (GPU-089), and never at 0x0.
- `SKIPPED`: only from acquire. No image became free within the bound; nothing is wrong. The caller draws nothing and calls `platform_wait_events` (GPU-089).

*Test:* a resized X11 window gets one of the first two, never an error.

**GPU-084 (`gpu_swapchain_acquire`).** Gives the next image, borrowed, in `PRESENT` with **undefined contents**, usage `RENDER_TARGET` only. The backend does any first transition that the API needs, as for a texture, so an image that the caller never draws to can still be presented. It waits at most **one second** in total, Wayland pacing included, and then reports `SKIPPED`; backends SHOULD use less where they can choose. No backend passes an infinite timeout. GPU-086 says what holds where a driver ignores the timeout. The bound is not a parameter, because Metal [waits up to one second](https://developer.apple.com/documentation/quartzcore/cametallayer/nextdrawable()) and [offers no other finite value](https://developer.apple.com/documentation/quartzcore/cametallayer/allowsnextdrawabletimeout). A suboptimal acquire returns `READY` with the image, and the following present reports `RECONFIGURE`; an out-of-date one reports `RECONFIGURE` without an image. `INVALID_STATE`: *unconfigured*, or an image is already acquired. `gpu_texture_destroy` on a swapchain image logs `ERROR` and does nothing. *Test:* a second acquire fails; an acquire on a hidden window returns within the bound.

**GPU-085 (`gpu_swapchain_present`).** Hands over the acquired image, after all work submitted so far. The image is in `PRESENT` when that work ends. `INVALID_STATE`: no image is acquired, or nothing was submitted since the acquire. On `SUCCESS`, and on `NOT_SUPPORTED`, the image is no longer acquired; on `OUT_OF_MEMORY` it still is, and present may be called again. Present never reports `SKIPPED`. It never tears, and it is synchronized with the display; GPU-086 and GPU-088 say how far that paces the caller. How the present waits for the GPU is hidden: a Vulkan backend keeps **one present semaphore per swapchain image**, because the semaphore is free only after [the same image is acquired again **and** that acquire's own semaphore is waited on](https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html); the image index alone does not prove it, and neither does a completed submission. The submission that present requires after each acquire carries that wait (§13). *Test:* present without acquire, twice, and without a submission; after a configure, present every image once with a submission that never touches it; no validation error in at least 300 frames with a configure in between (#111), nor when a present forced to fail with `OUT_OF_MEMORY` is followed by another submission and a second present.

**GPU-086 (bounds on Win32 and Cocoa).** On a `WIN32` or `COCOA` surface, **each** call of `gpu_swapchain_acquire`, `gpu_queue_submit` and `gpu_swapchain_present` returns within **one second**, whether the window is visible, hidden, covered or minimized.
- *Why all three:* the driver chooses where it waits for an image. MoltenVK [does not use the acquire timeout](https://github.com/KhronosGroup/MoltenVK/blob/v1.4.2/MoltenVK/MoltenVK/GPUObjects/MVKSwapchain.mm#L77-104). It [takes the drawable when work first needs it](https://github.com/KhronosGroup/MoltenVK/blob/v1.4.2/MoltenVK/MoltenVK/GPUObjects/MVKImage.mm#L1605-1637), and [by default](https://github.com/KhronosGroup/MoltenVK/blob/v1.4.2/Docs/MoltenVK_Configuration_Parameters.md#mvk_config_synchronous_queue_submits) does so on the calling thread, so the wait shows up in submit (#166).
- *What the backend does:* it passes a finite timeout wherever the API takes one, and adds no wait for the display to submit or present. Where the driver ignores the timeout, the bound is the driver's own, and the test checks it. §16 item 9 lists what is not proven.
- *Results:* a hidden window is not an error. Where nothing else fails, acquire reports `READY`, `SKIPPED` or `RECONFIGURE`; submit returns `SUCCESS`; present reports `READY` or `RECONFIGURE`. No status says "hidden", and `READY` does not say that anyone saw the image: D3D12 [must use a flip-model swapchain](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/ne-dxgi-dxgi_swap_effect), which [never receives `DXGI_STATUS_OCCLUDED`](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/dxgi-status), so not every backend could report it.
- *What paces the loop:* the driver's display synchronization (§13, Present), and nothing else while images are presented. It is not a promise of a minimum time. On macOS hidden and covered windows still took about 7 ms per frame on the development Mac (#166); on the Windows runner a software driver paced nothing, not even a visible window (#167). Only an iteration that presented nothing is paced by the caller (GPU-089); a minimized window is one, because its size is 0x0. This is the contract's answer to `platform.md` §6, which leaves pacing a hidden window to it.

*Test:* `contract/gpu_present` on macOS (#174) and Windows (#175), one case each for a resize, a minimized window whose swapchain stays configured, and a hidden window: it times every acquire, submit and present, and fails if one takes 1.5 seconds (the bound plus 0.5 for scheduling) or returns anything not listed above. With the drivers of CI the hidden case must present at least one image, so that submit and present are really timed. It asserts no minimum time.

**GPU-088 (Wayland pacing).** A backend that presents to a Wayland surface MUST NOT let a hidden window block the platform thread. It uses the `MAILBOX` present mode, which Vulkan [requires every Wayland surface to offer](https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html), and paces itself with its own frame callback:
- Before each present it requests `wl_surface.frame`. The request [takes effect on the next commit](https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/protocol/wayland.xml#L1566-1602), which is the one [the driver makes inside `vkQueuePresentKHR`](https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html).
- The next acquire waits for that callback within the bound of GPU-084, and otherwise returns `SKIPPED`. The callback stays outstanding for a later acquire. The compositor [should not signal it while the surface is not visible](https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/protocol/wayland.xml#L1566-1602), so `SKIPPED` is the normal result for a hidden window.
- The first acquire after a configure has no callback to wait for, and does not wait. Configure and destroy drop an outstanding callback. So does a present that the driver rejected, because it committed nothing and the callback would never fire.
- The callback lives on a private event queue, set through [a proxy wrapper](https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/src/wayland-client.c#L2645-2692). The backend reads with [`wl_display_prepare_read_queue`](https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/src/wayland-client.c#L1867-1922) and a bounded poll, and dispatches only that queue, never the platform's.
- The backend never commits, attaches or sets state on the `wl_surface` itself.

Requesting a frame callback and presenting are **use** of the surface, not a mutation in the sense of PLATFORM-072. A driver that does not offer `MAILBOX` breaks its specification; `gpu_device_can_present` then answers `false`, because `FIFO` would leave the wait inside the driver. *Test:* #62 and #111: on a hidden window acquire returns `SKIPPED` within the bound, and the platform's events still arrive through `platform_pump_events`.

**GPU-089 (frame loop).** The loop every backend supports: pump events; read the size with `platform_window_get_framebuffer_size`; if it is 0x0, call `platform_wait_events` and start again; configure if the swapchain is *unconfigured*, if a resize event or `RECONFIGURE` is pending, or if the size differs from the one last **passed** to configure; acquire; on `READY`, record, submit and present. After any iteration that presented nothing, the caller calls `platform_wait_events` with a **finite** timeout, because neither a frame callback nor a freed image is a platform event and nothing else would wake it. The caller compares with the size it passed, not with `gpu_swapchain_get_info`, whose size may be clamped and would differ in every frame. Events alone are not enough: creating a window queues none (PLATFORM-041), and a full queue drops them (PLATFORM-052). *Test:* the first frame presents without any resize event; a resize whose event is discarded still configures (#111); the application's loop runs with the window minimized and restored, and uses no busy wait (#114).

---

## 13. How each API implements it

One row per concept, with the upstream page for each API. Where no upstream statement was found, the cell says so, and that backend proves the behaviour with the shared test before it is accepted. No row needs a caller to know which backend runs.

| Concept | Vulkan 1.3 | D3D12 / DXGI | Metal |
|---|---|---|---|
| Instance (GPU-020) | [`vkCreateInstance`][vk-inst] | [`CreateDXGIFactory2`][dx-factory] | no object; the backend's own struct holds [`MTLCopyAllDevices`][mt-devices] |
| Adapter list (GPU-023) | [`vkEnumeratePhysicalDevices`][vk-enum] | [`EnumAdapters1`][dx-enum] | [`MTLCopyAllDevices`][mt-devices] |
| Adapter info (GPU-024) | [`VkPhysicalDeviceProperties`][vk-props] | [`DXGI_ADAPTER_DESC1`][dx-desc] | [`name`][mt-name], [`recommendedMaxWorkingSetSize`][mt-ws] |
| Validation (GPU-022) | [debug messenger][vk-msg] | [`EnableDebugLayer`][dx-debug], [`ID3D12InfoQueue`][dx-info] with a [limit][dx-info-limit] and a [count of discarded messages][dx-info-lost] | [`MTL_DEBUG_LAYER`][mt-val] in the environment |
| Device (GPU-030) | [version 1.3 features][vk-feat] | [`D3D12CreateDevice`][dx-dev] | [`MTLDevice`][mt-dev] |
| Queue (GPU-032) | [queue family][vk-dev] | [`ExecuteCommandLists`][dx-exec] | [`MTLCommandQueue`][mt-queue] |
| Largest buffer (GPU-031) | [`maxBufferSize`][vk-13p] | [address bits per resource][dx-va] | [`maxBufferLength`][mt-maxbuf] |
| Largest texture (GPU-031) | [`maxImageDimension2D`][vk-lim] | [16384][dx-fl] | [per GPU family][mt-fst] |
| Readback buffer (GPU-040) | [`vkAllocateMemory`][vk-alloc], host-visible | [`READBACK` heap][dx-heap] | [`makeBuffer`][mt-mkbuf], [shared storage][mt-shared] |
| Map (GPU-041) | [`vkMapMemory`][vk-map], [invalidate][vk-inv] | [`Map`][dx-map] | [`contents()`][mt-contents] |
| Texture (GPU-045) | [`VkImageCreateInfo`][vk-img]; initial layout is undefined, so the backend adds the first transition to the next submission | [`CreateCommittedResource`][dx-commit] with an initial state | [`makeTexture`][mt-mktex] |
| Transition (GPU-047) | [`VkImageMemoryBarrier2`][vk-barrier] | [`ResourceBarrier`][dx-barrier] | nothing; [tracked hazards][mt-hazard] |
| Recording (GPU-050) | [`vkBeginCommandBuffer`][vk-begin] | [allocator `Reset`][dx-areset], [`Close`][dx-close] | [`MTLCommandBuffer`][mt-cb], a new one per recording |
| Clearing pass (GPU-051) | [`vkCmdBeginRendering`][vk-rend], [load op clear][vk-att] | [`ClearRenderTargetView`][dx-clear] | [`MTLLoadAction.clear`][mt-clear] |
| Copy (GPU-053) | [`vkCmdCopyImageToBuffer`][vk-copy] | [`CopyTextureRegion`][dx-copy] | [blit copy][mt-blit] |
| Submission value (GPU-060) | [`vkQueueSubmit2`][vk-submit] signalling a [timeline semaphore][vk-tl] | [`Signal`][dx-signal] on a fence | [completion handler][mt-done] stores the value |
| Timed wait (GPU-061) | [`vkWaitSemaphores`][vk-wait] | [`SetEventOnCompletion`][dx-event], [`WaitForSingleObjectEx`][dx-wfso] | a [timed wait on a condition][mt-cond] that the [handler][mt-done] signals |
| Device loss (GPU-016) | [`VK_ERROR_DEVICE_LOST`][vk-dev] | [`GetDeviceRemovedReason`][dx-removed], [`GetCompletedValue`][dx-completed] | command buffer [`status`][mt-status] and [`error`][mt-error] |
| Surface (GPU-070) | [per window system][vk-wsi] | the `HWND` in [`CreateSwapChainForHwnd`][dx-sc] | a [`CAMetalLayer`][mt-layer] on the view, scaled by the backend (GPU-073) |
| Can present (GPU-071) | [surface support][vk-supp] | always: [`CreateSwapChainForHwnd`][dx-sc] takes a direct queue and an `HWND`. That every such pair works: no upstream statement; the backend proves it | always: the layer takes [a device][mt-ldev]. That every device works: no upstream statement; the backend proves it |
| Configure (GPU-081) | [`vkCreateSwapchainKHR`][vk-sc] | [`ResizeBuffers`][dx-resize] after releasing the buffers | [`drawableSize`][mt-size] |
| Acquire (GPU-084) | [`vkAcquireNextImageKHR`][vk-acq] with a finite timeout | bounded wait on the [latency waitable][dx-lat], then [`GetCurrentBackBufferIndex`][dx-idx] | [`nextDrawable()`][mt-next]; `nil` is `SKIPPED` |
| Needs configure (GPU-083) | [`VK_SUBOPTIMAL_KHR`, `VK_ERROR_OUT_OF_DATE_KHR`][vk-result] | never reported: [`Present`][dx-present] lists no such status, an old size [is scaled][dx-scaling], and [`ResizeBuffers`][dx-resize] is called when the window is resized | never reported: [`nextDrawable()`][mt-next] describes no such result, and configure sets [`drawableSize`][mt-size]. What an old size shows: no upstream statement; the backend proves it |
| Present (GPU-085) | [`vkQueuePresentKHR`][vk-present] | [`Present`][dx-present] with interval 1, buffer in [`PRESENT`][dx-pbar] | [`present(_:)`][mt-present] on a command buffer, [`displaySyncEnabled`][mt-sync] |
| Shader (GPU-101) | [`VkShaderModuleCreateInfo`][vk-shader] | [`D3D12_SHADER_BYTECODE`][dx-shader], kept by the backend until a pipeline is made | [`makeLibrary(data:)`][mt-lib], [`makeFunction(name:)`][mt-func] |
| Shader format query (GPU-100) | SPIR-V, always: [version 1.6 and below][vk-spirv] | DXIL, if the [highest shader model][dx-sm] is at least 6.0 | metallib, always |
| Vertex layout (GPU-110) | [`VkVertexInputAttributeDescription`][vk-attr] by location | [`D3D12_INPUT_ELEMENT_DESC`][dx-elem], semantic `TEXCOORD` with the location as index | [`MTLVertexDescriptor`][mt-vdesc] by attribute index |
| Pipeline (GPU-111) | [`VkGraphicsPipelineCreateInfo`][vk-pipe] with [`VkPipelineRenderingCreateInfo`][vk-prend] | [`D3D12_GRAPHICS_PIPELINE_STATE_DESC`][dx-pso] and a root signature that [allows the input layout][dx-rootsig] | [`makeRenderPipelineState`][mt-pso] |
| Viewport, scissor (GPU-113) | [`VkViewport`][vk-viewport] with a negative height, set when the pass begins | [`RSSetViewports`][dx-viewport], [`RSSetScissorRects`][dx-scissor], set when the pass begins | nothing; the [viewport][mt-viewport] and [scissor][mt-scissor] defaults are the whole target |
| Front face (GPU-112) | [`VK_FRONT_FACE_CLOCKWISE`][vk-front] | [`FrontCounterClockwise`][dx-raster] `FALSE` | [clockwise][mt-front], the default |
| Vertex memory (GPU-040) | [`vkAllocateMemory`][vk-alloc], host-visible; [flush][vk-flush] | [`UPLOAD` heap][dx-heap] | [`makeBuffer`][mt-mkbuf], [shared storage][mt-shared] |
| Bind pipeline (GPU-121) | [`vkCmdBindPipeline`][vk-bindp] | [`SetPipelineState`][dx-setpso], [`IASetPrimitiveTopology`][dx-topo] | [`setRenderPipelineState(_:)`][mt-setpso] |
| Bind vertex buffer (GPU-122) | [`vkCmdBindVertexBuffers`][vk-bindv] | [`IASetVertexBuffers`][dx-setvb], delayed until the draw, because the [view holds the stride][dx-vbv] | [`setVertexBuffer(_:offset:index:)`][mt-setvb] |
| Draw (GPU-123) | [`vkCmdDraw`][vk-draw] | [`DrawInstanced`][dx-draw] with one instance | [`drawPrimitives`][mt-draw] |
| Hidden window (GPU-086, GPU-088) | [`wl_surface.frame`][wl-frame] on Wayland; on Win32 and Cocoa the driver's own wait, in acquire, submit or present | the bounded [latency waitable][dx-lat], in acquire. That `Present` then does not wait longer: no upstream statement; the backend proves it | the bounded [`nextDrawable()`][mt-next], in acquire |

**Backend workarounds, invisible to the caller:**
- *Vulkan, semaphores:* they are binary, so the backend records two facts and never waits or signals twice.
  - *Is the acquire semaphore still to be waited on?* The first submission that succeeds after an acquire waits on it, at all stages, even if its commands never touch the image. This is the wait that frees the image's present semaphore (GPU-085). A submission that fails with an out-of-memory error [leaves its semaphores unaffected](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueSubmit2.html), so the next one carries the wait. The semaphore is given to another acquire only after the submission that waited on it has completed, because an acquire needs a semaphore with [no pending signal or wait](https://docs.vulkan.org/refpages/latest/refpages/source/vkAcquireNextImageKHR.html) (VUID-vkAcquireNextImageKHR-semaphore-01779).
  - *Does the image's present semaphore hold a signal that nothing consumed?* Present makes an empty submission that signals it, then calls `vkQueuePresentKHR`. The caller's submissions need no marking, because the signal [covers everything earlier in submission order](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueSubmit2.html). If `vkQueuePresentKHR` fails with an out-of-memory error, the semaphore [is unaffected](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueuePresentKHR.html) and stays signalled. The retry then submits two batches in one call: the first waits on the semaphore, the second signals it again. The new signal also covers work submitted between the attempts. An out-of-date or lost surface [still consumes the signal](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueuePresentKHR.html).
  - Before configure and destroy wait for the device's submissions, they drain an image that was not presented: one empty submission waits on the acquire semaphore **only if no submission has**, and on the present semaphore only if it holds a signal. A second wait on a consumed semaphore [is invalid](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueSubmit2.html) and might never end. Then [`vkQueueWaitIdle`](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueWaitIdle.html) waits for everything submitted; for presentation that is not a proof. With present fences, they then wait for those (below); without, the gap of §16 item 4 stays. Each step can run out of memory. Configure then returns `OUT_OF_MEMORY` and keeps the old swapchain and its semaphores, with both facts as the driver left them, so the next configure drains only what is left. Destroy leaks the swapchain (GPU-014).
  - *Has presentation released the present semaphore and the swapchain?* The backend asks the driver for [`VK_KHR_swapchain_maintenance1`](https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_swapchain_maintenance1.html) or its `EXT` form. It needs the instance extensions `VK_KHR_get_surface_capabilities2` and `surface_maintenance1`, the device extension `swapchain_maintenance1` of the same form (`KHR` or `EXT`) and the `swapchainMaintenance1` feature; without all of them it does not enable the device extension or the feature, and presents without a fence. With them every present carries a [present fence](https://docs.vulkan.org/refpages/latest/refpages/source/VkSwapchainPresentFenceInfoKHR.html), taken from a fixed set per swapchain whose signalled fences are reused, so present waits for nothing; when all 32 are pending, present returns `OUT_OF_MEMORY`. A present that fails with an out-of-memory error [leaves the fence unaffected](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueuePresentKHR.html); success, suboptimal, out-of-date and surface-lost [enqueue it](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueuePresentKHR.html); after any other error the backend can get, it is not waited for. Configure and destroy wait, without a timeout, for every enqueued fence of the swapchain, after which [its wait semaphores and the swapchain may be destroyed](https://docs.vulkan.org/refpages/latest/refpages/source/VkSwapchainPresentFenceInfoKHR.html). A lost device is not waited for. A failed wait follows the rule above. A fence that cannot be made makes present report the error, with the image still acquired after `OUT_OF_MEMORY` (GPU-085).
- *Vulkan, layouts:* a new swapchain image [has an undefined layout](https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html), so after its first acquire the backend adds its transition to `PRESENT` to the next submission, as for a texture. A transition out of `PRESENT` uses the [undefined old layout](https://docs.vulkan.org/refpages/latest/refpages/source/VkImageMemoryBarrier2.html).
- *Vulkan on macOS:* the surface extension takes a [`CAMetalLayer`](https://docs.vulkan.org/refpages/latest/refpages/source/VkMetalSurfaceCreateInfoEXT.html), not a view, so the Vulkan backend installs and scales the layer exactly as a Metal backend does (GPU-073).
- *D3D12:* back buffers [start in `COMMON`, which is `PRESENT`][dx-pbar], so they need no first transition. The backend creates a view for each clear target, and copies debug messages out of the info queue at the end of each call.
- *Metal:* completion handlers run on another thread, so they store only a value and a status; logging waits for the next call (GPU-012). `present(_:)` must be called before its command buffer is committed, and the caller's are committed already, so present commits one of the backend's own, which the GPU [starts after those ahead of it in the queue](https://developer.apple.com/documentation/metal/mtlcommandbuffer/commit()). The layer's [`framebufferOnly`](https://developer.apple.com/documentation/quartzcore/cametallayer/framebufferonly) default fits swapchain images, which cannot be copied. The layer offers BGRA8 but not RGBA8 among [its formats](https://developer.apple.com/documentation/quartzcore/cametallayer/pixelformat), which is why the backend chooses the format.

---

## 14. Optional features

| Optional | How the caller asks | Without it |
|---|---|---|
| Presenting at all | `GPU_CAPABILITY_PRESENT` | offscreen work is unaffected; `gpu_swapchain_create` is `NOT_SUPPORTED` |
| Presenting to one surface | `gpu_device_can_present` | try another adapter |
| Buffer and texture sizes | `gpu_device_get_capabilities` | larger sizes are `NOT_SUPPORTED` |
| A shader format | `GPU_CAPABILITY_SHADER_SPIRV`, `_DXIL`, `_METALLIB` | `gpu_shader_create` with that tag is `NOT_SUPPORTED`; the caller uses a format whose bit is set. With no bit set, the device can clear, copy and present but not draw |
| Validation | `gpu_instance_is_validation_active` | misuse is not reported |
| An adapter | the adapter count | the application decides (ADR-013) |

---

## 15. Requirements and rules

| Requirement of #102 | Rule |
|---|---|
| Result plus status, valid only on `SUCCESS` | GPU-083 |
| `RECONFIGURE` is a hint; configure on resize, never at 0x0 | GPU-083, GPU-089 |
| A suboptimal acquire uses the image and reports at present | GPU-084 |
| `SKIPPED` after a bounded wait, then `platform_wait_events` | GPU-089 |
| Device loss: `NOT_SUPPORTED`, logged, sticky; waits return; destroy valid; tests fail | GPU-016 |
| Device loss does not trigger #18 | GPU-011 |
| Explicit before and after transitions | GPU-047 |
| Third state for the copy, with the reason | GPU-046 |
| Acquired image is in `PRESENT` with undefined contents; no infinite acquire | GPU-084 |
| Increasing `uint64_t` per submission | GPU-060 |
| Timed wait | GPU-061 |
| D3D12's `UINT64_MAX` means failure | GPU-016 |
| Hidden present semaphores, one per image | GPU-085 |
| Vulkan 1.3 minimum, else `NOT_SUPPORTED` | GPU-030 |
| Every call on the platform thread | GPU-012 |
| Wayland pacing; use, not mutation | GPU-088 |
| Invalid, zero and maximum sizes | GPU-010 |
| Buffer sizes are `uint64_t` | GPU-040 |

| Requirement of #112 | Rule |
|---|---|
| Shader representation: a binary with a format tag | ADR-014, GPU-100 |
| Committed SPIR-V, its source, no compiler in the build | ADR-014 Decisions 4 and 5 |
| Shader module | GPU-101, GPU-103 |
| Malformed or unsupported binary; what the backend checks itself | GPU-102 |
| Vertex layout | GPU-110 |
| Graphics pipeline | GPU-111, GPU-112 |
| Vertex buffer and its binding | GPU-040, GPU-041, GPU-122 |
| Viewport | GPU-113 |
| Draw | GPU-123, GPU-124 |

| Requirement of #169 | Rule |
|---|---|
| Who sets the Cocoa layer's scale, and when; another display | GPU-073 |
| What destroying a Cocoa surface does to the layer | GPU-073 |
| Hidden and covered windows: results and a bound per call | GPU-086 |
| What paces the loop there | GPU-086, GPU-089 |

| Obligation of ADR-013 | Rule |
|---|---|
| `VK_ERROR_INCOMPATIBLE_DRIVER` is `NOT_SUPPORTED`, logged (Decision 1) | GPU-021 |
| `none`: its device-creating entry points; no native handle (Decision 3) | GPU-026 |
| A result for "found none" that covers both loader forms (Decision 5) | GPU-021 |
| Any other instance or enumeration error is a different result (Decision 5) | GPU-021 |
| Enumeration lists adapters that device creation refuses (Decision 5) | GPU-023 |
| A missing validation layer is not `NOT_SUPPORTED` (Decision 5) | GPU-022 |

---

## 16. Known limits and deferred items

1. **The loader cannot tell a missing driver from a broken one.** Both are `NOT_SUPPORTED` or a count of 0 (ADR-013 Decision 5, *Known limit*).
2. **One graphics queue family.** A Vulkan device whose graphics family cannot present to a surface answers `false`, even if another family could. Reopen when such a machine matters.
3. **Behaviour without an upstream statement.** For Metal's rounding of clear values and shader outputs (GPU-052, GPU-112), for the points of GPU-103 and GPU-112 that say so, and for the cells of §13 that say so, none was found. The backend proves each with the shared test before it is accepted.
4. **Without present fences, destroying a Vulkan swapchain or its present semaphores is not proven safe.** Where the driver offers swapchain maintenance, configure and destroy wait for the present fences (§13). Where it does not, they drain and call `vkQueueWaitIdle` only. That covers the submissions, but not the present's own wait on its semaphore: idling [waits only for work submitted through functions that accept a fence, which an unextended present does not](https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html). The same guide says applications do this because core Vulkan has no better alternative, and that the validation layer therefore reports no error, so a clean validation run is **not** evidence. The remaining risk, on those drivers, is a driver that still uses a present semaphore or the swapchain when it is destroyed. With present fences the other limit is time: no upstream statement was found that a present fence signals in finite time, and configure and destroy wait for it without a timeout.
5. **Wayland pacing is only partly tried.** `contract/gpu_surface` (#62) checks that the frame callback fires. `contract/gpu_present` (#111) checks the pace, then `SKIPPED` and recovery with a stopped compositor. Both use headless Weston. No test minimizes a Wayland window: #106 saw the callback stop on one, but configuring a swapchain while the window is minimized has never been run. A contradiction comes back here.
6. **Not offered:** a query for device loss (each result already says it), copying a swapchain image, tearing or low-latency presentation, HDR and sRGB formats, a load operation that keeps contents, several swapchains in one present, setting the viewport or scissor, culling, primitives other than triangle lists, instancing, index buffers, a first vertex, several vertex buffers. Each is added when a caller needs it.
7. **A frozen Wayland compositor can hang the caller.** On Wayland, only acquire has a specified bound (GPU-084) among the swapchain calls. With the compositor stopped, `vkDestroySwapchainKHR` did not return within 8 seconds (measured in #106, Mesa 26.2.4). Mesa [makes a round trip](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-26.2.4/src/vulkan/wsi/wsi_common_wayland.c#L3685-3688) there, which [blocks until the compositor replies](https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/src/wayland-client.c#L1417-1464). So `gpu_swapchain_destroy` can hang until the compositor resumes or the connection breaks. From the same source, not from a run, so can `gpu_swapchain_configure` ([replacing a swapchain](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-26.2.4/src/vulkan/wsi/wsi_common_wayland.c#L3818-3823)), and `gpu_device_can_present` and `gpu_swapchain_create` (the [format query](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-26.2.4/src/vulkan/wsi/wsi_common_wayland.c#L2173), which [makes round trips](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-26.2.4/src/vulkan/wsi/wsi_common_wayland.c#L1647-1689)). Vulkan gives these calls no timeout. A hidden window on a running compositor is not this case.
8. **A leaked swapchain outlives its window.** After the leak of GPU-014 the caller still destroys the window, while the driver's objects remain; Mesa, for example, runs [threads for each X11 swapchain](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-26.2.4/src/vulkan/wsi/wsi_common_x11.c#L3371-3378). No upstream statement was found on what happens then. It needs a driver that runs out of memory during the drain.
9. **The bound of GPU-086 is measured, not guaranteed by every driver.** In runs where several images had not been held at once before, the longest calls were 42 ms with MoltenVK and 130 ms with lavapipe on macOS (#166), and under 2 ms with lavapipe on Windows (#167). What remains:
   - On macOS the Mesa drivers (lavapipe, KosmicKrisp) stalled in acquire for up to 1.17 seconds, more than the bound but within the test's limit. This was seen only after several images had been held at once, which GPU-084 does not let a caller do, but it then also hit later ordinary frames, even with a recreated swapchain. The cause is not verified (#166), so an ordinary caller is not proven safe from it. MoltenVK showed no such stall.
   - MoltenVK's source allows more. It [tries `nextDrawable()` once per image](https://github.com/KhronosGroup/MoltenVK/blob/v1.4.2/MoltenVK/MoltenVK/GPUObjects/MVKImage.mm#L1608-1631), and each try may [wait one second](https://developer.apple.com/documentation/quartzcore/cametallayer/nextdrawable()), so with three images a call could take about three seconds, and present, which [asks twice](https://github.com/KhronosGroup/MoltenVK/blob/v1.4.2/MoltenVK/MoltenVK/GPUObjects/MVKImage.mm#L1640-1648), more. It then records `VK_ERROR_OUT_OF_POOL_MEMORY`; a call that returned it would be `NOT_SUPPORTED` in the Vulkan backend. Neither was seen in #166.
   - Not tried: several submissions in flight, a display that sleeps, a locked session, a real display or graphics driver on Windows, a window dragged between displays.
   - A covered window was measured only in #166 and #167; the test of GPU-086 has no case for it.

   If `contract/gpu_present` exceeds the bound, or a user's machine does, the next step is bounded presentation for hidden windows in the Vulkan backend (task K of #165), not a longer bound.

## 17. Migration

`src/gpu/api.h` gained the declarations in §2 with #103 and gains those of §18 with #113; its allocator block does not change. Part 2 only adds: no signature, struct layout or value of part 1 changes. Nothing calls the GPU API today, so no caller changes. `result.md` §4 has a note for GPU-011.

---

## 18. Part 2: types and signatures

`src/gpu/api.h` gains these with #113. The rules of §3 apply to them unchanged: result order, threads, allocator, arguments, device loss.

```c
#define GPU_CAPABILITY_SHADER_SPIRV      (1u << 1)
#define GPU_CAPABILITY_SHADER_DXIL       (1u << 2)
#define GPU_CAPABILITY_SHADER_METALLIB   (1u << 3)
#define GPU_BUFFER_USAGE_VERTEX          (1u << 1)

#define GPU_SHADER_MAX_SIZE              (16u << 20)   /* bytes */
#define GPU_VERTEX_MAX_ATTRIBUTES        16u
#define GPU_VERTEX_MAX_STRIDE            2048u         /* bytes */

/* GpuMemory gains GPU_MEMORY_UPLOAD = 2. */
typedef enum GpuShaderFormat {
    GPU_SHADER_FORMAT_NONE = 0, GPU_SHADER_FORMAT_SPIRV = 1, GPU_SHADER_FORMAT_DXIL = 2, GPU_SHADER_FORMAT_METALLIB = 3
} GpuShaderFormat;
typedef enum GpuShaderStage  { GPU_SHADER_STAGE_NONE = 0, GPU_SHADER_STAGE_VERTEX = 1, GPU_SHADER_STAGE_FRAGMENT = 2 } GpuShaderStage;
typedef enum GpuVertexFormat {
    GPU_VERTEX_FORMAT_NONE = 0, GPU_VERTEX_FORMAT_FLOAT32X2 = 1, GPU_VERTEX_FORMAT_FLOAT32X3 = 2, GPU_VERTEX_FORMAT_FLOAT32X4 = 3
} GpuVertexFormat;

typedef struct GpuShaderDesc {
    const uint8_t *code; size_t code_size;   /* borrowed for the call; any alignment */
    int32_t format, stage;                   /* GpuShaderFormat, GpuShaderStage */
} GpuShaderDesc;
typedef struct GpuVertexAttribute { uint32_t location; int32_t format; uint32_t offset; } GpuVertexAttribute;
typedef struct GpuGraphicsPipelineDesc {
    const GpuShader *vertex_shader, *fragment_shader;
    const GpuVertexAttribute *attributes;    /* borrowed for the call */
    uint32_t attribute_count, vertex_stride;
    int32_t color_format;                    /* GpuFormat */
    uint32_t reserved;                       /* 0 */
} GpuGraphicsPipelineDesc;

EngineResult gpu_shader_create(GpuShader **out, GpuDevice *device, const EngineAllocator *allocator, const GpuShaderDesc *desc);
void         gpu_shader_destroy(GpuShader *shader);
EngineResult gpu_graphics_pipeline_create(GpuPipeline **out, GpuDevice *device, const EngineAllocator *allocator, const GpuGraphicsPipelineDesc *desc);
void         gpu_pipeline_destroy(GpuPipeline *pipeline);

EngineResult gpu_cmd_bind_pipeline(GpuCommandBuffer *cmd, GpuPipeline *pipeline);
EngineResult gpu_cmd_bind_vertex_buffer(GpuCommandBuffer *cmd, GpuBuffer *buffer, uint64_t offset);
EngineResult gpu_cmd_draw(GpuCommandBuffer *cmd, uint32_t vertex_count);
```

---

## 19. Shaders

**GPU-100 (formats).** A shader is a binary compiled offline, with a tag that names its format (ADR-014): `SPIRV`, `DXIL` or `METALLIB`. The device's capability flags say which tags it accepts. A caller selects its binary by the flags, never by backend, and handles the case that none is set. A Vulkan device always accepts `SPIRV`, a Metal device always `METALLIB`. A D3D12 device accepts `DXIL` only if its [highest shader model](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_shader_model) is at least 6.0, because feature level 11_0 [lists shader model "6.0/5.1"](https://learn.microsoft.com/en-us/windows/win32/direct3d12/hardware-feature-levels). *Test:* on Vulkan the `SPIRV` bit is set and the other two are not.

**GPU-101 (`gpu_shader_create`).** Makes a shader from `code_size` bytes at `code`. The bytes need no alignment and are not used after the call returns; a backend copies what it needs through `allocator`. The binary contains exactly one entry point, of the stage that `stage` names; its name is free, and the backend finds it.
The checks run in this order, and the first that fails decides the result:
1. `INVALID_ARGUMENT`: an argument that breaks GPU-015; `code` is `NULL`; `code_size` is 0; `format` or `stage` is `NONE` or unknown.
2. `NOT_SUPPORTED`: `code_size` is above `GPU_SHADER_MAX_SIZE`, or the device does not accept the format. No byte of `code` is read.
3. The checks of GPU-102: first those that give `INVALID_ARGUMENT` (the binary is malformed, holds no entry point or several, or one of another stage), then those that give `NOT_SUPPORTED` (it needs something this contract does not offer).
4. The driver: `NOT_SUPPORTED` when the device is lost (GPU-016) or the driver refuses the binary, `OUT_OF_MEMORY` for lack of memory.

Steps 1 to 3 do not call the allocator, so lack of memory never hides their result. Step 2 comes before the `INVALID_ARGUMENT` results of step 3, because a backend cannot judge a format it does not know, and must not walk a binary of unlimited size. A binary counts as malformed only once it is examined, so CORE-RESULT-012 still holds. So a size above the maximum is `NOT_SUPPORTED` even if it is not a multiple of 4, and `DXIL` bytes on a Vulkan device are `NOT_SUPPORTED` whether or not they are damaged.

*Test:* the same bytes with each known tag and an unknown one; malformed bytes with a tag the device does not accept; `code` at an odd address; sizes 0, `GPU_SHADER_MAX_SIZE + 1` and `SIZE_MAX`, with a counting allocator.

**GPU-102 (what the backend checks itself).** A driver need not reject a bad binary. Core Vulkan [assumes correct use; anything else is undefined and may end the program](https://docs.vulkan.org/spec/latest/chapters/fundamentals.html), and the code [must be valid SPIR-V](https://docs.vulkan.org/refpages/latest/refpages/source/VkShaderModuleCreateInfo.html). So the Vulkan and D3D12 backends check the binary, in every build type, before the driver sees it; Metal is described below. Every length read from the binary is compared with the bytes that remain before it is used, without a sum that can overflow.

The Vulkan backend walks the whole module once. The layout is SPIR-V's [physical layout](https://registry.khronos.org/SPIR-V/specs/unified1/SPIRV.html), the values are [those of its header](https://github.com/KhronosGroup/SPIRV-Headers/blob/vulkan-sdk-1.4.370.0/include/spirv/unified1/spirv.h):

| Check | Otherwise |
|---|---|
| `code_size` is a multiple of 4 and holds the 5-word header | IA |
| the first word is `0x07230203` in [the host's byte order](https://docs.vulkan.org/spec/latest/appendices/spirvenv.html) | IA |
| the version word is `0x00010000` (1.0) to `0x00010600` (1.6) with its lowest and highest bytes 0; 1.6 is the highest that [Vulkan 1.3 must accept](https://docs.vulkan.org/guide/latest/versions.html) | NS |
| every instruction has a word count of at least 1 that stays inside the module, and enough words for the fields read here | IA |
| exactly one `OpEntryPoint`; its execution model is `Vertex` or `Fragment` as `stage` says; its name is terminated inside the instruction | IA |
| the function that the entry point names is defined; each `OpFunction` is closed by an `OpFunctionEnd` before the next one and before the module ends | IA |
| every `OpCapability` is `Matrix` or `Shader`; there is no `OpExtension`. Vulkan forbids [a capability or extension that the device does not support](https://docs.vulkan.org/refpages/latest/refpages/source/VkShaderModuleCreateInfo.html) | NS |
| every `OpVariable` has storage class `Input`, `Output`, `Private` or `Function`. The others are resources and push constants, which part 2 cannot bind | NS |

If a module breaks several rows, all IA rows come before the NS rows (GPU-101, step 3). The function row finds a module that was cut between two instructions, since [function definitions come last](https://registry.khronos.org/SPIR-V/specs/unified1/SPIRV.html). One cut is not found: after a complete entry point, when a function that it calls is lost. Finding it needs a table of IDs, and it belongs to *What remains undefined* below.

A D3D12 backend checks the [container's header](https://github.com/microsoft/DirectXShaderCompiler/blob/v1.10.2611/include/dxc/DxilContainer/DxilContainer.h): its four-character code, its size against `code_size`, each part's offset and size, and the shader kind. A Metal backend has no documented file format to scan, so it loads the library first and then requires one name in [`functionNames`](https://developer.apple.com/documentation/metal/mtllibrary/functionnames) and the right [`functionType`](https://developer.apple.com/documentation/metal/mtlfunction/functiontype); a library that loads and breaks either is `INVALID_ARGUMENT`.

**A Metal library that does not load** follows the driver rule of GPU-101 step 4: `OUT_OF_MEMORY` when the error reports lack of memory, otherwise `NOT_SUPPORTED`, logged with the error's text. It is `INVALID_ARGUMENT` only when the error proves that the bytes are malformed. [The documented error codes](https://developer.apple.com/documentation/metal/mtllibraryerror-swift.struct/code) are compile failure and warning, file or function not found, unsupported and internal; none says "damaged library", so today none gives that proof. This is the one place where formats differ: damaged `SPIRV` or `DXIL` that fails a check above is always `INVALID_ARGUMENT`, damaged `METALLIB` may be `NOT_SUPPORTED`. A portable caller treats both as "this binary cannot be used".

**What remains undefined.** A binary that passes these checks but is still invalid may be refused by shader or pipeline creation with `NOT_SUPPORTED`, or be undefined behaviour. Vulkan's validation layer [passes modules to `spirv-val`](https://github.com/KhronosGroup/Vulkan-ValidationLayers/blob/vulkan-sdk-1.4.370.0/docs/shader_validation.md), so a Debug run with GPU-022 reports it. A shader binary is therefore as trusted as the program itself (ADR-014 Decision 6). *Test:* empty, one byte short, a module with a single function truncated at every word, wrong and byte-swapped magic, versions 0, 1.0, 1.6 and 1.7, word count 0, word count past the end, no entry point, two, the wrong stage, an unterminated name, a foreign capability, an extension, a uniform variable; ASan and UBSan stay silent and no validation message appears. For `METALLIB`, damaged bytes give either code and never a shader.

**GPU-103 (shader lifetime).** A shader is used only while `gpu_graphics_pipeline_create` runs. It may be destroyed as soon as that call returns, without waiting, and it may be used for several pipelines. *Upstream:* Vulkan allows this [while pipelines made from the module are in use](https://docs.vulkan.org/refpages/latest/refpages/source/vkDestroyShaderModule.html). For D3D12 no upstream statement was found that a pipeline state copies its bytecode, so that backend's pipeline keeps the bytes alive unless the test proves it unnecessary. A Metal pipeline is made from [function objects](https://developer.apple.com/documentation/metal/mtlrenderpipelinedescriptor/vertexfunction) that the backend can retain. *Test:* destroy both shaders right after creating the pipeline, then draw.

---

## 20. Graphics pipeline

**GPU-110 (vertex layout).** One vertex buffer holds all attributes, interleaved, advancing once per vertex. `attribute_count` is 1 to `GPU_VERTEX_MAX_ATTRIBUTES`. Each `location` is below `GPU_VERTEX_MAX_ATTRIBUTES` and used once. `vertex_stride` is a multiple of 4, from 4 to `GPU_VERTEX_MAX_STRIDE`. Each `offset` is a multiple of 4, and the attribute ends inside the stride (`offset <= stride` and `format size <= stride - offset`). Anything else is `INVALID_ARGUMENT`: the limits are constants and not capabilities, so a caller has one code path. The formats are 2, 3 or 4 floats of 32 bits, 8, 12 or 16 bytes.

`location` is what the shader declares: `layout(location = n)` in GLSL, the semantic `TEXCOORDn` in HLSL (also [what SPIRV-Cross writes](https://github.com/KhronosGroup/SPIRV-Cross/blob/vulkan-sdk-1.4.370.0/spirv_hlsl.cpp#L1060)), `[[attribute(n)]]` [in MSL](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf). An attribute that the shader does not read is allowed.

*Upstream, the smallest limit wins:*

| | Vulkan | D3D12 | Metal |
|---|---|---|---|
| Attributes | [at least 16](https://docs.vulkan.org/spec/latest/chapters/limits.html) | [32](https://learn.microsoft.com/en-us/windows/win32/direct3d12/constants) | [31](https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf) |
| Stride | [at least 2048](https://docs.vulkan.org/spec/latest/chapters/limits.html) | [2048](https://learn.microsoft.com/en-us/windows/win32/direct3d12/constants) for the structure | [no limit](https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf) |
| Alignment | [the component's 4 bytes](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdDraw.html) | [4 bytes](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm) for 32-bit components | [4 bytes](https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf) on some GPU families |
| The three formats | [mandatory](https://docs.vulkan.org/spec/latest/chapters/formats.html) | [required](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/format-support-for-direct3d-11-0-feature-level-hardware) | [`MTLVertexFormat`](https://developer.apple.com/documentation/metal/mtlvertexformat) |

*Test:* each limit exact and one past it, a repeated location, `offset` of `UINT32_MAX - 3`.

**GPU-111 (`gpu_graphics_pipeline_create`).** Makes an immutable pipeline from a vertex shader, a fragment shader, the layout and the format of the colour target. `INVALID_ARGUMENT`: a `NULL` shader, a shader in the wrong field, objects of another device, a layout that breaks GPU-110, a `color_format` that is `NONE` or unknown. A driver failure other than lack of memory is `NOT_SUPPORTED`. The call may be slow; the caller makes pipelines before the frame loop. Like a buffer, a pipeline is destroyed only after the submissions that use it have finished (GPU-014).

The two shaders fit each other and the layout: the vertex shader's inputs are all in the layout, and the fragment shader's inputs are all written by the vertex shader with the same type. Each API demands this in its own words, for example [Vulkan's interface matching](https://docs.vulkan.org/spec/latest/chapters/interfaces.html). The engine does not check it, because that is reflection. A mismatch may be refused with `NOT_SUPPORTED` or be undefined; validation reports it. *Test:* each argument; create, destroy, balanced allocator.

**GPU-112 (fixed state).** Not in the description, the same everywhere: triangle lists, filled, both faces drawn, clipped at the depth range, no depth or stencil, one sample, no blending, all four channels written. The fragment shader's output at location 0 (`SV_Target0`, `[[color(0)]]`) goes to the colour target and is converted as in GPU-052, except that a NaN's result is not specified. Because both faces are drawn, winding does not change **which pixels** are drawn. Each of these becomes a field when a caller needs another value.

A fragment shader can still see the winding, through `gl_FrontFacing` ([SPIR-V's `FrontFacing`](https://docs.vulkan.org/refpages/latest/refpages/source/FrontFacing.html)), `SV_IsFrontFace` or `[[front_facing]]`. So the front face is fixed too: a triangle is front-facing when its vertices run **clockwise as seen on the target**, with row 0 at the top. In the clip space of GPU-113, with Y up, that is also clockwise. *Upstream:*
- Vulkan: the backend sets [`VK_FRONT_FACE_CLOCKWISE`](https://docs.vulkan.org/refpages/latest/refpages/source/VkFrontFace.html). The face follows from the sign of the area [in framebuffer coordinates](https://docs.vulkan.org/spec/latest/chapters/primsrast.html), which is after the viewport. The negative height of GPU-113 is therefore already included, and the backend MUST NOT swap the value to make up for it.
- D3D12: `FrontCounterClockwise` is `FALSE`, its default; the order is judged [on the render target](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_rasterizer_desc).
- Metal: [clockwise is the default](https://developer.apple.com/documentation/metal/mtlrendercommandencoder/setfrontfacing(_:)). That the order is judged on the target: no upstream statement; the backend proves it with the shared test.

*Test:* the same triangle with both windings covers the same pixels; a fragment shader that writes one colour for a front face and another for a back face gives the front colour for the clockwise one.

**GPU-113 (clip space and viewport).** The vertex shader writes a clip-space position. After division by `w`, x runs from -1 (left) to 1 (right), y from -1 (bottom) to **1 (top)**, z from 0 to 1. This maps to the whole colour target, whose row 0 is the top (GPU-053). The viewport and the scissor rectangle always cover the whole target of the current pass; there is no call to set them. *Upstream:* this is the space of [Direct3D](https://learn.microsoft.com/en-us/windows/win32/direct3d11/d3d10-graphics-programming-guide-rasterizer-stage-getting-started) and [Metal](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf). The Vulkan backend reaches it with [a viewport of negative height whose `y` is the target's height](https://docs.vulkan.org/refpages/latest/refpages/source/VkViewport.html), core since 1.1, so shader sources contain no flip. A viewport of `max_texture_dimension_2d` is allowed, because Vulkan's viewport limit [covers the largest attachment](https://docs.vulkan.org/spec/latest/chapters/limits.html). *Test:* a triangle in the upper left quarter colours the first rows of the readback, and only their left half.

---

## 21. Binding and drawing

**GPU-121 (`gpu_cmd_bind_pipeline`).** Selects the pipeline for the following draws of this pass. Outside a render pass it is `INVALID_STATE`. A pipeline whose `color_format` differs from the format of the pass's target is `INVALID_ARGUMENT`; this check needs the pass, so it comes after the state check. A swapchain's format is known only after configure (GPU-082) and may change with the next one: the caller compares it and makes a new pipeline if it differs. Bindings end with the pass, because in Metal they [belong to the encoder](https://developer.apple.com/documentation/metal/mtlrendercommandencoder/setrenderpipelinestate(_:)); each pass binds again. *Test:* before, inside and after a pass; a BGRA8 pipeline on an RGBA8 target.

**GPU-122 (`gpu_cmd_bind_vertex_buffer`).** Selects the buffer and the byte `offset` at which vertex 0 starts. Outside a render pass it is `INVALID_STATE`. A buffer without `VERTEX` usage, an `offset` that is not a multiple of 4, or one that is not below the buffer's size is `INVALID_ARGUMENT`. The pipeline and the buffer may be bound in either order. Binding again replaces the earlier one. *Test:* `offset` at size - 4, at size and near `UINT64_MAX`; both orders.

**GPU-123 (`gpu_cmd_draw`).** Draws `vertex_count / 3` triangles from the bound buffer. The checks run in this order:
1. `vertex_count` is 0 or not a multiple of 3: `INVALID_ARGUMENT`.
2. Outside a render pass, or no pipeline or no vertex buffer bound in this pass: `INVALID_STATE`.
3. The vertices do not fit: `INVALID_ARGUMENT`. With `end` the largest `offset + format size` of the layout, the last byte is computed in `uint64_t` as `(vertex_count - 1) * vertex_stride + end` and compared with `buffer size - bound offset`. It cannot overflow, because the stride is at most 2048. The backend always checks this: a read outside the buffer is [invalid in Vulkan](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdDraw.html) unless robust access is enabled.
4. The same number is above `UINT32_MAX`: `NOT_SUPPORTED`, because D3D12's view [holds its size in a `UINT`](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_vertex_buffer_view).

There is no first-vertex parameter. The vertex index in the shader would start at that value [in Vulkan](https://docs.vulkan.org/spec/latest/chapters/interfaces.html) and [in Metal](https://developer.apple.com/documentation/metal/mtlrendercommandencoder/drawprimitives(type:vertexstart:vertexcount:)), but at 0 [in Direct3D](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm). The offset of GPU-122 selects the start, and the index starts at 0 everywhere. *Test:* counts 0, 1, 3, 4 and `UINT32_MAX`; the last fitting count and three more; a rebind to a pipeline with a larger stride; a draw in a second pass without binding. Check 4 needs a buffer above 4 GiB, which a test machine may not have. The backend therefore computes checks 3 and 4 in one private function that takes only numbers, and a test calls it without a device: a last byte of `UINT32_MAX` passes and `UINT32_MAX + 1` is `NOT_SUPPORTED`. No shared test proves check 4 through `gpu_cmd_draw`.

**GPU-124 (what a draw covers).** A pixel whose centre is inside the triangle and at least one pixel away from every edge is drawn; one whose centre is outside and at least one pixel away is not. Closer to an edge the result is not specified, because the APIs snap vertices to grids of different precision: Vulkan promises [at least 4 bits](https://docs.vulkan.org/spec/latest/chapters/limits.html), Direct3D [uses 8](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm). Interpolated values are not exact either. A shared test therefore compares pixels away from the edges, against a constant colour or with a tolerance. *Test:* a triangle over the clear colour, pixels inside and outside (#113).


[vk-inst]: https://docs.vulkan.org/refpages/latest/refpages/source/vkCreateInstance.html
[vk-enum]: https://docs.vulkan.org/refpages/latest/refpages/source/vkEnumeratePhysicalDevices.html
[vk-props]: https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceProperties.html
[vk-msg]: https://docs.vulkan.org/refpages/latest/refpages/source/VkDebugUtilsMessengerCreateInfoEXT.html
[vk-feat]: https://docs.vulkan.org/spec/latest/chapters/features.html
[vk-dev]: https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html
[vk-13p]: https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceVulkan13Properties.html
[vk-lim]: https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceLimits.html
[vk-alloc]: https://docs.vulkan.org/refpages/latest/refpages/source/vkAllocateMemory.html
[vk-map]: https://docs.vulkan.org/refpages/latest/refpages/source/vkMapMemory.html
[vk-inv]: https://docs.vulkan.org/refpages/latest/refpages/source/vkInvalidateMappedMemoryRanges.html
[vk-img]: https://docs.vulkan.org/refpages/latest/refpages/source/VkImageCreateInfo.html
[vk-barrier]: https://docs.vulkan.org/refpages/latest/refpages/source/VkImageMemoryBarrier2.html
[vk-begin]: https://docs.vulkan.org/refpages/latest/refpages/source/vkBeginCommandBuffer.html
[vk-rend]: https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBeginRendering.html
[vk-att]: https://docs.vulkan.org/refpages/latest/refpages/source/VkRenderingAttachmentInfo.html
[vk-copy]: https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdCopyImageToBuffer.html
[vk-submit]: https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueSubmit2.html
[vk-tl]: https://docs.vulkan.org/refpages/latest/refpages/source/VkSemaphoreTypeCreateInfo.html
[vk-wait]: https://docs.vulkan.org/refpages/latest/refpages/source/vkWaitSemaphores.html
[vk-wsi]: https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html
[vk-supp]: https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPhysicalDeviceSurfaceSupportKHR.html
[vk-sc]: https://docs.vulkan.org/refpages/latest/refpages/source/vkCreateSwapchainKHR.html
[vk-acq]: https://docs.vulkan.org/refpages/latest/refpages/source/vkAcquireNextImageKHR.html
[vk-result]: https://docs.vulkan.org/refpages/latest/refpages/source/VkResult.html
[vk-present]: https://docs.vulkan.org/refpages/latest/refpages/source/vkQueuePresentKHR.html
[vk-shader]: https://docs.vulkan.org/refpages/latest/refpages/source/VkShaderModuleCreateInfo.html
[vk-spirv]: https://docs.vulkan.org/guide/latest/versions.html
[vk-attr]: https://docs.vulkan.org/refpages/latest/refpages/source/VkVertexInputAttributeDescription.html
[vk-pipe]: https://docs.vulkan.org/refpages/latest/refpages/source/VkGraphicsPipelineCreateInfo.html
[vk-prend]: https://docs.vulkan.org/refpages/latest/refpages/source/VkPipelineRenderingCreateInfo.html
[vk-viewport]: https://docs.vulkan.org/refpages/latest/refpages/source/VkViewport.html
[vk-front]: https://docs.vulkan.org/refpages/latest/refpages/source/VkFrontFace.html
[vk-flush]: https://docs.vulkan.org/refpages/latest/refpages/source/vkFlushMappedMemoryRanges.html
[vk-bindp]: https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBindPipeline.html
[vk-bindv]: https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBindVertexBuffers.html
[vk-draw]: https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdDraw.html
[wl-frame]: https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/protocol/wayland.xml#L1566-1602
[dx-factory]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_3/nf-dxgi1_3-createdxgifactory2
[dx-enum]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgifactory1-enumadapters1
[dx-desc]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi/ns-dxgi-dxgi_adapter_desc1
[dx-debug]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12sdklayers/nf-d3d12sdklayers-id3d12debug-enabledebuglayer
[dx-info]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12sdklayers/nn-d3d12sdklayers-id3d12infoqueue
[dx-info-limit]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12sdklayers/nf-d3d12sdklayers-id3d12infoqueue-setmessagecountlimit
[dx-info-lost]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12sdklayers/nf-d3d12sdklayers-id3d12infoqueue-getnummessagesdiscardedbymessagecountlimit
[dx-dev]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-d3d12createdevice
[dx-exec]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandqueue-executecommandlists
[dx-va]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_gpu_virtual_address_support
[dx-fl]: https://learn.microsoft.com/en-us/windows/win32/direct3d12/hardware-feature-levels
[dx-heap]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_heap_type
[dx-map]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12resource-map
[dx-commit]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-createcommittedresource
[dx-barrier]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-resourcebarrier
[dx-areset]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandallocator-reset
[dx-close]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-close
[dx-clear]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-clearrendertargetview
[dx-copy]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-copytextureregion
[dx-signal]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandqueue-signal
[dx-event]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12fence-seteventoncompletion
[dx-wfso]: https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitforsingleobjectex
[dx-removed]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-getdeviceremovedreason
[dx-completed]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12fence-getcompletedvalue
[dx-sc]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgifactory2-createswapchainforhwnd
[dx-resize]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-resizebuffers
[dx-lat]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_3/nf-dxgi1_3-idxgiswapchain2-getframelatencywaitableobject
[dx-idx]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_4/nf-dxgi1_4-idxgiswapchain3-getcurrentbackbufferindex
[dx-present]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-present
[dx-scaling]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/ne-dxgi1_2-dxgi_scaling
[dx-pbar]: https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12
[dx-shader]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_shader_bytecode
[dx-sm]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_shader_model
[dx-elem]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_input_element_desc
[dx-pso]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_graphics_pipeline_state_desc
[dx-rootsig]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_root_signature_flags
[dx-viewport]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-rssetviewports
[dx-scissor]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-rssetscissorrects
[dx-raster]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_rasterizer_desc
[dx-setpso]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-setpipelinestate
[dx-topo]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-iasetprimitivetopology
[dx-setvb]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-iasetvertexbuffers
[dx-vbv]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_vertex_buffer_view
[dx-draw]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-drawinstanced
[mt-devices]: https://developer.apple.com/documentation/metal/mtlcopyalldevices()
[mt-name]: https://developer.apple.com/documentation/metal/mtldevice/name
[mt-ws]: https://developer.apple.com/documentation/metal/mtldevice/recommendedmaxworkingsetsize
[mt-val]: https://developer.apple.com/documentation/xcode/validating-your-apps-metal-api-usage
[mt-dev]: https://developer.apple.com/documentation/metal/mtldevice
[mt-queue]: https://developer.apple.com/documentation/metal/mtlcommandqueue
[mt-maxbuf]: https://developer.apple.com/documentation/metal/mtldevice/maxbufferlength
[mt-fst]: https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf
[mt-mkbuf]: https://developer.apple.com/documentation/metal/mtldevice/makebuffer(length:options:)
[mt-shared]: https://developer.apple.com/documentation/metal/mtlstoragemode/shared
[mt-contents]: https://developer.apple.com/documentation/metal/mtlbuffer/contents()
[mt-mktex]: https://developer.apple.com/documentation/metal/mtldevice/maketexture(descriptor:)
[mt-hazard]: https://developer.apple.com/documentation/metal/mtlhazardtrackingmode/tracked
[mt-cb]: https://developer.apple.com/documentation/metal/mtlcommandbuffer
[mt-clear]: https://developer.apple.com/documentation/metal/mtlloadaction/clear
[mt-blit]: https://developer.apple.com/documentation/metal/mtlblitcommandencoder/copy(from:sourceslice:sourcelevel:sourceorigin:sourcesize:to:destinationoffset:destinationbytesperrow:destinationbytesperimage:)
[mt-done]: https://developer.apple.com/documentation/metal/mtlcommandbuffer/addcompletedhandler(_:)
[mt-status]: https://developer.apple.com/documentation/metal/mtlcommandbuffer/status
[mt-error]: https://developer.apple.com/documentation/metal/mtlcommandbuffer/error
[mt-layer]: https://developer.apple.com/documentation/quartzcore/cametallayer
[mt-size]: https://developer.apple.com/documentation/quartzcore/cametallayer/drawablesize
[mt-next]: https://developer.apple.com/documentation/quartzcore/cametallayer/nextdrawable()
[mt-ldev]: https://developer.apple.com/documentation/quartzcore/cametallayer/device
[mt-cond]: https://developer.apple.com/documentation/foundation/nscondition/wait(until:)
[mt-present]: https://developer.apple.com/documentation/metal/mtlcommandbuffer/present(_:)
[mt-sync]: https://developer.apple.com/documentation/quartzcore/cametallayer/displaysyncenabled
[mt-lib]: https://developer.apple.com/documentation/metal/mtldevice/makelibrary(data:)
[mt-func]: https://developer.apple.com/documentation/metal/mtllibrary/makefunction(name:)
[mt-vdesc]: https://developer.apple.com/documentation/metal/mtlvertexdescriptor
[mt-pso]: https://developer.apple.com/documentation/metal/mtldevice/makerenderpipelinestate(descriptor:)
[mt-viewport]: https://developer.apple.com/documentation/metal/mtlrendercommandencoder/setviewport(_:)
[mt-scissor]: https://developer.apple.com/documentation/metal/mtlrendercommandencoder/setscissorrect(_:)
[mt-front]: https://developer.apple.com/documentation/metal/mtlrendercommandencoder/setfrontfacing(_:)
[mt-setpso]: https://developer.apple.com/documentation/metal/mtlrendercommandencoder/setrenderpipelinestate(_:)
[mt-setvb]: https://developer.apple.com/documentation/metal/mtlrendercommandencoder/setvertexbuffer(_:offset:index:)
[mt-draw]: https://developer.apple.com/documentation/metal/mtlrendercommandencoder/drawprimitives(type:vertexstart:vertexcount:)
