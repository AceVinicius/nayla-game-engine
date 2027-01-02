# Nayla Game Engine

C17/C23 portable game engine with hard architectural boundaries between core, renderer, and platform/GPU backends.

## Quick Start

```bash
# Configure and build
cmake -S . -B cmake-build-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build cmake-build-debug

# Run
./cmake-build-debug/nayla_game_engine

# Test
ctest --test-dir cmake-build-debug --output-on-failure
```

Or use the convenience commands:

```bash
# Build
tools/factory build debug

# Test
tools/factory test unit
tools/factory test all

# Status
tools/factory status
```

## Architecture

Two hard boundaries:

```
Core (C code, no OS/GPU deps) ↔ Platform API ↔ OS Backends (Windows/Mac/Linux)
                           ↔ GPU API ↔ Graphics Backends (Vulkan/D3D12/Metal)
Renderer (GPU API only, no SDK types)
```

This is the design. Of the graphics backends, only Vulkan has code so far, and it is incomplete (see [Status](#status)).

See [docs/spec/architecture.md](docs/spec/architecture.md) for details.

## Core Invariants

1. **Core**: no OS or GPU SDK headers.
2. **Renderer**: no GPU SDK branching (Vulkan/D3D12/Metal).
3. **Public APIs**: only engine-defined types, never SDK types.
4. **Backend details**: opaque to core and renderer; isolation enforced.
5. **Ownership/lifetime**: explicit; no hidden global state.
6. **Capabilities**: queried, never assumed; graceful degradation.
7. **Architecture changes**: require ADRs; no implementation hacks.

## Development

See [.claude/CLAUDE.md](.claude/CLAUDE.md) for:
- Core invariants
- When to escalate (the decision ladder)
- Workflow and git rules

Task structure is in [.claude/rules/tasks.md](.claude/rules/tasks.md).

To see what to do next, run `/roadmap` in Claude Code. To work through the ready issues one after another, run this from a clean checkout of `main`; it merges the low-risk PRs itself ([rules](.claude/rules/tasks.md)) and waits for you on the rest (`QUEUE_NO_AUTOMERGE=1` waits on all):

```bash
tools/queue
```

## Directory Layout

```
nayla-game-engine/
├── CMakeLists.txt (root build config)
├── main.c (entry point)
├── cmake/ (CMake utilities)
├── shaders/ (the triangle's GLSL and SPIR-V)
├── src/
│   ├── core/ (portable engine core)
│   ├── platform/ (Platform API + win32, macos, linux backends)
│   ├── gpu/ (GPU API + none, vulkan backends)
│   └── renderer/ (renderer, above the GPU API)
├── tests/
│   ├── unit/ (unit tests)
│   ├── contract/ (API contract tests)
│   ├── integration/ (subsystem integration tests)
│   ├── platform/ (Platform API tests)
│   ├── gpu/ (GPU API tests)
│   └── architecture/ (dependency/invariant checks, tooling tests)
├── docs/
│   ├── spec/ (specifications)
│   └── adr/ (architecture decisions)
├── tools/
│   ├── factory (build/test CLI)
│   ├── queue (runs the ready issues)
│   └── ci/ (CI scripts)
└── .claude/ (Claude Code configuration)
```

## Building

### Requirements

- C compiler with C23 support (GCC, Clang or MSVC); on macOS also Objective-C
- CMake 4.3+
- Bash (on Windows, the one from Git for Windows)
- Linux: `pkg-config`, `wayland-scanner`, and the development packages of X11 (1.7+), Wayland, `wayland-protocols` (1.31+) and libdecor (0.2.0+)
- Vulkan backend (the default on Linux): the Vulkan development package (`libvulkan-dev`), or `-DNAYLA_GPU_BACKEND=none` to build without a GPU backend. On macOS and Windows it is optional: see [Vulkan on macOS](#vulkan-on-macos) and [Vulkan on Windows](#vulkan-on-windows)

The CI [workflow](.github/workflows/ci.yml) lists the exact Ubuntu packages.

### Build Modes

```bash
# Debug (with symbols, no optimization)
tools/factory build debug

# Release (optimized)
tools/factory build release

# Debug with ASan and UBSan
tools/factory build sanitize
```

`cmake --preset debug` and `cmake --preset release` configure the same directories. Both the presets and `tools/factory` treat warnings as errors.

### Vulkan on macOS

For development only: nothing here is shipped. With Homebrew:

```bash
brew install vulkan-headers vulkan-loader vulkan-validationlayers mesa   # mesa brings MoltenVK, the driver

cmake -S . -B cmake-build-debug -DCMAKE_BUILD_TYPE=Debug -DNAYLA_GPU_BACKEND=vulkan
cmake --build cmake-build-debug

# Several drivers are installed: choose MoltenVK
export VK_DRIVER_FILES="$(brew --prefix)/etc/vulkan/icd.d/MoltenVK_icd.json"
ctest --test-dir cmake-build-debug --output-on-failure
```

`tools/factory` selects `vulkan` by itself once CMake finds Vulkan. A plain `cmake` configure still defaults to `none`. The validation layer needs no environment variable. The backend renders offscreen only on macOS: it has no Cocoa surface yet, so the application presents nothing there.

### Vulkan on Windows

For development only: nothing here is shipped. Install the [LunarG Vulkan SDK](https://vulkan.lunarg.com/sdk/home), which sets `VULKAN_SDK`, brings the validation layer and [installs no driver](https://vulkan.lunarg.com/doc/view/1.4.370.0/windows/getting_started.html): the driver and the loader come with your GPU vendor's driver. Then, from a new Git Bash shell:

```bash
cmake -S . -B build -DNAYLA_GPU_BACKEND=vulkan
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

A plain `cmake` configure still defaults to `none`. The build lowers `test_gpu_instance.exe` to Medium integrity, so that the tests that hide the driver and the layer also work from an elevated shell. The backend renders offscreen only on Windows: it has no Win32 surface yet, so the application presents nothing there.

### Output

Executable: `cmake-build-debug/nayla_game_engine` or `cmake-build-release/nayla_game_engine`

## Testing

```bash
# Unit tests
tools/factory test unit

# Contract tests (API contracts)
tools/factory test contract

# Integration tests (subsystem interaction)
tools/factory test integration

# Architecture tests (invariant enforcement)
tools/factory test architecture

# All tests
tools/factory test all
```

The tests in `tests/platform/` and `tests/gpu/` run under these same groups.

## Status

- **Done**: foundation (result, allocator, logging), the Platform API and its macOS, Linux (Wayland and X11) and Win32 backends. The application opens a window, runs its event loop and, on Linux, presents a triangle through the Vulkan backend.
- **Skeletons**: core and renderer.
- **In progress**: the GPU API. The Vulkan backend has instance, device, buffers and textures, drawing and presenting to X11 and Wayland windows; Win32 and Cocoa surfaces are [planned](https://github.com/AceVinicius/nayla-game-engine/issues/100). There is no D3D12 or Metal code.

Work is tracked in [GitHub issues](https://github.com/AceVinicius/nayla-game-engine/issues).
