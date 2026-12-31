/* unit/gpu_vulkan_select: which adapters the Vulkan backend refuses (GPU-030)
 * and the capabilities of the others (GPU-031), on made-up records. No driver
 * is used. */

#include <stdint.h>

#include "src/gpu/vulkan/select.h"
#include "tests/check.h"

/* The second family is the first that can draw. */
static const VkQueueFamilyProperties families[] = {
    {.queueFlags = VK_QUEUE_COMPUTE_BIT, .queueCount = 1},
    {.queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT, .queueCount = 1},
    {.queueFlags = VK_QUEUE_GRAPHICS_BIT, .queueCount = 1},
};

static GpuVkAdapterRecord suitable(void) {
    return (GpuVkAdapterRecord){
        .api_version = VK_API_VERSION_1_3,
        .dynamic_rendering = true,
        .synchronization2 = true,
        .timeline_semaphore = true,
        .families = families,
        .family_count = 3,
        .max_buffer_size = 1u << 30,
        .max_image_dimension_2d = 16384,
    };
}

static int refused(const GpuVkAdapterRecord *record) {
    uint32_t family = UINT32_MAX;
    const char *missing = NULL;
    EXPECT(gpu_vk_select(record, &family, &missing), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(family == 0 && missing != NULL, "family %u, or nothing named", (unsigned)family);
    return 0;
}

static int accepted(void) {
    GpuVkAdapterRecord record = suitable();
    const uint32_t versions[] = {VK_API_VERSION_1_3, VK_MAKE_API_VERSION(0, 1, 4, 0)};
    for (size_t i = 0; i < 2; i++) {
        record.api_version = versions[i];
        uint32_t family = UINT32_MAX;
        const char *missing = "poison";
        EXPECT(gpu_vk_select(&record, &family, &missing), ENGINE_RESULT_SUCCESS);
        CHECK(family == 1 && missing == NULL, "family %u", (unsigned)family);
    }
    return 0;
}

static int old_version(void) {
    const uint32_t versions[] = {0, VK_MAKE_API_VERSION(0, 1, 2, 4095), VK_MAKE_API_VERSION(1, 1, 3, 0), UINT32_MAX};
    for (size_t i = 0; i < sizeof versions / sizeof versions[0]; i++) {
        GpuVkAdapterRecord record = suitable();
        record.api_version = versions[i];
        CHECK(refused(&record) == 0, "version case %u", (unsigned)i);
    }
    return 0;
}

static int no_graphics_queue(void) {
    static const VkQueueFamilyProperties none[] = {
        {.queueFlags = VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT, .queueCount = 4},
        {.queueFlags = VK_QUEUE_GRAPHICS_BIT, .queueCount = 0},
    };
    GpuVkAdapterRecord record = suitable();
    record.families = none;
    record.family_count = 2;
    CHECK(refused(&record) == 0, "no family draws");
    record.families = NULL;
    record.family_count = 0;
    CHECK(refused(&record) == 0, "no family");
    return 0;
}

static int no_dynamic_rendering(void) {
    GpuVkAdapterRecord record = suitable();
    record.dynamic_rendering = false;
    return refused(&record);
}

static int no_synchronization2(void) {
    GpuVkAdapterRecord record = suitable();
    record.synchronization2 = false;
    return refused(&record);
}

static int no_timeline_semaphore(void) {
    GpuVkAdapterRecord record = suitable();
    record.timeline_semaphore = false;
    return refused(&record);
}

static int no_limits(void) {
    GpuVkAdapterRecord record = suitable();
    record.max_buffer_size = 0;
    CHECK(refused(&record) == 0, "no buffer size");
    record = suitable();
    record.max_image_dimension_2d = 63;
    return refused(&record);
}

static int capabilities(void) {
    GpuVkAdapterRecord record = suitable();
    GpuCapabilities got = gpu_vk_capabilities(&record, false);
    CHECK(got.max_buffer_size == 1u << 30 && got.max_texture_dimension_2d == 16384 && got.flags == GPU_CAPABILITY_SHADER_SPIRV, "plain");
    CHECK(gpu_vk_capabilities(&record, true).flags == (GPU_CAPABILITY_SHADER_SPIRV | GPU_CAPABILITY_PRESENT), "present");
    record.max_buffer_size = UINT64_MAX;
    record.max_image_dimension_2d = 16447;
    got = gpu_vk_capabilities(&record, false);
    CHECK(got.max_buffer_size == INT64_MAX && got.max_texture_dimension_2d == 16384, "not capped");
    record.max_image_dimension_2d = UINT32_MAX;
    CHECK(gpu_vk_capabilities(&record, false).max_texture_dimension_2d == UINT32_MAX - 63, "maximum");
    return 0;
}

int main(void) {
    const TestCase tests[] = {
        {"accepted", accepted},
        {"version below 1.3", old_version},
        {"no graphics queue", no_graphics_queue},
        {"no dynamicRendering", no_dynamic_rendering},
        {"no synchronization2", no_synchronization2},
        {"no timelineSemaphore", no_timeline_semaphore},
        {"unusable limits", no_limits},
        {"capabilities", capabilities},
    };
    return RUN_TESTS(tests);
}
