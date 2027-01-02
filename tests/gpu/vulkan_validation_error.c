/* One invalid Vulkan call through the backend's own instance. The test policy
 * must turn it into a FAIL that prints the message, so this program is expected
 * to exit 1 (contract/gpu_validation_error, GPU-022). */

#include "src/gpu/vulkan/instance.h"
#include "tests/gpu/gpu_test.h"

/* A usage of zero is invalid whatever extensions are enabled. Layers name the
 * rule VUID-vkGetPhysicalDeviceImageFormatProperties-usage-requiredbitmask or, by
 * 1.4.363, ...-usage-parameter (#166); the policy test accepts those two. */
static void invalid_call(const GpuInstance *instance) {
    VkImageFormatProperties properties;
    (void)vkGetPhysicalDeviceImageFormatProperties(instance->adapters[0].physical_device, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D,
                                                   VK_IMAGE_TILING_OPTIMAL, 0, 0, &properties);
}

int main(void) {
    GpuTestLog log = {0};
    if (gpu_test_log_init(&log) != 0) {
        return GPU_TEST_FAIL;
    }
    GpuInstance *instance = NULL;
    const int status = gpu_test_open(&instance, &log);
    if (status != GPU_TEST_PASS) {
        return status;
    }
    /* GPU-012: each of these calls logs what the call before it raised. A call
     * that does not ends the program with a status the policy test rejects. */
    const GpuAdapter *adapter = gpu_instance_get_adapter(instance, 0);
    GpuAdapterInfo info;
    for (int call = 0; call < 3; call++) {
        const uint32_t before = log.errors;
        invalid_call(instance);
        if (call == 0) {
            (void)gpu_instance_get_adapter_count(instance);
        } else if (call == 1) {
            (void)gpu_instance_is_validation_active(instance);
        } else {
            (void)gpu_adapter_get_info(adapter, &info);
        }
        if (log.errors == before) {
            printf("✗ FAIL: call %d logged no queued error\n", call);
            gpu_instance_destroy(instance);
            return 2;
        }
    }
    gpu_instance_destroy(instance);
    return gpu_test_verdict(&log, GPU_TEST_PASS);
}
