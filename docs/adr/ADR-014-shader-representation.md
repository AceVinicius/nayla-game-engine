# ADR-014: Shader Representation

**Status:** Accepted
**Date:** 2026-12-30
**Deciders:** `gpu-architect`; the owner decided how `glslang` is used (Decision 4, issue #112)
**Resolves:** issue #112
**Amends:** `docs/spec/core/gpu.md` (part 2, GPU-100..124); `docs/spec/core/platform.md` §2 (filesystem row); `docs/spec/specs.md` §28, §61
**Related:** ADR-013; issues #100, #113, #114; `rules/gpu.md`; CLAUDE.md invariants #2, #3, #6

> Numbering note: specs.md §61 reserves the name ADR-007 for this topic. Issue #112 assigned 014, the next free number, so ADR-007 stays unused.

---

## Context

The triangle (#113, #114) needs shaders, and no document says what a shader is when it reaches the GPU API. `specs.md` §28 lists six possible languages and asks for one practical path that stays extensible.

**Problem.** The three graphics APIs take different binaries, and none takes another's:

| API | What it takes | How |
|---|---|---|
| Vulkan | SPIR-V | [`VkShaderModuleCreateInfo`](https://docs.vulkan.org/refpages/latest/refpages/source/VkShaderModuleCreateInfo.html) |
| D3D12 | compiled shader bytecode, a pointer and a length | [`D3D12_SHADER_BYTECODE`](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_shader_bytecode) in the pipeline description |
| Metal | a precompiled library | [`makeLibrary(data:)`](https://developer.apple.com/documentation/metal/mtldevice/makelibrary(data:)) |

A contract that says "SPIR-V" is renamed Vulkan. One that says "source" puts a compiler in the engine.

## Options considered

### What the API takes

1. **SPIR-V everywhere, translated at run time by the D3D12 and Metal backends.** **Rejected.** One binary would serve all three, but those backends would need a translator such as [SPIRV-Cross, which converts SPIR-V to MSL and HLSL](https://github.com/KhronosGroup/SPIRV-Cross/blob/vulkan-sdk-1.4.370.0/README.md), and D3D12 also a compiler for the HLSL it produces. These are third-party run-time dependencies that no ADR names, and Vulkan would be the only API that takes its input as it is.
2. **Source text, compiled at run time.** **Rejected.** It ships a compiler, makes a source error a run-time error, and needs one language that all three accept.
3. **One engine container that holds a binary per API.** **Rejected for now.** The caller would need no choice at all, but the container is a file format with a parser and a packing tool, for one shader pair and one backend. It can be added above the API without changing it.
4. **A binary without a tag, defined as "whatever this backend takes".** **Rejected.** A SPIR-V module given to a Metal build could not be told from a damaged library, and the caller could not ask what to load.
5. **A binary with a format tag; the device says which tags it accepts.** **Chosen.** This is the planner's recommendation.

### Where the binary comes from

1. **Compile in the build.** **Rejected by the owner.** Every build and CI machine would need the compiler.
2. **Files read at run time.** **Rejected for now.** It needs a filesystem service that the Platform API does not have (`platform.md` §2) and turns shader bytes into input from outside the program.
3. **Compiled binaries committed as C headers.** **Chosen.** The owner decided that the compiled SPIR-V is committed; the header form is this ADR's.

### How a reader knows which source a binary came from

1. **The file name only.** **Rejected.** An edited source with a stale binary looks correct.
2. **A CI job that recompiles and compares.** **Rejected.** CI does not have the compiler.
3. **The source's hash, the compiler version and the command, in the committed file.** **Chosen.**

## Decision

1. **Format tag.** The GPU API takes a shader as bytes, a `GpuShaderFormat` and a `GpuShaderStage`. The tags are `SPIRV`, `DXIL` and `METALLIB`, all three defined now, so "a known format that this device does not accept" (`NOT_SUPPORTED`) and "not a format" (`INVALID_ARGUMENT`) are different from the first backend on.
2. **Capability.** `GpuCapabilities.flags` has one bit per format. Callers choose by that bit and never by backend name. Several bits may be set.
3. **One entry point.** A binary holds exactly one entry point, of the stage the caller names. The API has no entry-point name, because the APIs do not share the concept: D3D12's bytecode structure [has no name field](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_shader_bytecode), and Metal [does not allow a function called `main`](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf), the name GLSL uses. The backend finds the name in the binary where its API needs one.
4. **`glslang` is a developer tool.** Neither the build, nor the tests, nor CI runs it or looks for it. It is not a dependency of the engine.
5. **Committed files.** Each GLSL source is committed next to one generated C header, embedded at compile time by including it in exactly one `.c` file. The header is made with

   ```text
   glslang -V --target-env vulkan1.3 --vn <array name> -o <file>.spv.h <file>
   ```

   where [`--vn` writes a C header with a `uint32_t` array](https://github.com/KhronosGroup/glslang/blob/16.7.0/StandAlone/StandAlone.cpp#L2227-L2248), which [starts with a line naming the compiler's version](https://github.com/KhronosGroup/glslang/blob/16.7.0/SPIRV/GlslangToSpv.cpp#L13275-L13309). The developer adds a comment above it with four facts:

   ```text
   /* Generated. Do not edit.
    * source:   triangle.vert
    * sha256:   <SHA-256 of the source file as committed>
    * compiler: glslang <version>
    * command:  <the exact command> */
   ```

   - **Which source:** the name and the hash. Any reader can recompute the hash without `glslang`. If it differs, the source changed and the binary is stale. `.gitattributes` fixes LF line endings, so the hash is the same on every checkout.
   - **Whether the bytes are that source's output:** the hash does not prove this. A reviewer proves it by running the command with the named version and comparing.
6. **Trust.** A shader binary is as trusted as the program that contains it. The backend checks what it needs to stay memory-safe itself and to answer the common mistakes with a defined error (GPU-102). It is not a sandbox: a driver is not required to survive an invalid binary. Loading shaders from files, mods or the network needs a new decision.

## What each backend needs

- **Vulkan:** nothing more than this ADR. Vulkan 1.3 [accepts SPIR-V 1.6 and below](https://docs.vulkan.org/guide/latest/versions.html), so the tag is always accepted. Core Vulkan [assumes correct use, and incorrect use is undefined](https://docs.vulkan.org/spec/latest/chapters/fundamentals.html), so the backend scans the module itself.
- **D3D12:**
  - DXIL made offline by [DXC](https://github.com/microsoft/DirectXShaderCompiler/blob/v1.10.2611/README.md), from HLSL. The file must be signed by the validator, whose hash the runtime [checks, and which is "never intended as a security feature"](https://devblogs.microsoft.com/directx/open-sourcing-dxil-validator-hash/).
  - The backend sets the `DXIL` bit only after it asks for [the highest shader model](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_shader_model), because feature level 11_0, the contract's minimum, [lists shader model "6.0/5.1"](https://learn.microsoft.com/en-us/windows/win32/direct3d12/hardware-feature-levels). A device that has only 5.1 sets no format bit. If such devices matter, a fourth tag for the older bytecode is added.
- **Metal:** a `.metallib` made offline with [Apple's command-line tools](https://developer.apple.com/documentation/metal/building-a-shader-library-by-precompiling-source-files), one function per library. The commands there name an SDK, so the caller may need one library per Apple platform; each is still the `METALLIB` tag. Metal's [error codes](https://developer.apple.com/documentation/metal/mtllibraryerror-swift.struct/code) name no damaged library, so a library that does not load is `NOT_SUPPORTED` unless the error proves it malformed (GPU-102).
- **Both:** the HLSL and MSL may be written by hand or generated offline by SPIRV-Cross. That is a developer's tool choice, with the same provenance comment, and changes neither the API nor the build. It is decided with the first of those backends.

## Consequences

**Positive**
- Each backend gives its driver the driver's own format. No translator or compiler is linked.
- The build, the tests and CI need no shader tool.
- A new format is a new tag and a new bit; no signature changes.

**Negative**
- A program for three backends carries three binaries per shader, and the caller selects one by capability. A helper for this belongs above the GPU API, when a second backend exists.
- Generated files are in git, and a stale one is found by comparing hashes, not by the build. #113 may add a test that compares them; it needs no compiler.
- Changing a shader needs `glslang` on the developer's machine.

## When to reopen

- A second backend, or more shaders than are comfortable to regenerate by hand: consider the container and a build step.
- Shaders loaded from outside the program: Decision 6 no longer holds.
- Reflection or bind groups: the backend's scan (GPU-102) refuses resources today and must grow with them.
