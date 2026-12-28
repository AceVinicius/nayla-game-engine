# GPU API — Contract Specification, Part 1

**Status:** Accepted (2026-12-28). Not implemented: the header is #103, the `none` backend #104, the Vulkan backend #107–#111.
**Date:** 2026-12-28
**Author:** `gpu-architect`
**Scope:** instance, adapter, device, one graphics queue, capabilities, buffer, render-target texture, commands (transition, clear, copy to buffer), submission, surface and swapchain. Binding on `src/gpu/api.h` and every GPU backend.
**Supersedes:** specs.md §18–27, §31–34 and §42 where they disagree with this document. specs.md remains a historical draft.
**Widens:** three result meanings of `result.md` §4 for the GPU API only (GPU-011). No code is added.
**Depends on:** `types.md` (no `bool` in cross-backend structs, `uint32_t` flags, `int32_t` stored enums). `result.md` (closed code set, precedence, out-parameters). `allocator.md` (borrow-and-store ownership, thread-safety levels). `logging.md` (explicit logger, `NULL` discards). `platform.md` (PLATFORM-055 wait, PLATFORM-070..074 native handles, PLATFORM-080 platform thread, PLATFORM-093 links).
**Related:** ADR-013 (backend selection, `none`, GPU tests); ADR-012 Decision 6 (Wayland surface state); issues #18, #62, #103–#112; `rules/gpu.md`.

**Numbering:** rules start at `GPU-010`, because specs.md §71 already uses `GPU-001`..`GPU-009` as task names. Gaps are intentional.

**Not in part 1:** shaders, pipelines, draw calls, depth, sampling, upload, more than one queue.

---

## 1. Design in one page

The contract states what a caller can observe. It names no semaphore, fence, layout, heap, descriptor, drawable or present mode. Where the three APIs differ, it takes the strictest rule that all three can meet:

| Difference | Contract |
|---|---|
| Metal commits a command buffer only once; Vulkan and D3D12 can resubmit | one submission per recording (GPU-060) |
| Metal's wait for a drawable is either up to one second or unlimited; Vulkan and D3D12 take a timeout | acquire has a bound, not a parameter (GPU-084) |
| D3D12 needs 256-byte rows and 512-byte offsets; Metal limits the row size; Vulkan needs neither | fixed copy layout (GPU-054) |
| Vulkan and D3D12 need explicit states; Metal tracks hazards itself | explicit transitions, which Metal accepts and ignores (GPU-046, GPU-047) |
| Vulkan waits on objects; D3D12 fences and Metal completion are values and events | one increasing `uint64_t` per submission (GPU-060, GPU-061) |

---

## 2. Types and signatures

`src/gpu/api.h` (#103) declares exactly these functions, plus the allocator block it already has. Opaque types: `GpuInstance`, `GpuAdapter`, `GpuDevice`, `GpuQueue`, `GpuBuffer`, `GpuTexture`, `GpuCommandBuffer`, `GpuSurface`, `GpuSwapchain`.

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

**GPU-010 (result order).** Checks run in the order `INVALID_ARGUMENT`, `INVALID_STATE`, `NOT_SUPPORTED`, `OUT_OF_MEMORY` (CORE-RESULT-012), before any allocation or driver call that has an effect. A size of 0 is `INVALID_ARGUMENT`; a size above a device limit, `UINT32_MAX` and `UINT64_MAX` included, is `NOT_SUPPORTED`. An offset or range outside an existing object is `INVALID_ARGUMENT`. *Test:* a counting allocator sees no call for each rejected size.

**GPU-011 (what the codes mean here).** `NOT_SUPPORTED` also covers a lost device (GPU-016), a lost surface (GPU-072) and any driver failure after the instance exists, logged at `ERROR` with the driver's error as text, as PLATFORM-034 does for the OS. `OUT_OF_MEMORY` also covers host or device memory exhaustion that the driver reports. `INVALID_STATE` also covers a driver failure inside `gpu_instance_create` that is neither "no adapter" nor lack of memory (GPU-021). No code is added, so issue #18 is not triggered: a caller reacts to a lost device as to any `NOT_SUPPORTED`, by logging and stopping or by building a new device. *Test:* each case of GPU-016, GPU-021 and GPU-072 returns the code named there and logs once.

**GPU-012 (threads).** Every GPU API function, present included, is `THREAD_AFFINE` to the platform thread (PLATFORM-080). The backend calls the allocator and the logger only on that thread, inside a GPU API call; a driver message that arrives on another thread is queued and logged by the next call. *Reason:* DXGI warns of a deadlock when [the presenting thread is not the window's message thread](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/d3d10-graphics-programming-guide-dxgi), and Vulkan makes the caller [synchronize access to these objects](https://docs.vulkan.org/spec/latest/chapters/fundamentals.html). *Test:* allocator and logger record their thread identity.

**GPU-013 (allocator and logger).** Every create function borrows its allocator until the object is destroyed (CORE-ALLOC-060..065); `NULL` is `INVALID_ARGUMENT`. The instance borrows the logger; its children log through it under the subsystem `"Gpu"`; `NULL` discards. Between creation and destruction, only `gpu_swapchain_configure` may call the allocator. Memory that a driver allocates for itself is outside this rule. *Test:* a counting allocator is unchanged across acquire, record, submit, wait and present, and balanced after destruction.

**GPU-014 (ownership).** Each created object belongs to the caller, who destroys it once, before its parent: swapchain before surface and device; surface before instance and before its `PlatformWindow` (PLATFORM-073); buffer, texture and command buffer before device; device before instance. Adapter, queue and swapchain image are borrowed and have no destroy call. Destroying `NULL` does nothing. Destroying a parent that has live children logs `ERROR` and leaks the parent, as PLATFORM-035 does. The caller waits (GPU-061) before it destroys a buffer, texture or command buffer that a submission uses; not waiting is undefined behaviour that native validation may report. `gpu_device_destroy` and `gpu_swapchain_destroy` wait for the queue's submissions themselves. *Test:* a device destroyed with a live buffer logs one `ERROR`, and both objects still work.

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

**GPU-022 (validation).** `GPU_INSTANCE_VALIDATION` asks for the graphics API's own validation. If it is missing, creation still succeeds, logs `WARN`, and `gpu_instance_is_validation_active` returns `false`; it is never reported as `NOT_SUPPORTED`. When active, each validation error is logged at `ERROR` and each warning at `WARN`. `gpu_instance_is_validation_active(NULL)` is `false`. Validation is optional: only its presence is promised, not which mistakes it finds. On Metal it is [set by the environment](https://developer.apple.com/documentation/xcode/validating-your-apps-metal-api-usage) before the process starts, so the flag cannot turn it on; the query reports whether it is on. *Test:* a Debug GPU test fails when the query is `false`.

**GPU-023 (adapter list).** The list is fixed when the instance is created; a new GPU needs a new instance, which is also [how DXGI works](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgifactory1-iscurrent). It contains every adapter the graphics API reports, software ones included, in the API's order. It MUST include adapters that `gpu_device_create` would refuse. On Vulkan the backend therefore repeats enumeration on [`VK_INCOMPLETE`](https://docs.vulkan.org/refpages/latest/refpages/source/vkEnumeratePhysicalDevices.html) and, when the loader offers it, enables [portability enumeration](https://docs.vulkan.org/refpages/latest/refpages/source/VkInstanceCreateFlagBits.html), without which [portability drivers are filtered out](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderDriverInterface.md#loader-implementation-of-vk_khr_portability_enumeration). `gpu_instance_get_adapter_count(NULL)` is 0. `gpu_instance_get_adapter` returns a pointer borrowed until the instance is destroyed, and `NULL` for a `NULL` instance or an index that is out of range, `UINT32_MAX` included. *Test:* two reads of the list are identical.

**GPU-024 (`gpu_adapter_get_info`).** `name` is always NUL-terminated, valid UTF-8, cut at a character boundary. IDs are 0 and memory sizes are 0 when the API does not report them; Metal reports [a name](https://developer.apple.com/documentation/metal/mtldevice/name) but no PCI IDs. The values are for logs and for choosing an adapter, never for deciding what a device can do (GPU-031). *Test:* the name validates as UTF-8.

**GPU-026 (`none` backend).** `engine_gpu_none` has two device-creating entry points: `gpu_instance_create` and `gpu_device_create`. Each validates its arguments, then returns `NOT_SUPPORTED`. No other object can exist, so every other function is reachable only with `NULL` objects and follows GPU-014, GPU-015, GPU-022, GPU-023 and GPU-032. It never references `platform_window_get_native` and never calls the allocator. *Test:* `contract/gpu_none` (#104), one case per row of §10.

---

## 5. Device, capabilities, queue

**GPU-030 (`gpu_device_create`).** Creates a device with one graphics queue. The minimum is Vulkan 1.3 with a graphics queue family, D3D12 feature level 11_0, or any Metal device that has a command queue. An adapter below the minimum is refused with `NOT_SUPPORTED`, logged with what is missing. Vulkan 1.3 makes [synchronization2, dynamic rendering and timeline semaphores mandatory](https://docs.vulkan.org/spec/latest/chapters/features.html), so the backend checks one version and not three extensions. Several devices may be alive, also on one adapter. No surface is involved: if the chosen graphics family cannot present to a surface, `gpu_device_can_present` says so. A caller that wants another adapter tries the next one. *Test:* an adapter below 1.3 (forced, #107) gives `NOT_SUPPORTED` and one log line.

**GPU-031 (`gpu_device_get_capabilities`).** The values never change for a device. `max_buffer_size` is the largest size `gpu_buffer_create` does not refuse for its size. The backend caps it at `INT64_MAX`, whatever the driver reports, so `max_buffer_size + 1` cannot wrap. `max_texture_dimension_2d` is the largest width or height of a texture, rounded down to a multiple of 64 so that a full row always meets GPU-054. `GPU_CAPABILITY_PRESENT` means the device can create swapchains at all. A capability is not a promise of memory: a permitted size may still return `OUT_OF_MEMORY`. *Test:* both limits are nonzero, and `max_buffer_size` is at most `INT64_MAX`.

**GPU-032 (`gpu_device_get_queue`).** Returns the device's only queue, borrowed until the device is destroyed: the same pointer on every call, `NULL` for `NULL`. *Test:* two calls are equal.

---

## 6. Buffers

**GPU-040 (`gpu_buffer_create`).** `size` is a `uint64_t`: 0 is `INVALID_ARGUMENT`, more than `max_buffer_size` is `NOT_SUPPORTED`. In part 1 `usage` is `GPU_BUFFER_USAGE_COPY_DESTINATION` and `memory` is `GPU_MEMORY_READBACK`; any other value, 0 included, is `INVALID_ARGUMENT`. The contents start undefined. The backend rounds the size up as it needs, with a checked addition. Buffers have no states: a readback buffer is always a copy destination, which D3D12 [requires of its readback heap](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_heap_type). *Test:* sizes 0, 1, `max_buffer_size + 1` and `UINT64_MAX`.

**GPU-041 (`gpu_buffer_map`, `gpu_buffer_unmap`).** Map gives a pointer to `size` bytes starting at `offset`, for reading and writing, valid until unmap. `size` 0, or a range that does not fit (`offset > buffer size` or `size > buffer size - offset`, never computed as a sum), is `INVALID_ARGUMENT`. A size that does not fit in `size_t` is `NOT_SUPPORTED`. A second map before unmap is `INVALID_STATE`. Unmapping `NULL` or an unmapped buffer does nothing. GPU writes are visible only through a mapping made **after** `gpu_queue_wait` reported their submission reached. Mapping never waits for the GPU; Vulkan [does not check whether the memory is in use](https://docs.vulkan.org/refpages/latest/refpages/source/vkMapMemory.html). A buffer may stay mapped while a submission writes it, but the caller does not access the mapping until that submission has finished; what it would read is undefined. *Test:* write a pattern, unmap, map, read it back; ranges that overflow.

---

## 7. Textures and states

**GPU-045 (`gpu_texture_create`).** Creates a 2D texture with one mip level and one sample. A `width` or `height` of 0 is `INVALID_ARGUMENT`; above `max_texture_dimension_2d` it is `NOT_SUPPORTED`. `format` is `RGBA8_UNORM` or `BGRA8_UNORM`; both are available on every device. `usage` contains `RENDER_TARGET` and may add `COPY_SOURCE`; anything else is `INVALID_ARGUMENT`. The texture starts in `RENDER_TARGET` with undefined contents. *Upstream:* both formats are mandatory colour attachments [in Vulkan](https://docs.vulkan.org/spec/latest/chapters/formats.html), renderable [in D3D](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/format-support-for-direct3d-11-0-feature-level-hardware) and available to all GPU families [in Metal](https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf). *Test:* each limit, and a first clear without a transition.

**GPU-046 (states).** There are three: `PRESENT` (only for swapchain images), `RENDER_TARGET` and `COPY_SOURCE`. `NONE` is never a valid argument. `COPY_SOURCE` is the third state that issue #102 left open. It exists because D3D12 [requires that state](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_resource_states) for the source of a copy, and Vulkan accepts only [the transfer-source, general or shared-present layout](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdCopyImageToBuffer.html). Hiding the change inside the copy command was rejected: the caller would no longer know the texture's state after a copy, and synchronization would not be explicit (`rules/gpu.md`). *Test:* clear, transition, copy, with no validation error.

**GPU-047 (`gpu_cmd_transition_texture`).** Records a change from `before` to `after` and orders earlier work on the texture before later work. It is `INVALID_ARGUMENT` when `before == after`, when either is `NONE` or unknown, when `PRESENT` is used with a texture that is not a swapchain image, or when `COPY_SOURCE` is used with a texture created without that usage. The state persists across submissions. A transition **out of** `PRESENT` leaves the contents undefined; every other transition keeps them. The caller names the true current state. A valid but wrong `before`, or a missing transition, is not detected by the engine: Vulkan and D3D12 validation report it, Metal has nothing to report. *Test:* omitting the transition before the copy produces an `ERROR` record under Vulkan validation (#110).

---

## 8. Commands

**GPU-050 (recording).** `gpu_command_buffer_create` gives an empty command buffer. It is in one of four states: *initial* (after creation), *recording*, *ended*, *submitted*. `gpu_cmd_begin` starts a recording from *initial*, from *ended* (the old recording is dropped) or from *submitted* once the submission has finished; while recording or while the submission is unfinished it is `INVALID_STATE`, and it never waits. `gpu_cmd_end` is valid while recording and outside a render pass. Transition and copy are valid while recording and outside a render pass. Any other order is `INVALID_STATE`. A call that fails records nothing and does not change the state, except that a driver failure in `gpu_cmd_end` returns the buffer to *initial*. *Upstream:* a D3D12 allocator [is not reset while the GPU uses it](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandallocator-reset), and a Vulkan command buffer [is not begun while pending](https://docs.vulkan.org/refpages/latest/refpages/source/vkBeginCommandBuffer.html). *Test:* a table of every call in every state.

**GPU-051 (render pass).** `gpu_cmd_begin_render_pass` takes one colour target with `RENDER_TARGET` usage and clears all of it to `clear_color`; `gpu_cmd_end_render_pass` stores the result. The target is in `RENDER_TARGET` when the pass runs. Beginning inside a pass, or ending outside one, is `INVALID_STATE`. In part 1 an empty pass is how a texture is cleared. There is no separate clear command, because Metal clears through [a pass's load action](https://developer.apple.com/documentation/metal/mtlloadaction/clear). *Test:* clear, copy, compare every pixel.

**GPU-052 (clear values).** A NaN or infinite component is `INVALID_ARGUMENT`. The backend clamps the others to [0, 1]. 0.0 is stored as 0 and 1.0 as 255; any other value `v` is stored within 1 of `v * 255`. Channels are linear, with no sRGB encoding. *Upstream:* Vulkan allows [either nearest integer, and requires exact 0 and 1](https://docs.vulkan.org/spec/latest/chapters/fundamentals.html); D3D [rounds to nearest](https://learn.microsoft.com/en-us/windows/win32/direct3d10/d3d10-graphics-programming-guide-resources-data-conversion). *Test:* 0, 1, 0.5, -1, 2, NaN.

**GPU-053 (`gpu_cmd_copy_texture_to_buffer`).** Copies the rectangle `x, y, width, height` of a texture in `COPY_SOURCE` to `destination`. Row `r` starts at `destination_offset + r * bytes_per_row`; row 0 is the top row; each pixel is 4 bytes in the order the format names. Padding bytes between rows are not specified. `INVALID_ARGUMENT`: a `width` or `height` of 0; a rectangle outside the texture (`x > texture width` or `width > texture width - x`, and the same for `y` and `height`, never computed as a sum); a layout that breaks GPU-054; a source without `COPY_SOURCE` usage; a last byte beyond the buffer. After the rectangle and the layout are known to be valid, the last byte is computed in `uint64_t` as `bytes_per_row * (height - 1) + width * 4` and compared with `size - destination_offset`, after `destination_offset <= size` is known, so nothing overflows. *Test:* each bound exact and one past it, `x` and `y` of `UINT32_MAX`, and offsets near `UINT64_MAX`.

**GPU-054 (copy layout).** `bytes_per_row` is a multiple of `GPU_COPY_ROW_ALIGNMENT` (256), at least `width * 4` and at most `max_texture_dimension_2d * 4`, both computed in `uint64_t`. `destination_offset` is a multiple of `GPU_COPY_OFFSET_ALIGNMENT` (512). These are constants and not capabilities, so a caller has one code path. *Upstream:* the multiples are [D3D12's](https://learn.microsoft.com/en-us/windows/win32/direct3d12/upload-and-readback-of-texture-data); the maximum is [Metal's](https://developer.apple.com/documentation/metal/mtlblitcommandencoder/copy(from:sourceslice:sourcelevel:sourceorigin:sourcesize:to:destinationoffset:destinationbytesperrow:destinationbytesperimage:)); Vulkan's [row length in texels](https://docs.vulkan.org/refpages/latest/refpages/source/VkBufferImageCopy.html) can express both. *Test:* 255, 256, 257 and the maximum.

---

## 9. Submission

**GPU-060 (`gpu_queue_submit`).** Submits one *ended* command buffer and returns its value. A device's first value is 1; each later one is greater; 0 and `UINT64_MAX` are never returned. Submissions run in order, and transitions order work across them. A buffer that is not *ended* is `INVALID_STATE`: one recording is submitted once, because Metal [commits a command buffer only one time](https://developer.apple.com/documentation/metal/mtlcommandbuffer/commit()). On failure `*out_value` is 0, no value is used, and the buffer stays *ended*. *Test:* values increase; a second submit fails.

**GPU-061 (`gpu_queue_wait`).** Waits until the submission with this value, and all before it, have finished. A timeout is not an error: the result is `SUCCESS` with `*out_reached == false`. Value 0 is reached at once. A value never returned by `gpu_queue_submit`, `UINT64_MAX` included, is `INVALID_ARGUMENT`, so it cannot hang. `timeout_ns` 0 only asks. `UINT64_MAX` waits until the work finishes or the device is lost. A backend whose timer is coarser rounds the timeout up and never down to a busy loop. On a lost device the result is `NOT_SUPPORTED`, at once. *Upstream:* [`vkWaitSemaphores`](https://docs.vulkan.org/refpages/latest/refpages/source/vkWaitSemaphores.html) has the same timeout rules. *Test:* 0, the last value, the last value + 1, `UINT64_MAX`.

**GPU-062 (visibility).** When a wait reports a value reached, the bytes its copies wrote can be read through a new mapping. The backend adds what its API needs: in Vulkan a [barrier to the host](https://docs.vulkan.org/refpages/latest/refpages/source/vkInvalidateMappedMemoryRanges.html) in the submission and an invalidate when mapping memory that is not coherent. The caller limits how many frames are in flight by waiting on older values. *Test:* the readback in GPU-051.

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
| `gpu_queue_submit` | GPU-060 | value | valid for the device's life | IA, IS, NS, OOM |
| `gpu_queue_wait` | GPU-061 | value | true when asked | IA, NS, OOM |
| `gpu_surface_create` | GPU-070 | caller | until destroy; inside the instance's and the window's | IA, IS, NS, OOM |
| `gpu_surface_destroy` | GPU-014 | — | ends the surface | — |
| `gpu_swapchain_create` | GPU-080 | caller | until destroy; inside the device's and the surface's | IA, IS, NS, OOM |
| `gpu_swapchain_destroy` | GPU-014 | — | ends the swapchain and its images | — |
| `gpu_swapchain_configure` | GPU-081 | swapchain | images live until the next configure or destroy | IA, NS, OOM |
| `gpu_swapchain_get_info` | GPU-082 | caller's struct | copy | IA, IS |
| `gpu_swapchain_acquire` | GPU-083, GPU-084 | swapchain | image is usable until present, configure or destroy | IA, IS, NS, OOM |
| `gpu_swapchain_present` | GPU-083, GPU-085 | — | ends the use of the image | IA, IS, NS, OOM |

---

## 11. Surface

**GPU-070 (`gpu_surface_create`).** Reads the window's native record (PLATFORM-070) and connects it to the instance, logging its type (`X11`, `WAYLAND`, `WIN32`, `COCOA`). A `NULL` window is `INVALID_ARGUMENT`. So is a record in which a field that the table of PLATFORM-071 fills for its type is `NULL` or 0, for example a `NULL` display or an X11 window ID of 0. A record type the backend or the installed driver cannot use is `NOT_SUPPORTED`. A window that already has a live `GpuSurface` is `INVALID_STATE`; the backend finds it in the instance's own list. The surface uses the window as PLATFORM-072 permits and never changes it, except for installing the `CAMetalLayer`. *Test:* #62's malformed records.

**GPU-071 (`gpu_device_can_present`).** Answers whether this device can make a swapchain for this surface: the queue can present to it, the surface offers one of the two formats of GPU-045, and, on Wayland, the present mode of GPU-088. "No" is `SUCCESS` with `false`. A `true` can become out of date if the surface is lost. *Upstream:* Vulkan asks [per queue family and surface](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPhysicalDeviceSurfaceSupportKHR.html); D3D12 and Metal have no such query that we found, so on a device with `GPU_CAPABILITY_PRESENT` those backends answer `true` for their own surface type (§13). *Test:* a device without `GPU_CAPABILITY_PRESENT` answers `false`.

**GPU-072 (surface loss).** When the window system takes the surface away ([`VK_ERROR_SURFACE_LOST_KHR`](https://docs.vulkan.org/refpages/latest/refpages/source/VkResult.html), or a broken Wayland or X11 connection), configure, acquire and present on it return `NOT_SUPPORTED` from then on, logged once at `ERROR`. The device is not lost and offscreen work continues. Recovery is a new swapchain and surface. *Test:* close the display connection (as in #61); offscreen submit still works.

---

## 12. Swapchain

**GPU-080 (`gpu_swapchain_create`).** Binds a device to a surface. It creates no images: the swapchain starts *unconfigured*. A surface that already has a live swapchain is `INVALID_STATE`; both [Vulkan](https://docs.vulkan.org/refpages/latest/refpages/source/vkCreateSwapchainKHR.html) and [DXGI](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgifactory2-createswapchainforhwnd) allow one per window. It is `NOT_SUPPORTED` when `gpu_device_can_present` would answer `false`. *Test:* a second create fails, and succeeds after the first is destroyed.

**GPU-081 (`gpu_swapchain_configure`).** Creates the images for a size in pixels. A `width` or `height` of 0 is `INVALID_ARGUMENT`: a minimized window is not configured at all. Above `max_texture_dimension_2d` it is `NOT_SUPPORTED`. Any other size is clamped to what the surface accepts, and the image count is the backend's choice within the surface's limits. It first waits for all submissions of the device, then drops an acquired image that was not presented; earlier `GpuTexture` pointers of this swapchain become invalid. If the surface has no area at that moment although the caller passed a nonzero size, which Vulkan [allows on Win32 and X11](https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html), the result is `SUCCESS` without images, and acquire reports `RECONFIGURE`. After any failure the swapchain is *unconfigured* and may be configured again. *Test:* 0x0, 0x1, `UINT32_MAX`, configure and destroy with an image acquired, both before and after a submission, and configure and destroy after a present forced to fail with `OUT_OF_MEMORY`; no validation error in any of them.

**GPU-082 (`gpu_swapchain_get_info`).** Gives the real width, height and format, which the caller uses instead of the size it asked for. The format is `BGRA8_UNORM` or `RGBA8_UNORM`, chosen by the backend. An *unconfigured* swapchain is `INVALID_STATE`. When configure succeeded without images, width and height are 0. *Test:* before the first configure, and after one that was clamped.

**GPU-083 (status).** Acquire and present return an `EngineResult` and a `GpuSwapchainStatus`. The status is meaningful only on `SUCCESS`; on failure it is `NONE`.
- `READY`: acquire gave an image; present handed it over.
- `RECONFIGURE`: from acquire, no image was given (`*out` is `NULL`); from present, the image was consumed and may or may not be shown. The caller configures with the current framebuffer size before the next acquire. It is a **hint**: some systems never report it, so the caller also configures on every `FRAMEBUFFER_RESIZED` event and whenever the size differs (GPU-089), and never at 0x0.
- `SKIPPED`: only from acquire. No image became free within the bound; nothing is wrong. The caller draws nothing and calls `platform_wait_events` (GPU-089).

*Test:* a resized X11 window gets one of the first two, never an error.

**GPU-084 (`gpu_swapchain_acquire`).** Gives the next image, borrowed, in `PRESENT` with **undefined contents**, usage `RENDER_TARGET` only. The backend does any first transition that the API needs, as for a texture, so an image that the caller never draws to can still be presented. It waits at most **one second** in total, Wayland pacing included, and then reports `SKIPPED`; backends SHOULD use less where they can choose. No backend passes an infinite timeout. The bound is not a parameter, because Metal [waits up to one second](https://developer.apple.com/documentation/quartzcore/cametallayer/nextdrawable()) and [offers no other finite value](https://developer.apple.com/documentation/quartzcore/cametallayer/allowsnextdrawabletimeout). A suboptimal acquire returns `READY` with the image, and the following present reports `RECONFIGURE`; an out-of-date one reports `RECONFIGURE` without an image. `INVALID_STATE`: *unconfigured*, or an image is already acquired. `gpu_texture_destroy` on a swapchain image logs `ERROR` and does nothing. *Test:* a second acquire fails; an acquire on a hidden window returns within the bound.

**GPU-085 (`gpu_swapchain_present`).** Hands over the acquired image, after all work submitted so far. The image is in `PRESENT` when that work ends. `INVALID_STATE`: no image is acquired, or nothing was submitted since the acquire. On `SUCCESS`, and on `NOT_SUPPORTED`, the image is no longer acquired; on `OUT_OF_MEMORY` it still is, and present may be called again. Present never reports `SKIPPED`. It is paced by the display and never tears. How the present waits for the GPU is hidden: a Vulkan backend keeps **one present semaphore per swapchain image**, because the semaphore is free only after [the same image is acquired again **and** that acquire's own semaphore is waited on](https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html); the image index alone does not prove it, and neither does a completed submission. The submission that present requires after each acquire carries that wait (§13). *Test:* present without acquire, twice, and without a submission; after a configure, present every image once with a submission that never touches it; no validation error in at least 300 frames with a configure in between (#111), nor when a present forced to fail with `OUT_OF_MEMORY` is followed by another submission and a second present.

**GPU-088 (Wayland pacing).** A backend that presents to a Wayland surface MUST NOT let a hidden window block the platform thread. It uses the `MAILBOX` present mode, which Vulkan [requires every Wayland surface to offer](https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html), and paces itself with its own frame callback:
- Before each present it requests `wl_surface.frame`. The request [takes effect on the next commit](https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/protocol/wayland.xml#L1566-1602), which is the one [the driver makes inside `vkQueuePresentKHR`](https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html).
- The next acquire waits for that callback within the bound of GPU-084, and otherwise returns `SKIPPED`. The callback stays outstanding for a later acquire. The compositor [should not signal it while the surface is not visible](https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/protocol/wayland.xml#L1566-1602), so `SKIPPED` is the normal result for a hidden window.
- The first acquire after a configure has no callback to wait for, and does not wait. Configure and destroy drop an outstanding callback. So does a present that the driver rejected, because it committed nothing and the callback would never fire.
- The callback lives on a private event queue, set through [a proxy wrapper](https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/src/wayland-client.c#L2645-2692). The backend reads with [`wl_display_prepare_read_queue`](https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/src/wayland-client.c#L1867-1922) and a bounded poll, and dispatches only that queue, never the platform's.
- The backend never commits, attaches or sets state on the `wl_surface` itself.

Requesting a frame callback and presenting are **use** of the surface, not a mutation in the sense of PLATFORM-072. A driver that does not offer `MAILBOX` breaks its specification; `gpu_device_can_present` then answers `false`, because `FIFO` would leave the wait inside the driver. *Test:* #62 and #111: on a hidden window acquire returns `SKIPPED` within the bound, and the platform's events still arrive through `platform_pump_events`.

**GPU-089 (frame loop).** The loop every backend supports: pump events; read the size with `platform_window_get_framebuffer_size`; if it is 0x0, call `platform_wait_events` and start again; configure if the swapchain is *unconfigured*, if a resize event or `RECONFIGURE` is pending, or if the size differs from the one last **passed** to configure; acquire; on `READY`, record, submit and present. After any iteration that presented nothing, the caller calls `platform_wait_events` with a **finite** timeout, because neither a frame callback nor a freed image is a platform event and nothing else would wake it. The caller compares with the size it passed, not with `gpu_swapchain_get_info`, whose size may be clamped and would differ in every frame. Events alone are not enough: creating a window queues none (PLATFORM-041), and a full queue drops them (PLATFORM-052). *Test:* the first frame presents without any resize event; a resize whose event is discarded still configures; the loop runs with the window minimized and restored, and uses no busy wait (#111).

---

## 13. How each API implements it

One row per concept, with the upstream page for each API. Where no upstream statement was found, the cell says so, and that backend proves the behaviour with the shared test before it is accepted. No row needs a caller to know which backend runs.

| Concept | Vulkan 1.3 | D3D12 / DXGI | Metal |
|---|---|---|---|
| Instance (GPU-020) | [`vkCreateInstance`][vk-inst] | [`CreateDXGIFactory2`][dx-factory] | no object; the backend's own struct holds [`MTLCopyAllDevices`][mt-devices] |
| Adapter list (GPU-023) | [`vkEnumeratePhysicalDevices`][vk-enum] | [`EnumAdapters1`][dx-enum] | [`MTLCopyAllDevices`][mt-devices] |
| Adapter info (GPU-024) | [`VkPhysicalDeviceProperties`][vk-props] | [`DXGI_ADAPTER_DESC1`][dx-desc] | [`name`][mt-name], [`recommendedMaxWorkingSetSize`][mt-ws] |
| Validation (GPU-022) | [debug messenger][vk-msg] | [`EnableDebugLayer`][dx-debug], [`ID3D12InfoQueue`][dx-info] | [`MTL_DEBUG_LAYER`][mt-val] in the environment |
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
| Surface (GPU-070) | [per window system][vk-wsi] | the `HWND` in [`CreateSwapChainForHwnd`][dx-sc] | a [`CAMetalLayer`][mt-layer] on the view |
| Can present (GPU-071) | [surface support][vk-supp] | always: [`CreateSwapChainForHwnd`][dx-sc] takes a direct queue and an `HWND`. That every such pair works: no upstream statement; the backend proves it | always: the layer takes [a device][mt-ldev]. That every device works: no upstream statement; the backend proves it |
| Configure (GPU-081) | [`vkCreateSwapchainKHR`][vk-sc] | [`ResizeBuffers`][dx-resize] after releasing the buffers | [`drawableSize`][mt-size] |
| Acquire (GPU-084) | [`vkAcquireNextImageKHR`][vk-acq] with a finite timeout | bounded wait on the [latency waitable][dx-lat], then [`GetCurrentBackBufferIndex`][dx-idx] | [`nextDrawable()`][mt-next]; `nil` is `SKIPPED` |
| Needs configure (GPU-083) | [`VK_SUBOPTIMAL_KHR`, `VK_ERROR_OUT_OF_DATE_KHR`][vk-result] | never reported: [`Present`][dx-present] lists no such status, an old size [is scaled][dx-scaling], and [`ResizeBuffers`][dx-resize] is called when the window is resized | never reported: [`nextDrawable()`][mt-next] describes no such result, and configure sets [`drawableSize`][mt-size]. What an old size shows: no upstream statement; the backend proves it |
| Present (GPU-085) | [`vkQueuePresentKHR`][vk-present] | [`Present`][dx-present] with interval 1, buffer in [`PRESENT`][dx-pbar] | [`present(_:)`][mt-present] on a command buffer, [`displaySyncEnabled`][mt-sync] |
| Hidden window (GPU-088) | [`wl_surface.frame`][wl-frame] on Wayland | the bounded [latency waitable][dx-lat] | the bounded [`nextDrawable()`][mt-next] |

**Backend workarounds, invisible to the caller:**
- *Vulkan, semaphores:* they are binary, so the backend records two facts and never waits or signals twice.
  - *Is the acquire semaphore still to be waited on?* The first submission that succeeds after an acquire waits on it, at all stages, even if its commands never touch the image. This is the wait that frees the image's present semaphore (GPU-085). A submission that fails with an out-of-memory error [leaves its semaphores unaffected](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueSubmit2.html), so the next one carries the wait. The semaphore is given to another acquire only after the submission that waited on it has completed, because an acquire needs a semaphore with [no pending signal or wait](https://docs.vulkan.org/refpages/latest/refpages/source/vkAcquireNextImageKHR.html) (VUID-vkAcquireNextImageKHR-semaphore-01779).
  - *Does the image's present semaphore hold a signal that nothing consumed?* Present makes an empty submission that signals it, then calls `vkQueuePresentKHR`. The caller's submissions need no marking, because the signal [covers everything earlier in submission order](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueSubmit2.html). If `vkQueuePresentKHR` fails with an out-of-memory error, the semaphore [is unaffected](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueuePresentKHR.html) and stays signalled. The retry then submits two batches in one call: the first waits on the semaphore, the second signals it again. The new signal also covers work submitted between the attempts. An out-of-date or lost surface [still consumes the signal](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueuePresentKHR.html).
  - Before configure and destroy wait for the device's submissions, they drain an image that was not presented: one empty submission waits on the acquire semaphore **only if no submission has**, and on the present semaphore only if it holds a signal. A second wait on a consumed semaphore [is invalid](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueueSubmit2.html) and might never end. The drain can itself run out of memory. Configure then returns `OUT_OF_MEMORY` and keeps the old swapchain, its semaphores and both facts, so the next configure drains again. Destroy returns nothing; #111 decides what it does (§16 item 4).
- *Vulkan, layouts:* a new swapchain image [has an undefined layout](https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html), so after its first acquire the backend adds its transition to `PRESENT` to the next submission, as for a texture. A transition out of `PRESENT` uses the [undefined old layout](https://docs.vulkan.org/refpages/latest/refpages/source/VkImageMemoryBarrier2.html).
- *D3D12:* back buffers [start in `COMMON`, which is `PRESENT`][dx-pbar], so they need no first transition. The backend creates a view for each clear target, and copies debug messages out of the info queue at the end of each call.
- *Metal:* completion handlers run on another thread, so they store only a value and a status; logging waits for the next call (GPU-012). `present(_:)` must be called before its command buffer is committed, and the caller's are committed already, so present commits one of the backend's own, which the GPU [starts after those ahead of it in the queue](https://developer.apple.com/documentation/metal/mtlcommandbuffer/commit()). The layer's [`framebufferOnly`](https://developer.apple.com/documentation/quartzcore/cametallayer/framebufferonly) default fits swapchain images, which cannot be copied. The layer offers BGRA8 but not RGBA8 among [its formats](https://developer.apple.com/documentation/quartzcore/cametallayer/pixelformat), which is why the backend chooses the format.

---

## 14. Optional features

| Optional | How the caller asks | Without it |
|---|---|---|
| Presenting at all | `GPU_CAPABILITY_PRESENT` | offscreen work is unaffected; `gpu_swapchain_create` is `NOT_SUPPORTED` |
| Presenting to one surface | `gpu_device_can_present` | try another adapter |
| Buffer and texture sizes | `gpu_device_get_capabilities` | larger sizes are `NOT_SUPPORTED` |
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
3. **Behaviour without an upstream statement.** For Metal clear rounding (GPU-052), and for the cells of §13 that say so, none was found. The backend proves each with the shared test before it is accepted.
4. **Destroying a Vulkan swapchain** needs its last presents to have finished, and a completed submission [does not prove that](https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html). #111 chooses the mechanism. It also decides what `gpu_swapchain_destroy` does when the drain of §13 runs out of memory: it must not hang, and must not destroy an object that is still in use. The contract does not change.
5. **Wayland pacing is not yet tried.** The spike (#106) checks that the callback fires as GPU-088 expects. A contradiction comes back here.
6. **Not offered:** a query for device loss (each result already says it), copying a swapchain image, tearing or low-latency presentation, HDR and sRGB formats, a load operation that keeps contents, several swapchains in one present. Each is added when a caller needs it.

## 17. Migration

`src/gpu/api.h` gains the declarations in §2 with #103; its allocator block does not change. Nothing calls the GPU API today, so no caller changes. `result.md` §4 gets a note for GPU-011.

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
[wl-frame]: https://gitlab.freedesktop.org/wayland/wayland/-/blob/1.24.0/protocol/wayland.xml#L1566-1602
[dx-factory]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_3/nf-dxgi1_3-createdxgifactory2
[dx-enum]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgifactory1-enumadapters1
[dx-desc]: https://learn.microsoft.com/en-us/windows/win32/api/dxgi/ns-dxgi-dxgi_adapter_desc1
[dx-debug]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12sdklayers/nf-d3d12sdklayers-id3d12debug-enabledebuglayer
[dx-info]: https://learn.microsoft.com/en-us/windows/win32/api/d3d12sdklayers/nn-d3d12sdklayers-id3d12infoqueue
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
