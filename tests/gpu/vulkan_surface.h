/* contract/gpu_surface: what its portable cases (vulkan_surface.c) ask of the
 * file of each window system (vulkan_surface_<system>.c), which this program is
 * also built from. No system header here. */
#ifndef NAYLA_TESTS_GPU_VULKAN_SURFACE_H
#define NAYLA_TESTS_GPU_VULKAN_SURFACE_H

#include "src/gpu/vulkan/surface.h"
#include "src/platform/api.h"

/* The name the backend logs for this surface's type; NULL: the surface is not
 * the one asked for, and why was printed. */
const char *surface_test_type_name(const GpuSurface *surface);
/* What only this window system has, on a live surface. */
int surface_test_system(Platform *platform, GpuSurface *surface);

#endif
