# ADR-013: GPU Backend Selection, Loader Linking and Test Placement

**Status:** Accepted
**Date:** 2026-12-28
**Deciders:** `architect`
**Resolves:** issue #19 (may a Vulkan backend `dlopen` the loader?)
**Amends:** `docs/spec/core/platform.md` §2 (dynamic libraries row), PLATFORM-093, PLATFORM-100, PLAT-INV-4; `docs/spec/specs.md` §2.1, §7, §40, §41, §44
**Related:** ADR-010; ADR-012 Decision 2; `docs/spec/core/platform.md` PLATFORM-010, -034, -092, -101, PLAT-INV-2, PLAT-INV-3; `rules/gpu.md`; CLAUDE.md invariants #1, #2, #4, #6

---

## Context

The first GPU backend (#100, Vulkan on Linux) needs four answers that the documents leave open or contradict:

- **Loader.** `platform.md` §2 left the Vulkan loader to the Vulkan backend, but PLAT-INV-3(b) forbids `dlfcn.h`, `windows.h` and `win*.h` in every GPU backend file except the surface files. Loading the loader at run time was both allowed and impossible (#19).
- **Selection.** `specs.md` asked for dynamically selectable backends (§2.1), one `ENABLE` switch per API (§7), and an `AUTO` value chosen at run time (§40). The platform side already has one cache variable and one backend per build (PLATFORM-092).
- **Symbols without a GPU.** Once the renderer calls the GPU API, everything that links the renderer needs a definition of those functions, including tests on machines with no GPU SDK.
- **Tests.** A GPU test needs a window, but PLATFORM-100 let only `tests/platform/` link a platform backend.

## Options considered

### Loader

1. **`dlopen`/`LoadLibrary` in a named file (`loader_*.c`), exempted by an ADR-010 amendment.** **Rejected for now.** Its benefit is real: the application can [fail gracefully if the loader cannot be found](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderApplicationInterface.md#indirectly-linking-to-the-loader). It costs a second OS-header exemption, one implementation per OS, and a function-pointer table for every Vulkan command, for a binary that has only one GPU backend to offer.
2. **A dynamic-library service in the Platform API.** **Rejected for now.** PLATFORM-010 adds a service only for a call site that needs it, and a GPU backend would then need a platform function beyond `platform_window_get_native`.
3. **volk.** **Rejected.** It is a new third-party dependency that does what option 1 does: [its source](https://github.com/zeux/volk/blob/vulkan-sdk-1.4.370.0/volk.c) calls `dlopen` and `LoadLibraryA`. It would move the run-time loading out of the checked directories, not remove it.
4. **Link at build time.** **Chosen.** The loader's documentation names the CMake target `Vulkan::Vulkan` as a way to link it for [Linux applications with a hard dependency on Vulkan](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderApplicationInterface.md#linux-dynamic-library-usage). ADR-012 Decision 2 made the same choice for the window-system libraries.

### Selection

1. **One boolean per API.** **Rejected.** It allows several backends in one binary, which needs run-time dispatch and an ABI that specs.md §41 says must be defined first.
2. **Run-time choice (`AUTO`).** **Rejected for now**, for the same reason. On Linux, the only OS this goal targets, there is one candidate.
3. **Use Vulkan if configure finds it, otherwise build without it.** **Rejected.** A missing package would silently produce a build that renders nothing and tests nothing.
4. **`none` as the default everywhere.** **Rejected.** The default Linux build would not compile the backend it exists for.
5. **One cache variable, one backend per build, failing loudly.** **Chosen.**

### Builds and tests without a GPU SDK

1. **No library when no backend is selected.** **Rejected.** `engine_gpu` would not exist, and whatever links the renderer would fail to link.
2. **Stub functions inside the tests.** **Rejected.** Every test would keep its own copy of the API, and the application would still not link.
3. **Renderer tests link the alias.** **Rejected.** Their result would depend on the configured backend, and a Vulkan build would need the loader to test renderer code.
4. **A real `none` library, always built.** **Chosen.**

### Links

Letting the renderer link `engine_gpu`, or a GPU backend link `engine_platform`, so that executables need no link order: **rejected**, because it ties a portable library to the configured backend and, for the renderer, brings the SDK into its link graph.

### Test placement

1. **GPU tests in `tests/platform/`.** **Rejected.** That directory may include `native.h`; GPU tests must prove that the opaque `PlatformWindow *` is enough.
2. **Skip whenever no GPU is found.** **Rejected.** A broken backend or a missing driver in CI would pass as a skip.
3. **Skip on a declaration plus `NOT_SUPPORTED` from instance creation**, as PLATFORM-101 does for `platform_init`. **Rejected.** That result also covers a refused or broken driver, which would then skip.
4. **A separate `tests/gpu/`, skipping only on a declaration and a verified absence.** **Chosen.**

## Decision

1. **Loader.**
   - The Vulkan backend links the loader at build time, privately, through [`Vulkan::Vulkan`](https://cmake.org/cmake/help/v4.3/module/FindVulkan.html). PLAT-INV-3(b) is unchanged: no loader file joins the exemptions, and no GPU backend file calls `dlopen` or `LoadLibrary`.
   - The loader library [exports all core and the appropriate window-system entry points](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderApplicationInterface.md#vulkan-direct-exports). The backend gets any other command through `vkGetInstanceProcAddr` or `vkGetDeviceProcAddr`, which need no OS header.
   - `VK_ERROR_INCOMPATIBLE_DRIVER` from instance creation maps to `ENGINE_RESULT_NOT_SUPPORTED` and is logged. Vulkan defines it as [the requested version not being supported by the driver, or another incompatibility](https://docs.vulkan.org/refpages/latest/refpages/source/VkResult.html), and the loader also returns it when it [finds no driver](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/trampoline.c#L685-L712). A machine with the loader but no usable driver therefore degrades normally (CLAUDE.md invariant #6).
2. **Selection.**
   - The cache variable `NAYLA_GPU_BACKEND` is `none` or `vulkan`; any other value stops configure. Each build has exactly one selected backend, and `engine_gpu` is an `ALIAS` of its target (`engine_gpu_none` or `engine_gpu_vulkan`), like `engine_platform`. A new backend adds one value.
   - The default is `vulkan` when the target OS is Linux and `none` elsewhere. Choosing `vulkan` explicitly on another OS is allowed.
   - When `vulkan` is selected, by default or explicitly, and Vulkan is not found, configure fails with a message that names `NAYLA_GPU_BACKEND=none`. It never falls back.
   - Order of landing: #104 adds the variable with `none` as the only value and default; #105 adds `vulkan` and makes it the Linux default.
3. **`engine_gpu_none`.**
   - It is a real static library that defines every GPU API entry point, uses no SDK or OS header, and is built whichever backend is selected.
   - It validates arguments as the GPU contract requires. Its device-creating entry points then return `ENGINE_RESULT_NOT_SUPPORTED`; `gpu.md` (#102) names them.
   - It never references `platform_window_get_native`, so an executable can link it without a platform backend.
   - `test_renderer_contracts` and `test_c17_build` use it directly, never the alias. `test_c17_build` may compile its sources instead of linking the library, as it already does for the other engine libraries.
4. **Links.**
   - Only executables link `engine_gpu` or a GPU backend, and none links more than one, because every backend defines the same functions.
   - An executable lists the renderer, then `engine_gpu`, then `engine_platform`. The renderer leaves GPU API symbols unresolved and a GPU backend leaves `platform_window_get_native` unresolved (PLATFORM-093), and GNU ld [searches an archive only once, where it appears](https://sourceware.org/binutils/docs/ld/Options.html). CMake [keeps the order of direct entries by default](https://cmake.org/cmake/help/v4.3/prop_tgt/LINK_LIBRARIES_STRATEGY.html).
   - `engine_renderer` links `engine_gpu_api` only, never a GPU backend or the alias. `engine_core` links neither (specs.md §51). A GPU backend never links a platform backend or `engine_platform`.
   - PLAT-INV-4 checks the library rules (the previous bullet) with `forbid_transitive_link`; the GPU rows land with #104. The one-backend limit and the link order are left to review.
5. **Tests.**
   - Tests that need a GPU live in `tests/gpu/`. They may link `engine_gpu` and `engine_platform`, and they never include `native.h` (PLAT-INV-2 already forbids it there).
   - They are registered only when a real backend is selected, so a `none` build has nothing to skip.
   - A GPU test exits with CTest's [skip code](https://cmake.org/cmake/help/v4.3/prop_test/SKIP_RETURN_CODE.html) (77), printing the reason, only when the adapter is verified absent **and** `NAYLA_TEST_NO_GPU` is `1`. Without the declaration an absent adapter is a FAIL. With an adapter present the test runs, declared or not. CI never declares it.
   - **Verified absent** means, through the public GPU API alone: instance creation returned `SUCCESS`, and adapter enumeration on that instance returned `SUCCESS` with a count of zero. For this to hold, `gpu.md` (#102) must require that enumeration lists every adapter the backend's API reports, including one that device creation would refuse, and that a failed enumeration returns an error, never a count of zero.
   - Everything else fails, declared or not: instance creation or enumeration returning any error, an adapter the backend refuses, a lost device or, in Debug, a missing validation layer.
   - *Why `NOT_SUPPORTED` from instance creation is not absence:* the loader also returns `VK_ERROR_INCOMPATIBLE_DRIVER` when drivers are installed but all of them [need the portability opt-in](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/trampoline.c#L685-L712), [fail to load](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/loader.c#L3658-L3666), or [fail their own instance creation](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/loader.c#L5475-L5484). The backend cannot tell these from "no driver" by the result.
   - *Known limit:* zero means that the loader reported none. It [skips a failing driver](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/loader.c#L5475-L5484) when another one works, and its [ID filter variables](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderInterfaceArchitecture.md) can hide adapters. A declared run then skips although hardware exists. The public API cannot show this. It is accepted because only a person sets the declaration.
   - A GPU test that opens a window treats `platform_init` by PLATFORM-101's rule (`NAYLA_TEST_NO_DISPLAY`). The two declarations are independent.

## Consequences

- The build tasks (#104, #105) and the first GPU test (#107) have no open choice left.
- **Cost of linking:** a Vulkan build does not start on a machine without the loader library, not even to print an error of its own. On Linux with glibc, a library missing at startup [is a fatal error](https://github.com/bminor/glibc/blob/glibc-2.42/elf/dl-catch.c#L76-L90); on Windows, [the OS terminates the process](https://learn.microsoft.com/en-us/cpp/build/linking-an-executable-to-a-dll). This is accepted on Linux because the loader is [generally provided through the system package manager](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderApplicationInterface.md#dynamic-linking), so a package can depend on it. The installed loader must also be new enough to export every command the backend links directly.
- Building on Linux needs the Vulkan development package, or `NAYLA_GPU_BACKEND=none`. macOS and Windows build as before.
- A machine with the loader but no driver cannot skip the GPU tests: instance creation returns `NOT_SUPPORTED`, so they fail even when declared. Such a machine builds with `NAYLA_GPU_BACKEND=none`, which registers no GPU test.
- A `none` build runs, opens its window and gets `NOT_SUPPORTED` from the GPU. The application decides what to do then.
- Changing the backend means reconfiguring. Core and renderer code do not change.

## When to reopen

| Decision | Trigger |
|---|---|
| 1 (loader) | Before shipping Vulkan on Windows, or when one binary holds two GPU backends: a missing loader must then not stop the application. Loader options 1 and 2 are the candidates. |
| 2 (selection) | When one binary must hold two GPU backends, for example Vulkan and D3D12 on Windows. Run-time selection or loading then needs ADR-006 and the ABI of specs.md §41. Revisit the per-OS default when another OS gets a working backend. |
| 3 (`none`) | When the renderer cannot be tested without a working device. A software or recording backend would then be a new backend, not a change to `none`. |
| 4 (links) | Together with 2: run-time selection replaces the one-backend-per-executable rule. |
| 5 (tests) | When a CI job must run a real backend on a machine that cannot provide an adapter, not even a software one. |
