# ADR-013: GPU Backend Selection, Loader Linking and Test Placement

**Status:** Accepted
**Date:** 2026-12-28
**Amended:** 2027-01-01 (#168): Vulkan on Windows and macOS, for development and CI (Decisions 1, 2 and 5, new Decision 6)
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
3. **Skip on a declaration, but only when the adapter is proven absent.** **Rejected.** The Vulkan loader gives no such proof: a missing, a refused and a broken driver return the same errors (Decision 5).
4. **A separate `tests/gpu/`, skipping only on a declaration and when no adapter was obtained.** **Chosen.**

### Windows and macOS (#168)

*Policy tests where the loader ignores the environment.* The tests for a missing driver and a missing validation layer hide them with environment variables, which the Windows loader ignores in an elevated process (Decision 5).

1. **Skip them, or accept either result, when the process is elevated.** **Rejected.** The hosted Windows runner is elevated, so the rules would never be tested there.
2. **Remove the registry entries around each test.** **Rejected.** The entries are machine-wide, so a GPU test running at the same time would lose its driver, and an interrupted test would leave the machine changed.
3. **Start the whole test run without elevation.** **Rejected for now.** It was not tried in #167, and only these tests need it.
4. **Lower the integrity level of the one executable they run.** **Chosen.**

*The loader DLL in Windows CI.* The SDK tree that CI unpacks has none ([#167](https://github.com/AceVinicius/nayla-game-engine/issues/167)).

1. **LunarG's separate runtime components archive.** **Not chosen.** The owner's approval names the SDK, not this archive, and the tests pass without it, as far as #167 shows (Decision 6, *Known limit*). Its benefit would be a pinned loader.
2. **The loader already on the runner image.** **Chosen.**

## Decision

1. **Loader.**
   - The Vulkan backend links the loader at build time, privately, through [`Vulkan::Vulkan`](https://cmake.org/cmake/help/v4.3/module/FindVulkan.html). PLAT-INV-3(b) is unchanged: no loader file joins the exemptions, and no GPU backend file calls `dlopen` or `LoadLibrary`.
   - The loader library [exports all core and the appropriate window-system entry points](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderApplicationInterface.md#vulkan-direct-exports). The backend gets any other command through `vkGetInstanceProcAddr` or `vkGetDeviceProcAddr`, which need no OS header.
   - `VK_ERROR_INCOMPATIBLE_DRIVER` from instance creation maps to `ENGINE_RESULT_NOT_SUPPORTED` and is logged. Vulkan defines it as [the requested version not being supported by the driver, or another incompatibility](https://docs.vulkan.org/refpages/latest/refpages/source/VkResult.html), and the loader also returns it when it [finds no driver](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/trampoline.c#L685-L712) or when [no driver creates an instance](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/loader.c#L5543-L5549). A machine with the loader but no usable driver therefore degrades normally (CLAUDE.md invariant #6).
   - *Windows and macOS (#168):* linking at build time also holds there, for development and CI only. *Reason:* whoever builds with `vulkan` has installed the loader, and run-time loading would cost what loader options 1 and 2 cost, for builds that nobody else receives. It does not hold for a build given to anyone else (§ When to reopen).
2. **Selection.**
   - The cache variable `NAYLA_GPU_BACKEND` is `none` or `vulkan`; any other value stops configure. Each build has exactly one selected backend, and `engine_gpu` is an `ALIAS` of its target (`engine_gpu_none` or `engine_gpu_vulkan`), like `engine_platform`. A new backend adds one value.
   - The default is `vulkan` when the target OS is Linux and `none` elsewhere. Choosing `vulkan` explicitly on another OS is allowed.
   - When `vulkan` is selected, by default or explicitly, and Vulkan is not found, configure fails with a message that names `NAYLA_GPU_BACKEND=none`. It never falls back.
   - *Windows and macOS (#168):* the default stays `none`, also once the backend presents there. *Reason:* a plain configure must keep working on a machine with no Vulkan package. With `vulkan` as the default it would fail, because a missing package never falls back. The `windows` CI job configures with the default and installs no Vulkan package; the `macos` job installs none either, and `tools/factory` passes it `none`. Both stay as they are, and separate jobs select `vulkan` (#172, #173).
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
   - A GPU test exits with CTest's [skip code](https://cmake.org/cmake/help/v4.3/prop_test/SKIP_RETURN_CODE.html) (77), printing the reason, only when no adapter was obtained **and** `NAYLA_TEST_NO_GPU` is `1`. Without the declaration, obtaining no adapter is a FAIL. CI never declares it.
   - **No adapter was obtained** means that instance creation returned `NOT_SUPPORTED`, or that enumeration found none. `gpu.md` (#102) defines the result for "found none". It must cover both forms the loader has: `VK_ERROR_INITIALIZATION_FAILED` when [no driver reports a device](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/physical_device_enumeration.c#L437-L443), and success with a count of zero when [its ID filters hide every device](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/physical_device_enumeration.c#L1704-L1745).
   - The declaration excuses nothing else. Any other error from instance creation or enumeration fails. Once an adapter is obtained the test runs, declared or not, and an adapter the backend refuses, a lost device or, in Debug, a missing validation layer fails. So enumeration must list the adapters that device creation would refuse, and a missing validation layer must not be reported as `NOT_SUPPORTED`.
   - *Known limit:* a declared run also skips when a driver is installed but refused or broken, because the loader does not distinguish these from no driver. Instance creation returns `VK_ERROR_INCOMPATIBLE_DRIVER` for all of them (Decision 1), and a driver whose enumeration fails, except for lack of host memory, [counts as having no device](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/physical_device_enumeration.c#L403-L422). PLATFORM-101 has the same limit for `platform_init`. It is accepted because only a person sets the declaration, and an undeclared run still fails.
   - A GPU test that opens a window treats `platform_init` by PLATFORM-101's rule (`NAYLA_TEST_NO_DISPLAY`). The two declarations are independent.
   - **Hiding the driver or the layer (#168).** The rules above are the same on every OS, and so are the tests that prove them: `contract/gpu_no_driver`, `gpu_no_driver_declared` and `gpu_no_validation` run the real loader with `VK_DRIVER_FILES` or `VK_LAYER_PATH` naming something that does not exist. None is skipped, removed or given another expected result on any OS.
     - *Windows:* the loader [ignores both variables with elevated privileges](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderInterfaceArchitecture.md#elevated-privilege-caveats), which it defines as [an integrity level of High or above](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/loader_environment.c#L91-L112). The hosted runner's process is High ([#167](https://github.com/AceVinicius/nayla-game-engine/issues/167)). So the build gives the executable of these three tests, and no other, the Medium label ([`icacls /setintegritylevel`](https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/icacls)). Windows creates a process with [the minimum of the user's and the file's integrity level](https://learn.microsoft.com/en-us/windows/win32/secauthz/mandatory-integrity-control), so the loader reads the variables again. #167 measured both cases. A label that cannot be set fails the build. Setting it was tried only from an elevated process.
     - *Why this weakens nothing:* if the label is missing or has no effect, the driver and the layer stay visible and the three tests **fail**. They cannot pass or skip by mistake. The label changes only how the test starts: no engine code, test expectation or machine setting.
     - *macOS:* the loader ignores the variables only when [the effective and real user or group differ](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/loader/loader_environment.c#L40), that is for setuid and setgid programs. The tests are not, so they need nothing.
   - **Making them visible (#168).** The other GPU tests need a driver and, in Debug, the validation layer.
     - *Windows:* CI registers both manifests under `HKEY_LOCAL_MACHINE`, in [`SOFTWARE\Khronos\Vulkan\Drivers`](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderDriverInterface.md#driver-discovery-on-windows) and [`ExplicitLayers`](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderLayerInterface.md#windows-layer-discovery). An elevated process reads these keys; it does not read the `HKEY_CURRENT_USER` ones.
     - *macOS:* CI selects the driver with [`VK_DRIVER_FILES`](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderDriverInterface.md#overriding-the-default-driver-discovery), because several are installed. Homebrew's layer manifest gives only a file name, which the loader leaves to [the system's library search](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderLayerInterface.md#layer-manifest-file-format), and that does not include Homebrew's directory. Instance creation then fails, and so do the Debug tests ([#166](https://github.com/AceVinicius/nayla-game-engine/issues/166)). #172 adds that directory to the run path of the build tree's executables.
6. **Packages for Windows and macOS (#168).** As the owner approved them in [#100](https://github.com/AceVinicius/nayla-game-engine/issues/100) and [#165](https://github.com/AceVinicius/nayla-game-engine/issues/165). **None is shipped:** not MoltenVK, the loader, the layer or any driver.

   | | Headers, loader to link, validation layer | Loader at run time | Driver in CI | Approved for |
   |---|---|---|---|---|
   | macOS | Homebrew `vulkan-headers`, `vulkan-loader`, `vulkan-validationlayers` | the same `vulkan-loader` | MoltenVK, which Homebrew's `mesa` [pulls in](https://github.com/Homebrew/homebrew-core/blob/1bba535dc40ea54ba0aea4206edb2b889b14e56c/Formula/m/mesa.rb#L67) | the development Mac and CI |
   | Windows | the [LunarG Vulkan SDK](https://vulkan.lunarg.com/sdk/home) | the one already in `System32`, not a package of ours | Mesa lavapipe from [`pal1000/mesa-dist-win`](https://github.com/pal1000/mesa-dist-win), a third-party build | development and CI |

   - *Pins.* The Windows downloads are pinned by version and SHA-256, and checked before anything from them runs. The workflow holds the values. Homebrew packages are not pinned, so the macOS job prints their versions.
   - *Driver on macOS:* MoltenVK, because it passes every GPU contract test on the runner once the fixes of #166 are in, and runs on the machine's GPU instead of the CPU. Mesa's lavapipe also passes and stays the alternative; KosmicKrisp finds no device on the runner (#166).
   - *Loader on Windows.* A development PC gets it [with the GPU vendor's driver](https://vulkan.lunarg.com/doc/view/1.4.370.0/windows/getting_started.html). The runner image has version 1.3.300 in `System32`, which Windows searches [right after the executable's folder](https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-search-order), so CI copies no loader. That version [exports every command](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.3.300/loader/vulkan-1.def) the backend links directly today. It is not pinned, so the Windows job prints its version. If an image drops it, the GPU tests cannot start and the job fails.
   - *Known limit:* in #167 the full test suite passed with the image's loader (inferred there from the search order, not logged). Presenting was tried only with a 1.4.370 loader. #175 is the first proof of presenting with the image's.

## Consequences

- The build tasks (#104, #105) and the first GPU test (#107) have no open choice left.
- **Cost of linking:** a Vulkan build does not start on a machine without the loader library, not even to print an error of its own. On Linux with glibc, a library missing at startup [is a fatal error](https://github.com/bminor/glibc/blob/glibc-2.42/elf/dl-catch.c#L76-L90); on Windows, [the OS terminates the process](https://learn.microsoft.com/en-us/cpp/build/linking-an-executable-to-a-dll). This is accepted on Linux because the loader is [generally provided through the system package manager](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.372/docs/LoaderApplicationInterface.md#dynamic-linking), so a package can depend on it. The installed loader must also be new enough to export every command the backend links directly. On Windows and macOS the cost is accepted for development and CI only (#168).
- Building on Linux needs the Vulkan development package, or `NAYLA_GPU_BACKEND=none`. macOS and Windows build as before, and need the packages of Decision 6 only with `NAYLA_GPU_BACKEND=vulkan`.
- On a machine with the loader but no usable driver, the GPU tests fail until the person running them declares `NAYLA_TEST_NO_GPU=1` or builds with `NAYLA_GPU_BACKEND=none`. A declared run that skips proves nothing about the GPU backend.
- A `none` build runs, opens its window and gets `NOT_SUPPORTED` from the GPU. The application decides what to do then.
- Changing the backend means reconfiguring. Core and renderer code do not change.
- A Vulkan build for Windows or macOS starts only where a loader is already installed, and renders only where a usable driver is too. Without a driver it starts and gets `NOT_SUPPORTED` or no adapter (Decisions 1 and 5). It is not a build for players. `specs.md` §47 still names Metal for macOS.
- The Windows GPU tests run on a CPU driver and the macOS ones on a virtual GPU. They prove the contract, not the behaviour of real hardware.

## When to reopen

| Decision | Trigger |
|---|---|
| 1 (loader) | Before a Vulkan build for Windows or macOS is given to anyone who does not build the engine, or when one binary holds two GPU backends: a missing loader must then not stop the application. Loader options 1 and 2 are the candidates. |
| 2 (selection) | When one binary must hold two GPU backends, for example Vulkan and D3D12 on Windows. Run-time selection or loading then needs ADR-006 and the ABI of specs.md §41. Revisit the default on Windows or macOS when a backend there can be shipped: one that needs no package beyond the OS's own SDK (D3D12, Metal), or Vulkan once its loader and driver are approved for shipping. |
| 3 (`none`) | When the renderer cannot be tested without a working device. A software or recording backend would then be a new backend, not a change to `none`. |
| 4 (links) | Together with 2: run-time selection replaces the one-backend-per-executable rule. |
| 5 (tests) | When a CI job must run a real backend on a machine that cannot provide an adapter, not even a software one. For hiding the driver or the layer: when one of the three policy tests fails on Windows because the label no longer lowers the process or the loader no longer reads the variables there. Options 2 and 3 of § Windows and macOS are then the candidates, never a skip. |
| 6 (packages) | Before any of them is shipped; when a package, source or use outside the table is needed, the LunarG runtime archive included; or when the runner image has no loader or one too old for the backend. The first two are the owner's decision, and so is the third if the new loader comes from outside the table. |
