/* contract/gpu_surface_native: what its portable file shares with the Cocoa one
 * (GPU-073). */
#ifndef NAYLA_TESTS_PLATFORM_GPU_SURFACE_NATIVE_H
#define NAYLA_TESTS_PLATFORM_GPU_SURFACE_NATIVE_H

#include "src/gpu/vulkan/instance.h"
#include "src/platform/native.h"
#include "tests/gpu/gpu_test.h"

/* What the next platform_window_get_native returns. */
extern PlatformNativeWindow record;

#define WINDOW ((const PlatformWindow *)(const void *)&record)

/* GPU-073, on a window and view that the test makes. Returns 0 if they passed. */
int cocoa_cases(GpuInstance *instance, GpuTestLog *log);

#endif
