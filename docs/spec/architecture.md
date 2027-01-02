# Architecture

For the two hard boundaries and the seven Core Invariants, see `.claude/CLAUDE.md` — not duplicated here.

This page describes what is built today. The rules are in the per-subsystem specs (`docs/spec/core/`) and the ADRs (`docs/adr/`).

## Subsystems

All code is C (built as C23; the build also compiles the foundation, core, renderer and GPU backend sources as C17), except the macOS platform backend, which is Objective-C (ADR-011). Libraries are static; the API targets are header-only (CMake `INTERFACE`) and produce no file.

### Core
- **Location**: `src/core/`
- **Targets**: `engine_foundation` (result, allocator, logging) and `engine_core` (engine lifecycle), which links it
- **Dependencies**: no OS or GPU headers; `engine_foundation` links no other engine library
- **State**: the foundation is implemented. The engine is a skeleton: init, tick and shutdown, and the tick does no work yet.

### Platform API
- **Location**: `src/platform/`: `api.h`, plus `native.h` for native window handles (backends only)
- **Targets**: `engine_platform_api` (headers); one backend library per build, `engine_platform_<win32|macos|linux>`, with the alias `engine_platform`
- **Selection**: `NAYLA_PLATFORM_BACKEND`, default: the host OS
- **Responsibility**: window-system lifecycle, windows, events (close, framebuffer resize), monotonic time, thread identity. Input and thread creation are outside the current scope (`platform.md` §2).
- **State**: all three backends are implemented; Linux supports Wayland and X11, chosen at run time (ADR-012).

### GPU API
- **Location**: `src/gpu/`: `api.h`
- **Targets**: `engine_gpu_api` (headers); `engine_gpu_none`, always built; `engine_gpu_vulkan`, built only when selected; the alias `engine_gpu` for the selected backend
- **Selection**: `NAYLA_GPU_BACKEND` (`none` or `vulkan`), default: `vulkan` on Linux, `none` elsewhere (ADR-013)
- **Responsibility**: instance, adapters, device, queue, buffers, textures, command recording, surfaces, swapchains (`gpu.md`)
- **State**:
  - `none` creates no device and reports `ENGINE_RESULT_NOT_SUPPORTED`.
  - Vulkan implements instance, adapters, device, queue wait, buffers and textures, command recording and submission (#110), shaders and pipelines (#113, ADR-014), X11 and Wayland surfaces (#62), Cocoa surfaces (#174), and swapchains and present (#111). Planned: Win32 surfaces.
  - D3D12 and Metal have no code. The contract is designed to fit them.

### Renderer
- **Location**: `src/renderer/`
- **Target**: `engine_renderer`
- **Dependencies**: `engine_foundation` and `engine_gpu_api` only (no SDK types)
- **State**: a skeleton with init and shutdown. It makes no GPU call yet, and the application does not link it. Meshes, materials and scenes are the direction in `specs.md` §35, not code.

### Application
- **Location**: `main.c`
- **Target**: `nayla_game_engine`, linking `engine_core`, `engine_gpu` and `engine_platform`
- **State**: opens a window, runs the event loop and presents a triangle through the GPU API. Where no GPU can present (the `none` backend), the window and the loop remain. `NAYLA_FRAME_LIMIT` ends a run after that many frames (see `main.c`).

## Dependency Direction

What each target links today (`→` means "links"):

```
nayla_game_engine       → engine_core, engine_gpu, engine_platform
engine_core             → engine_foundation
engine_renderer         → engine_foundation, engine_gpu_api
engine_platform_api     → engine_foundation
engine_platform_<os>    → engine_platform_api, engine_foundation, OS libraries
engine_gpu_none         → engine_gpu_api, engine_foundation
engine_gpu_vulkan       → engine_gpu_api, engine_foundation, Vulkan loader
```

Only executables link `engine_platform` or `engine_gpu`. What each target may link is defined by PLATFORM-093 and ADR-013 Decision 4; configure-time checks in `src/CMakeLists.txt` enforce the main library rules.

No circular dependencies. Backends do NOT depend on each other.
