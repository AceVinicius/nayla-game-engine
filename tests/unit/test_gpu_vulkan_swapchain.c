/* unit/gpu_vulkan_swapchain: what the Vulkan backend makes of a surface's
 * formats, extents and image counts (GPU-080, GPU-081), on made-up records. No
 * driver is used. */

#include <stdint.h>

#include "src/gpu/vulkan/swapchain_select.h"
#include "tests/check.h"

#define SRGB VK_COLOR_SPACE_SRGB_NONLINEAR_KHR

static VkSurfaceCapabilitiesKHR surface(void) {
    return (VkSurfaceCapabilitiesKHR){
        .minImageCount = 2,
        .maxImageCount = 8,
        .currentExtent = {UINT32_MAX, UINT32_MAX},
        .minImageExtent = {4, 4},
        .maxImageExtent = {4096, 2048},
        .currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR | VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
    };
}

static GpuVkSwapchainChoice poisoned(void) {
    return (GpuVkSwapchainChoice){.extent = {77, 77}, .image_count = 77};
}

static int formats(void) {
    const VkSurfaceFormatKHR both[] = {{VK_FORMAT_R8G8B8A8_UNORM, SRGB}, {VK_FORMAT_B8G8R8A8_UNORM, SRGB}};
    const VkSurfaceFormatKHR other[] = {{VK_FORMAT_B8G8R8A8_SRGB, SRGB},
                                        {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_HDR10_ST2084_EXT},
                                        {VK_FORMAT_R8G8B8A8_UNORM, SRGB}};
    VkFormat format = VK_FORMAT_UNDEFINED;
    CHECK(gpu_vk_swapchain_format(both, 2, &format) && format == VK_FORMAT_B8G8R8A8_UNORM, "BGRA8 is preferred");
    CHECK(gpu_vk_swapchain_format(other, 3, &format) && format == VK_FORMAT_R8G8B8A8_UNORM, "RGBA8 is taken");
    CHECK(!gpu_vk_swapchain_format(other, 2, &format), "no usable format");
    CHECK(!gpu_vk_swapchain_format(both, 0, &format), "no formats at all");
    return 0;
}

static int extent_is(VkSurfaceCapabilitiesKHR caps, uint32_t width, uint32_t height, uint32_t want_width,
                     uint32_t want_height) {
    GpuVkSwapchainChoice choice = poisoned();
    CHECK(gpu_vk_swapchain_choose(&caps, width, height, &choice), "%ux%u refused", width, height);
    CHECK(choice.extent.width == want_width && choice.extent.height == want_height, "%ux%u gave %ux%u", width, height,
          choice.extent.width, choice.extent.height);
    return 0;
}

static int undefined_extent(void) {
    CHECK(extent_is(surface(), 640, 480, 640, 480) == 0, "inside the limits");
    CHECK(extent_is(surface(), 1, UINT32_MAX, 4, 2048) == 0, "clamped to the limits");
    VkSurfaceCapabilitiesKHR caps = surface();
    caps.minImageExtent.width = 5000; /* above the maximum */
    GpuVkSwapchainChoice choice = poisoned();
    CHECK(!gpu_vk_swapchain_choose(&caps, 640, 480, &choice), "contradicting limits");
    return 0;
}

static int defined_extent(void) {
    VkSurfaceCapabilitiesKHR caps = surface();
    caps.currentExtent = (VkExtent2D){300, 200};
    CHECK(extent_is(caps, 640, 480, 300, 200) == 0, "the surface's size wins");
    const VkExtent2D refused[] = {{UINT32_MAX, 5}, {5, UINT32_MAX}, {3, 200}, {300, 3}, {4097, 200}, {300, 2049}};
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        caps.currentExtent = refused[i];
        GpuVkSwapchainChoice choice = poisoned();
        CHECK(!gpu_vk_swapchain_choose(&caps, 640, 480, &choice), "current %ux%u accepted", refused[i].width,
              refused[i].height);
    }
    return 0;
}

static int no_area(void) {
    VkSurfaceCapabilitiesKHR caps = surface();
    caps.currentExtent = (VkExtent2D){0, 0};
    CHECK(extent_is(caps, 640, 480, 0, 0) == 0, "zero current extent");
    caps.currentExtent = (VkExtent2D){300, 0};
    CHECK(extent_is(caps, 640, 480, 0, 0) == 0, "zero height");
    caps = surface();
    caps.maxImageExtent = (VkExtent2D){0, 0};
    caps.minImageExtent = (VkExtent2D){0, 0};
    CHECK(extent_is(caps, 640, 480, 0, 0) == 0, "zero maximum extent");
    return 0;
}

static int count_is(uint32_t least, uint32_t most, uint32_t want) {
    VkSurfaceCapabilitiesKHR caps = surface();
    caps.minImageCount = least;
    caps.maxImageCount = most;
    GpuVkSwapchainChoice choice = poisoned();
    const bool chosen = gpu_vk_swapchain_choose(&caps, 64, 64, &choice);
    CHECK(chosen == (want != 0), "limits %u..%u: chosen %d", least, most, (int)chosen);
    CHECK(!chosen || choice.image_count == want, "limits %u..%u gave %u images", least, most, choice.image_count);
    return 0;
}

static int image_counts(void) {
    CHECK(count_is(2, 8, 3) == 0, "one above the minimum");
    CHECK(count_is(4, 0, 5) == 0, "no maximum");
    CHECK(count_is(2, 2, 2) == 0, "capped by the maximum");
    CHECK(count_is(GPU_VK_MAX_SWAPCHAIN_IMAGES, 0, GPU_VK_MAX_SWAPCHAIN_IMAGES) == 0, "the backend's limit");
    CHECK(count_is(GPU_VK_MAX_SWAPCHAIN_IMAGES + 1, 0, 0) == 0, "above the backend's limit");
    CHECK(count_is(UINT32_MAX, 0, 0) == 0, "a hostile minimum");
    CHECK(count_is(3, 2, 0) == 0, "maximum below minimum");
    return 0;
}

static int transform_and_alpha(void) {
    VkSurfaceCapabilitiesKHR caps = surface();
    caps.currentTransform = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
    caps.supportedCompositeAlpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR | VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    GpuVkSwapchainChoice choice = poisoned();
    CHECK(gpu_vk_swapchain_choose(&caps, 64, 64, &choice), "refused");
    CHECK(choice.transform == caps.currentTransform, "the current transform is kept");
    CHECK(choice.alpha == VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, "a supported alpha mode");
    caps.supportedCompositeAlpha = 0;
    CHECK(!gpu_vk_swapchain_choose(&caps, 64, 64, &choice), "no alpha mode at all");
    return 0;
}

/* gpu.md section 13: every partial set of what present fences need falls back. */
static int maintenance(void) {
    static const struct {
        const char *what;
        GpuVkMaintenanceRecord record; /* capabilities2, KHR, EXT; swapchain, KHR, EXT, feature */
        GpuVkMaintenance want;
    } rows[] = {
        {"all KHR", {true, true, false, true, true, false, true}, GPU_VK_MAINTENANCE_KHR},
        {"all EXT", {true, false, true, true, false, true, true}, GPU_VK_MAINTENANCE_EXT},
        {"both forms", {true, true, true, true, true, true, true}, GPU_VK_MAINTENANCE_EXT},
        {"both, KHR surface only", {true, true, false, true, true, true, true}, GPU_VK_MAINTENANCE_KHR},
        {"nothing", {false, false, false, false, false, false, false}, GPU_VK_MAINTENANCE_NONE},
        {"no get_surface_capabilities2", {false, true, true, true, true, true, true}, GPU_VK_MAINTENANCE_NONE},
        {"KHR surface, no device", {true, true, false, true, false, false, true}, GPU_VK_MAINTENANCE_NONE},
        {"EXT surface, no device", {true, false, true, true, false, false, true}, GPU_VK_MAINTENANCE_NONE},
        {"KHR device, no surface", {true, false, false, true, true, false, true}, GPU_VK_MAINTENANCE_NONE},
        {"EXT device, no surface", {true, false, false, true, false, true, true}, GPU_VK_MAINTENANCE_NONE},
        {"KHR device, EXT surface", {true, false, true, true, true, false, true}, GPU_VK_MAINTENANCE_NONE},
        {"EXT device, KHR surface", {true, true, false, true, false, true, true}, GPU_VK_MAINTENANCE_NONE},
        {"no feature", {true, true, true, true, true, true, false}, GPU_VK_MAINTENANCE_NONE},
        {"no swapchain", {true, true, true, false, true, true, true}, GPU_VK_MAINTENANCE_NONE},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        const GpuVkMaintenance got = gpu_vk_swapchain_maintenance(&rows[i].record);
        CHECK(got == rows[i].want, "%s: %d, expected %d", rows[i].what, (int)got, (int)rows[i].want);
    }
    return 0;
}

int main(void) {
    static const TestCase tests[] = {
        {"formats", formats},
        {"undefined extent", undefined_extent},
        {"defined extent", defined_extent},
        {"no area", no_area},
        {"image counts", image_counts},
        {"transform and alpha", transform_and_alpha},
        {"swapchain maintenance", maintenance},
    };
    return RUN_TESTS(tests);
}
